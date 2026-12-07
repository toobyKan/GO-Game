#include "states/pause_state.hpp"

#include "states/state_manager.hpp"
#include "states/main_menu_state.hpp"
#include "graphics_renderer.hpp"

#include <memory>
#include <algorithm>


PauseState::PauseState(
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

void PauseState::registerButtons() {
    buttons_.push_back(
        std::unique_ptr<Button>(
            new Button(
                "Resume",
                [this]() {
                    stateManager_.popState();
                }
            )
        )
    );

    buttons_.push_back(
        std::unique_ptr<Button>(
            new Button(
                "Main Menu",
                [this]() {
                    stateManager_.resetState(
                        std::unique_ptr<AppState>(
                            new MainMenuState(
                                stateManager_,
                                windowWidth_,
                                windowHeight_,
                                boardSize_
                            )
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

void PauseState::updateLayout() {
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

void PauseState::onEnter() {
    updateLayout();
}

void PauseState::onWindowResized(int width, int height) {
    windowWidth_ = width;
    windowHeight_ = height;

    updateLayout();
}

void PauseState::handleEvent(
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
        return;
    }

    if (const auto* key = std::get_if<KeyPressed>(&event)) {
        if (key->key == AppKey::Escape) {
            for (const auto& button : buttons_) {
                if (button->getLabel() == "Resume"){
                    button->activate();
                    break;
                }
            }
        }
    }
}

void PauseState::update(double deltaTime) {
    (void)deltaTime;
}

void PauseState::render(
    IGraphicsRenderer& renderer
) {
    for (const auto& button : buttons_) {
        button->draw(renderer);
    }
}