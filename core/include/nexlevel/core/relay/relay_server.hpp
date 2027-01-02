#pragma once
// The Forg3 relay server (see relay/protocol.hpp). Runs its own network thread.
// Used by the nexlevel_relay program and by the tests.
#include <nexlevel/core/crypto/secure_channel.hpp>

#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>
#include <cstddef>

namespace nexlevel::relay {

struct RelayStats {
    std::size_t rooms = 0;
    std::size_t pipes = 0;           // players currently connected through the relay
    std::uint64_t bytesRelayed = 0;  // total, both directions
    std::uint64_t joinsRefused = 0;
    std::size_t online = 0;          // games with the mod open (heartbeats in the last few minutes)
};

class RelayServer {
public:
    struct Options {
        std::size_t maxRooms = 5000;
        std::size_t maxStreamsPerRoom = 32;        // players per room (session allows 16)
        std::size_t maxConnectionsPerIp = 64;
        std::size_t maxFailedJoinsPerIpPerMinute = 30;  // slows down room-id guessing
        std::chrono::seconds handshakeTimeout{10};  // to send the first message
        std::chrono::seconds pairTimeout{8};        // host must open the data connection
        std::chrono::seconds controlIdleTimeout{60};  // hosts ping every 15 s
        std::chrono::seconds reclaimWindow{90};     // host may reclaim its room id after a drop
        std::chrono::seconds joinRequestTimeout{45};  // a private room's host must answer within this
        std::size_t maxJoinRequestsPerRoom = 8;       // waiting at once
        std::size_t maxJoinRequestsPerIpPerMinute = 6;
        std::chrono::seconds onlineWindow{300};  // a game counts as online this long after its heartbeat
        std::size_t maxInstancesPerIp = 16;      // games counted per IP address (anti-inflation)
        std::size_t maxInstances = 500000;
        // Official builds only: who connects must prove to have one of these keys (relay/build_key.hpp).
        // Empty: open to everyone.
        std::vector<crypto::Key32> buildKeys;
        std::size_t maxForgedPerIp = 5;             // made-up keys from an address in forgedWindow: then it is ignored
        std::chrono::seconds forgedWindow{900};
        std::size_t maxNewConnectionsPerIpPerMinute = 600;  // floods (many players can share an address)
    };

    RelayServer();
    explicit RelayServer(Options opts);
    ~RelayServer();
    RelayServer(const RelayServer&) = delete;
    RelayServer& operator=(const RelayServer&) = delete;

    // Listens on port (0 = any free port). Returns the port, or nullopt with *error set.
    std::optional<std::uint16_t> start(std::uint16_t port, bool loopbackOnly, std::string* error = nullptr);
    void stop();
    RelayStats stats() const;

private:
    struct Impl;
    std::shared_ptr<Impl> m;
};

} // namespace nexlevel::relay
