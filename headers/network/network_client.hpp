#ifndef NETWORK_CLIENT_H
#define NETWORK_CLIENT_H

#include "wire_message.hpp"

#include <vector>

class INetworkClient {
public:
    virtual ~INetworkClient() = default;

    virtual bool connect() = 0;
    virtual void disconnect() = 0;
    virtual void update(double deltaTime) = 0;

    // True while the connection is usable. Becomes false after disconnect(),
    // a failed connect(), the peer closing, or a transport/framing error.
    // Messages received before the connection dropped can still be polled.
    virtual bool isConnected() const = 0;

    virtual bool sendMessage(const WireMessage& message) = 0;
    virtual std::vector<WireMessage> pollMessages() = 0;
};

#endif