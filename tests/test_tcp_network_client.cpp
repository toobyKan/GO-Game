#include "network/tcp_network_client.hpp"

#include "network/frame_reader.hpp"
#include "network/tcp_listener.hpp"
#include "network/network_codec.hpp"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <memory>
#include <string>
#include <thread>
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

using Clock = std::chrono::steady_clock;

void nap()
{
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
}

// ---------------------------------------------------------------- messages

// A MoveRequest-typed message whose payload starts with `index` (big endian)
// followed by filler, so tests can check ordering and integrity.
WireMessage makeMessage(std::uint32_t index, std::size_t payloadSize)
{
    WireMessage message;
    message.type = network::ProtocolMessageType::MoveRequest;
    message.payload.assign(std::max<std::size_t>(payloadSize, 4), 0xAB);
    message.payload[0] = static_cast<std::uint8_t>(index >> 24);
    message.payload[1] = static_cast<std::uint8_t>(index >> 16);
    message.payload[2] = static_cast<std::uint8_t>(index >> 8);
    message.payload[3] = static_cast<std::uint8_t>(index);
    return message;
}

std::uint32_t indexOf(const WireMessage& message)
{
    return (static_cast<std::uint32_t>(message.payload[0]) << 24) |
           (static_cast<std::uint32_t>(message.payload[1]) << 16) |
           (static_cast<std::uint32_t>(message.payload[2]) << 8) |
           static_cast<std::uint32_t>(message.payload[3]);
}

std::vector<std::uint8_t> frameBytes(const WireMessage& message)
{
    std::vector<std::uint8_t> bytes;
    NetworkCodec::serialize(message, bytes);
    return bytes;
}

void appendBytes(std::vector<std::uint8_t>& to, const std::vector<std::uint8_t>& from)
{
    to.insert(to.end(), from.begin(), from.end());
}

// ----------------------------------------------------------- loopback setup

// A client connected to a real listener on 127.0.0.1. `server` is the
// accepted end, i.e. the test plays the role of the remote peer.
struct Loopback {
    TCPListener listener;
    std::unique_ptr<TCPNetworkClient> client;
    TCPStream server;
    bool ready = false;

    Loopback()
    {
        if (!listener.listenOn("127.0.0.1", 0)) return;
        listener.setNonBlocking(true);

        client = std::make_unique<TCPNetworkClient>("127.0.0.1", listener.localPort());
        if (!client->connect()) return;

        ready = acceptServer();
    }

    bool acceptServer()
    {
        for (int attempt = 0; attempt < 500; ++attempt) {
            const AcceptStatus status = listener.accept(server);
            if (status == AcceptStatus::Accepted) return true;
            if (status == AcceptStatus::Error) return false;
            nap();
        }
        return false;
    }
};

// ------------------------------------------------------------ test helpers

// Runs client.update() and collects delivered messages.
void pump(TCPNetworkClient& client, std::vector<WireMessage>& received, int iterations)
{
    for (int i = 0; i < iterations; ++i) {
        client.update(0.0);
        for (WireMessage& message : client.pollMessages()) {
            received.push_back(std::move(message));
        }
        nap();
    }
}

// Pumps until `count` messages arrived or about two seconds pass.
bool pumpUntilCount(TCPNetworkClient& client, std::vector<WireMessage>& received, std::size_t count)
{
    const auto deadline = Clock::now() + std::chrono::seconds(2);
    while (received.size() < count && Clock::now() < deadline) {
        pump(client, received, 1);
    }
    return received.size() >= count;
}

// The remote peer writes everything it is given (retrying on would-block).
bool serverSendAll(TCPStream& server, const std::vector<std::uint8_t>& bytes)
{
    std::size_t offset = 0;
    const auto deadline = Clock::now() + std::chrono::seconds(2);

    while (offset < bytes.size() && Clock::now() < deadline) {
        const ssize_t count = server.sendSome(bytes.data() + offset, bytes.size() - offset);
        if (count > 0) {
            offset += static_cast<std::size_t>(count);
        } else if (count < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) {
            nap();
        } else {
            return false;
        }
    }

    return offset == bytes.size();
}

// The remote peer reads exactly `size` bytes.
bool serverReceiveExactly(TCPStream& server, std::size_t size, std::vector<std::uint8_t>& out)
{
    out.clear();
    std::uint8_t buffer[4096];
    const auto deadline = Clock::now() + std::chrono::seconds(2);

    while (out.size() < size && Clock::now() < deadline) {
        const ssize_t count = server.receiveSome(buffer, std::min(sizeof(buffer), size - out.size()));
        if (count > 0) {
            out.insert(out.end(), buffer, buffer + count);
        } else if (count < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) {
            nap();
        } else {
            return false;
        }
    }

    return out.size() == size;
}

// ------------------------------------------------------------------- tests

void testSendBeforeConnectFails()
{
    TCPNetworkClient client("127.0.0.1", 1);
    expect(!client.isConnected(), "client is not connected before connect");
    expect(!client.sendMessage(makeMessage(1, 8)),
           "sendMessage fails before connect");
    expect(client.pollMessages().empty(), "nothing to poll before connect");
}

void testConnectToClosedPortFails()
{
    std::uint16_t port = 0;
    {
        TCPListener listener;
        listener.listenOn("127.0.0.1", 0);
        port = listener.localPort();
    } // listener closed: nobody is listening on `port` any more

    TCPNetworkClient client("127.0.0.1", port);
    expect(!client.connect(), "connect to a port nobody listens on fails");
    expect(!client.isConnected(),
           "client stays disconnected after a failed connect");
}

void testConnectSucceeds()
{
    Loopback loopback;
    expect(loopback.ready, "client connects and the server accepts it");
    expect(loopback.ready && loopback.client->isConnected(),
           "client reports connected after connect");
}

void testSendDeliversFrameBytes()
{
    Loopback loopback;
    if (!loopback.ready) { expect(false, "loopback setup"); return; }

    const WireMessage message = makeMessage(42, 16);
    expect(loopback.client->sendMessage(message), "sendMessage queues a frame");

    // Nothing is written until update() runs: sends are queued, not blocking.
    std::vector<WireMessage> unused;
    pump(*loopback.client, unused, 3);

    const std::vector<std::uint8_t> expected = frameBytes(message);
    std::vector<std::uint8_t> actual;
    expect(serverReceiveExactly(loopback.server, expected.size(), actual) && actual == expected,
           "server receives exactly the serialized frame");
}

void testSendPreservesOrder()
{
    Loopback loopback;
    if (!loopback.ready) { expect(false, "loopback setup"); return; }

    std::vector<std::uint8_t> expected;
    for (std::uint32_t i = 0; i < 5; ++i) {
        const WireMessage message = makeMessage(i, 8 + i);
        loopback.client->sendMessage(message);
        appendBytes(expected, frameBytes(message));
    }

    std::vector<WireMessage> unused;
    pump(*loopback.client, unused, 3);

    std::vector<std::uint8_t> actual;
    expect(serverReceiveExactly(loopback.server, expected.size(), actual) && actual == expected,
           "queued frames reach the server back to back, in order");
}

void testReceiveSingleFrame()
{
    Loopback loopback;
    if (!loopback.ready) { expect(false, "loopback setup"); return; }

    const WireMessage sent = makeMessage(7, 20);
    serverSendAll(loopback.server, frameBytes(sent));

    std::vector<WireMessage> received;
    expect(pumpUntilCount(*loopback.client, received, 1), "client receives the frame");
    expect(received.size() == 1 &&
           received[0].type == sent.type &&
           received[0].payload == sent.payload,
           "received message matches what was sent");
}

void testReceiveFrameOneByteAtATime()
{
    Loopback loopback;
    if (!loopback.ready) { expect(false, "loopback setup"); return; }

    const std::vector<std::uint8_t> bytes = frameBytes(makeMessage(9, 12));
    std::vector<WireMessage> received;

    for (std::size_t i = 0; i < bytes.size(); ++i) {
        serverSendAll(loopback.server, std::vector<std::uint8_t>(1, bytes[i]));
        pump(*loopback.client, received, 3);

        if (i + 1 < bytes.size()) {
            expect(received.empty(), "no message before the last byte arrives");
        }
    }

    expect(pumpUntilCount(*loopback.client, received, 1) && received.size() == 1 &&
           indexOf(received[0]) == 9,
           "frame is delivered once its last byte arrives");
}

void testReceiveFrameSplitAcrossUpdates()
{
    Loopback loopback;
    if (!loopback.ready) { expect(false, "loopback setup"); return; }

    const std::vector<std::uint8_t> bytes = frameBytes(makeMessage(3, 40));
    const std::size_t split = NetworkCodec::HeaderSize + 5; // inside the payload

    std::vector<WireMessage> received;
    serverSendAll(loopback.server, std::vector<std::uint8_t>(bytes.begin(), bytes.begin() + split));
    pump(*loopback.client, received, 5);
    expect(received.empty(), "partial frame is held back");

    serverSendAll(loopback.server, std::vector<std::uint8_t>(bytes.begin() + split, bytes.end()));
    expect(pumpUntilCount(*loopback.client, received, 1) && indexOf(received[0]) == 3,
           "frame completes when the rest arrives");
}

void testReceiveCoalescedFrames()
{
    Loopback loopback;
    if (!loopback.ready) { expect(false, "loopback setup"); return; }

    std::vector<std::uint8_t> bytes;
    for (std::uint32_t i = 0; i < 4; ++i) {
        appendBytes(bytes, frameBytes(makeMessage(i, 10)));
    }
    serverSendAll(loopback.server, bytes); // one send(), four frames

    std::vector<WireMessage> received;
    expect(pumpUntilCount(*loopback.client, received, 4), "all four frames are delivered");

    bool inOrder = received.size() == 4;
    for (std::size_t i = 0; inOrder && i < received.size(); ++i) {
        inOrder = indexOf(received[i]) == i;
    }
    expect(inOrder, "coalesced frames keep their order");
}

void testPollMessagesDrains()
{
    Loopback loopback;
    if (!loopback.ready) { expect(false, "loopback setup"); return; }

    serverSendAll(loopback.server, frameBytes(makeMessage(1, 8)));

    std::vector<WireMessage> received;
    pumpUntilCount(*loopback.client, received, 1);

    expect(loopback.client->pollMessages().empty(),
           "pollMessages returns each message only once");
}

void testFrameBeforeServerCloseIsStillDelivered()
{
    Loopback loopback;
    if (!loopback.ready) { expect(false, "loopback setup"); return; }

    // The frame and the FIN reach the client together: the same update()
    // decodes the frame and then sees the close.
    serverSendAll(loopback.server, frameBytes(makeMessage(5, 8)));
    loopback.server.close();

    std::vector<WireMessage> received;
    pump(*loopback.client, received, 20);

    expect(received.size() == 1 && indexOf(received[0]) == 5,
           "a frame received just before the close is not lost");
    expect(!loopback.client->isConnected(),
           "client notices the server closed the connection");
}

void testServerCloseDisconnectsClient()
{
    Loopback loopback;
    if (!loopback.ready) { expect(false, "loopback setup"); return; }

    loopback.server.close();

    std::vector<WireMessage> received;
    pump(*loopback.client, received, 20);

    expect(received.empty(), "no messages from a plain close");
    expect(!loopback.client->isConnected(),
           "client reports disconnected after the server closed");
    expect(!loopback.client->sendMessage(makeMessage(1, 8)),
           "sendMessage fails after the server closed");
}

void testGarbageDisconnectsClient()
{
    Loopback loopback;
    if (!loopback.ready) { expect(false, "loopback setup"); return; }

    serverSendAll(loopback.server, std::vector<std::uint8_t>{99, 0, 0, 0, 0, 0, 0, 0});

    std::vector<WireMessage> received;
    pump(*loopback.client, received, 20);

    expect(received.empty(), "garbage produces no messages");
    expect(!loopback.client->isConnected(),
           "client drops a connection that sent an invalid frame");
}

void testOversizedLengthDisconnectsClient()
{
    Loopback loopback;
    if (!loopback.ready) { expect(false, "loopback setup"); return; }

    std::vector<std::uint8_t> bytes = frameBytes(makeMessage(1, 8));
    bytes[3] = 0xff; // payload length -> far above the maximum
    bytes[4] = 0xff;
    bytes[5] = 0xff;
    bytes[6] = 0xff;
    bytes.resize(NetworkCodec::HeaderSize); // only the header ever arrives
    serverSendAll(loopback.server, bytes);

    std::vector<WireMessage> received;
    pump(*loopback.client, received, 20);

    expect(!loopback.client->isConnected(),
           "oversized length is rejected without waiting for the payload");
}

void testGoodFrameThenGarbageKeepsTheFrame()
{
    Loopback loopback;
    if (!loopback.ready) { expect(false, "loopback setup"); return; }

    std::vector<std::uint8_t> bytes = frameBytes(makeMessage(11, 8));
    bytes.push_back(99); // corrupt byte right after a valid frame
    serverSendAll(loopback.server, bytes);

    std::vector<WireMessage> received;
    pump(*loopback.client, received, 20);

    expect(received.size() == 1 && indexOf(received[0]) == 11,
           "valid frame before the corruption is still delivered");
    expect(!loopback.client->isConnected(),
           "client disconnects after the corruption");
}

void testExplicitDisconnect()
{
    Loopback loopback;
    if (!loopback.ready) { expect(false, "loopback setup"); return; }

    loopback.client->disconnect();
    expect(!loopback.client->isConnected(), "client reports disconnected after disconnect()");
    expect(!loopback.client->sendMessage(makeMessage(1, 8)),
           "sendMessage fails after disconnect()");

    std::uint8_t buffer[4];
    // The server sees end-of-stream.
    ssize_t count = -1;
    for (int attempt = 0; attempt < 500 && count < 0; ++attempt) {
        count = loopback.server.receiveSome(buffer, sizeof(buffer));
        if (count < 0) nap();
    }
    expect(count == 0, "server sees the client close the connection");
}

void testReconnect()
{
    Loopback loopback;
    if (!loopback.ready) { expect(false, "loopback setup"); return; }

    loopback.client->disconnect();
    expect(loopback.client->connect(), "client can connect again");
    expect(loopback.client->isConnected(), "client reports connected after reconnecting");

    TCPStream secondServer;
    bool accepted = false;
    for (int attempt = 0; attempt < 500 && !accepted; ++attempt) {
        accepted = loopback.listener.accept(secondServer) == AcceptStatus::Accepted;
        if (!accepted) nap();
    }
    expect(accepted, "server accepts the second connection");

    serverSendAll(secondServer, frameBytes(makeMessage(21, 8)));

    std::vector<WireMessage> received;
    expect(pumpUntilCount(*loopback.client, received, 1) && indexOf(received[0]) == 21,
           "reconnected client receives frames");
}

void testReconnectDiscardsStaleBytes()
{
    Loopback loopback;
    if (!loopback.ready) { expect(false, "loopback setup"); return; }

    // Leave half a frame in the reader, then reconnect.
    const std::vector<std::uint8_t> bytes = frameBytes(makeMessage(1, 30));
    serverSendAll(loopback.server, std::vector<std::uint8_t>(bytes.begin(), bytes.begin() + 10));
    std::vector<WireMessage> received;
    pump(*loopback.client, received, 5);

    loopback.client->connect(); // disconnects first, then reconnects

    TCPStream secondServer;
    for (int attempt = 0; attempt < 500; ++attempt) {
        if (loopback.listener.accept(secondServer) == AcceptStatus::Accepted) break;
        nap();
    }

    serverSendAll(secondServer, frameBytes(makeMessage(2, 8)));
    expect(pumpUntilCount(*loopback.client, received, 1) && indexOf(received[0]) == 2,
           "half a frame from the old connection does not corrupt the new one");
}

void testManyFramesSentToServer()
{
    Loopback loopback;
    if (!loopback.ready) { expect(false, "loopback setup"); return; }

    // About 5 MB: far more than the socket buffers hold, so flushOutgoing()
    // must cope with partial writes and would-block.
    const std::uint32_t total = 5000;
    for (std::uint32_t i = 0; i < total; ++i) {
        expect(loopback.client->sendMessage(makeMessage(i, 1024)), "queue large burst");
    }

    FrameReader reader;
    std::uint32_t next = 0;
    bool inOrder = true;
    std::uint8_t buffer[65536];
    const auto deadline = Clock::now() + std::chrono::seconds(10);

    while (next < total && Clock::now() < deadline) {
        loopback.client->update(0.0);

        const ssize_t count = loopback.server.receiveSome(buffer, sizeof(buffer));
        if (count > 0) {
            reader.append(buffer, static_cast<std::size_t>(count));
            WireMessage message;
            while (reader.next(message) == FrameStatus::Frame) {
                inOrder = inOrder && indexOf(message) == next && message.payload.size() == 1024;
                ++next;
            }
        }
    }

    expect(next == total, "server receives every queued frame");
    expect(inOrder, "frames arrive intact and in order despite partial writes");
}

void testManyFramesReceivedFromServer()
{
    Loopback loopback;
    if (!loopback.ready) { expect(false, "loopback setup"); return; }

    const std::uint32_t total = 5000;
    std::vector<std::uint8_t> bytes;
    for (std::uint32_t i = 0; i < total; ++i) {
        appendBytes(bytes, frameBytes(makeMessage(i, 1024)));
    }

    std::vector<WireMessage> received;
    std::size_t offset = 0;
    const auto deadline = Clock::now() + std::chrono::seconds(10);

    while (received.size() < total && Clock::now() < deadline) {
        if (offset < bytes.size()) {
            const ssize_t count = loopback.server.sendSome(
                bytes.data() + offset, std::min<std::size_t>(65536, bytes.size() - offset));
            if (count > 0) offset += static_cast<std::size_t>(count);
        }

        loopback.client->update(0.0);
        for (WireMessage& message : loopback.client->pollMessages()) {
            received.push_back(std::move(message));
        }
    }

    bool inOrder = received.size() == total;
    for (std::size_t i = 0; inOrder && i < received.size(); ++i) {
        inOrder = indexOf(received[i]) == i && received[i].payload.size() == 1024;
    }

    expect(received.size() == total, "client receives every frame");
    expect(inOrder, "frames arrive intact and in order");
}

} // namespace

int main()
{
    testSendBeforeConnectFails();
    testConnectToClosedPortFails();
    testConnectSucceeds();
    testSendDeliversFrameBytes();
    testSendPreservesOrder();
    testReceiveSingleFrame();
    testReceiveFrameOneByteAtATime();
    testReceiveFrameSplitAcrossUpdates();
    testReceiveCoalescedFrames();
    testPollMessagesDrains();
    testFrameBeforeServerCloseIsStillDelivered();
    testServerCloseDisconnectsClient();
    testGarbageDisconnectsClient();
    testOversizedLengthDisconnectsClient();
    testGoodFrameThenGarbageKeepsTheFrame();
    testExplicitDisconnect();
    testReconnect();
    testReconnectDiscardsStaleBytes();
    testManyFramesSentToServer();
    testManyFramesReceivedFromServer();

    if (failures != 0) {
        std::cerr << failures << " test(s) failed\n";
        return 1;
    }

    std::cout << "All TCP network client tests passed\n";
    return 0;
}
