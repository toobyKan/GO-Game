#include "online_game_session.hpp"
#include "network_client/fake_network_client.hpp"
#include "network/network_codec.hpp"

#include <cstddef>
#include <cstdint>
#include <iostream>
#include <string>
#include <variant>
#include <vector>

namespace {

int failures = 0;

// A nonzero match ID: with 0, a forgotten match-ID check could pass by
// accident, because 0 is also what an uninitialised field tends to hold.
constexpr std::uint32_t MatchId = 7;
constexpr std::uint32_t OtherMatchId = 8;
constexpr int BoardSize = 3;

void expect(bool condition, const std::string& description) {
    if (!condition) {
        ++failures;
        std::cerr << "FAIL: " << description << '\n';
    }
}

// Builds the MatchFound the lobby would hand to a session. Black always
// starts; `local` is the colour this session plays.
network::MatchFound makeMatchFound(std::uint32_t matchId, int size, Stone local) {
    network::MatchFound match;
    match.matchId = matchId;
    match.boardSize = static_cast<std::uint8_t>(size);
    match.localPlayer = static_cast<std::uint8_t>(local);
    match.startingPlayer = static_cast<std::uint8_t>(Stone::Black);
    return match;
}

WireMessage makeAccepted(
    std::uint32_t sequence,
    std::int16_t x,
    std::int16_t y,
    std::uint8_t player
) {
    network::MoveAccepted accepted;
    accepted.matchId = MatchId;
    accepted.sequenceNumber = sequence;
    accepted.x = x;
    accepted.y = y;
    accepted.player = player;

    WireMessage message;
    NetworkCodec::encode(accepted, message);
    return message;
}

WireMessage makeRejected(
    std::uint32_t sequence,
    network::MoveRejectReason reason,
    std::uint32_t matchId = MatchId
) {
    network::MoveRejected rejected;
    rejected.matchId = matchId;
    rejected.sequenceNumber = sequence;
    rejected.reason = reason;

    WireMessage message;
    NetworkCodec::encode(rejected, message);
    return message;
}

// A stone placed on the snapshot board, for readable test setup.
struct Placed {
    int x;
    int y;
    Stone stone;
};

network::BoardSnapshot makeSnapshotData(
    std::uint32_t version,
    Stone toMove,
    const std::vector<Placed>& placed,
    int size = BoardSize,
    std::uint32_t matchId = MatchId
) {
    network::BoardSnapshot snapshot;
    snapshot.matchId = matchId;
    snapshot.stateVersion = version;
    snapshot.boardSize = static_cast<std::uint8_t>(size);
    snapshot.currentPlayer = static_cast<std::uint8_t>(toMove);
    snapshot.stones.assign(static_cast<std::size_t>(size * size), 0);

    // Same layout as Board: index = y * size + x.
    for (const Placed& p : placed) {
        snapshot.stones[static_cast<std::size_t>(p.y * size + p.x)] =
            static_cast<std::uint8_t>(p.stone);
    }
    return snapshot;
}

WireMessage encodeSnapshot(const network::BoardSnapshot& snapshot) {
    WireMessage message;
    expect(NetworkCodec::encode(snapshot, message),
           "test snapshot encodes");
    return message;
}

WireMessage makeSnapshot(
    std::uint32_t version,
    Stone toMove,
    const std::vector<Placed>& placed,
    int size = BoardSize,
    std::uint32_t matchId = MatchId
) {
    return encodeSnapshot(makeSnapshotData(version, toMove, placed, size, matchId));
}

WireMessage makeOpponentDisconnected(std::uint32_t matchId = MatchId) {
    network::OpponentDisconnected disconnected{matchId};
    WireMessage message;
    NetworkCodec::encode(disconnected, message);
    return message;
}

// A connected session playing `local` on the default 3x3 board.
struct Fixture {
    FakeNetworkClient client;
    OnlineGameSession session;

    explicit Fixture(Stone local = Stone::Black)
        : session(makeMatchFound(MatchId, BoardSize, local), client) {
        client.connect();
    }

    // Delivers one server message and runs one frame.
    void receive(const WireMessage& message) {
        client.injectIncoming(message);
        session.update(0.016);
    }
};

template <typename Event>
std::size_t countOf(const std::vector<SessionEvent>& events) {
    std::size_t count = 0;
    for (const SessionEvent& event : events) {
        if (std::holds_alternative<Event>(event)) ++count;
    }
    return count;
}

// Reads the sequence number of the single request the client sent, or 0.
std::uint32_t takeSentSequence(FakeNetworkClient& client) {
    const std::vector<WireMessage> outgoing = client.takeOutgoing();
    expect(outgoing.size() == 1, "exactly one request was sent");
    if (outgoing.size() != 1) return 0;

    network::MoveRequest request;
    expect(NetworkCodec::decode(outgoing[0], request),
           "sent message is a move request");
    return request.sequenceNumber;
}

// ---- construction ----------------------------------------------------------

void test_constructor_takes_match_settings() {
    FakeNetworkClient client;
    client.connect();
    OnlineGameSession session(makeMatchFound(MatchId, 5, Stone::White), client);

    expect(session.getBoard().getSize() == 5,
           "board size comes from MatchFound");
    expect(session.getLocalPlayer() == Stone::White,
           "local player comes from MatchFound");
    expect(session.getCurrentPlayer() == Stone::Black,
           "current player starts as MatchFound's starting player");
    expect(session.takeEvents().empty(),
           "a new session has no events");
}

// ---- submitting moves ------------------------------------------------------

void test_connection_and_outgoing_request() {
    Fixture f;

    expect(f.session.submitMove(1, 2).status == MoveStatus::Pending,
           "online move is pending after being sent");

    const std::vector<WireMessage> outgoing = f.client.takeOutgoing();
    expect(outgoing.size() == 1,
           "online session sends one move request");
    if (outgoing.size() != 1) return;

    network::MoveRequest request;
    expect(NetworkCodec::decode(outgoing[0], request),
           "outgoing message is a move request");
    expect(request.matchId == MatchId,
           "request carries the match ID from MatchFound");
    expect(request.sequenceNumber == 1,
           "first move uses sequence number one");
    expect(request.x == 1 && request.y == 2,
           "outgoing request preserves coordinates");
}

void test_pending_move_blocks_another_request() {
    Fixture f;

    expect(f.session.submitMove(0, 0).status == MoveStatus::Pending,
           "first move becomes pending");
    expect(f.session.submitMove(2, 2).status == MoveStatus::Pending,
           "second move remains pending while first is unresolved");

    expect(f.client.takeOutgoing().size() == 1,
           "only one request is sent while a move is pending");
}

void test_move_when_not_your_turn_is_rejected_locally() {
    Fixture f(Stone::White);

    expect(f.session.submitMove(0, 0).status == MoveStatus::NotYourTurn,
           "white cannot move while it is black's turn");
    expect(f.client.takeOutgoing().empty(),
           "an out-of-turn move is not sent");

    // Black moved; now it is White's turn.
    f.receive(makeSnapshot(1, Stone::White, {{1, 1, Stone::Black}}));

    expect(f.session.submitMove(0, 0).status == MoveStatus::Pending,
           "white can move once the snapshot says it is white's turn");
    expect(takeSentSequence(f.client) == 1,
           "the refused move did not use up a sequence number");
}

void test_disconnected_client_reports_network_error() {
    FakeNetworkClient client;   // never connected
    OnlineGameSession session(makeMatchFound(MatchId, BoardSize, Stone::Black), client);

    expect(session.submitMove(0, 0).status == MoveStatus::NetworkError,
           "sending while disconnected reports a network error");
}

void test_invalid_coordinate_is_rejected_locally() {
    Fixture f;

    expect(f.session.submitMove(-1, 0).status == MoveStatus::OutOfBounds,
           "negative coordinate is rejected locally");
    expect(f.session.submitMove(0, BoardSize).status == MoveStatus::OutOfBounds,
           "coordinate equal to the board size is rejected locally");
    expect(f.client.takeOutgoing().empty(),
           "invalid coordinates are not sent to the network");
}

// ---- MoveAccepted is deliberately unused -----------------------------------

void test_move_accepted_is_ignored() {
    Fixture f;

    expect(f.session.submitMove(1, 1).status == MoveStatus::Pending,
           "move is sent");
    f.client.takeOutgoing();

    f.receive(makeAccepted(1, 1, 1, 1));

    expect(f.session.getBoard().getStoneAt(1, 1) == Stone::None,
           "MoveAccepted does not change the board");
    expect(f.session.getCurrentPlayer() == Stone::Black,
           "MoveAccepted does not change the turn");
    expect(f.session.takeEvents().empty(),
           "MoveAccepted produces no event");
    expect(f.session.submitMove(0, 0).status == MoveStatus::Pending &&
               f.client.takeOutgoing().empty(),
           "MoveAccepted does not resolve the pending move");

    // Only the snapshot changes the board and resolves the move.
    f.receive(makeSnapshot(1, Stone::White, {{1, 1, Stone::Black}}));
    expect(f.session.getBoard().getStoneAt(1, 1) == Stone::Black,
           "the snapshot that follows does update the board");
}

// ---- snapshots ---------------------------------------------------------------

void test_snapshot_updates_board_turn_and_resolves_pending() {
    Fixture f;

    f.session.submitMove(1, 1);
    expect(takeSentSequence(f.client) == 1, "first move is sequence one");

    f.receive(makeSnapshot(1, Stone::White, {{1, 1, Stone::Black}}));

    expect(f.session.getBoard().getStoneAt(1, 1) == Stone::Black,
           "snapshot places black's stone");
    expect(f.session.getCurrentPlayer() == Stone::White,
           "snapshot sets the current player");

    const std::vector<SessionEvent> events = f.session.takeEvents();
    expect(events.size() == 1 && countOf<BoardUpdatedEvent>(events) == 1,
           "applying a snapshot produces one BoardUpdatedEvent");
    if (events.size() == 1 && std::holds_alternative<BoardUpdatedEvent>(events[0])) {
        expect(std::get<BoardUpdatedEvent>(events[0]).stateVersion == 1,
               "BoardUpdatedEvent carries the snapshot's version");
    }

    // White replies; it is Black's turn again and the next move goes out.
    f.receive(makeSnapshot(2, Stone::Black,
                           {{1, 1, Stone::Black}, {0, 0, Stone::White}}));
    expect(f.session.getBoard().getStoneAt(0, 0) == Stone::White,
           "second snapshot places white's stone");

    expect(f.session.submitMove(2, 2).status == MoveStatus::Pending,
           "black can move again after the snapshot");
    expect(takeSentSequence(f.client) == 2,
           "second move uses sequence two");
}

void test_snapshot_replaces_the_whole_board() {
    Fixture f;

    f.receive(makeSnapshot(1, Stone::White, {{0, 0, Stone::Black}}));
    // A capture on the server removes (0,0); the snapshot says so.
    f.receive(makeSnapshot(2, Stone::Black, {{2, 2, Stone::White}}));

    expect(f.session.getBoard().getStoneAt(0, 0) == Stone::None,
           "stones missing from the snapshot are removed");
    expect(f.session.getBoard().getStoneAt(2, 2) == Stone::White,
           "stones in the snapshot are present");
}

void test_duplicate_and_stale_snapshots_are_ignored() {
    Fixture f;

    f.receive(makeSnapshot(2, Stone::Black,
                           {{1, 1, Stone::Black}, {0, 0, Stone::White}}));
    f.session.takeEvents();

    f.receive(makeSnapshot(2, Stone::White, {{2, 2, Stone::Black}}));
    expect(f.session.getBoard().getStoneAt(2, 2) == Stone::None &&
               f.session.getCurrentPlayer() == Stone::Black,
           "a snapshot with the same version is ignored");

    f.receive(makeSnapshot(1, Stone::White, {{1, 1, Stone::Black}}));
    expect(f.session.getBoard().getStoneAt(0, 0) == Stone::White,
           "an older snapshot does not roll the board back");

    expect(f.session.takeEvents().empty(),
           "ignored snapshots produce no events");
}

void test_snapshot_for_another_board_size_is_ignored() {
    Fixture f;

    f.receive(makeSnapshot(1, Stone::White, {{1, 1, Stone::Black}}, 5));

    expect(f.session.getBoard().getStoneAt(1, 1) == Stone::None,
           "a 5x5 snapshot is not applied to a 3x3 board");
    expect(f.session.takeEvents().empty(),
           "the wrong-size snapshot produces no event");

    // The rejected snapshot must not have used up version 1.
    f.receive(makeSnapshot(1, Stone::White, {{1, 1, Stone::Black}}));
    expect(f.session.getBoard().getStoneAt(1, 1) == Stone::Black,
           "a valid version-1 snapshot still applies afterwards");
}

void test_snapshot_without_current_player_is_ignored() {
    Fixture f;

    // The codec allows currentPlayer 0 (None); the session must not.
    f.receive(makeSnapshot(1, Stone::None, {{1, 1, Stone::Black}}));

    expect(f.session.getBoard().getStoneAt(1, 1) == Stone::None,
           "a snapshot with no current player is not applied");
    expect(f.session.getCurrentPlayer() == Stone::Black,
           "the turn is unchanged");
    expect(f.session.takeEvents().empty(),
           "the invalid snapshot produces no event");

    f.receive(makeSnapshot(1, Stone::White, {{1, 1, Stone::Black}}));
    expect(f.session.getBoard().getStoneAt(1, 1) == Stone::Black,
           "the invalid snapshot did not use up its version");
}

// ---- rejections -------------------------------------------------------------

void test_rejected_move_leaves_replica_unchanged() {
    Fixture f;

    expect(f.session.submitMove(1, 1).status == MoveStatus::Pending,
           "move is sent before rejection");
    expect(takeSentSequence(f.client) == 1, "rejected move was sequence one");

    f.receive(makeRejected(1, network::MoveRejectReason::Occupied));

    expect(f.session.getBoard().getStoneAt(1, 1) == Stone::None,
           "rejected move does not update the client board");

    const std::vector<SessionEvent> events = f.session.takeEvents();
    expect(events.size() == 1 && countOf<MoveRejectedEvent>(events) == 1,
           "a rejection produces one MoveRejectedEvent");
    if (events.size() == 1 && std::holds_alternative<MoveRejectedEvent>(events[0])) {
        expect(std::get<MoveRejectedEvent>(events[0]).reason == MoveStatus::Occupied,
               "the event carries the rejection reason");
    }

    expect(f.session.submitMove(0, 0).status == MoveStatus::Pending,
           "a new move can be sent after rejection");
    expect(takeSentSequence(f.client) == 2,
           "the rejected move's sequence number is not reused");
}

void test_every_reject_reason_is_mapped() {
    struct Case {
        network::MoveRejectReason wire;
        MoveStatus expected;
        const char* name;
    };
    const Case cases[] = {
        {network::MoveRejectReason::OutOfBounds, MoveStatus::OutOfBounds, "OutOfBounds"},
        {network::MoveRejectReason::Occupied, MoveStatus::Occupied, "Occupied"},
        {network::MoveRejectReason::Suicide, MoveStatus::Suicide, "Suicide"},
        {network::MoveRejectReason::Ko, MoveStatus::Ko, "Ko"},
        {network::MoveRejectReason::NotYourTurn, MoveStatus::NotYourTurn, "NotYourTurn"},
        {network::MoveRejectReason::InvalidSequence, MoveStatus::InvalidSequence, "InvalidSequence"},
    };

    for (const Case& c : cases) {
        Fixture f;
        f.session.submitMove(0, 0);
        f.receive(makeRejected(1, c.wire));

        const std::vector<SessionEvent> events = f.session.takeEvents();
        const bool mapped =
            events.size() == 1 &&
            std::holds_alternative<MoveRejectedEvent>(events[0]) &&
            std::get<MoveRejectedEvent>(events[0]).reason == c.expected;
        expect(mapped, std::string("reject reason maps to MoveStatus::") + c.name);
    }
}

void test_rejection_for_another_sequence_keeps_move_pending() {
    Fixture f;

    f.session.submitMove(1, 1);
    f.client.takeOutgoing();

    f.receive(makeRejected(99, network::MoveRejectReason::Occupied));

    expect(f.session.submitMove(0, 0).status == MoveStatus::Pending &&
               f.client.takeOutgoing().empty(),
           "a rejection for a different sequence does not resolve the move");
}

// ---- match ID ----------------------------------------------------------------

void test_messages_for_another_match_are_ignored() {
    Fixture f;

    f.session.submitMove(1, 1);
    f.client.takeOutgoing();

    f.receive(makeSnapshot(1, Stone::White, {{1, 1, Stone::Black}},
                           BoardSize, OtherMatchId));
    f.receive(makeRejected(1, network::MoveRejectReason::Occupied, OtherMatchId));
    f.receive(makeOpponentDisconnected(OtherMatchId));

    expect(f.session.getBoard().getStoneAt(1, 1) == Stone::None,
           "another match's snapshot is not applied");
    expect(f.session.takeEvents().empty(),
           "another match's messages produce no events");
    expect(f.session.submitMove(0, 0).status == MoveStatus::Pending &&
               f.client.takeOutgoing().empty(),
           "the pending move is still pending");

    // The match did not end: our own snapshot still applies.
    f.receive(makeSnapshot(1, Stone::White, {{1, 1, Stone::Black}}));
    expect(f.session.getBoard().getStoneAt(1, 1) == Stone::Black,
           "the session still plays its own match");
}

// ---- end of the match -------------------------------------------------------

void test_opponent_left_ends_the_match() {
    Fixture f;

    f.session.submitMove(1, 1);
    f.client.takeOutgoing();

    f.receive(makeOpponentDisconnected());

    const std::vector<SessionEvent> events = f.session.takeEvents();
    expect(events.size() == 1 && countOf<OpponentLeftEvent>(events) == 1,
           "OpponentDisconnected produces one OpponentLeftEvent");

    expect(f.session.submitMove(0, 0).status == MoveStatus::MatchOver,
           "no moves after the opponent left");
    expect(f.client.takeOutgoing().empty(),
           "nothing is sent after the opponent left");

    // The server closing the socket later must not add a second end event.
    f.client.disconnect();
    f.session.update(0.016);
    expect(f.session.takeEvents().empty(),
           "a later disconnect does not report ConnectionLost as well");
}

void test_connection_lost_is_reported_once() {
    Fixture f;

    f.session.submitMove(1, 1);
    f.client.takeOutgoing();

    f.client.disconnect();
    f.session.update(0.016);

    const std::vector<SessionEvent> events = f.session.takeEvents();
    expect(events.size() == 1 && countOf<ConnectionLostEvent>(events) == 1,
           "a dropped connection produces one ConnectionLostEvent");

    f.session.update(0.016);
    f.session.update(0.016);
    expect(f.session.takeEvents().empty(),
           "ConnectionLostEvent is not repeated on later frames");

    expect(f.session.submitMove(0, 0).status == MoveStatus::MatchOver,
           "no moves after the connection was lost");
}

void test_messages_before_disconnect_are_handled_first() {
    Fixture f;

    // The final snapshot and the close arrive in the same frame.
    f.client.injectIncoming(makeSnapshot(1, Stone::White, {{1, 1, Stone::Black}}));
    f.client.disconnect();
    f.session.update(0.016);

    expect(f.session.getBoard().getStoneAt(1, 1) == Stone::Black,
           "the last snapshot is applied even though the connection closed");

    const std::vector<SessionEvent> events = f.session.takeEvents();
    expect(events.size() == 2 &&
               std::holds_alternative<BoardUpdatedEvent>(events[0]) &&
               std::holds_alternative<ConnectionLostEvent>(events[1]),
           "events arrive as BoardUpdated, then ConnectionLost");
}

// ---- the event queue --------------------------------------------------------

void test_take_events_empties_the_queue() {
    Fixture f;

    f.session.submitMove(1, 1);
    f.receive(makeRejected(1, network::MoveRejectReason::Occupied));
    f.receive(makeSnapshot(1, Stone::White, {{0, 0, Stone::Black}}));

    expect(f.session.takeEvents().size() == 2,
           "events from several frames accumulate until taken");
    expect(f.session.takeEvents().empty(),
           "taking the events empties the queue");
}

} // namespace

int main() {
    test_constructor_takes_match_settings();

    test_connection_and_outgoing_request();
    test_pending_move_blocks_another_request();
    test_move_when_not_your_turn_is_rejected_locally();
    test_disconnected_client_reports_network_error();
    test_invalid_coordinate_is_rejected_locally();

    test_move_accepted_is_ignored();

    test_snapshot_updates_board_turn_and_resolves_pending();
    test_snapshot_replaces_the_whole_board();
    test_duplicate_and_stale_snapshots_are_ignored();
    test_snapshot_for_another_board_size_is_ignored();
    test_snapshot_without_current_player_is_ignored();

    test_rejected_move_leaves_replica_unchanged();
    test_every_reject_reason_is_mapped();
    test_rejection_for_another_sequence_keeps_move_pending();

    test_messages_for_another_match_are_ignored();

    test_opponent_left_ends_the_match();
    test_connection_lost_is_reported_once();
    test_messages_before_disconnect_are_handled_first();

    test_take_events_empties_the_queue();

    if (failures != 0) {
        std::cerr << failures << " test(s) failed\n";
        return 1;
    }

    std::cout << "All online-session tests passed\n";
    return 0;
}
