#include "network/tcp_listener.hpp"

#include <cerrno>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {

int failures = 0;

void expect(bool condition, const std::string& description)
{
    if (!condition) {
        ++failures;
        std::cerr << "FAIL: " << description << '\n';
    }
}

// Loopback connects complete into the listen backlog, so a single thread can
// connect() and then accept(). The accepted socket is non-blocking, so poll
// briefly instead of assuming the bytes are already there.
ssize_t receiveWithRetry(TCPStream& socket, std::uint8_t* buffer, std::size_t capacity)
{
    for (int attempt = 0; attempt < 200; ++attempt) {
        const ssize_t count = socket.receiveSome(buffer, capacity);
        if (count >= 0) return count;
        if (errno != EAGAIN && errno != EWOULDBLOCK) return -1;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return -1;
}

AcceptStatus acceptWithRetry(TCPListener& listener, TCPStream& out)
{
    AcceptStatus status = AcceptStatus::WouldBlock;
    for (int attempt = 0; attempt < 200 && status == AcceptStatus::WouldBlock; ++attempt) {
        status = listener.accept(out);
        if (status == AcceptStatus::WouldBlock) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    }
    return status;
}

void testDefaultListenerIsClosed()
{
    TCPListener listener;
    TCPStream accepted;

    expect(!listener.isOpen(), "default listener is closed");
    expect(listener.localPort() == 0, "closed listener has no port");
    expect(!listener.setNonBlocking(true), "closed listener cannot change blocking mode");
    expect(listener.accept(accepted) == AcceptStatus::Error,
           "accept on a closed listener is an error");
}

void testListenOnEphemeralPort()
{
    TCPListener listener;

    expect(listener.listenOn("127.0.0.1", 0), "listen on an ephemeral port");
    expect(listener.isOpen(), "listener is open after listenOn");
    expect(listener.localPort() != 0, "OS assigned a real port");
}

void testListenOnInvalidHostFails()
{
    TCPListener listener;

    expect(!listener.listenOn("not a valid host!", 0), "invalid host fails");
    expect(!listener.isOpen(), "listener stays closed after a failed listenOn");
}

void testListenOnPortInUseFails()
{
    TCPListener first;
    expect(first.listenOn("127.0.0.1", 0), "first listener binds");

    TCPListener second;
    expect(!second.listenOn("127.0.0.1", first.localPort()),
           "second listener cannot bind a port that is already listening");
    expect(!second.isOpen(), "failed listener stays closed");
}

void testAcceptWouldBlockWithoutClient()
{
    TCPListener listener;
    listener.listenOn("127.0.0.1", 0);
    expect(listener.setNonBlocking(true), "listener switches to non-blocking");

    TCPStream accepted;
    expect(listener.accept(accepted) == AcceptStatus::WouldBlock,
           "accept with no pending client would block");
    expect(!accepted.isOpen(), "no socket is produced on WouldBlock");
}

void testAcceptsClientAndExchangesBytes()
{
    TCPListener listener;
    listener.listenOn("127.0.0.1", 0);
    listener.setNonBlocking(true);

    TCPStream client;
    expect(client.connectTo("127.0.0.1", listener.localPort()),
           "client connects to the listener");

    TCPStream server;
    expect(acceptWithRetry(listener, server) == AcceptStatus::Accepted,
           "listener accepts the pending client");
    expect(server.isOpen(), "accepted socket is open");

    const std::uint8_t outbound[3] = {1, 2, 3};
    expect(client.sendSome(outbound, sizeof(outbound)) == 3,
           "client sends 3 bytes");

    std::uint8_t buffer[8] = {};
    expect(receiveWithRetry(server, buffer, sizeof(buffer)) == 3 &&
           buffer[0] == 1 && buffer[1] == 2 && buffer[2] == 3,
           "server receives the client's bytes");

    const std::uint8_t reply[2] = {9, 8};
    expect(server.sendSome(reply, sizeof(reply)) == 2,
           "server sends 2 bytes");

    expect(receiveWithRetry(client, buffer, sizeof(buffer)) == 2 &&
           buffer[0] == 9 && buffer[1] == 8,
           "client receives the server's bytes");
}

void testAcceptedSocketIsNonBlocking()
{
    TCPListener listener;
    listener.listenOn("127.0.0.1", 0);
    listener.setNonBlocking(true);

    TCPStream client;
    client.connectTo("127.0.0.1", listener.localPort());

    TCPStream server;
    acceptWithRetry(listener, server);

    std::uint8_t buffer[8];
    errno = 0;
    const ssize_t count = server.receiveSome(buffer, sizeof(buffer));
    expect(count == -1 && (errno == EAGAIN || errno == EWOULDBLOCK),
           "accepted socket reports would-block instead of blocking");
}

void testPeerCloseIsDetected()
{
    TCPListener listener;
    listener.listenOn("127.0.0.1", 0);
    listener.setNonBlocking(true);

    TCPStream client;
    client.connectTo("127.0.0.1", listener.localPort());

    TCPStream server;
    acceptWithRetry(listener, server);

    client.close();

    std::uint8_t buffer[8];
    expect(receiveWithRetry(server, buffer, sizeof(buffer)) == 0,
           "receive returns 0 after the peer closes");
}

void testAcceptsMultipleClients()
{
    TCPListener listener;
    listener.listenOn("127.0.0.1", 0);
    listener.setNonBlocking(true);

    TCPStream clientA;
    TCPStream clientB;
    clientA.connectTo("127.0.0.1", listener.localPort());
    clientB.connectTo("127.0.0.1", listener.localPort());

    TCPStream serverA;
    TCPStream serverB;
    expect(acceptWithRetry(listener, serverA) == AcceptStatus::Accepted,
           "first client accepted");
    expect(acceptWithRetry(listener, serverB) == AcceptStatus::Accepted,
           "second client accepted");

    // The two accepted sockets must be distinct connections.
    const std::uint8_t fromA = 0xA;
    const std::uint8_t fromB = 0xB;
    clientA.sendSome(&fromA, 1);
    clientB.sendSome(&fromB, 1);

    std::uint8_t buffer[4] = {};
    expect(receiveWithRetry(serverA, buffer, sizeof(buffer)) == 1 && buffer[0] == 0xA,
           "first accepted socket is the first client");
    expect(receiveWithRetry(serverB, buffer, sizeof(buffer)) == 1 && buffer[0] == 0xB,
           "second accepted socket is the second client");
}

void testAcceptOverwritesPreviousSocket()
{
    TCPListener listener;
    listener.listenOn("127.0.0.1", 0);
    listener.setNonBlocking(true);

    TCPStream clientA;
    TCPStream clientB;
    clientA.connectTo("127.0.0.1", listener.localPort());
    clientB.connectTo("127.0.0.1", listener.localPort());

    TCPStream server;
    acceptWithRetry(listener, server);
    expect(acceptWithRetry(listener, server) == AcceptStatus::Accepted,
           "reusing the same TCPStream for a second accept works");

    // The first accepted connection was closed by the overwrite,
    // so clientA sees the end of the stream.
    std::uint8_t buffer[4];
    expect(receiveWithRetry(clientA, buffer, sizeof(buffer)) == 0,
           "overwritten accepted socket was closed, not leaked");
}

void testPortCanBeRebound()
{
    TCPListener first;
    first.listenOn("127.0.0.1", 0);
    first.setNonBlocking(true);
    const std::uint16_t port = first.localPort();

    // Leave a connection behind so the port goes through TIME_WAIT.
    TCPStream client;
    client.connectTo("127.0.0.1", port);
    TCPStream server;
    acceptWithRetry(first, server);
    server.close();
    client.close();
    first.close();

    TCPListener second;
    expect(second.listenOn("127.0.0.1", port),
           "SO_REUSEADDR allows rebinding right after close");
}

void testClose()
{
    TCPListener listener;
    listener.listenOn("127.0.0.1", 0);
    listener.close();

    expect(!listener.isOpen(), "closed listener is not open");
    expect(listener.localPort() == 0, "closed listener has no port");

    listener.close();
    expect(!listener.isOpen(), "closing twice is harmless");
}

void testListenOnTwiceReplacesListener()
{
    TCPListener listener;
    listener.listenOn("127.0.0.1", 0);
    const std::uint16_t firstPort = listener.localPort();

    expect(listener.listenOn("127.0.0.1", 0), "listenOn can be called again");

    // The first port was released, so a new listener can take it.
    TCPListener other;
    expect(other.listenOn("127.0.0.1", firstPort),
           "first port is released when listenOn is called again");
}

void testMove()
{
    TCPListener original;
    original.listenOn("127.0.0.1", 0);
    const std::uint16_t port = original.localPort();

    TCPListener moved(std::move(original));
    expect(moved.isOpen() && moved.localPort() == port,
           "move constructor transfers the listener");
    expect(!original.isOpen(), "moved-from listener is closed");

    TCPListener assigned;
    assigned = std::move(moved);
    expect(assigned.isOpen() && assigned.localPort() == port,
           "move assignment transfers the listener");
    expect(!moved.isOpen(), "move-assigned-from listener is closed");
}

} // namespace

int main()
{
    testDefaultListenerIsClosed();
    testListenOnEphemeralPort();
    testListenOnInvalidHostFails();
    testListenOnPortInUseFails();
    testAcceptWouldBlockWithoutClient();
    testAcceptsClientAndExchangesBytes();
    testAcceptedSocketIsNonBlocking();
    testPeerCloseIsDetected();
    testAcceptsMultipleClients();
    testAcceptOverwritesPreviousSocket();
    testPortCanBeRebound();
    testClose();
    testListenOnTwiceReplacesListener();
    testMove();

    if (failures != 0) {
        std::cerr << failures << " test(s) failed\n";
        return 1;
    }

    std::cout << "All TCP listener tests passed\n";
    return 0;
}
