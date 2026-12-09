#include "network/tcp_stream.hpp"

#include <netdb.h>
#include <sys/socket.h>
#include <unistd.h>
#include <string>
#include <fcntl.h>

TCPStream::TCPStream(int fd) noexcept
    : fd_(fd) {}

TCPStream::~TCPStream() {
    close();
}

TCPStream::TCPStream(TCPStream&& other) noexcept
    : fd_(other.fd_) {
    other.fd_ = -1;
}

TCPStream& TCPStream::operator=(TCPStream&& other) noexcept {
    if (this != &other) {
        close();
        fd_ = other.fd_;
        other.fd_ = -1;
    }
    return *this;
}

bool TCPStream::connectTo(const char* host, std::uint16_t port) {
    close();

    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;

    addrinfo* addresses = nullptr;
    const std::string service = std::to_string(port);

    if (getaddrinfo(host, service.c_str(), &hints, &addresses) != 0) return false;


    for (addrinfo* address = addresses; address; address = address->ai_next) {
        const int candidate = socket(
            address->ai_family,
            address->ai_socktype,
            address->ai_protocol
        );

        if (candidate < 0) continue;

        if (::connect(candidate, address->ai_addr, address->ai_addrlen) == 0) {
            fd_ = candidate;
            break;
        }

        ::close(candidate);
    }

    freeaddrinfo(addresses);
    return isOpen();
}

ssize_t TCPStream::sendSome(const std::uint8_t* data, std::size_t size) {
    return ::send(fd_, data, size, MSG_NOSIGNAL);
}

ssize_t TCPStream::receiveSome(std::uint8_t* buffer, std::size_t capacity) {
    return ::recv(fd_, buffer, capacity, 0);
}

void TCPStream::close() {
    if (fd_ >= 0) {
        ::close(fd_);
        fd_ = -1;
    }
}

bool TCPStream::isOpen() const {
    return fd_ >= 0;
}

int TCPStream::fd() const {
    return fd_;
}

bool TCPStream::setNonBlocking(bool enabled) {
    if (fd_ < 0) {
        return false;
    }

    const int flags = ::fcntl(fd_, F_GETFL, 0);
    if (flags == -1) {
        return false;
    }

    const int updatedFlags = enabled
        ? (flags | O_NONBLOCK)
        : (flags & ~O_NONBLOCK);

    return ::fcntl(fd_, F_SETFL, updatedFlags) != -1;
}