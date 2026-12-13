#include "server/game_server.hpp"

#include "network/network_codec.hpp"
#include "network/network_messages.hpp"

#include <poll.h>

#include <algorithm>
#include <cerrno>

GameServer::GameServer(int boardSize, std::size_t maxConnections)
    : boardSize_(boardSize), maxConnections_(maxConnections) {}

bool GameServer::start(const char* host, std::uint16_t port) {
    if (!listener_.listenOn(host, port)) return false;

    // A blocking listener would stall the whole loop in accept().
    if (!listener_.setNonBlocking(true)) {
        listener_.close();    
        return false;
    }

    return true;
}

std::uint16_t GameServer::port() const {
    return listener_.localPort();
}

std::size_t GameServer::connectionCount() const {
    return connections_.size();
}

bool GameServer::hasActiveMatch() const {
    return !matches_.empty();
}

void GameServer::step(int timeoutMs) {
    if (!listener_.isOpen()) return;

    // Slot 0 is the listener; slot i + 1 is connections_[i]. Remember how
    // many connections were polled: accepting below appends new ones that
    // have no slot in this round's fds.
    const std::size_t polledCount = connections_.size();

    std::vector<pollfd> fds;
    fds.reserve(polledCount + 1);
    fds.push_back({listener_.fd(), POLLIN, 0});
    for (std::size_t i = 0; i < polledCount; ++i) {
        const short events = connections_[i]->outgoing.empty() ? POLLIN : (POLLIN | POLLOUT);
        fds.push_back({connections_[i]->stream.fd(), events, 0});
    }

    if (::poll(fds.data(), fds.size(), timeoutMs) < 0) return;

    if (fds[0].revents & POLLIN) acceptNewConnections();

    // POLLHUP/POLLERR are handled by reading too: recv() then returns 0 or
    // an error, so every way a connection ends goes through readFrom().
    for (std::size_t i = 0; i < polledCount; ++i) {
        Connection& connection = *connections_[i];
        if (connection.closed) continue;

        if (fds[i + 1].revents & (POLLIN | POLLHUP | POLLERR)) {
            readFrom(connection);
        }
    }

    tryStartMatch();
    // Erase only after the loops, so indices and fds stay valid above.
    removeClosedConnections();

    for (auto& connection: connections_){
        if (!connection->outgoing.empty()){
            flush(*connection);
        }
    }
}

void GameServer::acceptNewConnections() {
    while (true) {
        TCPStream stream;
        AcceptStatus status = listener_.accept(stream);

        if (status != AcceptStatus::Accepted) return;

        // Full: `stream` closes at the end of this iteration, which turns
        // the client away.
        if (connectionCount() >= maxConnections_) continue;

        auto connection = std::make_unique<Connection>();
        connection->stream = std::move(stream);
        connections_.push_back(std::move(connection));
    }
}

void GameServer::readFrom(Connection& connection) {
    std::uint8_t chunk[ReadChunkSize];

    while (true) {
        const ssize_t count = connection.stream.receiveSome(chunk, sizeof(chunk));

        if (count > 0) {
            connection.reader.append(chunk, static_cast<std::size_t>(count));

            WireMessage message;
            FrameStatus status;
            while ((status = connection.reader.next(message)) == FrameStatus::Frame) {
                handleMessage(connection, message);

                // Handling a message may close this connection (later stages).
                if (connection.closed) return;
            }

            if (status == FrameStatus::Error) {
                connection.closed = true;
                return;
            }
            continue;
        }

        if (count == 0) {
            // The client closed the connection.
            connection.closed = true;
            return;
        }

        if (errno == EINTR) continue;

        // Nothing more to read right now: the normal way out.
        if (errno == EAGAIN || errno == EWOULDBLOCK) return;

        connection.closed = true;
        return;
    }
}

void GameServer::handleMessage(Connection& sender, const WireMessage& message) {
    using Phase = Connection::Phase;

    switch (message.type) {
    case network::ProtocolMessageType::FindMatchRequest: {
        network::FindMatchRequest request;
        if (!NetworkCodec::decode(message, request)) return;

        if (sender.phase == Phase::Idle) {
            sender.phase = Phase::Searching;
        }
        return;
    }

    case network::ProtocolMessageType::CancelMatchRequest: {
        network::CancelMatchRequest request;
        if (!NetworkCodec::decode(message, request)) return;

        if (sender.phase == Phase::Searching) {
            sender.phase = Phase::Idle;
        }
        return;
    }

    case network::ProtocolMessageType::MoveRequest: {
        if (sender.phase != Phase::InMatch) return;

        ActiveMatch* activeMatch = findMatch(sender.matchId);
        if (!activeMatch) return;

        auto outputs = activeMatch->match->handleMessage(sender.player, message);
        for (const auto& output: outputs){
            queue(*activeMatch->findPlayer(output.target), output.message);
        }
        return;
    }

    default:
        // Server-to-client types (MatchFound, BoardSnapshot, ...) and
        // anything unexpected from a client are ignored.
        return;
    }
}

void GameServer::tryStartMatch() {    
    using Phase = Connection::Phase;

    std::vector<Connection*> searchers;
    
    for (const auto& connection: connections_) {
        if (!connection->closed && connection->phase == Phase::Searching) {            
            searchers.push_back(connection.get());
        }
    }

    for (std::size_t i = 0; i + 1 < searchers.size(); i += 2) {
        startMatch(*searchers[i], *searchers[i+1]);
    }
}

void GameServer::startMatch(Connection& black, Connection& white) {
    const std::uint32_t matchId = nextMatchId_++;
    using Phase = Connection::Phase;

    
    black.player = MatchPlayer::Black;
    black.phase = Phase::InMatch;

    white.player = MatchPlayer::White;
    white.phase = Phase::InMatch;

    black.matchId = white.matchId = matchId;

    matches_.emplace(
        matchId, 
        ActiveMatch{
            std::make_unique<ServerMatch>(matchId, boardSize_), 
            &black, 
            &white
        }
    );

    auto sendMatchFound = [&](Connection& recipient, Stone color) {
        network::MatchFound protocolMessage{
            matchId, 
            static_cast<std::uint8_t>(boardSize_), 
            static_cast<std::uint8_t>(color),
            static_cast<std::uint8_t>(Stone::Black)
        };
        
        WireMessage message;
        if (!NetworkCodec::encode(protocolMessage, message)) return;
        queue(recipient, message);
    };

    sendMatchFound(black, Stone::Black);
    sendMatchFound(white, Stone::White);
}

void GameServer::queue(Connection& recipient, const WireMessage& message) {
    if (recipient.closed) return;

    std::vector<std::uint8_t> bytes;

    if (!NetworkCodec::serialize(message, bytes)) return;

    recipient.outgoing.push_back(std::move(bytes));
}

void GameServer::flush(Connection& connection) {
    while (!connection.outgoing.empty()) {
        std::vector<std::uint8_t>& frame = connection.outgoing.front();

        const ssize_t count = connection.stream.sendSome(
            frame.data() + connection.outgoingOffset,
            frame.size() - connection.outgoingOffset
        );

        if (count > 0) {
            connection.outgoingOffset += static_cast<std::size_t>(count);

            if (connection.outgoingOffset == frame.size()) {
                connection.outgoing.pop_front();
                connection.outgoingOffset = 0;
            }

            continue;
        }

        if (count == 0) {
            connection.closed = true;
            return;
        }

        if (errno == EINTR) continue;

        // Keep the remaining bytes queued for the next update().
        if (errno == EAGAIN || errno == EWOULDBLOCK) return;
        
        connection.closed = true;
        return;
    }
}

void GameServer::removeClosedConnections() {
    endMatchesWithLeavers();

    connections_.erase(
        std::remove_if(
            connections_.begin(),
            connections_.end(),
            [](const std::unique_ptr<Connection>& connection) {
                return connection->closed;
            }
        ),
        connections_.end()
    );
}

GameServer::ActiveMatch* GameServer::findMatch(std::uint32_t matchId) {
    auto item = matches_.find(matchId);
    return item == matches_.end() ? nullptr : &item->second;
}

void GameServer::endMatchesWithLeavers() {
    using Phase = Connection::Phase;

    for (auto it = matches_.begin(); it != matches_.end(); ) {
        ActiveMatch& active = it->second;
        if (!active.black->closed && !active.white->closed) {
            it++;
            continue;
        }

        auto activePlayer = active.black->closed ? active.white : active.black;
        network::OpponentDisconnected protocolMessage{active.match->getMatchId()};
        WireMessage message;
        if (NetworkCodec::encode(protocolMessage, message)) {
            queue(*activePlayer, message);
        } 
        activePlayer->phase = Phase::Idle;
        activePlayer->matchId = 0;

        it = matches_.erase(it);
    }
}