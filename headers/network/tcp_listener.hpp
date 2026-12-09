#ifndef TCP_LISTENER_H
#define TCP_LISTENER_H

#include "tcp_stream.hpp"


enum class AcceptStatus { Accepted, WouldBlock, Error };

class TCPListener {
public:
    TCPListener() = default;
    ~TCPListener();

    TCPListener(const TCPListener&) = delete;
    TCPListener& operator=(const TCPListener&) = delete;

    TCPListener(TCPListener&& other) noexcept;
    TCPListener& operator=(TCPListener&& other) noexcept;

    bool listenOn(const char* host, std::uint16_t port, int backlog = 16);
    bool setNonBlocking(bool enabled);
    
    AcceptStatus accept(TCPStream& out);
    std::uint16_t localPort() const;

    void close();
    bool isOpen() const;
    int fd() const;

private:
    int fd_ = -1;
};



#endif