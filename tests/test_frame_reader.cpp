#include "network/frame_reader.hpp"

#include <algorithm>
#include <cstdint>
#include <iostream>
#include <string>
#include <vector>

namespace {

int failures = 0;

void expect(bool condition, const std::string& description)
{
    if (!condition) {
        ++failures;
        std::cerr << "FAIL: " << description << '\n';
    }
}

// Builds one serialized frame whose payload is `payloadSize` copies of `fill`.
std::vector<std::uint8_t> makeFrame(std::size_t payloadSize, std::uint8_t fill = 7)
{
    WireMessage message;
    message.type = network::ProtocolMessageType::MoveRequest;
    message.payload.assign(payloadSize, fill);

    std::vector<std::uint8_t> bytes;
    NetworkCodec::serialize(message, bytes);
    return bytes;
}

void appendAll(FrameReader& reader, const std::vector<std::uint8_t>& bytes)
{
    reader.append(bytes.data(), bytes.size());
}

// Drains next() until it stops returning Frame; returns the final status.
FrameStatus drain(FrameReader& reader, std::vector<WireMessage>& out)
{
    WireMessage message;
    FrameStatus status;
    while ((status = reader.next(message)) == FrameStatus::Frame) {
        out.push_back(message);
    }
    return status;
}

void testEmptyReaderNeedsMore()
{
    FrameReader reader;
    WireMessage message;
    expect(reader.next(message) == FrameStatus::NeedMore,
           "empty reader needs more");
}

void testSingleFrame()
{
    FrameReader reader;
    appendAll(reader, makeFrame(5, 9));

    WireMessage message;
    expect(reader.next(message) == FrameStatus::Frame, "single frame is returned");
    expect(message.type == network::ProtocolMessageType::MoveRequest,
           "single frame keeps its type");
    expect(message.payload == std::vector<std::uint8_t>(5, 9),
           "single frame keeps its payload");
    expect(reader.next(message) == FrameStatus::NeedMore,
           "reader is empty after the frame");
}

void testZeroLengthPayload()
{
    FrameReader reader;
    appendAll(reader, makeFrame(0));

    WireMessage message;
    expect(reader.next(message) == FrameStatus::Frame, "zero-length payload frame");
    expect(message.payload.empty(), "zero-length payload stays empty");
}

void testOneByteAtATime()
{
    const std::vector<std::uint8_t> frame = makeFrame(4);
    FrameReader reader;
    WireMessage message;

    for (std::size_t i = 0; i < frame.size(); ++i) {
        reader.append(&frame[i], 1);
        const FrameStatus status = reader.next(message);
        if (i + 1 < frame.size()) {
            expect(status == FrameStatus::NeedMore,
                   "byte-at-a-time: NeedMore before the last byte");
        } else {
            expect(status == FrameStatus::Frame,
                   "byte-at-a-time: Frame on the last byte");
        }
    }
}

void testCoalescedFrames()
{
    std::vector<std::uint8_t> bytes;
    for (std::size_t i = 0; i < 3; ++i) {
        const std::vector<std::uint8_t> frame = makeFrame(i);
        bytes.insert(bytes.end(), frame.begin(), frame.end());
    }

    FrameReader reader;
    appendAll(reader, bytes);

    std::vector<WireMessage> messages;
    expect(drain(reader, messages) == FrameStatus::NeedMore,
           "coalesced: drain ends with NeedMore");
    expect(messages.size() == 3, "coalesced: three frames from one chunk");
    expect(messages.size() == 3 &&
           messages[0].payload.size() == 0 &&
           messages[1].payload.size() == 1 &&
           messages[2].payload.size() == 2,
           "coalesced: frames come out in order");
}

void testFrameSplitInsideHeader()
{
    const std::vector<std::uint8_t> frame = makeFrame(3);
    FrameReader reader;
    WireMessage message;

    reader.append(frame.data(), 4);
    expect(reader.next(message) == FrameStatus::NeedMore,
           "split in header: NeedMore");
    reader.append(frame.data() + 4, frame.size() - 4);
    expect(reader.next(message) == FrameStatus::Frame,
           "split in header: Frame after the rest arrives");
    expect(message.payload.size() == 3, "split in header: payload intact");
}

void testFrameSplitInsidePayload()
{
    const std::vector<std::uint8_t> frame = makeFrame(10);
    FrameReader reader;
    WireMessage message;

    reader.append(frame.data(), NetworkCodec::HeaderSize + 4);
    expect(reader.next(message) == FrameStatus::NeedMore,
           "split in payload: NeedMore");
    reader.append(frame.data() + NetworkCodec::HeaderSize + 4,
                  frame.size() - NetworkCodec::HeaderSize - 4);
    expect(reader.next(message) == FrameStatus::Frame,
           "split in payload: Frame after the rest arrives");
    expect(message.payload.size() == 10, "split in payload: payload intact");
}

void testEveryChunkSize()
{
    std::vector<std::uint8_t> bytes;
    for (std::size_t i = 0; i < 6; ++i) {
        const std::vector<std::uint8_t> frame = makeFrame(i * 3);
        bytes.insert(bytes.end(), frame.begin(), frame.end());
    }

    for (std::size_t chunk = 1; chunk <= bytes.size(); ++chunk) {
        FrameReader reader;
        std::vector<WireMessage> messages;
        bool endedCleanly = true;

        for (std::size_t offset = 0; offset < bytes.size(); offset += chunk) {
            reader.append(bytes.data() + offset,
                          std::min(chunk, bytes.size() - offset));
            endedCleanly = endedCleanly &&
                drain(reader, messages) == FrameStatus::NeedMore;
        }

        bool inOrder = messages.size() == 6;
        for (std::size_t i = 0; inOrder && i < messages.size(); ++i) {
            inOrder = messages[i].payload.size() == i * 3;
        }

        expect(endedCleanly && inOrder,
               "chunk size " + std::to_string(chunk) + " yields all frames in order");
    }
}

void testBadVersionFailsOnFirstByte()
{
    FrameReader reader;
    const std::uint8_t bad = 99;
    reader.append(&bad, 1);

    WireMessage message;
    expect(reader.next(message) == FrameStatus::Error,
           "bad version is an error after one byte");
}

void testUnknownTypeFails()
{
    std::vector<std::uint8_t> frame = makeFrame(0);
    frame[1] = 0xff;
    frame[2] = 0xff;

    FrameReader reader;
    reader.append(frame.data(), 3);

    WireMessage message;
    expect(reader.next(message) == FrameStatus::Error,
           "unknown type is an error once 3 bytes arrive");
}

void testOversizedLengthFails()
{
    std::vector<std::uint8_t> frame = makeFrame(0);
    frame[3] = 0xff;
    frame[4] = 0xff;
    frame[5] = 0xff;
    frame[6] = 0xff;

    FrameReader reader;
    reader.append(frame.data(), NetworkCodec::HeaderSize);

    WireMessage message;
    expect(reader.next(message) == FrameStatus::Error,
           "oversized length is an error from the header alone");
}

void testGoodFrameThenGarbage()
{
    std::vector<std::uint8_t> bytes = makeFrame(2);
    bytes.push_back(99);

    FrameReader reader;
    appendAll(reader, bytes);

    WireMessage message;
    expect(reader.next(message) == FrameStatus::Frame,
           "good frame is returned before the garbage");
    expect(reader.next(message) == FrameStatus::Error,
           "garbage after the frame is an error");
    expect(reader.next(message) == FrameStatus::Error,
           "error is sticky");

    appendAll(reader, makeFrame(1));
    expect(reader.next(message) == FrameStatus::Error,
           "append after an error does not revive the reader");
}

void testClearResetsError()
{
    FrameReader reader;
    const std::uint8_t bad = 99;
    reader.append(&bad, 1);

    WireMessage message;
    reader.next(message);
    reader.clear();

    appendAll(reader, makeFrame(2));
    expect(reader.next(message) == FrameStatus::Frame,
           "clear() resets the error state");
}

void testClearDropsPartialFrame()
{
    // A whole frame, then a partial one: readOffset_ is non-zero and the
    // buffer is not empty when clear() is called.
    std::vector<std::uint8_t> bytes = makeFrame(1);
    const std::vector<std::uint8_t> second = makeFrame(8);
    bytes.insert(bytes.end(), second.begin(), second.begin() + 5);

    FrameReader reader;
    appendAll(reader, bytes);

    WireMessage message;
    expect(reader.next(message) == FrameStatus::Frame, "first frame read");
    expect(reader.next(message) == FrameStatus::NeedMore, "second frame partial");

    reader.clear();
    expect(reader.next(message) == FrameStatus::NeedMore,
           "cleared reader has nothing buffered");

    appendAll(reader, makeFrame(3));
    expect(reader.next(message) == FrameStatus::Frame &&
           message.payload.size() == 3,
           "reader works normally after clear() with a partial frame");
}

void testAppendIgnoresEmptyInput()
{
    FrameReader reader;
    reader.append(nullptr, 0);
    const std::uint8_t byte = 0;
    reader.append(&byte, 0);

    WireMessage message;
    expect(reader.next(message) == FrameStatus::NeedMore,
           "empty appends buffer nothing");
}

} // namespace

int main()
{
    testEmptyReaderNeedsMore();
    testSingleFrame();
    testZeroLengthPayload();
    testOneByteAtATime();
    testCoalescedFrames();
    testFrameSplitInsideHeader();
    testFrameSplitInsidePayload();
    testEveryChunkSize();
    testBadVersionFailsOnFirstByte();
    testUnknownTypeFails();
    testOversizedLengthFails();
    testGoodFrameThenGarbage();
    testClearResetsError();
    testClearDropsPartialFrame();
    testAppendIgnoresEmptyInput();

    if (failures != 0) {
        std::cerr << failures << " test(s) failed\n";
        return 1;
    }

    std::cout << "All frame-reader tests passed\n";
    return 0;
}
