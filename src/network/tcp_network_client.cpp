#include "network/tcp_network_client.hpp"

#include "network/network_codec.hpp"

#include <cerrno>
#include <utility>

namespace {
constexpr std::size_t ReadChunkSize = 4096;

}

TCPNetworkClient::TCPNetworkClient(std::string host, std::uint16_t port)
    : host_(std::move(host)),
      port_(port) {}

bool TCPNetworkClient::connect() {
    disconnect();

    if (!socket_.connectTo(host_.c_str(), port_)) {
        return false;
    }

    if (!socket_.setNonBlocking(true)) {
        disconnect();
        return false;
    }

    return true;
}

bool TCPNetworkClient::isConnected() const {
    return socket_.isOpen();
}

void TCPNetworkClient::disconnect() {
    closeConnection();
    incomingMessages_.clear();
}

void TCPNetworkClient::closeConnection() {
    socket_.close();
    outgoingFrames_.clear();
    outgoingOffset_ = 0;
    reader_.clear();
}

bool TCPNetworkClient::sendMessage(const WireMessage& message) {
    if (!socket_.isOpen()) return false;
    

    std::vector<std::uint8_t> frame;
    if (!NetworkCodec::serialize(message, frame)) return false;

    outgoingFrames_.push_back(std::move(frame));
    return true;
}

void TCPNetworkClient::update(double) {
    if (!socket_.isOpen()) return;
    flushOutgoing();
    if (!socket_.isOpen()) return;

    std::uint8_t chunk[ReadChunkSize];

    while (true) {
        const ssize_t count = socket_.receiveSome(chunk, sizeof(chunk));

        if (count > 0 ) {
            reader_.append(chunk, static_cast<std::size_t>(count));

            WireMessage message;
            FrameStatus status;

            while ((status = reader_.next(message)) == FrameStatus::Frame) {
                incomingMessages_.push_back(std::move(message));
            }

            if (status == FrameStatus::Error) {
                closeConnection();
                return;
            }
            continue;
        }

        if (count == 0) {
            // server closed the connection
            closeConnection();
            return;
        }

        if (errno == EINTR) continue;

        // No more bytes are ready right now.
        if (errno == EAGAIN || errno == EWOULDBLOCK) return;

        // Any other recv error closes this connection.
        closeConnection();
        return;
    }
}


std::vector<WireMessage> TCPNetworkClient::pollMessages() {
    std::vector<WireMessage> messages;
    messages.reserve(incomingMessages_.size());

    while (!incomingMessages_.empty()) {
        messages.push_back(std::move(incomingMessages_.front()));
        incomingMessages_.pop_front();
    }

    return messages;
}

void TCPNetworkClient::flushOutgoing() {
    while (!outgoingFrames_.empty()) {
        std::vector<std::uint8_t>& frame = outgoingFrames_.front();

        const ssize_t count = socket_.sendSome(
            frame.data() + outgoingOffset_,
            frame.size() - outgoingOffset_
        );

        if (count > 0) {
            outgoingOffset_ += static_cast<std::size_t>(count);

            if (outgoingOffset_ == frame.size()) {
                outgoingFrames_.pop_front();
                outgoingOffset_ = 0;
            }

            continue;
        }

        if (count == 0) {
            closeConnection();
            return;
        }

        if (errno == EINTR) continue;

        // Keep the remaining bytes queued for the next update().
        if (errno == EAGAIN || errno == EWOULDBLOCK) return;
        
        closeConnection();
        return;
    }
}
