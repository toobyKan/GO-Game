#ifndef SESSION_EVENT_H
#define SESSION_EVENT_H

#include "move_result.hpp"

#include <variant>
#include <cstdint>


struct OpponentLeftEvent {};

struct ConnectionLostEvent {};

struct MoveRejectedEvent { 
    MoveStatus reason; 
};

struct BoardUpdatedEvent { 
    std::uint32_t stateVersion; 
};


using SessionEvent = std::variant<
    BoardUpdatedEvent,
    MoveRejectedEvent,
    ConnectionLostEvent,
    OpponentLeftEvent
>;


#endif
