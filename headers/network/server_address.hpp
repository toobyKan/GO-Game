#ifndef SERVER_ADDRESS_H
#define SERVER_ADDRESS_H

#include <cstdint>

namespace network {

// Where the client looks for the server; go_server listens here by default.
constexpr std::uint16_t DefaultServerPort = 5555;
constexpr const char* DefaultServerHost = "127.0.0.1";

} // namespace network

#endif
