// Collaboration extras: live selections, object locks, co-hosts, spectators, room name, timelapse.
#include "session_manager.hpp"
#include "geode_compat.hpp"
#include "toast.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <iterator>

using namespace geode::prelude;

namespace nexlevel::mod {

namespace {
constexpr std::size_t kMaxTimelineEntries = 200000;
const std::map<sync::PeerId, std::vector<sync::NetId>> kNoSelections;
// The host's zones and notes of a level, kept for the next time it is opened in a room.
std::filesystem::path boardFile(GJGameLevel* level) {
    std::string safe;
    if (level) {
        for (char c : std::string(level->m_levelName)) safe += std::isalnum(static_cast<unsigned char>(c)) ? c : '_';
    }
    return compat::stdPath(Mod::get()->getSaveDir()) / "boards" / ((safe.empty() ? std::string("level") : safe) + ".bin");
}
}

void SessionManager::resetCollab() {
    m_timeline.clear();
    m_pendingSelection.reset();
    m_sentSelection.clear();
    m_revert.clear();
    m_lockTried.reset();
    m_wasCoHost = false;
    m_boardShown.reset();
}

const session::Board* SessionManager::board() const {
    if (m_host) return &m_host->board();
    if (m_client && inSession() && m_client->board()) return &*m_client->board();
    return nullptr;
}
bool SessionManager::changeBoard(const session::BoardRequest& req) {
    if (m_host) return m_host->changeBoard(req);
    if (!board() || selfSpectator()) return false;
    m_client->requestBoard(req);
    return true;
}
const session::Zone* SessionManager::zoneAgainstMe(float x) const {
    const auto* b = board();
    const auto self = selfId();
    return b && self && !m_host ? session::zoneAgainst(*b, peers(), *self, x) : nullptr;
}
void SessionManager::loadBoard() {
    if (!m_host) return;
    std::ifstream in(boardFile(m_roomLevel), std::ios::binary);
    const std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (bytes.empty()) return;
    if (auto kept = session::decodeBoard(bytes)) m_host->loadBoard(std::move(*kept));
}
void SessionManager::boardTick() {
    if (m_client) {  // the host put back what this player did in someone else's zone
        const auto now = std::chrono::steady_clock::now();
        if (m_client->takeZoneRefusals() > 0 && now - m_lastZoneNotice > std::chrono::seconds(4)) {
            m_lastZoneNotice = now;
            toast("Someone else's zone", "You can look, not change: your change was undone", ToastKind::Warning);
        }
    }
    const auto* b = board();
    if (!b || (m_boardShown && *m_boardShown == *b)) return;
    const auto self = selfId();
    if (m_boardShown) {  // not the first one: who added what
        for (auto const& z : b->zones) {
            if (std::any_of(m_boardShown->zones.begin(), m_boardShown->zones.end(), [&](auto const& o) { return o.id == z.id; }) || z.owner == self) continue;
            playerToast(z.accountId, z.name, z.name, "has a zone now: only they build there", ToastKind::Info, true);
        }
        for (auto const& n : b->notes) {
            if (std::any_of(m_boardShown->notes.begin(), m_boardShown->notes.end(), [&](auto const& o) { return o.id == n.id; }) || n.author == self) continue;
            playerToast(n.accountId, n.name, n.name + " left a note", n.text, ToastKind::Info, true);
        }
    }
    m_boardShown = *b;
    if (!m_host) return;
    const auto file = boardFile(m_roomLevel);
    std::error_code ec;
    if (b->zones.empty() && b->notes.empty()) {
        std::filesystem::remove(file, ec);
        return;
    }
    std::filesystem::create_directories(file.parent_path(), ec);
    const auto bytes = session::encode(*b);
    std::ofstream(file, std::ios::binary | std::ios::trunc).write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

void SessionManager::setLocalSelection(const std::vector<sync::NetId>& ids) {
    if (!inSession()) return;
    auto list = ids;
    if (list.size() > session::kMaxSelection) list.resize(session::kMaxSelection);
    if (list == m_sentSelection) {
        m_pendingSelection.reset();
        return;
    }
    m_pendingSelection = std::move(list);  // sent by collabTick (at most 5 per second)
}

const std::map<sync::PeerId, std::vector<sync::NetId>>& SessionManager::selections() const {
    if (m_host) return m_host->selections();
    if (m_client) return m_client->selections();
    return kNoSelections;
}

void SessionManager::lockObjects(const std::vector<sync::NetId>& ids, bool lock) {
    if (ids.empty()) return;
    if (m_host) m_host->lockObjects(ids, lock);
    else if (m_client) m_client->requestLock(ids, lock);
}

std::optional<sync::PeerId> SessionManager::lockOwner(sync::NetId id) const {
    if (m_host) {
        const auto& l = m_host->locks();
        if (auto it = l.find(id); it != l.end()) return it->second;
    } else if (m_client) {
        const auto& l = m_client->locks();
        if (auto it = l.find(id); it != l.end()) return it->second;
    }
    return std::nullopt;
}

bool SessionManager::lockedForMe(sync::NetId id) const {
    if (m_host || !m_client) return false;  // the host may change anything
    auto owner = lockOwner(id);
    return owner && owner != m_client->peerId();
}

std::optional<sync::NetId> SessionManager::lockTried() const {
    if (std::chrono::steady_clock::now() - m_lockTriedAt > std::chrono::milliseconds(2500)) return std::nullopt;
    return m_lockTried;
}

std::vector<std::pair<sync::NetId, sync::PeerId>> SessionManager::locksList() const {
    std::vector<std::pair<sync::NetId, sync::PeerId>> out;
    if (m_host) out.assign(m_host->locks().begin(), m_host->locks().end());
    else if (m_client) out.assign(m_client->locks().begin(), m_client->locks().end());
    return out;
}

bool SessionManager::isCoHost(sync::PeerId peer) const {
    if (m_host) return m_host->isCoHost(peer);
    for (auto& p : peers()) if (p.id == peer) return p.role == session::PeerRole::CoHost;
    return false;
}

bool SessionManager::isSpectator(sync::PeerId peer) const {
    for (auto& p : peers()) if (p.id == peer) return p.role == session::PeerRole::Spectator;
    return false;
}

bool SessionManager::selfCoHost() const {
    auto self = selfId();
    return m_client && self && isCoHost(*self);
}

bool SessionManager::selfSpectator() const {
    auto self = selfId();
    return m_client && self && isSpectator(*self);
}

void SessionManager::setCoHost(sync::PeerId peer, bool on) {
    if (!m_host || isSpectator(peer)) return;
    m_host->setCoHost(peer, on);
    playerToast(accountOf(peer), peerName(peer), peerName(peer), on ? "is now a co-host" : "is no longer a co-host", ToastKind::Info, true);
}

bool SessionManager::manage(session::ManageAction action, sync::PeerId peer) {
    using A = session::ManageAction;
    if (m_host) {
        switch (action) {
            case A::Kick: return kick(peer);
            case A::Ban: return ban(peer);
            case A::ViewOnlyOn: setViewOnly(peer, true); return true;
            case A::ViewOnlyOff: setViewOnly(peer, false); return true;
        }
        return false;
    }
    if (!m_client || !selfCoHost() || peer == session::SessionHost::kHostPeer || isCoHost(peer)) return false;
    m_client->sendManage(action, peer);
    return true;
}

bool SessionManager::joinAsSpectator() { return Mod::get()->getSavedValue<bool>("join-as-spectator", false); }
void SessionManager::setJoinAsSpectator(bool on) { Mod::get()->setSavedValue<bool>("join-as-spectator", on); }

std::string SessionManager::roomName() {
    auto name = Mod::get()->getSavedValue<std::string>("room-name", "");
    // Same limit as the room list (21 bytes), printable ASCII only.
    std::string clean;
    for (char c : name) {
        if (c >= 32 && c < 127) clean += c;
        if (clean.size() >= 21) break;
    }
    return clean;
}
void SessionManager::setRoomName(const std::string& name) {
    Mod::get()->setSavedValue<std::string>("room-name", name);
    m_lastListing = {};  // send the new name right away
}

void SessionManager::collabTick() {
    if (!inSession()) return;
    boardTick();
    const auto now = std::chrono::steady_clock::now();
    if (m_client) {  // the host made (or unmade) this player a co-host
        const bool co = selfCoHost();
        if (co != m_wasCoHost) {
            m_wasCoHost = co;
            toast(co ? "You are a co-host" : "No longer a co-host",
                  co ? "You can turn editing off, kick and ban players (Players tab)" : "", co ? ToastKind::Success : ToastKind::Info);
        }
    }
    // Selection, throttled.
    if (m_pendingSelection && now - m_lastSelectionSent > std::chrono::milliseconds(200)) {
        m_lastSelectionSent = now;
        m_sentSelection = std::move(*m_pendingSelection);
        m_pendingSelection.reset();
        if (m_host) m_host->sendSelection(m_sentSelection);
        else if (m_client) m_client->sendSelection(m_sentSelection);
    }
    // Edits to objects someone else locked: put them back.
    if (!m_revert.empty()) {
        std::sort(m_revert.begin(), m_revert.end(), [](auto a, auto b) { return a.value < b.value; });
        m_revert.erase(std::unique(m_revert.begin(), m_revert.end()), m_revert.end());
        auto owner = lockOwner(m_revert.front());
        m_lockTried = m_revert.front();
        m_lockTriedAt = now;
        if (m_editor) m_editor->applyRemote(m_revert);
        m_revert.clear();
        if (now - m_lastLockNotice > std::chrono::seconds(3)) {
            m_lastLockNotice = now;
            toast("Locked", owner ? "Locked by " + peerName(*owner) + " - your change was undone" : "That object is locked", ToastKind::Warning);
        }
    }
    // Timelapse.
    auto ops = m_host ? m_host->takeTimeline() : m_client ? m_client->takeTimeline() : std::vector<session::TimelineOp>{};
    if (!ops.empty()) {
        const float t = std::chrono::duration<float>(now - m_roomStarted).count();
        if (m_timeline.size() + ops.size() > kMaxTimelineEntries) {
            m_timeline.erase(m_timeline.begin(), m_timeline.begin() + std::min(m_timeline.size(), kMaxTimelineEntries / 4));
        }
        for (auto& o : ops) m_timeline.push_back({t, o.author, o.kind, o.x, o.y, o.hasPos, o.target.value});
    }
}

} // namespace nexlevel::mod
