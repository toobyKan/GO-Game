// End-to-end tests: a real GameServer and real TCPNetworkClients over
// loopback, with OnlineGameSessions on top. Each layer has its own tests;
// these check that they agree with each other (codec, framing, transport,
// server routing, ServerMatch and the client replica).
//
// Everything runs in this one thread, the same way the game will: each
// "round" steps the server once and updates every client once. Tests pump
// until a condition holds, never for a fixed number of rounds, so they are
// fast when things work and fail (rather than hang) when they do not.

#include "server/game_server.hpp"

#include "online_game_session.hpp"
#include "session_event.hpp"
#include "network/network_codec.hpp"
#include "network/tcp_network_client.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <iostream>
#include <memory>
#include <string>
#include <thread>
#include <variant>
#include <vector>

namespace {

int failures = 0;

constexpr int BoardSize = 9;
constexpr int MaxRounds = 1000;   // ~2 s at 2 ms per round

void expect(bool condition, const std::string& description) {
    if (!condition) {
        ++failures;
        std::cerr << "FAIL: " << description << '\n';
    }
}

// One player: a connection, and a session once a match has been found.
//
// `client` is declared before `session` on purpose: the session holds a
// reference to the client, and members are destroyed in reverse order, so
// the session always goes first. OnlineGameState will need the same order.
struct Player {
    explicit Player(std::uint16_t port) : client("127.0.0.1", port) {}

    TCPNetworkClient client;
    std::unique_ptr<OnlineGameSession> session;
    std::vector<SessionEvent> events;           // everything the session reported
    network::MatchFound lastMatch{};            // the MatchFound that built `session`
    std::size_t matchesFound = 0;
    bool receivedInvalidMatch = false;
};

// The lobby's check before trusting a MatchFound: the codec accepts
// localPlayer/startingPlayer 0 (None), which a session must never get.
bool isPlayableMatch(const network::MatchFound& match) {
    const auto isColour = [](std::uint8_t value) {
        return value == static_cast<std::uint8_t>(Stone::Black) ||
               value == static_cast<std::uint8_t>(Stone::White);
    };
    return match.boardSize != 0 &&
           isColour(match.localPlayer) &&
           isColour(match.startingPlayer);
}

// What OnlineLobbyState will do each frame while searching: read messages
// until a MatchFound arrives, then build the session and stop reading.
//
// Once the session exists it owns reading: calling pollMessages() here
// afterwards would steal its messages. Anything that arrived after
// MatchFound in the same batch would be lost; the server sends nothing more
// until someone moves, so that cannot happen today.
void updateLobby(Player& player) {
    player.client.update(0.016);

    for (const WireMessage& message : player.client.pollMessages()) {
        network::MatchFound match;
        if (!NetworkCodec::decode(message, match)) continue;

        if (!isPlayableMatch(match)) {
            player.receivedInvalidMatch = true;
            continue;
        }

        player.lastMatch = match;
        ++player.matchesFound;
        player.session = std::make_unique<OnlineGameSession>(match, player.client);
        return;
    }
}

// One round: step the server (if there is one), then update every player.
void runRound(GameServer* server, const std::vector<Player*>& players) {
    if (server) {
        // The poll timeout doubles as the pause that lets loopback deliver.
        server->step(2);
    } else {
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }

    for (Player* player : players) {
        if (!player->session) {
            updateLobby(*player);
            continue;
        }

        player->session->update(0.016);
        for (SessionEvent& event : player->session->takeEvents()) {
            player->events.push_back(std::move(event));
        }
    }
}

bool pumpUntil(GameServer* server,
               const std::vector<Player*>& players,
               const std::function<bool()>& done) {
    for (int round = 0; round < MaxRounds; ++round) {
        if (done()) return true;
        runRound(server, players);
    }
    return done();
}

// For checking that something did NOT happen: give it time to happen.
void pumpRounds(GameServer* server, const std::vector<Player*>& players, int rounds) {
    for (int round = 0; round < rounds; ++round) {
        runRound(server, players);
    }
}

template <typename Event>
std::size_t countOf(const Player& player) {
    std::size_t count = 0;
    for (const SessionEvent& event : player.events) {
        if (std::holds_alternative<Event>(event)) ++count;
    }
    return count;
}

// The newest event of type Event; only call after checking countOf > 0.
template <typename Event>
Event lastOf(const Player& player) {
    for (auto it = player.events.rbegin(); it != player.events.rend(); ++it) {
        if (std::holds_alternative<Event>(*it)) return std::get<Event>(*it);
    }
    return Event{};
}

bool sameBoard(const Board& a, const Board& b) {
    if (a.getSize() != b.getSize()) return false;
    for (int y = 0; y < a.getSize(); ++y) {
        for (int x = 0; x < a.getSize(); ++x) {
            if (a.getStoneAt(x, y) != b.getStoneAt(x, y)) return false;
        }
    }
    return true;
}

int stoneCount(const Board& board, Stone stone) {
    int count = 0;
    for (int y = 0; y < board.getSize(); ++y) {
        for (int x = 0; x < board.getSize(); ++x) {
            if (board.getStoneAt(x, y) == stone) ++count;
        }
    }
    return count;
}

void sendFindMatch(Player& player) {
    WireMessage message;
    expect(NetworkCodec::encode(network::FindMatchRequest{}, message),
           "FindMatchRequest encodes");
    expect(player.client.sendMessage(message), "FindMatchRequest is queued");
}

// Connects one player and waits until the server has accepted it. Doing
// this one player at a time fixes the connection order, which decides the
// colours: the earlier connection plays Black.
bool connectPlayer(GameServer& server, Player& player) {
    const std::size_t before = server.connectionCount();
    if (!player.client.connect()) return false;
    return pumpUntil(&server, {}, [&] { return server.connectionCount() == before + 1; });
}

// The lobby's whole job, for two players: connect in order, search, wait
// for both MatchFounds and build the sessions. Returns false on timeout.
bool startMatch(GameServer& server, Player& black, Player& white) {
    if (!connectPlayer(server, black)) return false;
    if (!connectPlayer(server, white)) return false;

    sendFindMatch(black);
    sendFindMatch(white);

    return pumpUntil(&server, {&black, &white},
                     [&] { return black.session && white.session; });
}

// Submits a move for `mover` and waits until both players have applied the
// resulting snapshot.
bool play(GameServer& server, Player& mover, Player& other, int x, int y) {
    const std::size_t moverBefore = countOf<BoardUpdatedEvent>(mover);
    const std::size_t otherBefore = countOf<BoardUpdatedEvent>(other);

    const MoveResult result = mover.session->submitMove(x, y);
    expect(result.status == MoveStatus::Pending,
           "move (" + std::to_string(x) + "," + std::to_string(y) + ") is sent");
    if (result.status != MoveStatus::Pending) return false;

    return pumpUntil(&server, {&mover, &other}, [&] {
        return countOf<BoardUpdatedEvent>(mover) > moverBefore &&
               countOf<BoardUpdatedEvent>(other) > otherBefore;
    });
}

// A started server on an ephemeral port, or nullptr.
std::unique_ptr<GameServer> startServer() {
    auto server = std::make_unique<GameServer>(BoardSize);
    if (!server->start("127.0.0.1", 0)) {
        expect(false, "server starts on an ephemeral port");
        return nullptr;
    }
    return server;
}

// ---------------------------------------------------------------- matchmaking

void testMatchmakingHandsOverToSessions() {
    auto server = startServer();
    if (!server) return;
    Player black(server->port());
    Player white(server->port());

    expect(startMatch(*server, black, white), "both players get a match");
    if (!black.session || !white.session) return;

    expect(!black.receivedInvalidMatch && !white.receivedInvalidMatch,
           "no unplayable MatchFound arrived");
    expect(black.lastMatch.matchId == white.lastMatch.matchId,
           "both players are told the same match ID");
    expect(black.lastMatch.boardSize == BoardSize &&
               white.lastMatch.boardSize == BoardSize,
           "both players are told the server's board size");

    expect(black.session->getLocalPlayer() == Stone::Black,
           "the first connection plays Black");
    expect(white.session->getLocalPlayer() == Stone::White,
           "the second connection plays White");
    expect(black.session->getCurrentPlayer() == Stone::Black &&
               white.session->getCurrentPlayer() == Stone::Black,
           "both sessions start with Black to move");
    expect(black.session->getBoard().getSize() == BoardSize,
           "the session board has the server's size");
    expect(server->hasActiveMatch(), "the server is running the match");
}

// ---------------------------------------------------------------- moves

void testFirstMoveReachesBothReplicas() {
    auto server = startServer();
    if (!server) return;
    Player black(server->port());
    Player white(server->port());
    if (!startMatch(*server, black, white)) {
        expect(false, "match starts");
        return;
    }

    // An asymmetric point, so a swapped x/y anywhere on the way would show.
    expect(play(*server, black, white, 2, 5),
           "both players receive the first snapshot");

    expect(black.session->getBoard().getStoneAt(2, 5) == Stone::Black,
           "black's replica has the stone");
    expect(white.session->getBoard().getStoneAt(2, 5) == Stone::Black,
           "white's replica has the stone");
    expect(white.session->getBoard().getStoneAt(5, 2) == Stone::None,
           "the stone is not at the mirrored point");
    expect(black.session->getCurrentPlayer() == Stone::White &&
               white.session->getCurrentPlayer() == Stone::White,
           "both replicas say White is to move");
    expect(lastOf<BoardUpdatedEvent>(black).stateVersion == 1 &&
               lastOf<BoardUpdatedEvent>(white).stateVersion == 1,
           "both received state version 1");
}

void testReplicasStayInSync() {
    auto server = startServer();
    if (!server) return;
    Player black(server->port());
    Player white(server->port());
    if (!startMatch(*server, black, white)) {
        expect(false, "match starts");
        return;
    }

    struct Move { int x; int y; };
    const Move moves[] = {{2, 2}, {6, 6}, {2, 6}, {6, 2}, {4, 4}, {4, 5}};

    for (std::size_t i = 0; i < sizeof(moves) / sizeof(moves[0]); ++i) {
        Player& mover = (i % 2 == 0) ? black : white;
        Player& other = (i % 2 == 0) ? white : black;

        if (!play(*server, mover, other, moves[i].x, moves[i].y)) {
            expect(false, "move " + std::to_string(i + 1) + " reaches both players");
            return;
        }

        expect(sameBoard(black.session->getBoard(), white.session->getBoard()),
               "replicas match after move " + std::to_string(i + 1));

        const Stone nextToMove = (i % 2 == 0) ? Stone::White : Stone::Black;
        expect(black.session->getCurrentPlayer() == nextToMove &&
                   white.session->getCurrentPlayer() == nextToMove,
               "turn alternates after move " + std::to_string(i + 1));
    }

    expect(stoneCount(black.session->getBoard(), Stone::Black) == 3 &&
               stoneCount(black.session->getBoard(), Stone::White) == 3,
           "all six stones are on the board");
    expect(lastOf<BoardUpdatedEvent>(white).stateVersion == 6,
           "six accepted moves produce state version 6");
}

// The client never runs capture logic: the server does, and the snapshot
// carries the result. This proves the replica follows the server.
void testCaptureReachesBothReplicas() {
    auto server = startServer();
    if (!server) return;
    Player black(server->port());
    Player white(server->port());
    if (!startMatch(*server, black, white)) {
        expect(false, "match starts");
        return;
    }

    const bool played =
        play(*server, black, white, 0, 0) &&   // black in the corner
        play(*server, white, black, 1, 0) &&
        play(*server, black, white, 8, 8) &&   // elsewhere
        play(*server, white, black, 0, 1);     // white takes the last liberty
    expect(played, "the capture sequence is played");
    if (!played) return;

    expect(black.session->getBoard().getStoneAt(0, 0) == Stone::None,
           "black's replica no longer has the captured stone");
    expect(white.session->getBoard().getStoneAt(0, 0) == Stone::None,
           "white's replica no longer has the captured stone");
    expect(sameBoard(black.session->getBoard(), white.session->getBoard()),
           "replicas match after the capture");
}

// ---------------------------------------------------------------- rejections

void testRejectionReachesOnlyTheMover() {
    auto server = startServer();
    if (!server) return;
    Player black(server->port());
    Player white(server->port());
    if (!startMatch(*server, black, white)) {
        expect(false, "match starts");
        return;
    }
    if (!play(*server, black, white, 4, 4)) {
        expect(false, "black's first move is played");
        return;
    }

    const std::size_t blackEventsBefore = black.events.size();

    expect(white.session->submitMove(4, 4).status == MoveStatus::Pending,
           "white's move on an occupied point is sent (the server decides)");
    expect(pumpUntil(server.get(), {&black, &white},
                     [&] { return countOf<MoveRejectedEvent>(white) == 1; }),
           "white is told the move was rejected");
    expect(lastOf<MoveRejectedEvent>(white).reason == MoveStatus::Occupied,
           "the rejection reason is Occupied");

    // Give a wrong broadcast time to arrive before checking it did not.
    pumpRounds(server.get(), {&black, &white}, 20);
    expect(black.events.size() == blackEventsBefore,
           "black hears nothing about white's rejected move");
    expect(stoneCount(white.session->getBoard(), Stone::White) == 0 &&
               sameBoard(black.session->getBoard(), white.session->getBoard()),
           "the rejected move changed neither replica");

    expect(play(*server, white, black, 5, 5),
           "white can still play a legal move after the rejection");
    expect(white.session->getBoard().getStoneAt(5, 5) == Stone::White,
           "white's legal move is on the board");
}

void testOutOfTurnNeverReachesServer() {
    auto server = startServer();
    if (!server) return;
    Player black(server->port());
    Player white(server->port());
    if (!startMatch(*server, black, white)) {
        expect(false, "match starts");
        return;
    }

    expect(white.session->submitMove(0, 0).status == MoveStatus::NotYourTurn,
           "white cannot move first");

    expect(black.session->submitMove(3, 3).status == MoveStatus::Pending,
           "black's first move is sent");
    expect(black.session->submitMove(5, 5).status == MoveStatus::Pending,
           "a second click while pending is not sent");
    expect(pumpUntil(server.get(), {&black, &white},
                     [&] { return countOf<BoardUpdatedEvent>(white) == 1; }),
           "black's move is applied");
    expect(black.session->submitMove(5, 5).status == MoveStatus::NotYourTurn,
           "black cannot move again before white");

    pumpRounds(server.get(), {&black, &white}, 20);
    expect(stoneCount(white.session->getBoard(), Stone::Black) == 1,
           "only one black stone reached the server");
    expect(countOf<MoveRejectedEvent>(black) == 0,
           "the server never had to reject anything");
}

// ---------------------------------------------------------------- endings

void testOpponentLeavingIsReported() {
    auto server = startServer();
    if (!server) return;
    Player black(server->port());
    Player white(server->port());
    if (!startMatch(*server, black, white)) {
        expect(false, "match starts");
        return;
    }
    if (!play(*server, black, white, 2, 2)) {
        expect(false, "a move is played first");
        return;
    }

    white.client.disconnect();

    expect(pumpUntil(server.get(), {&black, &white},
                     [&] { return countOf<OpponentLeftEvent>(black) == 1; }),
           "black is told the opponent left");
    expect(!server->hasActiveMatch(), "the server ended the match");
    expect(countOf<ConnectionLostEvent>(black) == 0,
           "black's own connection is still fine");
    expect(black.client.isConnected(), "black stays connected");

    expect(black.session->submitMove(5, 5).status == MoveStatus::MatchOver,
           "black cannot move in the ended match");
    expect(black.session->getBoard().getStoneAt(2, 2) == Stone::Black,
           "the last board stays visible");
}

void testServerShutdownIsReportedAsConnectionLost() {
    auto server = startServer();
    if (!server) return;
    Player black(server->port());
    Player white(server->port());
    if (!startMatch(*server, black, white)) {
        expect(false, "match starts");
        return;
    }
    if (!play(*server, black, white, 2, 2)) {
        expect(false, "a move is played first");
        return;
    }

    // Closes the listener and both connections.
    server.reset();

    expect(pumpUntil(nullptr, {&black, &white}, [&] {
               return countOf<ConnectionLostEvent>(black) == 1 &&
                      countOf<ConnectionLostEvent>(white) == 1;
           }),
           "both players notice the server is gone");

    pumpRounds(nullptr, {&black, &white}, 20);
    expect(countOf<ConnectionLostEvent>(black) == 1 &&
               countOf<ConnectionLostEvent>(white) == 1,
           "each player is told exactly once");
    expect(countOf<OpponentLeftEvent>(black) == 0 &&
               countOf<OpponentLeftEvent>(white) == 0,
           "a server shutdown is not reported as the opponent leaving");
    expect(black.session->submitMove(5, 5).status == MoveStatus::MatchOver,
           "no moves once the connection is lost");
}

// The connection outlives a game; the session does not. This is what the
// lobby will do when a player chooses "play again".
void testPlayAgainAfterOpponentLeft() {
    auto server = startServer();
    if (!server) return;
    Player black(server->port());
    Player white(server->port());
    if (!startMatch(*server, black, white)) {
        expect(false, "match starts");
        return;
    }
    const std::uint32_t firstMatchId = black.lastMatch.matchId;
    if (!play(*server, black, white, 2, 2)) {
        expect(false, "a move is played first");
        return;
    }

    white.client.disconnect();
    if (!pumpUntil(server.get(), {&black, &white},
                   [&] { return countOf<OpponentLeftEvent>(black) == 1; })) {
        expect(false, "black is told the opponent left");
        return;
    }
    // Let the server drop white's connection so the newcomer gets a slot.
    expect(pumpUntil(server.get(), {&black},
                     [&] { return server->connectionCount() == 1; }),
           "the server removed the leaver");

    // Back to the lobby: drop the finished session before searching again,
    // or it would keep reading (and ignoring) the new MatchFound.
    black.session.reset();
    black.events.clear();
    sendFindMatch(black);

    Player newcomer(server->port());
    expect(connectPlayer(*server, newcomer), "a new player connects");
    sendFindMatch(newcomer);

    expect(pumpUntil(server.get(), {&black, &newcomer},
                     [&] { return black.session && newcomer.session; }),
           "black and the newcomer are matched");
    if (!black.session || !newcomer.session) return;

    expect(black.matchesFound == 2, "black has now found two matches");
    expect(black.lastMatch.matchId != firstMatchId,
           "the new match has a new ID");
    expect(black.lastMatch.matchId == newcomer.lastMatch.matchId,
           "both are in the same new match");
    expect(black.session->getLocalPlayer() == Stone::Black,
           "black connected earlier, so plays Black again");
    expect(stoneCount(black.session->getBoard(), Stone::Black) == 0,
           "the new session starts with an empty board");

    expect(play(*server, black, newcomer, 4, 4),
           "the first move of the new match is accepted");
    expect(newcomer.session->getBoard().getStoneAt(4, 4) == Stone::Black,
           "the newcomer sees black's move");
}

} // namespace

int main() {
    testMatchmakingHandsOverToSessions();

    testFirstMoveReachesBothReplicas();
    testReplicasStayInSync();
    testCaptureReachesBothReplicas();

    testRejectionReachesOnlyTheMover();
    testOutOfTurnNeverReachesServer();

    testOpponentLeavingIsReported();
    testServerShutdownIsReportedAsConnectionLost();
    testPlayAgainAfterOpponentLeft();

    if (failures != 0) {
        std::cerr << failures << " test(s) failed\n";
        return 1;
    }

    std::cout << "All online end-to-end tests passed\n";
    return 0;
}
