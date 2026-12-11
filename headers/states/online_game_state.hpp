#ifndef ONLINE_GAME_STATE_H
#define ONLINE_GAME_STATE_H

#include "app_state.hpp"
#include "online_game_session.hpp"
#include "network/network_client.hpp"
#include "board_view.hpp"
#include "input_controller.hpp"
#include "button.hpp"

#include <memory>
#include <string>
#include <vector>

class StateManager;

class OnlineGameState : public AppState {
public:
    OnlineGameState(
        StateManager& stateManager,
        std::unique_ptr<INetworkClient> client,
        const network::MatchFound& match,
        int windowWidth,
        int windowHeight,
        int menuBoardSize
    );

    void onEnter() override;

    void onWindowResized(int width, int height) override;

    void handleEvent(const AppEvent& event) override;
    void update(double deltaTime) override;
    void render(IGraphicsRenderer& renderer) override;

private:
    void handleMoveRequest(int x, int y);
    void handleSessionEvent(const SessionEvent& event);
    void showStatus(const std::string& message);
    void updateLayout();
    void leaveGame();

    StateManager& stateManager_;

    std::unique_ptr<INetworkClient> client_;
    OnlineGameSession session_;
    BoardView boardView_;
    InputController input_;

    std::vector<std::unique_ptr<Button>> overlayButtons_;

    int windowWidth_;
    int windowHeight_;
    int menuBoardSize_;

    std::string statusMessage_;
    double statusMessageTimer_ = 0.0;
    bool leaveConfirm_ = false;

    std::string endMessage_;
};

#endif
