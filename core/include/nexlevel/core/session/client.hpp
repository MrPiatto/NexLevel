#pragma once
// Session client: connects to a host, joins, keeps a ClientReplica in sync.
// Same threading model as SessionHost: call pump() once per frame on the game's main thread.
#include <nexlevel/core/session/messages.hpp>
#include <nexlevel/core/session/ping.hpp>
#include <nexlevel/core/session/playtest.hpp>
#include <nexlevel/core/relay/protocol.hpp>
#include <nexlevel/core/sync/client_replica.hpp>

#include <map>
#include <unordered_map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace nexlevel::session {

// Reconnecting: the connection dropped after joining; the client retries on its own and keeps
// accepting local edits, which are sent once it is back in the room.
enum class ClientState : std::uint8_t { Idle, Connecting, Joining, Joined, Reconnecting, Refused, Kicked, RoomClosed, Disconnected };

struct ConnectTarget {
    std::string host;
    std::uint16_t port = 0;
    std::uint32_t relayRoom = 0;  // non-zero: host:port is a relay, join this room through it
};

class SessionClient {
public:
    SessionClient(GameTarget target, std::string displayName);
    ~SessionClient();
    SessionClient(const SessionClient&) = delete;
    SessionClient& operator=(const SessionClient&) = delete;

    void connect(const std::string& host, std::uint16_t port, std::uint16_t roomKey);
    // Several addresses for the same room (e.g. public + LAN): tried in parallel, first wins.
    void connectTargets(std::vector<ConnectTarget> targets, std::uint16_t roomKey);
    // Relays for 10-character room codes: the code names a relay id, looked up here.
    void setRelayDirectory(std::vector<relay::RelayEndpoint> relays);
    // A relay from the player's own settings (relay id kCustomRelayId).
    void setRelayServer(const std::string& host, std::uint16_t port);
    // Join with a room code. Returns false (and does nothing) if the code is malformed, or is a
    // relay code and no relay server was set (lastError() says which).
    bool connectCode(std::string_view code);
    void disconnect();

    // Test hook: cut the connection as if the network dropped (triggers automatic reconnection).
    void simulateNetworkDrop();
    // True once after a reconnect that came back with a different identity (host restarted):
    // the editor should rebuild everything from the session.
    bool takeIdentityReset();

    // Process network events. Returns ids whose visible state changed (apply them to the local editor).
    std::vector<sync::NetId> pump();

    // A local editor change. While Joined or Reconnecting (sent after reconnecting); returns the op.
    std::optional<sync::Op> submitLocal(sync::Op op);
    std::optional<sync::NetId> newId();

    // This player's GD account id (sent at join, shown to others for the profile button).
    void setAccountId(std::uint32_t accountId);
    PingStats pingStats() const;                              // round trip to the host
    std::map<sync::PeerId, std::uint16_t> pingTable() const;  // everyone's ping to the host (ms)
    std::optional<ConnectTarget> connectedVia() const;        // address of the current connection

    // Playtest spectating: send this player's icon while testing (rate limited inside);
    // the others' icons and trails.
    void setLocalPlayerState(PlayerState state);
    const std::map<sync::PeerId, PlayTrail>& playTrails() const noexcept;

    // Editor presence (where each player is looking). Sent at most ~10 times per second.
    // cursor: where this player's mouse is over the level (nullopt = not over it).
    void setLocalPresence(float x, float y, float zoom, std::optional<std::pair<float, float>> cursor = std::nullopt);
    std::vector<Presence> presences() const;  // other players only
    // Room chat. takeChat(): lines received since the last call (this player's own included).
    void sendChat(const std::string& text);
    std::vector<ChatMessage> takeChat();
    void sendMarker(float x, float y);
    std::vector<Marker> takeMarkers();
    // Risky-action alerts: send one about this player (the others are told); take the others'.
    void sendAlert(AlertKind kind, std::uint32_t count, sync::PeerId subject = 0);
    std::vector<Alert> takeAlerts();
    // Ops sequenced since the last call, counted per author (the local player's included).
    std::map<sync::PeerId, OpTally> takeOpTally();
    // Join only to watch (set before connecting): never edits, does not take a player slot.
    void setSpectator(bool on);
    // What this player has selected (sent to everyone) and the others' selections.
    void sendSelection(const std::vector<sync::NetId>& ids);
    const std::map<sync::PeerId, std::vector<sync::NetId>>& selections() const noexcept;
    // Object locks: ask the host to lock/unlock objects; every lock in the room, by owner.
    void requestLock(const std::vector<sync::NetId>& ids, bool lock);
    const std::unordered_map<sync::NetId, sync::PeerId, sync::NetIdHash>& locks() const noexcept;
    // Co-hosts only: kick / ban / editing on-off for a player (the host checks).
    void sendManage(ManageAction action, sync::PeerId target);
    // Zones and notes as the host has them; nullopt: an older host, without them.
    const std::optional<Board>& board() const noexcept;
    void requestBoard(const BoardRequest& req);
    // Changes the host refused because they were in someone else's zone, since the last call.
    std::size_t takeZoneRefusals();
    // Every op sequenced since the last call (for the session timelapse).
    std::vector<TimelineOp> takeTimeline();

    ClientState state() const noexcept;
    const std::string& lastError() const noexcept;
    std::optional<RefuseReason> refuseReason() const noexcept;
    std::optional<GameTarget> hostTarget() const noexcept;  // set when refused for a version mismatch
    const sync::ClientReplica* replica() const noexcept;
    const std::vector<PeerInfo>& peers() const noexcept;  // host first; empty until joined
    std::optional<sync::PeerId> peerId() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> m;
};

} // namespace nexlevel::session
