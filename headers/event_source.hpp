#ifndef EVENT_SOURCE_H
#define EVENT_SOURCE_H

#include "app_event.hpp"

#include <vector>

class IEventSource {
public:
    virtual ~IEventSource() = default;

    virtual std::vector<AppEvent> pollEvents() = 0;
};

#endif