#include "sdl_event_source.hpp"

#include <SDL2/SDL_events.h>

std::vector<AppEvent> SDLEventSource::pollEvents() {
    SDL_Event event;
    std::vector<AppEvent> result;

    while(SDL_PollEvent(&event)) {
        switch (event.type) {
        case SDL_MOUSEBUTTONDOWN:
            result.emplace_back(MousePressed{
                event.button.x,
                event.button.y,
                translateButton(event.button.button)
            });
            break;
        
        case SDL_MOUSEMOTION:
            result.emplace_back(MouseMoved{
                event.motion.x,
                event.motion.y,
            });
            break;

        case SDL_KEYDOWN:
            if (event.key.repeat != 0) break;

            switch (event.key.keysym.sym) {
            case SDLK_ESCAPE:
                result.emplace_back(KeyPressed{
                    AppKey::Escape
                });
                break;

            default:
                result.emplace_back(KeyPressed{
                    AppKey::Unknown
                });
                break;
            }

            break;

        case SDL_WINDOWEVENT:
            if (event.window.event == SDL_WINDOWEVENT_SIZE_CHANGED) {
                result.emplace_back(WindowResized{
                    event.window.data1,
                    event.window.data2
                });
            }
            break;
        
            case SDL_QUIT:
            result.emplace_back(QuitApp{});
            break;

        }
    }

    return result;
}

MouseButton SDLEventSource::translateButton(uint8_t button) {
    switch (button) {
    case SDL_BUTTON_LEFT:
        return MouseButton::M1;
    case SDL_BUTTON_RIGHT:
        return MouseButton::M2;
    default:
        return MouseButton::Unknown;
    }
}  
