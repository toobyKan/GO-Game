#include "sdl_event_source.hpp"

#include <SDL2/SDL.h>

#include <iostream>
#include <string>
#include <vector>

namespace {

int failures = 0;

void expect(bool condition, const std::string& description) {
    if (!condition) {
        ++failures;
        std::cerr << "FAIL: " << description << '\n';
    }
}

void clearEvents() {
    SDL_FlushEvents(SDL_FIRSTEVENT, SDL_LASTEVENT);
}

bool pushEvent(SDL_Event event) {
    return SDL_PushEvent(&event) == 1;
}

void test_mouse_motion_preserves_coordinates(SDLEventSource& source) {
    clearEvents();
    SDL_Event event{};
    event.type = SDL_MOUSEMOTION;
    event.motion.x = 137;
    event.motion.y = 284;

    expect(pushEvent(event), "mouse motion event is queued");
    const std::vector<AppEvent> events = source.pollEvents();
    expect(events.size() == 1, "mouse motion produces one app event");

    if (events.size() == 1) {
        const auto* moved = std::get_if<MouseMoved>(&events.front());
        expect(moved != nullptr, "mouse motion becomes MouseMoved");
        if (moved) {
            expect(moved->x == 137 && moved->y == 284,
                   "MouseMoved preserves motion coordinates");
        }
    }
}

void test_mouse_button_translation(SDLEventSource& source) {
    clearEvents();
    SDL_Event event{};
    event.type = SDL_MOUSEBUTTONDOWN;
    event.button.x = 41;
    event.button.y = 59;
    event.button.button = SDL_BUTTON_LEFT;

    expect(pushEvent(event), "mouse button event is queued");
    std::vector<AppEvent> events = source.pollEvents();
    expect(events.size() == 1, "mouse button produces one app event");
    if (events.size() == 1) {
        const auto* pressed = std::get_if<MousePressed>(&events.front());
        expect(pressed != nullptr, "mouse button becomes MousePressed");
        if (pressed) {
            expect(pressed->x == 41 && pressed->y == 59,
                   "MousePressed preserves button coordinates");
            expect(pressed->button == MouseButton::M1,
                   "left mouse button maps to M1");
        }
    }

    clearEvents();
    event = SDL_Event{};
    event.type = SDL_MOUSEBUTTONDOWN;
    event.button.button = SDL_BUTTON_RIGHT;
    expect(pushEvent(event), "right mouse button event is queued");
    events = source.pollEvents();
    expect(events.size() == 1, "right mouse button produces one app event");
    if (events.size() == 1) {
        const auto* pressed = std::get_if<MousePressed>(&events.front());
        expect(pressed != nullptr, "right mouse button becomes MousePressed");
        if (pressed) {
            expect(pressed->button == MouseButton::M2,
                   "right mouse button maps to M2");
        }
    }

    clearEvents();
    event = SDL_Event{};
    event.type = SDL_MOUSEBUTTONDOWN;
    event.button.button = SDL_BUTTON_MIDDLE;
    expect(pushEvent(event), "middle mouse button event is queued");
    events = source.pollEvents();
    expect(events.size() == 1, "unsupported mouse button still produces an event");
    if (events.size() == 1) {
        const auto* pressed = std::get_if<MousePressed>(&events.front());
        expect(pressed != nullptr, "unsupported mouse button becomes MousePressed");
        if (pressed) {
            expect(pressed->button == MouseButton::Unknown,
                   "unsupported mouse button maps to Unknown");
        }
    }
}

void test_escape_and_unknown_key_translation(SDLEventSource& source) {
    clearEvents();
    SDL_Event event{};
    event.type = SDL_KEYDOWN;
    event.key.keysym.sym = SDLK_ESCAPE;
    event.key.repeat = 0;

    expect(pushEvent(event), "Escape keydown event is queued");
    std::vector<AppEvent> events = source.pollEvents();
    expect(events.size() == 1, "Escape keydown produces exactly one app event");
    if (events.size() == 1) {
        const auto* key = std::get_if<KeyPressed>(&events.front());
        expect(key != nullptr, "Escape keydown becomes KeyPressed");
        if (key) {
            expect(key->key == AppKey::Escape, "Escape maps to AppKey::Escape");
        }
    }

    clearEvents();
    event.key.repeat = 1;
    expect(pushEvent(event), "repeated Escape keydown event is queued");
    events = source.pollEvents();
    expect(events.empty(), "repeated Escape keydown is ignored");

    clearEvents();
    event = SDL_Event{};
    event.type = SDL_KEYDOWN;
    event.key.keysym.sym = SDLK_a;
    event.key.repeat = 0;
    expect(pushEvent(event), "unsupported keydown event is queued");
    events = source.pollEvents();
    expect(events.size() == 1, "unsupported keydown produces one app event");
    if (events.size() == 1) {
        const auto* key = std::get_if<KeyPressed>(&events.front());
        expect(key != nullptr, "unsupported keydown becomes KeyPressed");
        if (key) {
            expect(key->key == AppKey::Unknown,
                   "unsupported key maps to AppKey::Unknown");
        }
    }
}

void test_window_resize_translation(SDLEventSource& source) {
    clearEvents();
    SDL_Event event{};
    event.type = SDL_WINDOWEVENT;
    event.window.event = SDL_WINDOWEVENT_SIZE_CHANGED;
    event.window.data1 = 1024;
    event.window.data2 = 768;

    expect(pushEvent(event), "window resize event is queued");
    const std::vector<AppEvent> events = source.pollEvents();
    expect(events.size() == 1, "window resize produces one app event");
    if (events.size() == 1) {
        const auto* resized = std::get_if<WindowResized>(&events.front());
        expect(resized != nullptr, "window resize becomes WindowResized");
        if (resized) {
            expect(resized->width == 1024 && resized->height == 768,
                   "WindowResized preserves dimensions");
        }
    }
}

void test_quit_translation(SDLEventSource& source) {
    clearEvents();
    SDL_Event event{};
    event.type = SDL_QUIT;

    expect(pushEvent(event), "quit event is queued");
    const std::vector<AppEvent> events = source.pollEvents();
    expect(events.size() == 1, "quit produces one app event");
    if (events.size() == 1) {
        expect(std::get_if<QuitApp>(&events.front()) != nullptr,
               "quit becomes QuitApp");
    }
}

} // namespace

int main() {
    if (SDL_Init(SDL_INIT_EVENTS) != 0) {
        std::cerr << "SDL_Init failed: " << SDL_GetError() << '\n';
        return 1;
    }

    SDLEventSource source;
    test_mouse_motion_preserves_coordinates(source);
    test_mouse_button_translation(source);
    test_escape_and_unknown_key_translation(source);
    test_window_resize_translation(source);
    test_quit_translation(source);

    SDL_Quit();

    if (failures != 0) {
        std::cerr << failures << " test(s) failed\n";
        return 1;
    }

    std::cout << "All SDL event-source tests passed\n";
    return 0;
}
