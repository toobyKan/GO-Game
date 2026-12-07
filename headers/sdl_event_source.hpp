#ifndef SDL_EVENT_SOURCE_H
#define SDL_EVENT_SOURCE_H

#include "event_source.hpp"

#include <cstdint>

class SDLEventSource : public IEventSource {
public:
    std::vector<AppEvent> pollEvents() override;
private:
    MouseButton translateButton(std::uint8_t button);  
};

#endif