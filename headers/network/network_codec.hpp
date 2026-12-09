#ifndef NETWORK_CODEC_H
#define NETWORK_CODEC_H

#include "network_messages.hpp"
#include "wire_message.hpp"

#include <cstddef>
#include <cstdint>
#include <vector>

enum class FrameStatus {
    NeedMore,   // not enough bytes yet to know / complete the frame
    Frame,      // a complete, structurally valid frame is available
    Error       // the stream is corrupt; it cannot be resynchronised
};

class NetworkCodec {
public:
    // Frame layout: [version:1][type:2][payloadSize:4][payload]
    static constexpr std::size_t HeaderSize = 1 + 2 + 4;
    static constexpr std::uint32_t MaxPayloadSize = 1024;

    static bool encode(
        const network::MoveRequest& request,
        WireMessage& output
    );

    static bool decode(
        const WireMessage& message,
        network::MoveRequest& output
    );

    static bool encode(
        const network::MoveAccepted& message,
        WireMessage& output
    );

    static bool decode(
        const WireMessage& message,
        network::MoveAccepted& output
    );

    static bool encode(
        const network::MoveRejected& message,
        WireMessage& output
    );

    static bool decode(
        const WireMessage& message,
        network::MoveRejected& output
    );

    static bool encode(
        const network::FindMatchRequest& message,
        WireMessage& output
    );

    static bool decode(
        const WireMessage& message,
        network::FindMatchRequest& output
    );

    static bool encode(
        const network::CancelMatchRequest& message,
        WireMessage& output
    );

    static bool decode(
        const WireMessage& message,
        network::CancelMatchRequest& output
    );

    static bool encode(
        const network::MatchFound& message,
        WireMessage& output
    );

    static bool decode(
        const WireMessage& message,
        network::MatchFound& output
    );

    static bool encode(
        const network::OpponentDisconnected& request,
        WireMessage& output
    );

    static bool decode(
        const WireMessage& message,
        network::OpponentDisconnected& output
    );

    static bool encode(
        const network::BoardSnapshot& snapshot,
        WireMessage& output
    );

    static bool decode(
        const WireMessage& message,
        network::BoardSnapshot& output
    );

    static bool serialize(
        const WireMessage& message,
        std::vector<std::uint8_t>& output
    );

    static bool deserialize(
        const std::vector<std::uint8_t>& bytes,
        WireMessage& output
    );

    // Same as above for a raw byte range; must be exactly one frame.
    static bool deserialize(
        const std::uint8_t* data,
        std::size_t size,
        WireMessage& output
    );

    // Inspects the start of a byte stream without consuming it.
    // Validates as early as possible: the version byte as soon as it
    // arrives, the type once 3 bytes are present, the length once the
    // header is complete (so an oversized length is rejected before any
    // payload is buffered).
    //
    // frameSize is set to HeaderSize + payloadSize whenever the header is
    // complete and valid (NeedMore or Frame); it is left untouched on Error
    // or when fewer than HeaderSize bytes are available.
    // Frame means available >= frameSize.
    static FrameStatus peekFrame(
        const std::uint8_t* data,
        std::size_t available,
        std::size_t& frameSize
    );
};


#endif