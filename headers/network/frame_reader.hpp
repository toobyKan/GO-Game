#ifndef FRAME_READER_H
#define FRAME_READER_H

#include "network_codec.hpp"
#include "wire_message.hpp"

#include <cstddef>
#include <cstdint>
#include <vector>

// Turns a TCP byte stream (arbitrary chunks) into whole WireMessages.
//
// No socket I/O and no message decoding: the owner feeds it bytes from
// TCPStream::receiveSome() and drains complete messages. One reader per
// connection (one in TCPNetworkClient, one per client on the server).
//
// Usage:
//     reader.append(chunk, count);
//     WireMessage message;
//     FrameStatus status;
//     while ((status = reader.next(message)) == FrameStatus::Frame) {
//         handle(message);
//     }
//     if (status == FrameStatus::Error) disconnect();
//
// Header knowledge (layout, limits, validation) lives in NetworkCodec:
// use NetworkCodec::peekFrame() to find frame boundaries and
// NetworkCodec::deserialize(data, size, out) to decode one frame.
class FrameReader {
public:
    // Buffers received bytes. Never fails; validation happens in next().
    void append(const std::uint8_t* data, std::size_t size);

    // Frame:    `out` holds the next message, which has been consumed.
    // NeedMore: buffered bytes do not yet form a complete frame.
    // Error:    the stream is corrupt. Sticky: keeps returning Error
    //           until clear(), because a byte stream cannot be resynced.
    //
    // A complete frame that arrived before corrupt bytes is still
    // returned as Frame first; the Error comes on a later call.
    FrameStatus next(WireMessage& out);

    // Drops buffered bytes and the error state (e.g. on reconnect).
    void clear();

private:
    std::vector<std::uint8_t> buffer_;
    std::size_t readOffset_ = 0;   // consumed prefix; compact lazily
    bool failed_ = false;
};

#endif
