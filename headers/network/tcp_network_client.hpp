#ifndef TCP_NETWORK_CLIENT_H
#define TCP_NETWORK_CLIENT_H

#include "network_client.hpp"
#include "tcp_stream.hpp"
#include "frame_reader.hpp"

#include <cstdint>
#include <deque>
#include <string>
#include <vector>

class TCPNetworkClient : public INetworkClient {
public:
    TCPNetworkClient(std::string host, std::uint16_t port);

    bool connect() override;
    void disconnect() override;
    void update(double deltaTime) override;
    bool isConnected() const override;

    bool sendMessage(const WireMessage& message) override;
    std::vector<WireMessage> pollMessages() override;

private:
    void flushOutgoing();
    void closeConnection();

    std::string host_;
    std::uint16_t port_;
    TCPStream socket_;

    std::deque<std::vector<std::uint8_t>> outgoingFrames_;
    std::size_t outgoingOffset_ = 0;

    FrameReader reader_;
    std::deque<WireMessage> incomingMessages_;
};

#endif