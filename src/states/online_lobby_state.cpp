#include "states/online_lobby_state.hpp"
#include "states/online_game_state.hpp"
#include "states/main_menu_state.hpp"
#include "states/state_manager.hpp"
#include "network/network_codec.hpp"
#include "network/server_address.hpp"
#include "board.hpp"
#include "graphics_renderer.hpp"

#include <memory>
#include <variant>
#include <algorithm>
#include <cstdint>

namespace {

bool isPlayableMatch(const network::MatchFound& match) {
    const auto isColour = [](std::uint8_t value) {
        return value == static_cast<std::uint8_t>(Stone::Black) ||
               value == static_cast<std::uint8_t>(Stone::White);
    };
    return match.boardSize != 0 &&
           isColour(match.localPlayer) &&
           isColour(match.startingPlayer);
}

}

OnlineLobbyState::OnlineLobbyState(
    StateManager& stateManager,
    std::unique_ptr<INetworkClient> client,
    int windowWidth, 
    int windowHeight,
    int menuBoardSize
) : stateManager_(stateManager),
    client_(std::move(client)),
    windowWidth_(windowWidth),
    windowHeight_(windowHeight),
    menuBoardSize_(menuBoardSize) {
    
    buttons_.push_back(
        std::make_unique<Button>(
            "Back", [this] 
            { backToMenu(); 
            }
        )
    );
    updateLayout();
}


void OnlineLobbyState::update(double deltaTime) {
    if (handedOver_) return;

    elapsed_ += deltaTime;

    switch (phase_)
    {
    case Phase::Connecting:
        updateConnecting();
        break;
    
    case Phase::Searching:
        updateSearching(deltaTime);
        break;

    case Phase::Failed:
        break;
    }
}


void OnlineLobbyState::updateConnecting() {
    if (!client_->connect()) {
        fail("Could not reach the server");
        return;
    }

    network::FindMatchRequest request{};
    WireMessage message;

    if (!NetworkCodec::encode(request, message)) {
        fail("Could not reach the server");
        return;
    }

    if (!client_->sendMessage(message)) {
        fail("Could not reach the server");
        return;
    }

    phase_ = Phase::Searching;
}

void OnlineLobbyState::updateSearching(double deltaTime) {
    client_->update(deltaTime);
    auto messages = client_->pollMessages();

    for (const auto& message: messages) {
        if(message.type != network::ProtocolMessageType::MatchFound) continue;

        network::MatchFound match;
        if (!NetworkCodec::decode(message, match)) {
            fail("The server sent an invalid match");
            return;
        }

        if (!isPlayableMatch(match)) {
            fail("The server sent an invalid match");
            return;
        }

        startGame(match);
        return;
    }

    if (!client_->isConnected()) {
        fail("Lost connection to the server");
        return;
    }

}

void OnlineLobbyState::startGame(const network::MatchFound& match) {
    stateManager_.replaceState(
        std::make_unique<OnlineGameState>(
            stateManager_,
            std::move(client_),
            match,
            windowWidth_,
            windowHeight_,
            menuBoardSize_
        )
    );

    handedOver_ = true;
}

void OnlineLobbyState::backToMenu() {
    if (client_) {
        client_->disconnect();  
    }

    stateManager_.replaceState(
        std::make_unique<MainMenuState>(
            stateManager_,
            windowWidth_,
            windowHeight_,
            menuBoardSize_
        )
    );
}

void OnlineLobbyState::handleEvent(const AppEvent& event) {
    if (handedOver_) return;

    if (const auto* key = std::get_if<KeyPressed>(&event)) {
        if (key->key == AppKey::Escape) {
            backToMenu();
            return;
        }
    }

    if (const auto* moved = std::get_if<MouseMoved>(&event)) {
        for (const auto& button : buttons_) {
            button->setHovered(
                button->contains(
                    moved->x,
                    moved->y
                )
            );
        }
        return;
    }

    if (const auto* pressed = std::get_if<MousePressed>(&event)) {
        if (pressed->button != MouseButton::M1) {
            return;
        }

        for (const auto& button : buttons_) {
            if (button->contains(pressed->x, pressed->y)) {
                button->activate();
                break;
            }
        }
        return;
    }
}

void OnlineLobbyState::fail(const std::string& reason) {
    failureReason_ = reason;
    phase_ = Phase::Failed;
    client_->disconnect();
}

void OnlineLobbyState::updateLayout() {
    const int buttonWidth = 260;
    const int buttonHeight = 60;

    const int startX = std::max(0, (windowWidth_ - buttonWidth) / 2);

    const int startY = windowHeight_ / 2 + buttonHeight;

    for (const auto& button : buttons_) {
        button->setBounds(
            startX,
            startY,
            buttonWidth,
            buttonHeight
        );
    }
}

void OnlineLobbyState::onEnter() {
    updateLayout();
}

void OnlineLobbyState::onWindowResized(int width, int height) {
    windowWidth_ = width;
    windowHeight_ = height;

    updateLayout();
}

OnlineLobbyState::StatusLine OnlineLobbyState::statusLine() const {

    switch (phase_) {
    case Phase::Connecting:
        return {
            ("Connecting to " + std::string(network::DefaultServerHost) + ":" +
                std::to_string(network::DefaultServerPort) + "..."),
                255, 255, 255
            };

    case Phase::Searching: {
        const std::size_t dots = static_cast<std::size_t>(elapsed_ * 2) % 4;
        return {"Searching for an opponent" + std::string(dots, '.'), 255, 255, 255};
    }

    case Phase::Failed:
        return {failureReason_, 255, 80, 80};
    }

    return {"", 255, 255, 255};
}

void OnlineLobbyState::render(IGraphicsRenderer& renderer) {
    const StatusLine line = statusLine();

    renderer.drawText(
        line.text, 
        windowWidth_ / 2, 
        windowHeight_ / 2 - 20, 
        line.r, line.g, line.b
    );

    for (const auto& button : buttons_) {
        button->draw(renderer);
    }
}
