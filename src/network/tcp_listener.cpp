#include "network/tcp_listener.hpp"

#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cerrno>
#include <utility>
#include <string>

TCPListener::~TCPListener() {
    close();
}

TCPListener::TCPListener(TCPListener&& other) noexcept
    : fd_(other.fd_) {
    other.fd_ = -1;
}

TCPListener& TCPListener::operator=(TCPListener&& other) noexcept {
    if (this != &other) {
        close();
        fd_ = other.fd_;
        other.fd_ = -1;
    }
    return *this;
}

bool TCPListener::listenOn(const char* host, std::uint16_t port, int backlog) {
    close();

    addrinfo hints{};
    hints.ai_family = AF_INET;       // IPv4 only for now
    hints.ai_socktype = SOCK_STREAM; // TCP
    hints.ai_flags = AI_PASSIVE;

    addrinfo* addresses = nullptr;
    const std::string service = std::to_string(port);

    if (getaddrinfo(host, service.c_str(), &hints, &addresses) != 0) return false;

    for (addrinfo* address = addresses; address; address = address->ai_next) {
        const int candidate = ::socket(
            address->ai_family,
            address->ai_socktype,
            address->ai_protocol
        );
        if (candidate < 0) continue;

        // Allow restarting the server while old connections sit in TIME_WAIT.
        const int enabled = 1;
        ::setsockopt(candidate, SOL_SOCKET, SO_REUSEADDR, &enabled, sizeof enabled);

        if (::bind(candidate, address->ai_addr, address->ai_addrlen) == 0 &&
            ::listen(candidate, backlog) == 0) {
            fd_ = candidate;
            break;
        }

        ::close(candidate);
    }

    freeaddrinfo(addresses);
    return isOpen();
}

bool TCPListener::setNonBlocking(bool enabled) {
    if (fd_ < 0) return false;

    const int flags = ::fcntl(fd_, F_GETFL, 0);
    if (flags == -1) return false;

    const int updatedFlags = enabled
        ? (flags | O_NONBLOCK)
        : (flags & ~O_NONBLOCK);

    return ::fcntl(fd_, F_SETFL, updatedFlags) != -1;
}

AcceptStatus TCPListener::accept(TCPStream& out) {
    if (fd_ < 0) return AcceptStatus::Error;

    for (;;) {
        const int fd = ::accept(fd_, nullptr, nullptr);

        if (fd >= 0) {
            // Takes ownership right away, so the fd is closed on any early return.
            TCPStream accepted(fd);

            // Accepted sockets do not inherit O_NONBLOCK on Linux.
            if (!accepted.setNonBlocking(true)) return AcceptStatus::Error;

            out = std::move(accepted);
            return AcceptStatus::Accepted;
        }

        if (errno == EINTR || errno == ECONNABORTED) continue;
        if (errno == EAGAIN || errno == EWOULDBLOCK) return AcceptStatus::WouldBlock;

        return AcceptStatus::Error;
    }
}

std::uint16_t TCPListener::localPort() const {
    if (fd_ < 0) return 0;

    sockaddr_storage address{};
    socklen_t length = sizeof address;

    if (::getsockname(fd_, reinterpret_cast<sockaddr*>(&address), &length) != 0) return 0;
    if (address.ss_family != AF_INET) return 0;

    return ntohs(reinterpret_cast<const sockaddr_in*>(&address)->sin_port);
}

void TCPListener::close() {
    if (fd_ >= 0) {
        ::close(fd_);
        fd_ = -1;
    }
}

bool TCPListener::isOpen() const {
    return fd_ >= 0;
}

int TCPListener::fd() const {
    return fd_;
}
