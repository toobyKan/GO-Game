#ifndef APP_EVENT_H
#define APP_EVENT_H


#include <variant>

enum class MouseButton {
    Unknown,
    M1,
    M2
};

enum class AppKey {
    Unknown,
    Escape
};

struct MouseMoved {
    int x;
    int y;
};

struct MousePressed {
    int x;
    int y;
    MouseButton button;
};

struct WindowResized {
    int width;
    int height;
};

struct KeyPressed {
    AppKey key;
};

struct QuitApp {};

using AppEvent = std::variant<
    MouseMoved,
    MousePressed,
    WindowResized,
    KeyPressed,
    QuitApp
>;


#endif
