#pragma once
// Embedded session server, run by the hosting player inside the game process.
// Threading: networking runs on an internal thread; ALL session/sync logic runs on the caller's thread
// inside pump() (call it once per frame from the game's main thread). Nothing here blocks.
#include <nexlevel/core/relay/protocol.hpp>
#include <nexlevel/core/session/messages.hpp>
#include <nexlevel/core/session/ping.hpp>
#include <nexlevel/core/session/playtest.hpp>
#include <nexlevel/core/sync/host_sequencer.hpp>

#include <map>
#include <unordered_map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace nexlevel::session {

enum class RelayState : std::uint8_t { Off, Connecting, Ready, Reconnecting };

class SessionHost {
public:
    static constexpr sync::PeerId kHostPeer = 1;
    static constexpr std::size_t kMaxPeers = 16;

    SessionHost(GameTarget target, std::string hostName);
    ~SessionHost();
    SessionHost(const SessionHost&) = delete;
    SessionHost& operator=(const SessionHost&) = delete;

    // Listen on port (0 = any free port). loopbackOnly binds 127.0.0.1 (tests, local play).
    // Returns the bound port, or nullopt with *error set.
    std::optional<std::uint16_t> start(std::uint16_t port, bool loopbackOnly, std::string* error = nullptr);
    // Closes the room: every player gets a Closing notice, then the server shuts down.
    void stop();
    bool running() const noexcept;
    std::uint16_t port() const noexcept;
    std::uint16_t roomKey() const noexcept;  // random per room; players must present it (room code)

    // Also make the room reachable through a Forg3 relay, which works from any network (mobile
    // data, CGNAT, strict NAT). Call after start(). Non-blocking; reconnects on its own and keeps
    // the same relay room id when it can. Players use relayRoomId() in the room code.
    // relayId: the relay's id in the directory (goes into the room code; kCustomRelayId for a
    // relay from the player's settings).
    void startRelay(const std::string& relayHost, std::uint16_t relayPort, std::uint8_t relayId = 0);
    std::uint8_t relayId() const noexcept;
    RelayState relayState() const noexcept;
    std::uint32_t relayRoomId() const noexcept;  // 0 until the relay assigned one
    std::string relayError() const;
    void simulateRelayDrop();  // test hook: cut the relay control connection

    // Process network events. Returns ids changed by other peers' ops (apply them to the host's editor).
    std::vector<sync::NetId> pump();

    // The host player's own edit (already visible in the host editor): sequenced now and broadcast.
    sync::Op submitLocal(sync::Op op);
    sync::NetId newId();

    const sync::Replica& state() const noexcept;
    std::vector<PeerInfo> peers() const;  // host first

    // The host player's GD account id, shown to others for the profile button.
    void setAccountId(std::uint32_t accountId);
    // A player's round-trip time to the host (nullopt if not in the room).
    std::optional<PingStats> pingStats(sync::PeerId peer) const;
    // The host's own round trip to its relay (nullopt when the room is not on a relay).
    std::optional<PingStats> relayPingStats() const;

    // Playtest spectating: send this player's icon while testing (rate limited inside);
    // the others' icons and trails.
    void setLocalPlayerState(PlayerState state);
    const std::map<sync::PeerId, PlayTrail>& playTrails() const noexcept;

    // Editor presence (where each player is looking). Sent at most ~10 times per second.
    // cursor: where the host's mouse is over the level (nullopt = not over it).
    void setLocalPresence(float x, float y, float zoom, std::optional<std::pair<float, float>> cursor = std::nullopt);
    std::vector<Presence> presences() const;  // other players only

    // Remove a player: they get a Kicked notice and are disconnected. Returns false if not found.
    bool kick(sync::PeerId peer);
    // Turn editing off/on for a player (their edits are undone on their side; they can still watch).
    void setViewOnly(sync::PeerId peer, bool on);
    bool isViewOnly(sync::PeerId peer) const;
    // Room limits: how many players may join (1..16, host not counted), and whether only the host
    // may change the level settings. ban(): kick and never let that GD account (or name) back in.
    void setMaxPlayers(std::size_t n);
    std::size_t maxPlayers() const;
    void setSettingsLocked(bool on);
    bool settingsLocked() const;
    bool ban(sync::PeerId peer);
    // Banned players (GD account, or the name for players without one). setBans() restores a saved list.
    struct BanEntry {
        std::uint32_t accountId = 0;
        std::string name;
        bool operator==(const BanEntry&) const = default;
    };
    std::vector<BanEntry> bans() const;
    void setBans(std::vector<BanEntry> list);
    bool unban(const BanEntry& entry);
    // Co-hosts may kick, ban and turn editing off for players (not for the host or other co-hosts).
    void setCoHost(sync::PeerId peer, bool on);
    bool isCoHost(sync::PeerId peer) const;
    // Selected objects: this host's (sent to everyone) and the others' (latest per player).
    void sendSelection(const std::vector<sync::NetId>& ids);
    const std::map<sync::PeerId, std::vector<sync::NetId>>& selections() const;
    // Object locks. The host may lock/unlock anything; locks of a player who leaves are released.
    void lockObjects(const std::vector<sync::NetId>& ids, bool lock);
    const std::unordered_map<sync::NetId, sync::PeerId, sync::NetIdHash>& locks() const;
    // Zones and notes. changeBoard: as the host (who may remove anything). loadBoard: the ones kept from before.
    static constexpr sync::PeerId kNobody = 0xFFFF;
    const Board& board() const;
    bool changeBoard(const BoardRequest& req);
    void loadBoard(Board board);
    // Every op sequenced since the last call, in order (for the session timelapse).
    std::vector<TimelineOp> takeTimeline();
    // Public room list on the relay (relay::encodeListing; nullopt = not listed). Sent within a second.
    void setPublicListing(std::optional<std::array<std::uint8_t, relay::kListingSize>> listing);
    // Private listed rooms: players asking to join through the relay. answerJoinRequest() gives an
    // accepted player the room key (sent within a second); unanswered requests expire on the relay.
    struct JoinRequest {
        std::uint32_t id = 0;
        std::string name;
        std::uint32_t accountId = 0;
    };
    std::vector<JoinRequest> takeJoinRequests();
    void answerJoinRequest(std::uint32_t id, bool accept);
    // Room chat. takeChat(): lines received since the last call (the host's own included).
    void sendChat(const std::string& text);
    std::vector<ChatMessage> takeChat();
    // "Look here" markers from the others (this player's own are not echoed).
    void sendMarker(float x, float y);
    std::vector<Marker> takeMarkers();
    // Risky-action alerts: send one about this player (the others are told); take the others'.
    void sendAlert(AlertKind kind, std::uint32_t count, sync::PeerId subject = 0);
    std::vector<Alert> takeAlerts();
    // Ops sequenced since the last call, counted per author (the local player's included).
    std::map<sync::PeerId, OpTally> takeOpTally();

private:
    struct Impl;
    std::unique_ptr<Impl> m;
};

} // namespace nexlevel::session
