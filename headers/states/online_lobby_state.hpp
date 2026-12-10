#ifndef ONLINE_LOBBY_STATE_H
#define ONLINE_LOBBY_STATE_H

#include "app_state.hpp"
#include "network/network_client.hpp"
#include "network/network_messages.hpp"
#include "button.hpp"


#include <memory>
#include <string>
#include <vector>


class StateManager;

class OnlineLobbyState : public AppState {
public:
    OnlineLobbyState(
        StateManager& stateManager,
        std::unique_ptr<INetworkClient> client,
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
    enum class Phase { Connecting, Searching, Failed };
    
    struct StatusLine {
        std::string text;
        std::uint8_t r, g, b;
    };
    
    StatusLine statusLine() const;

    void backToMenu();
    void updateLayout();
    void updateConnecting();
    void updateSearching(double deltaTime);

    void fail(const std::string& reason);
    void startGame(const network::MatchFound& match);

    StateManager& stateManager_;
    
    std::unique_ptr<INetworkClient> client_;

    std::vector<std::unique_ptr<Button>> buttons_;

    Phase phase_ = Phase::Connecting;
    std::string failureReason_;
    bool handedOver_ = false;
    double elapsed_ = 0;

    int windowWidth_;
    int windowHeight_;
    int menuBoardSize_;
};

#endif