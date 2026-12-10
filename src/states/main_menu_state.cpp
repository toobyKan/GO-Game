#include "states/main_menu_state.hpp"

#include "states/state_manager.hpp"
#include "states/local_game_state.hpp"
#include "states/online_lobby_state.hpp"
#include "network/server_address.hpp"
#include "network/tcp_network_client.hpp"
#include "graphics_renderer.hpp"

#include <memory>
#include <algorithm>


MainMenuState::MainMenuState(
    StateManager& stateManager,
    int windowWidth,
    int windowHeight,
    int boardSize
)
    : stateManager_(stateManager),
      windowWidth_(windowWidth),
      windowHeight_(windowHeight),
      boardSize_(boardSize) {
    registerButtons();
    updateLayout();
}

void MainMenuState::registerButtons() {
    buttons_.push_back(
        std::unique_ptr<Button>(
            new Button(
                "Local Game",
                [this]() {
                    stateManager_.replaceState(
                        std::make_unique<LocalGameState>(
                            stateManager_,
                            boardSize_,
                            windowWidth_,
                            windowHeight_
                        )
                    );
                }
            )
        )
    );

    buttons_.push_back(
        std::unique_ptr<Button>(
            new Button(
                "Online Game",
                [this]() {
                    stateManager_.replaceState(
                        std::make_unique<OnlineLobbyState>(
                            stateManager_,
                            std::make_unique<TCPNetworkClient>(
                                network::DefaultServerHost, 
                                network::DefaultServerPort
                            ),
                            windowWidth_,
                            windowHeight_,
                            boardSize_
                        )
                    );
                }
            )
        )
    );

    buttons_.push_back(
        std::unique_ptr<Button>(
            new Button(
                "Exit",
                [this]() {
                    stateManager_.stop();
                }
            )
        )
    );
}

void MainMenuState::updateLayout() {
    const int buttonWidth = 260;
    const int buttonHeight = 60;
    const int spacing = 20;
    int buttonCount = 0;

    const int totalHeight =
        buttonHeight * 3 + spacing * 2;

    const int startX = std::max(0, (windowWidth_ - buttonWidth) / 2);

    const int startY =std::max(0, (windowHeight_ - totalHeight) / 2);

    for (const auto& button : buttons_) {
        button->setBounds(
            startX,
            startY + (buttonHeight + spacing) * buttonCount,
            buttonWidth,
            buttonHeight
        );
        buttonCount++;
    }
}

void MainMenuState::onEnter() {
    updateLayout();
}

void MainMenuState::onWindowResized(int width, int height) {
    windowWidth_ = width;
    windowHeight_ = height;

    updateLayout();
}

void MainMenuState::handleEvent(
    const AppEvent& event
) {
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
    }
}

void MainMenuState::update(double deltaTime) {
    (void)deltaTime;
}

void MainMenuState::render(IGraphicsRenderer& renderer) {
    for (const auto& button : buttons_) {
        button->draw(renderer);
    }
}
