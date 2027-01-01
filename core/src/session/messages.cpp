#include <cmath>
#include <nexlevel/core/session/messages.hpp>

#include <nexlevel/core/compress.hpp>

#include <algorithm>

namespace nexlevel::session {

namespace {
void writeProps(ByteWriter& w, const sync::PropMap& props) {
    w.u32(static_cast<std::uint32_t>(props.size()));
    for (const auto& [k, v] : props) {
        w.u32(static_cast<std::uint32_t>(k));
        w.str(v);
    }
}
bool readProps(ByteReader& r, sync::PropMap& out) {
    const sync::OpLimits limits;
    auto n = r.u32();
    if (!r.ok() || n > limits.maxProps) return false;
    for (std::uint32_t i = 0; i < n; ++i) {
        auto k = static_cast<int>(r.u32());
        auto v = r.str(limits.maxValueLen);
        if (!r.ok() || !out.emplace(k, std::move(v)).second) return false;
    }
    return true;
}
} // namespace

std::vector<std::uint8_t> encode(const Hello& m) {
    ByteWriter w;
    w.u8(static_cast<std::uint8_t>(m.target));
    w.u16(m.roomKey);
    w.u64(m.resumeToken);
    w.str(m.displayName.substr(0, kMaxDisplayName));
    w.bytes(m.publicKey);
    w.u32(m.accountId);
    w.u8(m.spectator ? 1 : 0);
    return w.take();
}
bool validPresence(const Presence& p) noexcept {
    auto ok = [](float v, float lim) { return v == v && v > -lim && v < lim; };  // v == v: not NaN
    return ok(p.x, 1e7f) && ok(p.y, 1e7f) && p.zoom > 0.01f && p.zoom < 100.f && (!p.cursor || (ok(p.cx, 1e7f) && ok(p.cy, 1e7f)));
}
std::vector<std::uint8_t> encode(const Presence& m) {
    ByteWriter w;
    w.u16(m.peer);
    w.f32(m.x);
    w.f32(m.y);
    w.f32(m.zoom);
    w.u8(m.cursor ? 1 : 0);
    w.f32(m.cursor ? m.cx : 0.f);
    w.f32(m.cursor ? m.cy : 0.f);
    return w.take();
}
std::vector<std::uint8_t> encode(const Secure& m) {
    ByteWriter w;
    w.bytes(m.publicKey);
    return w.take();
}
std::vector<std::uint8_t> encode(const Welcome& m) {
    ByteWriter w;
    w.u16(m.peerId);
    w.u64(m.resumeToken);
    w.u32(m.lastClientSeq);
    w.u8(m.resumed ? 1 : 0);
    return w.take();
}
std::vector<std::uint8_t> encode(const SnapshotEnd& m) {
    ByteWriter w;
    w.u64(m.lastSeq);
    w.u32(m.objectCount);
    w.u32(m.tombstoneCount);
    return w.take();
}
std::vector<std::uint8_t> encode(const Refuse& m) {
    ByteWriter w;
    w.u8(static_cast<std::uint8_t>(m.reason));
    w.u8(static_cast<std::uint8_t>(m.hostTarget));
    return w.take();
}
std::vector<std::uint8_t> encode(const Rejected& m) {
    ByteWriter w;
    w.u32(m.clientSeq);
    w.u8(m.reason);
    return w.take();
}
std::vector<std::uint8_t> encode(const Roster& m) {
    ByteWriter w;
    w.u16(static_cast<std::uint16_t>(m.peers.size()));
    for (const auto& p : m.peers) {
        w.u16(p.id);
        w.str(p.name.substr(0, kMaxDisplayName));
        w.u32(p.accountId);
        w.u8(p.viewOnly ? 1 : 0);
        w.u8(static_cast<std::uint8_t>(p.role));
    }
    return w.take();
}
std::vector<std::uint8_t> encodeOpMsg(const sync::Op& op) {
    ByteWriter w;
    sync::encodeOp(w, op);
    return w.take();
}

namespace {
std::vector<std::vector<std::uint8_t>> encodeChunks(const sync::Replica& state, std::size_t target);
}

std::vector<std::vector<std::uint8_t>> encodeSnapshotChunks(const sync::Replica& state) {
    return encodeChunks(state, kChunkTargetBytes);
}

std::vector<std::vector<std::uint8_t>> encodeSnapshotChunksZ(const sync::Replica& state) {
    auto raw = encodeChunks(state, kChunkTargetBytesZ);
    for (auto& chunk : raw) {
        auto packed = lzCompress(chunk);
        ByteWriter w;
        w.u32(static_cast<std::uint32_t>(chunk.size()));
        w.bytes(packed);
        chunk = w.take();
    }
    return raw;
}

std::optional<SnapshotChunk> decodeSnapshotChunkZ(std::span<const std::uint8_t> p) {
    if (p.size() < 4) return std::nullopt;
    const std::uint32_t rawSize = static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) |
                                  (static_cast<std::uint32_t>(p[2]) << 16) | (static_cast<std::uint32_t>(p[3]) << 24);
    if (rawSize > kMaxChunkRawBytes) return std::nullopt;
    auto raw = lzDecompress(p.subspan(4), rawSize);
    if (!raw) return std::nullopt;
    return decodeSnapshotChunk(*raw);
}

namespace {
std::vector<std::vector<std::uint8_t>> encodeChunks(const sync::Replica& state, std::size_t target) {
    std::vector<std::vector<std::uint8_t>> chunks;
    // Chunk layout: u32 objectCount, objects..., u32 tombstoneCount, tombstones...
    ByteWriter body;
    std::uint32_t count = 0;
    auto flushObjects = [&](bool force) {
        if (count == 0 && !force) return;
        ByteWriter w;
        w.u32(count);
        w.bytes(body.data());
        w.u32(0);  // no tombstones in object chunks
        chunks.push_back(w.take());
        body = ByteWriter{};
        count = 0;
    };
    for (const auto& [id, obj] : state.objects()) {
        body.u64(id.value);
        writeProps(body, obj.props);
        ++count;
        if (body.size() >= target || count >= kMaxChunkEntries) flushObjects(false);
    }
    flushObjects(false);

    // Tombstones, 8 bytes each.
    std::vector<sync::NetId> dead(state.tombstones().begin(), state.tombstones().end());
    for (std::size_t i = 0; i < dead.size();) {
        std::size_t n = std::min(dead.size() - i, std::min<std::size_t>(target / 8, kMaxChunkEntries));
        ByteWriter w;
        w.u32(0);
        w.u32(static_cast<std::uint32_t>(n));
        for (std::size_t j = 0; j < n; ++j) w.u64(dead[i + j].value);
        chunks.push_back(w.take());
        i += n;
    }
    if (chunks.empty()) flushObjects(true);  // empty level: still one (empty) chunk
    return chunks;
}
} // namespace

std::optional<Hello> decodeHello(std::span<const std::uint8_t> p) {
    ByteReader r(p);
    Hello m;
    m.target = static_cast<GameTarget>(r.u8());
    m.roomKey = r.u16();
    m.resumeToken = r.u64();
    m.displayName = r.str(kMaxDisplayName);
    auto pk = r.bytes(32);
    m.accountId = r.u32();
    m.spectator = r.u8() != 0;
    if (!r.ok() || !r.atEnd()) return std::nullopt;
    std::copy(pk.begin(), pk.end(), m.publicKey.begin());
    return m;
}
bool validPlayerState(const PlayerState& s) noexcept {
    auto ok = [](float v, float lim) { return v == v && v > -lim && v < lim; };
    return ok(s.x1, 1e7f) && ok(s.y1, 1e7f) && ok(s.rot1, 1e6f) && ok(s.scale1, 100.f) && ok(s.x2, 1e7f) && ok(s.y2, 1e7f) &&
           ok(s.rot2, 1e6f) && ok(s.scale2, 100.f) && s.mode1 < 32 && s.mode2 < 32 && s.icon1 < 2000 && s.icon2 < 2000;
}
std::vector<std::uint8_t> encode(const PlayerState& m) {
    ByteWriter w;
    w.u16(m.peer);
    w.u16(m.session);
    w.u8(m.flags);
    w.u8(m.mode1);
    w.u8(m.mode2);
    for (float v : {m.x1, m.y1, m.rot1, m.scale1, m.x2, m.y2, m.rot2, m.scale2}) w.f32(v);
    w.u16(m.icon1);
    w.u16(m.icon2);
    w.u8(m.r);
    w.u8(m.g);
    w.u8(m.b);
    return w.take();
}
std::optional<PlayerState> decodePlayerState(std::span<const std::uint8_t> p) {
    ByteReader r(p);
    PlayerState m;
    m.peer = r.u16();
    m.session = r.u16();
    m.flags = r.u8();
    m.mode1 = r.u8();
    m.mode2 = r.u8();
    for (float* v : {&m.x1, &m.y1, &m.rot1, &m.scale1, &m.x2, &m.y2, &m.rot2, &m.scale2}) *v = r.f32();
    m.icon1 = r.u16();
    m.icon2 = r.u16();
    m.r = r.u8();
    m.g = r.u8();
    m.b = r.u8();
    if (!r.atEnd() || !validPlayerState(m)) return std::nullopt;
    return m;
}
std::vector<std::uint8_t> encode(const Ping& m) {
    ByteWriter w;
    w.u32(m.seq);
    w.u64(m.sentMicros);
    return w.take();
}
std::vector<std::uint8_t> encode(const Pong& m) {
    ByteWriter w;
    w.u32(m.seq);
    w.u64(m.sentMicros);
    w.u32(m.holdMicros);
    return w.take();
}
std::vector<std::uint8_t> encode(const PingTable& m) {
    ByteWriter w;
    w.u16(static_cast<std::uint16_t>(m.pings.size()));
    for (auto& [peer, ms] : m.pings) {
        w.u16(peer);
        w.u16(ms);
    }
    return w.take();
}
std::optional<Ping> decodePing(std::span<const std::uint8_t> p) {
    ByteReader r(p);
    Ping m{r.u32(), r.u64()};
    if (!r.atEnd()) return std::nullopt;
    return m;
}
std::optional<Pong> decodePong(std::span<const std::uint8_t> p) {
    ByteReader r(p);
    Pong m;
    m.seq = r.u32();
    m.sentMicros = r.u64();
    m.holdMicros = r.u32();
    if (!r.atEnd()) return std::nullopt;
    return m;
}
std::optional<PingTable> decodePingTable(std::span<const std::uint8_t> p) {
    ByteReader r(p);
    PingTable m;
    auto n = r.u16();
    if (!r.ok() || n > kMaxRosterPeers) return std::nullopt;
    for (std::uint16_t i = 0; i < n; ++i) {
        auto peer = r.u16();
        auto ms = r.u16();
        m.pings.emplace_back(peer, ms);
    }
    if (!r.atEnd()) return std::nullopt;
    return m;
}
std::optional<Presence> decodePresence(std::span<const std::uint8_t> p) {
    ByteReader r(p);
    Presence m;
    m.peer = r.u16();
    m.x = r.f32();
    m.y = r.f32();
    m.zoom = r.f32();
    m.cursor = r.u8() != 0;
    m.cx = r.f32();
    m.cy = r.f32();
    if (!r.ok() || !r.atEnd() || !validPresence(m)) return std::nullopt;
    return m;
}
std::optional<Secure> decodeSecure(std::span<const std::uint8_t> p) {
    ByteReader r(p);
    Secure m;
    auto pk = r.bytes(32);
    if (!r.atEnd()) return std::nullopt;
    std::copy(pk.begin(), pk.end(), m.publicKey.begin());
    return m;
}
std::optional<Welcome> decodeWelcome(std::span<const std::uint8_t> p) {
    ByteReader r(p);
    Welcome m;
    m.peerId = r.u16();
    m.resumeToken = r.u64();
    m.lastClientSeq = r.u32();
    m.resumed = r.u8() != 0;
    if (!r.atEnd() || m.peerId == 0) return std::nullopt;
    return m;
}
std::optional<SnapshotChunk> decodeSnapshotChunk(std::span<const std::uint8_t> p) {
    ByteReader r(p);
    SnapshotChunk m;
    auto nObj = r.u32();
    if (!r.ok() || nObj > kMaxChunkEntries) return std::nullopt;
    m.objects.reserve(nObj);
    for (std::uint32_t i = 0; i < nObj; ++i) {
        sync::NetId id{r.u64()};
        sync::PropMap props;
        if (!r.ok() || !id.valid() || !readProps(r, props)) return std::nullopt;
        m.objects.emplace_back(id, std::move(props));
    }
    auto nDead = r.u32();
    if (!r.ok() || nDead > kMaxChunkEntries) return std::nullopt;
    m.tombstones.reserve(nDead);
    for (std::uint32_t i = 0; i < nDead; ++i) m.tombstones.push_back(sync::NetId{r.u64()});
    if (!r.atEnd()) return std::nullopt;
    return m;
}
std::optional<SnapshotEnd> decodeSnapshotEnd(std::span<const std::uint8_t> p) {
    ByteReader r(p);
    SnapshotEnd m;
    m.lastSeq = r.u64();
    m.objectCount = r.u32();
    m.tombstoneCount = r.u32();
    if (!r.atEnd()) return std::nullopt;
    return m;
}
std::optional<Refuse> decodeRefuse(std::span<const std::uint8_t> p) {
    ByteReader r(p);
    Refuse m;
    m.reason = static_cast<RefuseReason>(r.u8());
    m.hostTarget = static_cast<GameTarget>(r.u8());
    if (!r.atEnd()) return std::nullopt;
    return m;
}
std::optional<Rejected> decodeRejected(std::span<const std::uint8_t> p) {
    ByteReader r(p);
    Rejected m;
    m.clientSeq = r.u32();
    m.reason = r.u8();
    if (!r.atEnd()) return std::nullopt;
    return m;
}
std::string cleanChatText(std::string_view text) {
    std::string out;
    for (char c : text) {
        const auto u = static_cast<unsigned char>(c);
        if (u >= 32 && u != 127) out += c;  // no control characters (UTF-8 bytes >= 128 are kept)
        if (out.size() >= kMaxChatLen) break;
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    std::size_t start = 0;
    while (start < out.size() && out[start] == ' ') ++start;
    return out.substr(start);
}
std::vector<std::uint8_t> encode(const ChatMessage& m) {
    ByteWriter w;
    w.u16(m.peer);
    w.str(m.text.substr(0, kMaxChatLen));
    return w.take();
}
std::vector<std::uint8_t> encode(const Marker& m) {
    ByteWriter w;
    w.u16(m.peer);
    w.f32(m.x);
    w.f32(m.y);
    return w.take();
}
std::optional<Marker> decodeMarker(std::span<const std::uint8_t> p) {
    ByteReader r(p);
    Marker m;
    m.peer = r.u16();
    m.x = r.f32();
    m.y = r.f32();
    auto ok = [](float v) { return v == v && v > -1e7f && v < 1e7f; };
    if (!r.ok() || !r.atEnd() || !ok(m.x) || !ok(m.y)) return std::nullopt;
    return m;
}
std::optional<ChatMessage> decodeChat(std::span<const std::uint8_t> p) {
    ByteReader r(p);
    ChatMessage m;
    m.peer = r.u16();
    m.text = r.str(kMaxChatLen);
    if (!r.ok() || !r.atEnd()) return std::nullopt;
    m.text = cleanChatText(m.text);
    if (m.text.empty()) return std::nullopt;
    return m;
}
std::vector<std::uint8_t> encode(const Alert& m) {
    ByteWriter w;
    w.u16(m.peer);
    w.u8(static_cast<std::uint8_t>(m.kind));
    w.u32(m.count);
    w.u16(m.subject);
    return w.take();
}
std::optional<Alert> decodeAlert(std::span<const std::uint8_t> p) {
    ByteReader r(p);
    Alert m;
    m.peer = r.u16();
    const auto kind = r.u8();
    m.count = r.u32();
    m.subject = r.u16();
    if (!r.ok() || !r.atEnd() || kind < 1 || kind > 5) return std::nullopt;
    m.kind = static_cast<AlertKind>(kind);
    return m;
}
namespace {
void putIds(ByteWriter& w, const std::vector<sync::NetId>& ids, std::size_t max) {
    const auto n = std::min(ids.size(), max);
    w.u16(static_cast<std::uint16_t>(n));
    for (std::size_t i = 0; i < n; ++i) w.u64(ids[i].value);
}
bool getIds(ByteReader& r, std::vector<sync::NetId>& ids, std::size_t max) {
    const auto n = r.u16();
    if (!r.ok() || n > max) return false;
    ids.reserve(n);
    for (std::uint16_t i = 0; i < n; ++i) ids.push_back(sync::NetId{r.u64()});
    return r.ok();
}
} // namespace
std::vector<std::uint8_t> encode(const Selection& m) {
    ByteWriter w;
    w.u16(m.peer);
    putIds(w, m.ids, kMaxSelection);
    return w.take();
}
std::optional<Selection> decodeSelection(std::span<const std::uint8_t> p) {
    ByteReader r(p);
    Selection m;
    m.peer = r.u16();
    if (!getIds(r, m.ids, kMaxSelection) || !r.atEnd()) return std::nullopt;
    return m;
}
std::vector<std::uint8_t> encode(const ManageRequest& m) {
    ByteWriter w;
    w.u8(static_cast<std::uint8_t>(m.action));
    w.u16(m.target);
    return w.take();
}
std::optional<ManageRequest> decodeManage(std::span<const std::uint8_t> p) {
    ByteReader r(p);
    ManageRequest m;
    const auto a = r.u8();
    m.target = r.u16();
    if (!r.ok() || !r.atEnd() || a < 1 || a > 4) return std::nullopt;
    m.action = static_cast<ManageAction>(a);
    return m;
}
namespace {
bool goodAt(float v) { return v == v && v > -1e7f && v < 1e7f; }
constexpr std::size_t kMaxName = 64;
}
std::vector<std::uint8_t> encode(const Board& m) {
    ByteWriter w;
    const auto zones = std::min(m.zones.size(), kMaxZones), notes = std::min(m.notes.size(), kMaxNotes);
    w.u8(static_cast<std::uint8_t>(zones));
    for (std::size_t i = 0; i < zones; ++i) {
        const auto& z = m.zones[i];
        w.u16(z.id);
        w.u16(z.owner);
        w.u32(z.accountId);
        w.str(z.name.substr(0, kMaxName));
        w.f32(z.x0);
        w.f32(z.x1);
    }
    w.u8(static_cast<std::uint8_t>(notes));
    for (std::size_t i = 0; i < notes; ++i) {
        const auto& n = m.notes[i];
        w.u16(n.id);
        w.u16(n.author);
        w.u32(n.accountId);
        w.str(n.name.substr(0, kMaxName));
        w.f32(n.x);
        w.f32(n.y);
        w.str(n.text.substr(0, kMaxNoteLen));
        w.u8(n.done ? 1 : 0);
    }
    return w.take();
}
std::optional<Board> decodeBoard(std::span<const std::uint8_t> p) {
    ByteReader r(p);
    Board m;
    const std::size_t zones = r.u8();
    if (!r.ok() || zones > kMaxZones) return std::nullopt;
    for (std::size_t i = 0; i < zones && r.ok(); ++i) {
        Zone z;
        z.id = r.u16();
        z.owner = r.u16();
        z.accountId = r.u32();
        z.name = r.str(kMaxName);
        z.x0 = r.f32();
        z.x1 = r.f32();
        if (!goodAt(z.x0) || !goodAt(z.x1)) return std::nullopt;
        m.zones.push_back(std::move(z));
    }
    const std::size_t notes = r.u8();
    if (!r.ok() || notes > kMaxNotes) return std::nullopt;
    for (std::size_t i = 0; i < notes && r.ok(); ++i) {
        Note n;
        n.id = r.u16();
        n.author = r.u16();
        n.accountId = r.u32();
        n.name = r.str(kMaxName);
        n.x = r.f32();
        n.y = r.f32();
        n.text = cleanChatText(r.str(kMaxNoteLen));
        n.done = r.u8() != 0;
        if (!goodAt(n.x) || !goodAt(n.y)) return std::nullopt;
        m.notes.push_back(std::move(n));
    }
    if (!r.atEnd()) return std::nullopt;
    return m;
}
std::vector<std::uint8_t> encode(const BoardRequest& m) {
    ByteWriter w;
    w.u8(static_cast<std::uint8_t>(m.action));
    w.u16(m.id);
    w.f32(m.a);
    w.f32(m.b);
    w.str(m.text.substr(0, kMaxNoteLen));
    return w.take();
}
std::optional<BoardRequest> decodeBoardRequest(std::span<const std::uint8_t> p) {
    ByteReader r(p);
    BoardRequest m;
    const auto action = r.u8();
    m.id = r.u16();
    m.a = r.f32();
    m.b = r.f32();
    m.text = r.str(kMaxNoteLen);
    if (!r.atEnd() || action < 1 || action > 6 || !goodAt(m.a) || !goodAt(m.b)) return std::nullopt;
    m.action = static_cast<BoardAction>(action);
    m.text = cleanChatText(m.text);
    return m;
}
const Zone* zoneAgainst(const Board& board, const std::vector<PeerInfo>& here, sync::PeerId who, float x) {
    for (const auto& z : board.zones) {
        if (x < z.x0 || x > z.x1 || z.owner == who) continue;
        for (const auto& p : here) {
            if (p.id == z.owner) return &z;
        }
    }
    return nullptr;
}

std::vector<std::uint8_t> encode(const LockChange& m) {
    ByteWriter w;
    w.u16(m.owner);
    w.u8(m.lock ? 1 : 0);
    putIds(w, m.ids, kMaxLockBatch);
    return w.take();
}
std::optional<LockChange> decodeLockChange(std::span<const std::uint8_t> p) {
    ByteReader r(p);
    LockChange m;
    m.owner = r.u16();
    const auto l = r.u8();
    if (!r.ok() || l > 1 || !getIds(r, m.ids, kMaxLockBatch) || !r.atEnd()) return std::nullopt;
    m.lock = l == 1;
    return m;
}
std::optional<Roster> decodeRoster(std::span<const std::uint8_t> p) {
    ByteReader r(p);
    Roster m;
    auto n = r.u16();
    if (!r.ok() || n > kMaxRosterPeers) return std::nullopt;
    for (std::uint16_t i = 0; i < n; ++i) {
        PeerInfo pi;
        pi.id = r.u16();
        pi.name = r.str(kMaxDisplayName);
        pi.accountId = r.u32();
        pi.viewOnly = r.u8() != 0;
        const auto role = r.u8();
        if (!r.ok() || role > 2) return std::nullopt;
        pi.role = static_cast<PeerRole>(role);
        m.peers.push_back(std::move(pi));
    }
    if (!r.atEnd()) return std::nullopt;
    return m;
}
std::optional<sync::Op> decodeOpMsg(std::span<const std::uint8_t> p) {
    ByteReader r(p);
    auto op = sync::decodeOp(r);
    if (!op || !r.atEnd()) return std::nullopt;
    return op;
}


void recordTimeline(std::vector<TimelineOp>& out, const sync::Op& op) {
    TimelineOp t;
    t.author = op.author;
    t.kind = static_cast<std::uint8_t>(op.kind);
    t.target = op.target;
    auto num = [&](int key, float& v) {
        auto it = op.props.find(key);
        if (it == op.props.end()) return false;
        try { v = std::stof(it->second); } catch (...) { return false; }
        return std::isfinite(v);
    };
    t.hasPos = num(2, t.x) && num(3, t.y);
    if (out.size() >= kMaxTimeline) out.erase(out.begin(), out.begin() + kMaxTimeline / 4);
    out.push_back(t);
}
} // namespace nexlevel::session
