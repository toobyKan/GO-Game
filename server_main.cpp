#include "server/game_server.hpp"
#include "network/server_address.hpp"

#include <signal.h>

#include <cerrno>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <iostream>

namespace {

constexpr std::uint16_t DefaultPort = network::DefaultServerPort;
constexpr int DefaultBoardSize = 19;
constexpr int PollTimeoutMs = 100;


volatile std::sig_atomic_t stopRequested = 0;


void onSignal(int) {
    stopRequested = 1;
}


bool installSignalHandlers() {
    struct sigaction action{};
    action.sa_handler = onSignal;
    sigemptyset(&action.sa_mask);
    action.sa_flags = 0;

    return sigaction(SIGINT, &action, nullptr) == 0 &&
           sigaction(SIGTERM, &action, nullptr) == 0;
}


bool parseNumber(const char* text, long min, long max, long& out) {
    errno = 0;
    char* end = nullptr;
    const long value = std::strtol(text, &end, 10);

    if (end == text) return false;
    if (*end != '\0') return false;
    if (errno == ERANGE) return false;
    if (value < min || value > max) return false;

    out = value;
    return true;
}

bool isSupportedBoardSize(long size) {
    return size == 9 || size == 13 || size == 19;
}

void printUsage() {
    std::cerr << "usage: go_server [port 1-65535] [board size 9|13|19]\n"
              << "defaults: port " << DefaultPort
              << ", board size " << DefaultBoardSize << '\n';
}

}

int main(int argc, char* argv[]) {
    if (argc > 3) {
        printUsage();
        return 1;
    }

    std::uint16_t port = DefaultPort;
    int boardSize = DefaultBoardSize;

    if (argc >= 2) {
        long value = 0;
        if (!parseNumber(argv[1], 1, 65535, value)) {
            std::cerr << "invalid port: " << argv[1] << '\n';
            printUsage();
            return 1;
        }
        port = static_cast<std::uint16_t>(value);
    }

    if (argc >= 3) {
        long value = 0;
        if (!parseNumber(argv[2], 1, 19, value) || !isSupportedBoardSize(value)) {
            std::cerr << "invalid board size: " << argv[2] << '\n';
            printUsage();
            return 1;
        }
        boardSize = static_cast<int>(value);
    }

    if (!installSignalHandlers()) {
        std::cerr << "could not install signal handlers\n";
        return 1;
    }

    GameServer server(boardSize);

    if (!server.start("0.0.0.0", port)) {
        std::cerr << "could not listen on port " << port
                  << " (is another server already running?)\n";
        return 1;
    }

    std::cout << "go_server listening on port " << server.port()
              << " (board " << boardSize << 'x' << boardSize << ')' << std::endl;

    while (!stopRequested) {
        server.step(PollTimeoutMs);
    }

    std::cout << "shutting down" << std::endl;
    return 0;
}
