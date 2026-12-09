#ifndef TCP_STREAM_H
#define TCP_STREAM_H

#include <cstddef>
#include <cstdint>
#include <sys/types.h>

class TCPStream {
public:
    TCPStream() = default;
    ~TCPStream();

    TCPStream(const TCPStream&) = delete;
    TCPStream& operator=(const TCPStream&) = delete;

    TCPStream(TCPStream&& other) noexcept;
    TCPStream& operator=(TCPStream&& other) noexcept;

    bool connectTo(const char* host, std::uint16_t port);
    bool setNonBlocking(bool enabled);
    ssize_t sendSome(const std::uint8_t* data, std::size_t size);
    ssize_t receiveSome(std::uint8_t* buffer, std::size_t capacity);
    void close();

    bool isOpen() const;
    int fd() const;

private:
    friend class TCPListener;
    
    explicit TCPStream(int fd) noexcept;

    int fd_ = -1;
};


#endif