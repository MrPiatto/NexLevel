#pragma once
// Forg3 relay ("ponte") protocol: lets a host behind CGNAT / mobile data / strict NAT run a room.
//
// The host keeps one outgoing CONTROL connection to the relay and gets a room id. When a player
// joins (Join{roomId}), the relay tells the host (Incoming{stream}); the host opens a new outgoing
// DATA connection (Accept{roomId, secret, stream}) and from then on the relay just copies bytes
// between the player's socket and that data socket. The session protocol runs end to end over the
// pipe, encrypted (crypto/secure_channel.hpp): the relay never sees level data in the clear.
//
// Deliberately independent of the session protocol version, so one relay serves every mod release.
// Wire: 6-byte header (u32 magic "NXRL", u8 version, u8 kind) then a fixed-size body per kind,
// all little-endian.
#include <array>
#include <chrono>
#include <string>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>
#include <cstddef>

namespace nexlevel::relay {

inline constexpr std::uint32_t kMagic = 0x4C52584E;  // "NXRL"
inline constexpr std::uint8_t kVersion = 1;
inline constexpr std::size_t kHeaderSize = 6;
inline constexpr std::uint16_t kDefaultPort = 47800;

enum class Kind : std::uint8_t {
    // to the relay
    OpenRoom = 1,     // host control: u32 reclaimRoomId (0 = new), u64 reclaimSecret
    Accept = 2,       // host data:    u32 roomId, u64 secret, u32 stream
    Join = 3,         // player:       u32 roomId
    Ping = 4,         // host control keepalive, no body
    Probe = 5,        // latency check, no body: the relay answers Pong and closes
    StatsRequest = 6, // public counters, no body: the relay answers Stats and closes
    Announce = 7,     // host control: kListingSize bytes, the room's public listing (byte 0 = 0: not listed)
    ListRooms = 8,    // no body: the relay answers RoomList and closes
    JoinRequest = 9,  // player: u32 roomId, u32 accountId, 24 bytes name. Asks a private room's host to
                      // let them in; the relay answers JoinReply (or Error) and closes
    JoinAnswer = 10,  // host control: u32 requestId, u8 accepted, u16 roomKey
    Heartbeat = 11,   // any game with the mod open: u64 instance (random per game start, 0 = just ask);
                      // the relay answers OnlineStats and closes
    Prove = 12,       // the answer to Challenge: 16 bytes (relay/build_key.hpp)
    // from the relay
    RoomOpened = 0x81,  // u32 roomId, u64 secret
    Incoming = 0x82,    // u32 stream: open a data connection for it
    Pong = 0x83,        // no body
    Paired = 0x84,      // to the player: the pipe to the host is open, start the session
    Error = 0x85,       // u8 ErrorCode, then the relay closes
    Stats = 0x86,       // u32 rooms, u32 players (hosts + joined players right now)
    RoomList = 0x87,    // u16 count, then count records of (u32 roomId + kListingSize listing bytes)
    JoinAsk = 0x88,     // to the host: u32 requestId, u32 accountId, 24 bytes name (someone asks to join)
    JoinReply = 0x89,   // to the player: u8 accepted, u16 roomKey (0 when declined)
    OnlineStats = 0x8A, // u32 rooms, u32 players in rooms, u32 games with the mod open (last few minutes)
    Challenge = 0x8B,   // 16 random bytes: prove that this is an official build (before anything else)
};

enum class ErrorCode : std::uint8_t { NoRoom = 1, RoomFull = 2, RelayBusy = 3, BadRequest = 4, Timeout = 5, NotOfficial = 6 };

const char* toString(ErrorCode e) noexcept;

// Body size for a kind; nullopt for unknown kinds (close the connection).
std::optional<std::size_t> bodySize(Kind k) noexcept;

struct Message {
    Kind kind{};
    std::uint32_t roomId = 0;
    std::uint64_t secret = 0;
    std::uint32_t stream = 0;
    ErrorCode error = ErrorCode::BadRequest;
    std::uint32_t statRooms = 0;
    std::uint32_t statPlayers = 0;
    std::uint32_t statOnline = 0;
    std::uint64_t instance = 0;  // Heartbeat
    std::array<std::uint8_t, 48> listing{};
    std::uint16_t count = 0;
    // Join requests (stream = request id).
    std::string name;  // up to kJoinNameSize ASCII characters
    std::uint32_t accountId = 0;
    bool accepted = false;
    std::uint16_t roomKey = 0;
    std::array<std::uint8_t, 16> proof{};  // Prove: the answer; Challenge: the random bytes
};
inline constexpr std::size_t kJoinNameSize = 24;

// Room listing (opt-in by the host). Fixed 48 bytes: u8 listed (0 no, 1 public, 2 private: shown,
// joined by asking the host), u8 players, u8 maxPlayers, u16 roomKey (0 for private rooms),
// 21 bytes host name, 21 bytes room/level name (zero padded), u8 the host's session protocol
// version (0 = unknown: listings of older mods, whose name used that byte).
inline constexpr std::size_t kListingSize = 48;
inline constexpr std::size_t kListingRecordSize = 4 + kListingSize;
struct PublicRoom {
    std::uint32_t roomId = 0;
    std::uint16_t roomKey = 0;
    std::uint8_t players = 0;
    std::uint8_t maxPlayers = 0;
    std::string host;
    std::string level;
    bool privateRoom = false;  // no key: join with requestJoin()
    std::uint8_t protocol = 0; // host's session protocol (0 = older mod)
};
std::array<std::uint8_t, kListingSize> encodeListing(bool listed, std::uint8_t players, std::uint8_t maxPlayers,
                                                      std::uint16_t roomKey, const std::string& host, const std::string& level,
                                                      bool privateRoom = false, std::uint8_t protocol = 0);
std::optional<PublicRoom> decodeListingRecord(std::span<const std::uint8_t> record);

std::vector<std::uint8_t> encode(const Message& m);

struct RelayEndpoint {
    std::uint8_t id = 0;  // as in the room code (0..15)
    std::string name;     // e.g. "EU-1"
    std::string host;
    std::uint16_t port = kDefaultPort;
};
// Round trip to each relay (Probe -> Pong), nullopt if unreachable within the timeout.
// Blocking: call it from a worker thread. All relays are probed in parallel.
std::vector<std::optional<float>> probeRelays(const std::vector<RelayEndpoint>& relays, std::chrono::milliseconds timeout);
// Live counters of each relay (rooms open, players connected); nullopt if unreachable or too old.
// Blocking, all relays in parallel.
struct RelayCounters {
    std::uint32_t rooms = 0;
    std::uint32_t players = 0;
};
std::vector<std::optional<RelayCounters>> queryRelayStats(const std::vector<RelayEndpoint>& relays, std::chrono::milliseconds timeout);
// "The mod is open": counts this game as online for a few minutes (instance 0: not counted, just asks)
// and returns the relay's counters. Blocking; nullopt if unreachable or an older relay.
struct OnlineCounters {
    std::uint32_t rooms = 0;
    std::uint32_t players = 0;  // in rooms
    std::uint32_t online = 0;   // games with the mod open
};
std::optional<OnlineCounters> sendHeartbeat(const RelayEndpoint& relay, std::uint64_t instance, std::chrono::milliseconds timeout);
// Public rooms listed on a relay (blocking). Empty if none, unreachable or an older relay.
std::vector<PublicRoom> listPublicRooms(const RelayEndpoint& relay, std::chrono::milliseconds timeout);
// Asks a private room's host to let this player in (blocking until the host answers, up to `timeout`).
struct JoinRequestResult {
    enum class Status { Accepted, Declined, Failed } status = Status::Failed;
    std::uint16_t roomKey = 0;  // Accepted: join the room with it
    std::string error;          // Failed: why
};
JoinRequestResult requestJoin(const RelayEndpoint& relay, std::uint32_t roomId, const std::string& name, std::uint32_t accountId,
                              std::chrono::milliseconds timeout);
// Header check: nullopt if magic/version/kind is wrong.
std::optional<Kind> decodeHeader(std::span<const std::uint8_t> header);
std::optional<Message> decodeBody(Kind k, std::span<const std::uint8_t> body);

} // namespace nexlevel::relay
