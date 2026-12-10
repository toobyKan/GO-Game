#include "online_game_session.hpp"

#include "network/network_codec.hpp"
#include "network/network_messages.hpp"


namespace {
    MoveStatus mapMoveRejectReason2MoveStatus(network::MoveRejectReason reason) {
        switch (reason)
        {
        case network::MoveRejectReason::InvalidSequence:
            return MoveStatus::InvalidSequence;

        case network::MoveRejectReason::Ko:
            return MoveStatus::Ko;

        case network::MoveRejectReason::NotYourTurn:
            return MoveStatus::NotYourTurn;

        case network::MoveRejectReason::Occupied:
            return MoveStatus::Occupied;

        case network::MoveRejectReason::OutOfBounds:
            return MoveStatus::OutOfBounds;
        
        case network::MoveRejectReason::Suicide:
            return MoveStatus::Suicide;
        }

        return MoveStatus::NetworkError;
    }

}


OnlineGameSession::OnlineGameSession(const network::MatchFound& match, INetworkClient& client) 
:   board_(match.boardSize),
    client_(client),
    matchId_(match.matchId),
    currentPlayer_(static_cast<Stone>(match.startingPlayer)),
    localPlayer_(static_cast<Stone>(match.localPlayer)) {}

MoveResult OnlineGameSession::submitMove(int x, int y) {
    if (ended_) return MoveResult{MoveStatus::MatchOver};

    if (x < 0 || x >= board_.getSize() ||
        y < 0 || y >= board_.getSize()) {
        return MoveResult{MoveStatus::OutOfBounds};
    }

    if (movePending_) {
        return MoveResult{MoveStatus::Pending};
    }

    if (currentPlayer_ != localPlayer_) return MoveResult{MoveStatus::NotYourTurn};

    network::MoveRequest request;
    request.matchId = matchId_;
    request.sequenceNumber = nextSequenceNumber_;
    request.x = static_cast<std::int16_t>(x);
    request.y = static_cast<std::int16_t>(y);

    WireMessage message;
    if (!NetworkCodec::encode(request, message)) {
        return MoveResult{MoveStatus::NetworkError};
    }

    if (!client_.sendMessage(message)) {
        return MoveResult{MoveStatus::NetworkError};
    }

    pendingSequenceNumber_ = request.sequenceNumber;
    ++nextSequenceNumber_;
    movePending_ = true;

    return MoveResult{MoveStatus::Pending};
}

const Board& OnlineGameSession::getBoard() const {
    return board_;
}

Stone OnlineGameSession::getCurrentPlayer() const {
    return currentPlayer_;
}

Stone OnlineGameSession::getLocalPlayer() const {
    return localPlayer_;
}

void OnlineGameSession::update(double deltaTime) {
    client_.update(deltaTime);

    const std::vector<WireMessage> messages = client_.pollMessages();
    for (const WireMessage& message : messages) {
        handleMessage(message);
    }
    if (!client_.isConnected() && !ended_) {
        ended_ = true;
        eventQueue_.push_back(ConnectionLostEvent{});
        movePending_ = false;
    }
}

void OnlineGameSession::handleMessage(const WireMessage& message) {
    switch (message.type) {
    case network::ProtocolMessageType::MoveRejected:
        handleMoveRejected(message);
        break;

    case network::ProtocolMessageType::BoardSnapshot:
        handleBoardSnapshot(message);
        break;
    
    case network::ProtocolMessageType::OpponentDisconnected:
        handleOpponentDisconnected(message);
        break;

    default:
        break;
    }
}

void OnlineGameSession::handleOpponentDisconnected(const WireMessage& message) {
    network::OpponentDisconnected disconnection;

    if (!NetworkCodec::decode(message, disconnection) ||
        disconnection.matchId != matchId_) {
        return;
    }

    ended_ = true;
    eventQueue_.push_back(OpponentLeftEvent{});
    movePending_ = false;
}

void OnlineGameSession::handleMoveRejected(const WireMessage& message) {
    network::MoveRejected rejectedMove;

    if (!NetworkCodec::decode(message, rejectedMove) ||
        rejectedMove.matchId != matchId_) {
        return;
    }

    if (movePending_ &&
        rejectedMove.sequenceNumber == pendingSequenceNumber_) {
        movePending_ = false;
    }

    MoveStatus status = mapMoveRejectReason2MoveStatus(rejectedMove.reason);
    eventQueue_.push_back(MoveRejectedEvent{status});
}

void OnlineGameSession::handleBoardSnapshot(
    const WireMessage& message
) {
    network::BoardSnapshot snapshot;

    if (!NetworkCodec::decode(message, snapshot) ||
        snapshot.matchId != matchId_ ||
        snapshot.boardSize != board_.getSize() ||
        snapshot.stateVersion <= stateVersion_) {
        return;
    }

    if (snapshot.currentPlayer != 1 && snapshot.currentPlayer != 2) return;

    std::vector<Stone> stones;
    stones.reserve(snapshot.stones.size());

    for (std::uint8_t encodedStone : snapshot.stones) {
        if (encodedStone > 2) {
            return;
        }

        stones.push_back(static_cast<Stone>(encodedStone));
    }

    board_.restoreState(stones);
    stateVersion_ = snapshot.stateVersion;
    currentPlayer_ = static_cast<Stone>(snapshot.currentPlayer);
    movePending_ = false;

    eventQueue_.push_back(BoardUpdatedEvent{stateVersion_});
}

std::vector<SessionEvent> OnlineGameSession::takeEvents() {
    std::vector<SessionEvent> events;
    events.swap(eventQueue_);
    return events;
}