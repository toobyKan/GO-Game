#include "states/online_game_state.hpp"

#include "states/main_menu_state.hpp"
#include "states/state_manager.hpp"
#include "graphics_renderer.hpp"

#include <algorithm>
#include <cstddef>
#include <memory>
#include <string>
#include <variant>

namespace {

const char* colourName(Stone stone) {
    switch (stone) {
    case Stone::Black:
        return "Black";
    case Stone::White:
        return "White";
    case Stone::None:
        break;
    }
    return "unknown";
}


const char* describe(MoveStatus status) {
    switch (status) {
    case MoveStatus::Accepted:
    case MoveStatus::Pending:
        return "";
    case MoveStatus::Occupied:
        return "Point is already occupied";
    case MoveStatus::Suicide:
        return "Suicide moves are not allowed";
    case MoveStatus::Ko:
        return "Move violates Ko";
    case MoveStatus::OutOfBounds:
        return "Move is outside the board";
    case MoveStatus::NetworkError:
        return "Connection problem, move not sent";
    case MoveStatus::NotYourTurn:
        return "It's not your turn";
    case MoveStatus::InvalidSequence:
        return "Move was out of sync, try again";
    case MoveStatus::MatchOver:
        return "The game is over";
    }
    return "Move rejected";
}

constexpr double StatusMessageSeconds = 2.0;

}

OnlineGameState::OnlineGameState(
    StateManager& stateManager,
    std::unique_ptr<INetworkClient> client,
    const network::MatchFound& match,
    int windowWidth,
    int windowHeight,
    int menuBoardSize
) : stateManager_(stateManager),
    client_(std::move(client)),
    session_(match, *client_),
    boardView_(session_.getBoard(), windowWidth, windowHeight),
    input_(
        windowWidth, 
        windowHeight, 
        session_.getBoard().getSize(), 
        [this](int x, int y) { 
            handleMoveRequest(x, y); 
        }
    ),
    windowWidth_(windowWidth),
    windowHeight_(windowHeight),
    menuBoardSize_(menuBoardSize) {
        overlayButtons_.push_back(std::make_unique<Button>("Leave", [this] { leaveGame(); }));
        overlayButtons_.push_back(std::make_unique<Button>("Stay",  [this] { leaveConfirm_ = false; }));

        updateLayout();
}

void OnlineGameState::onWindowResized(int width, int height) {
    windowWidth_ = width;
    windowHeight_ = height;

    boardView_.setWindowSize(
        windowWidth_,
        windowHeight_
    );
    
    input_.setWindowSize(
        windowWidth_,
        windowHeight_
    );

    updateLayout();
}

void OnlineGameState::updateLayout() {
    // The confirmation dialog's buttons, side by side ("Leave" left, "Stay"
    // right), centred horizontally just below the middle of the window.
    const int buttonWidth = 200;
    const int buttonHeight = 60;
    const int gap = 40;

    const int rowWidth =
        static_cast<int>(overlayButtons_.size()) * buttonWidth +
        (static_cast<int>(overlayButtons_.size()) - 1) * gap;

    const int startX = std::max(0, (windowWidth_ - rowWidth) / 2);
    const int y = windowHeight_ / 2 + 20;

    for (std::size_t i = 0; i < overlayButtons_.size(); ++i) {
        overlayButtons_[i]->setBounds(
            startX + static_cast<int>(i) * (buttonWidth + gap),
            y,
            buttonWidth,
            buttonHeight
        );
    }
}

void OnlineGameState::onEnter(){
    boardView_.setWindowSize(
        windowWidth_,
        windowHeight_
    );
    
    input_.setWindowSize(
        windowWidth_,
        windowHeight_
    );

    updateLayout();
}

void OnlineGameState::update(double deltaTime) {
    session_.update(deltaTime);

    for (const auto& event: session_.takeEvents()) {
        handleSessionEvent(event);
    }

    if (statusMessageTimer_ > 0.0) {
        statusMessageTimer_ -= deltaTime;

        if (statusMessageTimer_ <= 0.0) {
            statusMessage_.clear();
            statusMessageTimer_ = 0.0;
        }
    }
}

void OnlineGameState::render(IGraphicsRenderer& renderer) {
    boardView_.draw(renderer);

    if (!endMessage_.empty()) {
        renderer.drawText(
            endMessage_,
            windowWidth_ / 2,
            30,
            170, 0, 0
        );
        renderer.drawText(
            "Press Esc to return to the menu",
            windowWidth_ / 2,
            55,
            0, 0, 0
        );
    }

    else {
        const std::string turnMessage = std::string("You are ") + colourName(session_.getLocalPlayer());

        if (session_.getCurrentPlayer() == session_.getLocalPlayer()) {
            renderer.drawText(
                turnMessage + " - your turn",
                windowWidth_ / 2,
                55,
                0, 110, 0
            );
        }

        else {
            renderer.drawText(
                turnMessage + " - opponent's turn",
                windowWidth_ / 2,
                55,
                60, 60, 60
            );
        }
    }

    if (!statusMessage_.empty()) {
        renderer.drawText(
            statusMessage_,
            windowWidth_ / 2,
            windowHeight_ - 30,
            170, 0, 0
        );
    }

    if (leaveConfirm_) {
        renderer.setColor(0, 0, 0, 160);
        renderer.drawFilledRect(0, 0, windowWidth_, windowHeight_);
        renderer.drawText(
            "Leave the game?",
            windowWidth_ / 2,
            windowHeight_ / 2 - 60,
            255, 255, 255
        );
        renderer.drawText(
            "Your opponent will win.",
            windowWidth_ / 2,
            windowHeight_ / 2 - 25,
            255, 255, 255
        );

        for (const auto& button : overlayButtons_) {
            button->draw(renderer);
        }
    }
}

void OnlineGameState::handleEvent(const AppEvent& event) {
    if (leaveConfirm_) {
        if (const auto* moved = std::get_if<MouseMoved>(&event)) {
            for (const auto& button : overlayButtons_) {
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

            for (const auto& button : overlayButtons_) {
                if (button->contains(pressed->x, pressed->y)) {
                    button->activate();
                    break;
                }
            }
            return;
        }
    }

    if (const auto* pressed = std::get_if<MousePressed>(&event)) {
        // A finished match takes no more moves; don't even try.
        if (pressed->button == MouseButton::M1 && endMessage_.empty()) {
            input_.handleMouseClick(pressed->x, pressed->y);
        }
        return;
    }

    if (const auto* key = std::get_if<KeyPressed>(&event)){
        if (!key || key->key != AppKey::Escape) return;

        if (!endMessage_.empty()) {
            leaveGame();
            return;
        }
        leaveConfirm_ = !leaveConfirm_;
    }
}


void OnlineGameState::handleMoveRequest(int x, int y) {
    const MoveResult result = session_.submitMove(x, y);

    switch (result.status) {
    case MoveStatus::Pending:
        statusMessage_.clear();
        statusMessageTimer_ = 0.0;
        return;

    case MoveStatus::MatchOver:
        return;

    case MoveStatus::NotYourTurn:
    case MoveStatus::NetworkError:
    case MoveStatus::OutOfBounds:
    case MoveStatus::Accepted:
    case MoveStatus::Occupied:
    case MoveStatus::Suicide:
    case MoveStatus::Ko:
    case MoveStatus::InvalidSequence:
        showStatus(describe(result.status));
        return;
    }
}

void OnlineGameState::showStatus(const std::string& message) {
    statusMessage_ = message;
    statusMessageTimer_ = message.empty() ? 0.0 : StatusMessageSeconds;
}

void OnlineGameState::handleSessionEvent(const SessionEvent& event) {
    if (const auto* e = std::get_if<MoveRejectedEvent>(&event)) {
        showStatus(describe(e->reason));
        return;
    }
    if (std::holds_alternative<BoardUpdatedEvent>(event)) {
        showStatus("");
        return;
    }
    if (std::holds_alternative<OpponentLeftEvent>(event)) {
        endMessage_ = "Your opponent left the game";
        leaveConfirm_ = false;
        return;
    }
    if (std::holds_alternative<ConnectionLostEvent>(event)) {
        endMessage_ = "Lost connection to the server";
        leaveConfirm_ = false;
        return;
    }
}

void OnlineGameState::leaveGame() {
    stateManager_.resetState(std::make_unique<MainMenuState>(
        stateManager_,
        windowWidth_,
        windowHeight_,
        menuBoardSize_
    ));
}

