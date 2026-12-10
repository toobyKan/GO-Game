#ifndef ONLINE_GAME_SESSION_H
#define ONLINE_GAME_SESSION_H

#include "game_session.hpp"
#include "board.hpp"
#include "session_event.hpp"
#include "network/network_client.hpp"
#include "network/network_messages.hpp"

#include <vector>


class OnlineGameSession : public IGameSession {
public:
    OnlineGameSession(const network::MatchFound& match, INetworkClient& client);

    MoveResult submitMove(int x, int y) override;

    const Board& getBoard() const override;
    Stone getCurrentPlayer() const override;
    Stone getLocalPlayer() const;

    std::vector<SessionEvent> takeEvents();
    
    void update(double deltaTime) override;

private:
    void handleMessage(const WireMessage& message);
    void handleMoveRejected(const WireMessage& message);
    void handleBoardSnapshot(const WireMessage& message);
    void handleOpponentDisconnected(const WireMessage& message);

    Board board_;
    INetworkClient& client_;

    std::vector<SessionEvent> eventQueue_;

    std::uint32_t matchId_;
    std::uint32_t stateVersion_ = 0;
    std::uint32_t nextSequenceNumber_ = 1;
    std::uint32_t pendingSequenceNumber_ = 0;
    Stone currentPlayer_;
    Stone localPlayer_;
    bool movePending_ = false;
    bool ended_ = false;
}; 

#endif
