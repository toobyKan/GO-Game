#include "states/online_game_state.hpp"

#include "states/main_menu_state.hpp"
#include "states/state_manager.hpp"
#include "graphics_renderer.hpp"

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
    menuBoardSize_(menuBoardSize) {}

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
}

void OnlineGameState::update(double deltaTime) {
    session_.update(deltaTime);

    // D4: react to the events (rejections, opponent left, connection lost).
    session_.takeEvents();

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

    // D5 adds the turn line and the end-of-match banner at the top.

    if (!statusMessage_.empty()) {
        renderer.drawText(
            statusMessage_,
            windowWidth_ / 2,
            windowHeight_ - 30,
            255, 80, 80
        );
    }
}

void OnlineGameState::handleEvent(const AppEvent& event) {
    if (const auto* pressed = std::get_if<MousePressed>(&event)) {
        // A finished match takes no more moves; don't even try.
        if (pressed->button == MouseButton::M1 && endMessage_.empty()) {
            input_.handleMouseClick(pressed->x, pressed->y);
        }
        return;
    }

    const auto* key = std::get_if<KeyPressed>(&event);
    if (!key || key->key != AppKey::Escape) return;

    // D6 replaces this with a "Leave the game?" confirmation during play.
    stateManager_.resetState(std::make_unique<MainMenuState>(
        stateManager_,
        windowWidth_,
        windowHeight_,
        menuBoardSize_
    ));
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
