#include "network/frame_reader.hpp"

#include <cstddef>

FrameStatus FrameReader::next(WireMessage& out) {
    if (failed_) return FrameStatus::Error;

    std::size_t frameSize = 0;

    FrameStatus status = NetworkCodec::peekFrame(buffer_.data() + readOffset_, buffer_.size() - readOffset_, frameSize);
    
    if (status == FrameStatus::Error) {
        failed_ = true;
        return status;
    }
    if (status == FrameStatus::NeedMore) return status;

    if (!NetworkCodec::deserialize(buffer_.data() + readOffset_, frameSize, out)) {
        failed_ = true;
        return FrameStatus::Error;
    }

    readOffset_ += frameSize;

    if (readOffset_ == buffer_.size()) {
        buffer_.clear();
        readOffset_ = 0;
    }

    return FrameStatus::Frame;
}


void FrameReader::clear() {
    buffer_.clear();
    readOffset_ = 0;
    failed_ = false;
}

void  FrameReader::append(const std::uint8_t* data, std::size_t size) {
    if (data == nullptr || size == 0 || failed_) return;

    buffer_.insert(buffer_.end(), data, data + size);
}