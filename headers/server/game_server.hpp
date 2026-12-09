#ifndef GAME_SERVER_H
#define GAME_SERVER_H

#include "server/server_match.hpp"
#include "network/tcp_stream.hpp"
#include "network/tcp_listener.hpp"
#include "network/frame_reader.hpp"

#include <deque>
#include <memory>
#include <vector>
#include <cstdint>
#include <cstddef>


class GameServer {
public:
    explicit GameServer(int boardSize);

    bool start(const char* host, std::uint16_t port);
    void step(int timeoutMs);

    std::uint16_t port() const;

    std::size_t connectionCount() const;
    bool hasActiveMatch() const;

private:
    struct Connection {
        TCPStream stream;
        FrameReader reader;
        std::deque<std::vector<std::uint8_t>> outgoing;
        std::size_t outgoingOffset = 0;
        enum class Phase { Idle, Searching, InMatch } phase = Phase::Idle;
        MatchPlayer player = MatchPlayer::Black;
        bool closed = false;
    };

    void acceptNewConnections();
    void readFrom(Connection& connection);
    void handleMessage(Connection& sender, const WireMessage& message);
    void tryStartMatch();
    void queue(Connection& recipient, const WireMessage& message);
    void flush(Connection& connection);
    void removeClosedConnections();
    void endMatchIfPlayerLeft();
    Connection* findPlayer(MatchPlayer player);

    int boardSize_;
    std::uint32_t nextMatchId_ = 1;
    TCPListener listener_;
    std::vector<std::unique_ptr<Connection>> connections_;
    std::unique_ptr<ServerMatch> match_;

    static constexpr std::size_t MaxConnections = 2;
    static constexpr std::size_t ReadChunkSize = 4096;
};

#endif