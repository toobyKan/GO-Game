#include "server/game_server.hpp"

#include "network/network_codec.hpp"
#include "network/tcp_network_client.hpp"
#include "network/tcp_stream.hpp"

#include <cerrno>
#include <chrono>
#include <cstdint>
#include <memory>
#include <iostream>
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

// Pause between pump rounds. Loopback delivers in microseconds, so a short
// nap is enough; it also sets how long the fixed-round "nothing arrives"
// checks wait. The pumpUntil* helpers scale their attempts by it.
constexpr auto PumpNap = std::chrono::microseconds(200);
constexpr int UntilAttempts = 1000;   // x 10 rounds x PumpNap = ~2 seconds

// Runs the server and every client for a fixed number of rounds, with a short
// nap so the kernel can deliver connects and closes on loopback. Everything
// is single-threaded: step(0) never waits, update() never blocks.
void pump(GameServer& server, const std::vector<TCPNetworkClient*>& clients, int rounds = 30)
{
    for (int round = 0; round < rounds; ++round) {
        server.step(0);
        for (TCPNetworkClient* client : clients) {
            client->update(0.0);
        }
        std::this_thread::sleep_for(PumpNap);
    }
}

// Pumps until the server holds `count` connections (or ~2 seconds pass).
bool pumpUntilConnections(GameServer& server,
                          const std::vector<TCPNetworkClient*>& clients,
                          std::size_t count)
{
    for (int attempt = 0; attempt < UntilAttempts; ++attempt) {
        if (server.connectionCount() == count) return true;
        pump(server, clients, 10);
    }
    return server.connectionCount() == count;
}

// A raw stream lets a test send bytes no well-behaved client would send.
// Returns what receiveSome() eventually reports: 0 means the server closed it.
ssize_t waitForServerClose(GameServer& server, TCPStream& stream)
{
    stream.setNonBlocking(true);
    std::uint8_t buffer[16];
    for (int attempt = 0; attempt < 200; ++attempt) {
        server.step(0);
        const ssize_t count = stream.receiveSome(buffer, sizeof(buffer));
        if (count >= 0) return count;
        if (errno != EAGAIN && errno != EWOULDBLOCK) return -1;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return -1;
}

// ------------------------------------------------------- stage 4 helpers

// A real TCP client plus every message it has received so far.
struct TestClient {
    explicit TestClient(std::uint16_t port) : net("127.0.0.1", port) {}

    TCPNetworkClient net;
    std::vector<WireMessage> received;
};

// Runs the server and the clients for `rounds`, collecting what each receives.
void pumpCollect(GameServer& server, const std::vector<TestClient*>& clients, int rounds = 30)
{
    for (int round = 0; round < rounds; ++round) {
        server.step(0);
        for (TestClient* client : clients) {
            client->net.update(0.0);
            for (WireMessage& message : client->net.pollMessages()) {
                client->received.push_back(std::move(message));
            }
        }
        std::this_thread::sleep_for(PumpNap);
    }
}

// Pumps until every client has at least `count` messages (or ~2 seconds pass).
bool pumpUntilReceived(GameServer& server, const std::vector<TestClient*>& clients, std::size_t count)
{
    for (int attempt = 0; attempt < UntilAttempts; ++attempt) {
        bool done = true;
        for (TestClient* client : clients) {
            done = done && client->received.size() >= count;
        }
        if (done) return true;
        pumpCollect(server, clients, 10);
    }
    return false;
}

// Connects the clients that are not connected yet (connect() on a connected
// client would drop and reopen its connection), then pumps until the server
// has accepted them. Already-connected clients are only pumped.
void connectAll(GameServer& server, const std::vector<TestClient*>& clients)
{
    std::size_t newlyConnected = 0;
    for (TestClient* client : clients) {
        if (client->net.isConnected()) continue;
        client->net.connect();
        ++newlyConnected;
    }
    pumpUntilConnections(server, {}, server.connectionCount() + newlyConnected);
    pumpCollect(server, clients, 5);
}

void sendFindMatch(TestClient& client)
{
    WireMessage message;
    NetworkCodec::encode(network::FindMatchRequest{}, message);
    client.net.sendMessage(message);
}

void sendCancelMatch(TestClient& client)
{
    WireMessage message;
    NetworkCodec::encode(network::CancelMatchRequest{}, message);
    client.net.sendMessage(message);
}

// Decodes the client's only message as MatchFound. False if the client did
// not receive exactly one message, or it is not a valid MatchFound.
bool onlyMatchFound(const TestClient& client, network::MatchFound& out)
{
    return client.received.size() == 1 &&
           NetworkCodec::decode(client.received[0], out);
}

const std::uint8_t BlackValue = static_cast<std::uint8_t>(Stone::Black);
const std::uint8_t WhiteValue = static_cast<std::uint8_t>(Stone::White);

// ------------------------------------------------------- stage 5 helpers

const int BoardSize = 9;

void sendMove(TestClient& client, std::uint32_t matchId, std::uint32_t sequence, int x, int y)
{
    network::MoveRequest request;
    request.matchId = matchId;
    request.sequenceNumber = sequence;
    request.x = static_cast<std::int16_t>(x);
    request.y = static_cast<std::int16_t>(y);

    WireMessage message;
    NetworkCodec::encode(request, message);
    client.net.sendMessage(message);
}

// Connects `black` then `white`, pairs them, and returns the match ID.
// Connection order decides colours, so `black` really is Black.
// Clears both inboxes so later checks only see what happens next.
std::uint32_t startMatch(GameServer& server, TestClient& black, TestClient& white)
{
    connectAll(server, {&black});
    connectAll(server, {&black, &white});

    sendFindMatch(black);
    sendFindMatch(white);
    pumpUntilReceived(server, {&black, &white}, 1);

    network::MatchFound found{};
    const bool ok = onlyMatchFound(black, found) && found.localPlayer == BlackValue;
    expect(ok, "startMatch: black client is paired as Black");

    black.received.clear();
    white.received.clear();
    return found.matchId;
}

bool lastSnapshot(const TestClient& client, network::BoardSnapshot& out)
{
    return !client.received.empty() &&
           NetworkCodec::decode(client.received.back(), out);
}

bool lastRejection(const TestClient& client, network::MoveRejected& out)
{
    return !client.received.empty() &&
           NetworkCodec::decode(client.received.back(), out);
}

std::uint8_t stoneAt(const network::BoardSnapshot& snapshot, int x, int y)
{
    const std::size_t index = static_cast<std::size_t>(y * BoardSize + x);
    return index < snapshot.stones.size() ? snapshot.stones[index] : 0xff;
}

void testNewServerIsEmpty()
{
    GameServer server(9);

    expect(server.connectionCount() == 0, "new server has no connections");
    expect(!server.hasActiveMatch(), "new server has no active match");
}

void testStepOnUnstartedServerIsHarmless()
{
    GameServer server(9);
    server.step(0);

    expect(server.connectionCount() == 0, "step() before start() changes nothing");
}

void testStartOnEphemeralPort()
{
    GameServer server(9);

    expect(server.port() == 0, "port is 0 before start()");
    expect(server.start("127.0.0.1", 0), "server starts on an ephemeral port");
    expect(server.port() != 0, "OS assigned a real port");
}

void testStartFailsOnPortInUse()
{
    GameServer first(9);
    first.start("127.0.0.1", 0);

    GameServer second(9);
    expect(!second.start("127.0.0.1", first.port()),
           "second server cannot start on a port already in use");
    expect(second.port() == 0, "failed server has no port");
}

void testStepWithoutClientsAcceptsNothing()
{
    GameServer server(9);
    server.start("127.0.0.1", 0);

    pump(server, {});

    expect(server.connectionCount() == 0, "no connections without clients");
}

void testAcceptsOneClient()
{
    GameServer server(9);
    server.start("127.0.0.1", 0);

    TCPNetworkClient client("127.0.0.1", server.port());
    expect(client.connect(), "client connects");

    pump(server, {&client});

    expect(server.connectionCount() == 1, "server holds one connection");
    expect(client.isConnected(), "client stays connected");
}

void testSecondClientDoesNotDisturbFirst()
{
    GameServer server(9);
    server.start("127.0.0.1", 0);

    TCPNetworkClient first("127.0.0.1", server.port());
    TCPNetworkClient second("127.0.0.1", server.port());

    first.connect();
    pump(server, {&first});

    second.connect();
    pump(server, {&first, &second});

    expect(server.connectionCount() == 2, "server holds two connections");
    expect(first.isConnected(), "first client is still connected after the second joins");
    expect(second.isConnected(), "second client is connected");
}

void testBothClientsConnectingAtOnce()
{
    GameServer server(9);
    server.start("127.0.0.1", 0);

    TCPNetworkClient first("127.0.0.1", server.port());
    TCPNetworkClient second("127.0.0.1", server.port());

    // Both are waiting in the backlog before the server runs a single step,
    // so one acceptNewConnections() call must take both.
    first.connect();
    second.connect();
    pump(server, {&first, &second});

    expect(server.connectionCount() == 2, "both pending clients are accepted");
    expect(first.isConnected() && second.isConnected(), "both clients stay connected");
}

void testThirdClientIsTurnedAway()
{
    GameServer server(9, 2);
    server.start("127.0.0.1", 0);

    TCPNetworkClient first("127.0.0.1", server.port());
    TCPNetworkClient second("127.0.0.1", server.port());
    TCPNetworkClient third("127.0.0.1", server.port());

    first.connect();
    second.connect();
    pump(server, {&first, &second});

    // The TCP handshake completes in the kernel, so connect() itself
    // succeeds; the server then accepts and immediately closes it.
    expect(third.connect(), "third client's TCP connect succeeds");
    pump(server, {&first, &second, &third});

    expect(server.connectionCount() == 2, "server stays at two connections");
    expect(!third.isConnected(), "third client sees the server close it");
    expect(first.isConnected() && second.isConnected(),
           "the two accepted clients are unaffected");
}

void testManyExtraClientsAreAllTurnedAway()
{
    GameServer server(9, 2);
    server.start("127.0.0.1", 0);

    std::vector<TCPNetworkClient> clients;
    clients.reserve(6);
    for (int i = 0; i < 6; ++i) {
        clients.emplace_back("127.0.0.1", server.port());
    }

    std::vector<TCPNetworkClient*> pointers;
    for (TCPNetworkClient& client : clients) {
        client.connect();
        pointers.push_back(&client);
    }
    pump(server, pointers);

    int connected = 0;
    for (TCPNetworkClient& client : clients) {
        if (client.isConnected()) ++connected;
    }

    expect(server.connectionCount() == 2, "cap holds with a burst of six clients");
    expect(connected == 2, "exactly two clients remain connected");
}

void testClientDisconnectIsNoticed()
{
    GameServer server(9);
    server.start("127.0.0.1", 0);

    TCPNetworkClient client("127.0.0.1", server.port());
    client.connect();
    pump(server, {&client});
    expect(server.connectionCount() == 1, "client connected");

    client.disconnect();
    expect(pumpUntilConnections(server, {&client}, 0),
           "server removes a connection whose client disconnected");
}

void testOnlyTheLeaverIsRemoved()
{
    GameServer server(9);
    server.start("127.0.0.1", 0);

    TCPNetworkClient staying("127.0.0.1", server.port());
    TCPNetworkClient leaving("127.0.0.1", server.port());
    staying.connect();
    leaving.connect();
    pump(server, {&staying, &leaving});

    leaving.disconnect();
    expect(pumpUntilConnections(server, {&staying, &leaving}, 1),
           "only the disconnected client is removed");
    expect(staying.isConnected(), "the other client stays connected");
}

void testFreedSlotIsReused()
{
    GameServer server(9);
    server.start("127.0.0.1", 0);

    TCPNetworkClient first("127.0.0.1", server.port());
    TCPNetworkClient second("127.0.0.1", server.port());
    first.connect();
    second.connect();
    pump(server, {&first, &second});

    second.disconnect();
    pumpUntilConnections(server, {&first, &second}, 1);

    TCPNetworkClient replacement("127.0.0.1", server.port());
    replacement.connect();
    pump(server, {&first, &replacement});

    expect(server.connectionCount() == 2, "a freed slot accepts a new client");
    expect(replacement.isConnected(), "the replacement client stays connected");
    expect(first.isConnected(), "the original client is unaffected");
}

void testValidMessageKeepsConnection()
{
    GameServer server(9);
    server.start("127.0.0.1", 0);

    TCPNetworkClient client("127.0.0.1", server.port());
    client.connect();
    pump(server, {&client});

    WireMessage message;
    NetworkCodec::encode(network::FindMatchRequest{}, message);
    expect(client.sendMessage(message), "client sends a valid message");
    pump(server, {&client});

    expect(server.connectionCount() == 1, "a valid message does not drop the client");
    expect(client.isConnected(), "client stays connected after sending");
}

void testGarbageClosesConnection()
{
    GameServer server(9);
    server.start("127.0.0.1", 0);

    TCPStream raw;
    expect(raw.connectTo("127.0.0.1", server.port()), "raw stream connects");
    pumpUntilConnections(server, {}, 1);

    const std::uint8_t badVersion[] = {99, 0, 0, 0, 0, 0, 0};
    raw.sendSome(badVersion, sizeof(badVersion));

    expect(waitForServerClose(server, raw) == 0,
           "server closes a connection that sends an invalid frame");
    expect(server.connectionCount() == 0, "the bad connection is removed");
}

void testOversizedLengthClosesConnection()
{
    GameServer server(9);
    server.start("127.0.0.1", 0);

    TCPStream raw;
    raw.connectTo("127.0.0.1", server.port());
    pumpUntilConnections(server, {}, 1);

    // A valid version and type, but a payload length far above the maximum.
    // Only the header is ever sent: the server must not wait for the payload.
    WireMessage message;
    NetworkCodec::encode(network::FindMatchRequest{}, message);
    std::vector<std::uint8_t> header;
    NetworkCodec::serialize(message, header);
    header[3] = 0xff;
    header[4] = 0xff;
    header[5] = 0xff;
    header[6] = 0xff;
    raw.sendSome(header.data(), header.size());

    expect(waitForServerClose(server, raw) == 0,
           "server closes a connection that announces an oversized payload");
    expect(server.connectionCount() == 0, "the oversized connection is removed");
}

void testPartialFrameKeepsConnection()
{
    GameServer server(9);
    server.start("127.0.0.1", 0);

    TCPStream raw;
    raw.connectTo("127.0.0.1", server.port());
    pumpUntilConnections(server, {}, 1);

    // Half a valid header: the server must keep waiting, not drop the client.
    WireMessage message;
    NetworkCodec::encode(network::FindMatchRequest{}, message);
    std::vector<std::uint8_t> bytes;
    NetworkCodec::serialize(message, bytes);
    raw.sendSome(bytes.data(), 3);
    pump(server, {});

    expect(server.connectionCount() == 1, "a partial frame keeps the connection open");

    raw.sendSome(bytes.data() + 3, bytes.size() - 3);
    pump(server, {});
    expect(server.connectionCount() == 1, "completing the frame keeps the connection open");
}

void testTwoSearchersArePaired()
{
    GameServer server(9);
    server.start("127.0.0.1", 0);

    TestClient a(server.port());
    TestClient b(server.port());
    connectAll(server, {&a, &b});

    sendFindMatch(a);
    sendFindMatch(b);
    expect(pumpUntilReceived(server, {&a, &b}, 1), "both searchers receive a message");

    network::MatchFound forA{};
    network::MatchFound forB{};
    expect(onlyMatchFound(a, forA), "first client receives exactly one MatchFound");
    expect(onlyMatchFound(b, forB), "second client receives exactly one MatchFound");

    expect(forA.matchId == forB.matchId, "both players share one match ID");
    expect(forA.boardSize == 9 && forB.boardSize == 9, "MatchFound carries the board size");
    expect(forA.startingPlayer == BlackValue && forB.startingPlayer == BlackValue,
           "Black starts");
    expect(forA.localPlayer != forB.localPlayer, "players get opposite colours");
    expect(server.hasActiveMatch(), "server has an active match");
}

void testColoursFollowConnectionOrder()
{
    // Colours are assigned in connection order (the order of connections_),
    // not in the order the requests arrive: the client that connected first
    // is Black even if it searches second.
    GameServer server(9);
    server.start("127.0.0.1", 0);

    TestClient first(server.port());
    TestClient second(server.port());
    connectAll(server, {&first});
    connectAll(server, {&first, &second});

    sendFindMatch(second);
    pumpCollect(server, {&first, &second});
    sendFindMatch(first);
    pumpUntilReceived(server, {&first, &second}, 1);

    network::MatchFound forFirst{};
    network::MatchFound forSecond{};
    expect(onlyMatchFound(first, forFirst) && forFirst.localPlayer == BlackValue,
           "earlier connection is Black, even when it searches second");
    expect(onlyMatchFound(second, forSecond) && forSecond.localPlayer == WhiteValue,
           "later connection is White, even when it searches first");
}

void testOneSearcherIsNotEnough()
{
    GameServer server(9);
    server.start("127.0.0.1", 0);

    TestClient a(server.port());
    connectAll(server, {&a});

    sendFindMatch(a);
    pumpCollect(server, {&a}, 50);

    expect(a.received.empty(), "a lone searcher receives nothing");
    expect(!server.hasActiveMatch(), "no match with a single searcher");
}

void testIdleClientIsNotMatched()
{
    GameServer server(9);
    server.start("127.0.0.1", 0);

    TestClient searching(server.port());
    TestClient idle(server.port());
    connectAll(server, {&searching, &idle});

    sendFindMatch(searching);
    pumpCollect(server, {&searching, &idle}, 50);

    expect(searching.received.empty() && idle.received.empty(),
           "nobody is told about a match");
    expect(!server.hasActiveMatch(), "an idle client is not pulled into a match");
}

void testCancelledSearcherIsNotMatched()
{
    GameServer server(9);
    server.start("127.0.0.1", 0);

    TestClient a(server.port());
    TestClient b(server.port());
    connectAll(server, {&a, &b});

    sendFindMatch(a);
    pumpCollect(server, {&a, &b});
    sendCancelMatch(a);
    pumpCollect(server, {&a, &b});

    sendFindMatch(b);
    pumpCollect(server, {&a, &b}, 50);

    expect(a.received.empty() && b.received.empty(), "no match after a cancel");
    expect(!server.hasActiveMatch(), "cancel takes the client out of the search");

    // Searching again after cancelling works.
    sendFindMatch(a);
    expect(pumpUntilReceived(server, {&a, &b}, 1), "searching again after cancel is matched");

    network::MatchFound forA{};
    network::MatchFound forB{};
    expect(onlyMatchFound(a, forA) && onlyMatchFound(b, forB),
           "each client gets one MatchFound after re-searching");
}

void testFindAndCancelInOneBatch()
{
    // Both requests can arrive in the same read; they are handled in order,
    // so the client ends up idle.
    GameServer server(9);
    server.start("127.0.0.1", 0);

    TestClient a(server.port());
    TestClient b(server.port());
    connectAll(server, {&a, &b});

    sendFindMatch(a);
    sendCancelMatch(a);
    pumpCollect(server, {&a, &b});

    sendFindMatch(b);
    pumpCollect(server, {&a, &b}, 50);

    expect(!server.hasActiveMatch(), "find followed by cancel leaves the client idle");
}

void testSearchingTwiceSendsOneMatchFound()
{
    GameServer server(9);
    server.start("127.0.0.1", 0);

    TestClient a(server.port());
    TestClient b(server.port());
    connectAll(server, {&a, &b});

    sendFindMatch(a);
    sendFindMatch(a);
    pumpCollect(server, {&a, &b});
    sendFindMatch(b);
    pumpUntilReceived(server, {&a, &b}, 1);

    // Keep pumping: a second MatchFound must never arrive, not even later.
    pumpCollect(server, {&a, &b}, 30);

    expect(a.received.size() == 1, "a repeated search gives one MatchFound");
    expect(b.received.size() == 1, "the partner gets one MatchFound");
}

void testFindMatchDuringMatchIsIgnored()
{
    GameServer server(9);
    server.start("127.0.0.1", 0);

    TestClient a(server.port());
    TestClient b(server.port());
    connectAll(server, {&a, &b});

    sendFindMatch(a);
    sendFindMatch(b);
    pumpUntilReceived(server, {&a, &b}, 1);

    sendFindMatch(a);
    sendCancelMatch(b);
    pumpCollect(server, {&a, &b}, 30);

    expect(server.hasActiveMatch(), "find/cancel during a match do not end it");
    expect(a.received.size() == 1 && b.received.size() == 1,
           "no extra MatchFound during a running match");
}

void testDisconnectedSearcherIsNotPaired()
{
    GameServer server(9);
    server.start("127.0.0.1", 0);

    TestClient leaver(server.port());
    TestClient waiting(server.port());
    connectAll(server, {&leaver, &waiting});

    sendFindMatch(leaver);
    pumpCollect(server, {&leaver, &waiting});
    leaver.net.disconnect();
    pumpUntilConnections(server, {&waiting.net}, 1);

    sendFindMatch(waiting);
    pumpCollect(server, {&waiting}, 50);

    expect(waiting.received.empty(), "a searcher who left is not paired");
    expect(!server.hasActiveMatch(), "no match with a disconnected searcher");

    // A newcomer takes the free slot and is paired with the waiting client.
    TestClient newcomer(server.port());
    connectAll(server, {&waiting, &newcomer});
    sendFindMatch(newcomer);
    expect(pumpUntilReceived(server, {&waiting, &newcomer}, 1),
           "the waiting client is matched with a newcomer");

    network::MatchFound forWaiting{};
    network::MatchFound forNewcomer{};
    expect(onlyMatchFound(waiting, forWaiting) && forWaiting.localPlayer == BlackValue,
           "the waiting (earlier) client is Black");
    expect(onlyMatchFound(newcomer, forNewcomer) && forNewcomer.localPlayer == WhiteValue,
           "the newcomer is White");
}

void testSearchAndDisconnectInSameStepIsNotPaired()
{
    // The leaver's FindMatchRequest and its close arrive together, so in one
    // step its connection is Searching *and* closed. tryStartMatch() runs
    // before removeClosedConnections() and must skip it.
    GameServer server(9);
    server.start("127.0.0.1", 0);

    TestClient leaver(server.port());
    TestClient waiting(server.port());
    connectAll(server, {&leaver, &waiting});

    sendFindMatch(waiting);
    pumpCollect(server, {&waiting});

    sendFindMatch(leaver);
    leaver.net.update(0.0);       // flush the request onto the wire...
    leaver.net.disconnect();      // ...then close right behind it
    pumpCollect(server, {&waiting}, 50);

    expect(waiting.received.empty(), "no MatchFound for a pairing with a closed client");
    expect(!server.hasActiveMatch(), "no match is created with a closed searcher");
}

void testMalformedFindMatchIsIgnored()
{
    GameServer server(9);
    server.start("127.0.0.1", 0);

    TCPStream raw;
    raw.connectTo("127.0.0.1", server.port());
    TestClient b(server.port());
    b.net.connect();
    pumpUntilConnections(server, {&b.net}, 2);

    // Right type, but a FindMatchRequest must have an empty payload.
    WireMessage bad;
    bad.type = network::ProtocolMessageType::FindMatchRequest;
    bad.payload = {1};
    std::vector<std::uint8_t> bytes;
    NetworkCodec::serialize(bad, bytes);
    raw.sendSome(bytes.data(), bytes.size());

    sendFindMatch(b);
    pumpCollect(server, {&b}, 50);

    expect(b.received.empty(), "a malformed request does not make a searcher");
    expect(!server.hasActiveMatch(), "no match from a malformed request");
}

void testBlackMoveReachesBothPlayers()
{
    GameServer server(BoardSize);
    server.start("127.0.0.1", 0);
    TestClient black(server.port());
    TestClient white(server.port());
    const std::uint32_t matchId = startMatch(server, black, white);

    sendMove(black, matchId, 1, 2, 3);
    expect(pumpUntilReceived(server, {&black, &white}, 1), "both players hear about the move");

    network::BoardSnapshot forBlack{};
    network::BoardSnapshot forWhite{};
    expect(black.received.size() == 1 && lastSnapshot(black, forBlack),
           "Black receives exactly one BoardSnapshot");
    expect(white.received.size() == 1 && lastSnapshot(white, forWhite),
           "White receives exactly one BoardSnapshot");

    expect(forBlack.matchId == matchId, "snapshot carries the match ID");
    expect(forBlack.stateVersion == 1, "first accepted move is state version 1");
    expect(stoneAt(forBlack, 2, 3) == BlackValue, "Black stone is at (2, 3)");
    expect(forBlack.currentPlayer == WhiteValue, "White moves next");
    expect(forBlack.stones == forWhite.stones &&
           forBlack.stateVersion == forWhite.stateVersion,
           "both players receive the same board");
}

void testTurnsAlternate()
{
    GameServer server(BoardSize);
    server.start("127.0.0.1", 0);
    TestClient black(server.port());
    TestClient white(server.port());
    const std::uint32_t matchId = startMatch(server, black, white);

    sendMove(black, matchId, 1, 0, 0);
    pumpUntilReceived(server, {&black, &white}, 1);
    sendMove(white, matchId, 1, 8, 8);
    expect(pumpUntilReceived(server, {&black, &white}, 2), "second move is broadcast");

    network::BoardSnapshot snapshot{};
    expect(lastSnapshot(black, snapshot) && snapshot.stateVersion == 2,
           "second accepted move is state version 2");
    expect(stoneAt(snapshot, 0, 0) == BlackValue && stoneAt(snapshot, 8, 8) == WhiteValue,
           "both stones are on the board");
    expect(snapshot.currentPlayer == BlackValue, "Black moves again");
}

void testMoveOutOfTurnIsRejectedForMoverOnly()
{
    GameServer server(BoardSize);
    server.start("127.0.0.1", 0);
    TestClient black(server.port());
    TestClient white(server.port());
    const std::uint32_t matchId = startMatch(server, black, white);

    sendMove(white, matchId, 1, 4, 4);
    expect(pumpUntilReceived(server, {&white}, 1), "White hears back");
    pumpCollect(server, {&black, &white}, 20);

    network::MoveRejected rejection{};
    expect(white.received.size() == 1 && lastRejection(white, rejection) &&
           rejection.reason == network::MoveRejectReason::NotYourTurn,
           "White is told it is not its turn");
    expect(rejection.sequenceNumber == 1, "rejection echoes the sequence number");
    expect(black.received.empty(), "Black is not told about White's rejected move");

    // The board is unchanged: Black's first move is still state version 1.
    sendMove(black, matchId, 1, 4, 4);
    pumpUntilReceived(server, {&black}, 1);
    network::BoardSnapshot snapshot{};
    expect(lastSnapshot(black, snapshot) && snapshot.stateVersion == 1,
           "the rejected move did not change the match state");
}

void testOccupiedPointIsRejected()
{
    GameServer server(BoardSize);
    server.start("127.0.0.1", 0);
    TestClient black(server.port());
    TestClient white(server.port());
    const std::uint32_t matchId = startMatch(server, black, white);

    sendMove(black, matchId, 1, 5, 5);
    pumpUntilReceived(server, {&black, &white}, 1);
    sendMove(white, matchId, 1, 5, 5);
    expect(pumpUntilReceived(server, {&white}, 2), "White hears back");

    network::MoveRejected rejection{};
    expect(lastRejection(white, rejection) &&
           rejection.reason == network::MoveRejectReason::Occupied,
           "playing on an occupied point is rejected as Occupied");
}

void testWrongSequenceIsRejected()
{
    GameServer server(BoardSize);
    server.start("127.0.0.1", 0);
    TestClient black(server.port());
    TestClient white(server.port());
    const std::uint32_t matchId = startMatch(server, black, white);

    sendMove(black, matchId, 5, 1, 1);
    expect(pumpUntilReceived(server, {&black}, 1), "Black hears back");

    network::MoveRejected rejection{};
    expect(lastRejection(black, rejection) &&
           rejection.reason == network::MoveRejectReason::InvalidSequence,
           "an unexpected sequence number is rejected");
}

void testWrongMatchIdIsIgnored()
{
    // Documents current ServerMatch behaviour: a mismatched match ID gets
    // no reply at all (CLAUDE.md lists an explicit error as a later fix).
    GameServer server(BoardSize);
    server.start("127.0.0.1", 0);
    TestClient black(server.port());
    TestClient white(server.port());
    const std::uint32_t matchId = startMatch(server, black, white);

    sendMove(black, matchId + 100, 1, 1, 1);
    pumpCollect(server, {&black, &white}, 40);

    expect(black.received.empty() && white.received.empty(),
           "a move for another match ID gets no reply");
    expect(black.net.isConnected(), "the sender stays connected");
}

void testMoveBeforeMatchIsIgnored()
{
    GameServer server(BoardSize);
    server.start("127.0.0.1", 0);
    TestClient idle(server.port());
    connectAll(server, {&idle});

    sendMove(idle, 1, 1, 0, 0);
    pumpCollect(server, {&idle}, 40);

    expect(idle.received.empty(), "an idle client's move gets no reply");
    expect(idle.net.isConnected() && server.connectionCount() == 1,
           "an idle client's move does not drop it");
}

void testMalformedMoveIsIgnored()
{
    GameServer server(BoardSize);
    server.start("127.0.0.1", 0);
    TestClient black(server.port());
    TestClient white(server.port());
    const std::uint32_t matchId = startMatch(server, black, white);

    WireMessage bad;
    bad.type = network::ProtocolMessageType::MoveRequest;
    bad.payload = {0, 0, 0, 1};   // far too short for a MoveRequest
    black.net.sendMessage(bad);
    pumpCollect(server, {&black, &white}, 40);

    expect(black.received.empty() && white.received.empty(),
           "a malformed move gets no reply");
    expect(black.net.isConnected(), "a malformed move does not drop the sender");

    // The match is unaffected: a well-formed first move still works.
    sendMove(black, matchId, 1, 0, 0);
    expect(pumpUntilReceived(server, {&black, &white}, 1),
           "a valid move after a malformed one is accepted");
}

void testFindMatchMidGameDoesNotBlockMoves()
{
    // Covers the Stage 4 gap: FindMatchRequest while InMatch must not move
    // the player back to Searching, or its moves would be ignored.
    GameServer server(BoardSize);
    server.start("127.0.0.1", 0);
    TestClient black(server.port());
    TestClient white(server.port());
    const std::uint32_t matchId = startMatch(server, black, white);

    sendFindMatch(black);
    pumpCollect(server, {&black, &white});
    sendMove(black, matchId, 1, 3, 3);

    expect(pumpUntilReceived(server, {&black, &white}, 1),
           "a player who sent FindMatchRequest mid-game can still move");
}

void testOpponentIsToldWhenPlayerLeaves()
{
    GameServer server(BoardSize);
    server.start("127.0.0.1", 0);
    TestClient black(server.port());
    TestClient white(server.port());
    const std::uint32_t matchId = startMatch(server, black, white);

    black.net.disconnect();
    expect(pumpUntilReceived(server, {&white}, 1), "White hears that Black left");

    network::OpponentDisconnected notice{};
    expect(white.received.size() == 1 &&
           NetworkCodec::decode(white.received[0], notice),
           "White receives exactly one OpponentDisconnected");
    expect(notice.matchId == matchId, "the notice names the match that ended");
    expect(!server.hasActiveMatch(), "the match is over");
    expect(white.net.isConnected(), "White stays connected");
}

void testMoveAfterMatchEndedIsIgnored()
{
    GameServer server(BoardSize);
    server.start("127.0.0.1", 0);
    TestClient black(server.port());
    TestClient white(server.port());
    const std::uint32_t matchId = startMatch(server, black, white);

    black.net.disconnect();
    pumpUntilReceived(server, {&white}, 1);
    white.received.clear();

    sendMove(white, matchId, 1, 0, 0);
    pumpCollect(server, {&white}, 40);

    expect(white.received.empty(), "a move after the match ended gets no reply");
    expect(white.net.isConnected(), "White stays connected");
}

void testPlayAgainAfterOpponentLeft()
{
    GameServer server(BoardSize);
    server.start("127.0.0.1", 0);
    TestClient black(server.port());
    TestClient white(server.port());
    const std::uint32_t firstMatch = startMatch(server, black, white);

    black.net.disconnect();
    pumpUntilReceived(server, {&white}, 1);
    white.received.clear();

    // White (now the earlier connection) searches again with a newcomer.
    TestClient newcomer(server.port());
    connectAll(server, {&white, &newcomer});
    sendFindMatch(white);
    sendFindMatch(newcomer);
    expect(pumpUntilReceived(server, {&white, &newcomer}, 1),
           "the remaining player can be matched again");

    network::MatchFound forWhite{};
    network::MatchFound forNewcomer{};
    expect(onlyMatchFound(white, forWhite) && onlyMatchFound(newcomer, forNewcomer),
           "both get one MatchFound");
    expect(forWhite.matchId != firstMatch && forWhite.matchId == forNewcomer.matchId,
           "the new match has a new ID");
    expect(forWhite.localPlayer == BlackValue, "the remaining (earlier) client is Black now");

    // A fresh ServerMatch starts sequence numbers at 1 again.
    white.received.clear();
    newcomer.received.clear();
    sendMove(white, forWhite.matchId, 1, 4, 4);
    expect(pumpUntilReceived(server, {&white, &newcomer}, 1),
           "the first move of the new match (sequence 1) is accepted");

    network::BoardSnapshot snapshot{};
    expect(lastSnapshot(newcomer, snapshot) && snapshot.stateVersion == 1 &&
           stoneAt(snapshot, 4, 4) == BlackValue,
           "the new match starts from an empty board");
}

void testBothPlayersLeavingEndsMatch()
{
    GameServer server(BoardSize);
    server.start("127.0.0.1", 0);
    TestClient black(server.port());
    TestClient white(server.port());
    startMatch(server, black, white);

    black.net.disconnect();
    white.net.disconnect();
    pumpUntilConnections(server, {}, 0);

    expect(!server.hasActiveMatch(), "the match ends when both players leave");

    // The server is usable again.
    TestClient a(server.port());
    TestClient b(server.port());
    startMatch(server, a, b);
    expect(server.hasActiveMatch(), "a new match can start afterwards");
}

} // namespace

int main()
{
    testNewServerIsEmpty();
    testStepOnUnstartedServerIsHarmless();
    testStartOnEphemeralPort();
    testStartFailsOnPortInUse();
    testStepWithoutClientsAcceptsNothing();
    testAcceptsOneClient();
    testSecondClientDoesNotDisturbFirst();
    testBothClientsConnectingAtOnce();
    testThirdClientIsTurnedAway();
    testManyExtraClientsAreAllTurnedAway();
    testClientDisconnectIsNoticed();
    testOnlyTheLeaverIsRemoved();
    testFreedSlotIsReused();
    testValidMessageKeepsConnection();
    testGarbageClosesConnection();
    testOversizedLengthClosesConnection();
    testPartialFrameKeepsConnection();
    testTwoSearchersArePaired();
    testColoursFollowConnectionOrder();
    testOneSearcherIsNotEnough();
    testIdleClientIsNotMatched();
    testCancelledSearcherIsNotMatched();
    testFindAndCancelInOneBatch();
    testSearchingTwiceSendsOneMatchFound();
    testFindMatchDuringMatchIsIgnored();
    testDisconnectedSearcherIsNotPaired();
    testSearchAndDisconnectInSameStepIsNotPaired();
    testMalformedFindMatchIsIgnored();
    testBlackMoveReachesBothPlayers();
    testTurnsAlternate();
    testMoveOutOfTurnIsRejectedForMoverOnly();
    testOccupiedPointIsRejected();
    testWrongSequenceIsRejected();
    testWrongMatchIdIsIgnored();
    testMoveBeforeMatchIsIgnored();
    testMalformedMoveIsIgnored();
    testFindMatchMidGameDoesNotBlockMoves();
    testOpponentIsToldWhenPlayerLeaves();
    testMoveAfterMatchEndedIsIgnored();
    testPlayAgainAfterOpponentLeft();
    testBothPlayersLeavingEndsMatch();

    if (failures != 0) {
        std::cerr << failures << " test(s) failed\n";
        return 1;
    }

    std::cout << "All game-server tests passed\n";
    return 0;
}
