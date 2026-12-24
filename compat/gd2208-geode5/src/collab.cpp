// Collaboration extras: live selections, object locks, co-hosts, spectators, room name, timelapse.
#include "session_manager.hpp"
#include "toast.hpp"

#include <algorithm>

using namespace geode::prelude;

namespace nexlevel::mod {

namespace {
constexpr std::size_t kMaxTimelineEntries = 200000;
const std::map<sync::PeerId, std::vector<sync::NetId>> kNoSelections;
}

void SessionManager::resetCollab() {
    m_timeline.clear();
    m_pendingSelection.reset();
    m_sentSelection.clear();
    m_revert.clear();
    m_lockTried.reset();
    m_wasCoHost = false;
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
