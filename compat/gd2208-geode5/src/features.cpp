// Collaboration extras: room chat, view-only players and the "GD closed during a room" report prompt.
#include "quick_popup.hpp"
#include "session_manager.hpp"
#include "timelapse_video.hpp"
#include "geode_compat.hpp"
#include "toast.hpp"
#include "join_request.hpp"
#include "relay_directory.hpp"

#include <Geode/modify/MenuLayer.hpp>
#include <Geode/utils/web.hpp>

#include <nexlevel/core/relay/protocol.hpp>
#include <nexlevel/core/version.hpp>
#include <nexlevel/core/sync/level_settings.hpp>
#include <algorithm>
#include <map>
#include <thread>
#include <filesystem>
#include <fstream>
#include <vector>

using namespace geode::prelude;

namespace nexlevel::mod {

namespace {

constexpr std::size_t kChatKeep = 60;
constexpr std::size_t kMassDeleteAlert = 100;  // deletes in one go that everyone is told about
bool g_markerOn = false;

// Present while this game is in a room; removed when the room ends normally or GD saves on exit.
// Still there at the next start = GD closed unexpectedly during a room.
std::filesystem::path sessionMarker() { return compat::stdPath(Mod::get()->getSaveDir()) / "in-room.marker"; }

void setMarker(bool on) {
    if (on == g_markerOn) return;
    g_markerOn = on;
    std::error_code ec;
    if (on) std::ofstream(sessionMarker()) << "1";
    else std::filesystem::remove(sessionMarker(), ec);
}

} // namespace

void SessionManager::sendChat(const std::string& text) {
    if (chatCommand(text)) return;  // "/mute Name" etc. stay on this computer
    if (m_host) m_host->sendChat(text);
    else if (m_client) m_client->sendChat(text);
}

void SessionManager::setViewOnly(sync::PeerId peer, bool on) {
    if (m_host) m_host->setViewOnly(peer, on);
}

bool SessionManager::isViewOnly(sync::PeerId peer) const {
    if (m_host) return m_host->isViewOnly(peer);
    for (auto& p : peers()) {
        if (p.id == peer) return p.viewOnly;
    }
    return false;
}

void SessionManager::editorClosed() {
    // A player leaving the room's editor can't take objects along: copying in there and pasting
    // into one of their own levels would copy the host's work.
    if (m_client || m_noSaveLevel) GameManager::get()->m_editorClipboard = "";
    if (m_noSaveLevel) {
        m_noSaveLevel->release();
        m_noSaveLevel = nullptr;
    }
}

void SessionManager::lockRoomLevel() {
    if (!m_editor || m_noSaveLevel) return;
    m_noSaveLevel = m_editor->level();
    if (m_noSaveLevel) m_noSaveLevel->retain();
}

// Nobody stays in someone else's level without being in its room: checked on every tick, so it holds
// however the room ended (closed, kicked, host crashed, connection lost for good, or the player left).
// The editor closes as with GD's "Exit" without saving; a room opened from the main menu goes back there,
// because its level is deleted.
void SessionManager::enforceRoomExit(float dt) {
    m_exitWait = std::max(0.f, m_exitWait - dt);
    if (m_client || m_videoRun || m_exitWait > 0.f || m_quitting) return;
    auto* director = CCDirector::sharedDirector();
    auto* scene = director->getRunningScene();
    if (!scene || typeinfo_cast<CCTransitionScene*>(scene)) return;  // next tick
    if (scene->getChildByType<GJGameLoadingLayer>(0)) return;  // a level is about to open
    auto* lel = LevelEditorLayer::get();
    if (auto* play = PlayLayer::get(); play && isTestLevel(play->m_level)) {  // was playing the room's level
        m_exitWait = 1.f;
        m_tempLevel->m_levelString = "";  // GD shows the level's page for a moment: nothing to open there
        log::info("NexLevel: the room is over, closing its level");
        play->onQuit();
        return;
    }
    if (lel && lel->m_level && (lel->m_level == m_noSaveLevel || lel->m_level == m_tempLevel)) {
        m_exitWait = 1.f;  // tried again if the editor is still there after this
        GameManager::get()->m_editorClipboard = "";
        log::info("NexLevel: the room is over, closing its editor");
        if (lel->m_playbackMode != PlaybackMode::Not && lel->m_editorUI) lel->m_editorUI->onStopPlaytest(nullptr);
        if (auto* pause = EditorPauseLayer::create(lel)) {
            Ref<EditorPauseLayer> keep = pause;
            // Not onExitNoSave: for the player's own kind of level GD asks "Exit without saving?" first, and that
            // question would outlive this pause layer (asked again every second, and a crash when answered).
            pause->onExitEditor(nullptr);
        }
        return;
    }
    // The page of the temporary level (GD shows it after its editor): nothing to see there.
    if (auto* page = scene->getChildByType<EditLevelLayer>(0); page && m_tempLevel && page->m_level == m_tempLevel) {
        m_exitWait = 1.f;
        director->replaceScene(CCTransitionFade::create(.3f, MenuLayer::scene(false)));
    }
}

// A player's room ended: forget what they could take with them.
void SessionManager::afterClientSession() {
    m_testRun = false;
    GameManager::get()->m_editorClipboard = "";  // no pasting the room into another level later
    // m_noSaveLevel stays locked until that editor closes; m_tempLevel is deleted by cleanupTempLevel.
}

// The level made to open a room from the main menu is deleted once nothing shows it any more.
void SessionManager::cleanupTempLevel() {
    if (!m_tempLevel || m_client || m_videoRun) return;
    auto* scene = CCDirector::sharedDirector()->getRunningScene();
    if (!scene || typeinfo_cast<CCTransitionScene*>(scene) || LevelEditorLayer::get() || PlayLayer::get() ||
        scene->getChildByType<EditLevelLayer>(0) || scene->getChildByType<GJGameLoadingLayer>(0)) {
        return;
    }
    GameLevelManager::sharedState()->deleteLevel(m_tempLevel);
    m_tempLevel->release();
    m_tempLevel = nullptr;
    nexlevel::mod::compat::saveLocalLevels();
    log::info("NexLevel: removed the temporary room level");
}

// ---------------------------------------------------------------- host room settings
void SessionManager::applyHostSettings() {
    if (!m_host) return;
    m_host->setMaxPlayers(static_cast<std::size_t>(maxPlayers()));
    m_host->setSettingsLocked(Mod::get()->getSavedValue<bool>("room-settings-locked", false));
    m_host->setBans(savedBans());
    // Older versions saved a public on/off switch; the default is now a private listed room.
    const auto legacyPublic = Mod::get()->getSavedValue<bool>("room-public", false);
    const auto saved = Mod::get()->getSavedValue<int64_t>("room-visibility", legacyPublic ? 2 : 1);
    m_visibility = static_cast<Visibility>(std::clamp<int64_t>(saved, 0, 2));
    m_lastListing = {};
}

void SessionManager::setVisibility(Visibility v) {
    m_visibility = v;
    Mod::get()->setSavedValue<int64_t>("room-visibility", static_cast<int64_t>(v));
    m_lastListing = {};  // send now
    if (m_host && v == Visibility::Hidden) m_host->setPublicListing(std::nullopt);
}

void SessionManager::setSettingsLocked(bool on) {
    Mod::get()->setSavedValue<bool>("room-settings-locked", on);
    if (m_host) m_host->setSettingsLocked(on);
}
bool SessionManager::settingsLocked() const { return Mod::get()->getSavedValue<bool>("room-settings-locked", false); }

void SessionManager::setMaxPlayers(int n) {
    n = std::clamp(n, 1, static_cast<int>(session::SessionHost::kMaxPeers));
    Mod::get()->setSavedValue<int64_t>("room-max-players", n);
    if (m_host) m_host->setMaxPlayers(static_cast<std::size_t>(n));
    m_lastListing = {};
}
int SessionManager::maxPlayers() const {
    return static_cast<int>(std::clamp<int64_t>(Mod::get()->getSavedValue<int64_t>("room-max-players", 16), 1, 16));
}

bool SessionManager::ban(sync::PeerId peer) {
    if (!m_host || !m_host->ban(peer)) return false;
    persistBans(m_host->bans());
    return true;
}

std::size_t SessionManager::undoPlayer(sync::PeerId peer) {
    if (!m_host) return 0;
    std::vector<sync::NetId> ids;
    for (const auto& [id, _] : m_host->state().objects()) {
        if (!sync::isLevelSettings(id) && id.peer() == peer) ids.push_back(id);
    }
    for (auto id : ids) m_host->submitLocal(sync::Op::erase(id));
    if (m_editor && !ids.empty()) m_editor->applyRemote(ids);  // the host's own editor follows
    m_roomDirty = true;
    if (!ids.empty()) sendAlert(session::AlertKind::UndoPlayer, static_cast<std::uint32_t>(ids.size()), peer);
    return ids.size();
}

// ---------------------------------------------------------------- credits
std::vector<std::pair<std::string, std::size_t>> SessionManager::credits() const {
    std::map<sync::PeerId, std::size_t> count;
    if (const auto* room = view()) {
        for (const auto& [id, _] : room->objects()) {
            if (!sync::isLevelSettings(id)) ++count[id.peer()];
        }
    }
    std::vector<std::pair<std::string, std::size_t>> out;
    for (auto& [peer, n] : count) out.emplace_back(peerName(peer), n);
    std::sort(out.begin(), out.end(), [](auto& a, auto& b) { return a.second > b.second; });
    return out;
}

std::string SessionManager::creditsText() const {
    std::string s = "Made together with NexLevel:";
    for (auto& [name, n] : credits()) s += "\n- " + name + " (" + std::to_string(n) + " objects)";
    return s;
}

// ---------------------------------------------------------------- markers
void SessionManager::sendMarker(bool atMouse) {
    const auto now = std::chrono::steady_clock::now();
    if (now - m_lastMarker < std::chrono::milliseconds(800)) return;  // a key is easy to press too often
    m_lastMarker = now;
    const auto [x, y] = atMouse && m_localCursor ? *m_localCursor : std::pair{m_localX, m_localY};
    if (m_host) m_host->sendMarker(x, y);
    else if (m_client) m_client->sendMarker(x, y);
    if (inSession()) {
        m_markers.push_back({selfId().value_or(0), x, y, now});
        notify("Marked this spot for everyone", NotificationIcon::Success);
    }
}

// ---------------------------------------------------------------- public rooms
std::string SessionManager::codeFor(const PublicRoomEntry& room) const { return session::encodeRoomCode(room.address); }

void SessionManager::refreshPublicRooms() {
    if (m_publicLoading) return;
    m_publicLoading = true;
    std::thread([relays = relayDirectory()] {
        std::vector<PublicRoomEntry> found;
        for (const auto& r : relays) {
            for (auto& pr : relay::listPublicRooms(r, std::chrono::milliseconds(2500))) {
                PublicRoomEntry e;
                e.relayId = r.id;
                e.address.relayRoom = pr.roomId;
                e.address.relayId = r.id;
                e.address.key = pr.roomKey;
                e.host = pr.host;
                e.level = pr.level;
                e.players = pr.players;
                e.maxPlayers = pr.maxPlayers;
                e.privateRoom = pr.privateRoom;
                e.protocol = pr.protocol;
                found.push_back(std::move(e));
            }
        }
        geode::queueInMainThread([found = std::move(found)]() mutable {
            auto* sm = SessionManager::get();
            sm->m_publicRooms = std::move(found);
            sm->m_publicLoading = false;
        });
    }).detach();
}

// ---------------------------------------------------------------- private rooms: join requests
void SessionManager::joinRequestsTick() {
    if (!m_host) {
        m_joinQueue.clear();
        return;
    }
    for (auto& r : m_host->takeJoinRequests()) {
        if (m_visibility != Visibility::Private) {  // no longer asking: say no right away
            m_host->answerJoinRequest(r.id, false);
            continue;
        }
        playerToast(r.accountId, r.name, r.name, "wants to join your room");
        m_joinQueue.push_back(std::move(r));
    }
    if (playingQuietly()) return;  // the question waits until the level is over
    if (m_joinPanelOpen || m_joinQueue.empty() || !CCDirector::sharedDirector()->getRunningScene()) return;
    auto req = std::move(m_joinQueue.front());
    m_joinQueue.pop_front();
    m_joinPanelOpen = true;
    const auto id = req.id;
    showJoinRequestPanel(req.accountId, req.name, [id](bool accept) {
        auto* sm = SessionManager::get();
        sm->m_joinPanelOpen = false;
        if (sm->m_host) sm->m_host->answerJoinRequest(id, accept);
    });
}

void SessionManager::askToJoin(const PublicRoomEntry& room, bool fromEditor) {
    if (m_askPending) {
        toast("Request already sent", "Waiting for the host to answer", ToastKind::Info);
        return;
    }
    std::optional<relay::RelayEndpoint> endpoint;
    for (const auto& r : relayDirectory()) {
        if (r.id == room.relayId) endpoint = r;
    }
    if (!endpoint) {
        toast("Can't reach this room", "Its relay is not in your relay list", ToastKind::Error);
        return;
    }
    m_askPending = true;
    toast("Request sent", "Waiting for " + room.host + " to accept", ToastKind::Info);
    const auto name = displayName();
    const auto account = static_cast<std::uint32_t>(std::max(0, GJAccountManager::sharedState()->m_accountID));
    std::thread([endpoint = *endpoint, room, name, account, fromEditor] {
        auto result = relay::requestJoin(endpoint, room.address.relayRoom, name, account, std::chrono::seconds(50));
        geode::queueInMainThread([result = std::move(result), room, fromEditor]() mutable {
            auto* sm = SessionManager::get();
            sm->m_askPending = false;
            using St = relay::JoinRequestResult::Status;
            if (result.status == St::Declined) {
                toast("Request declined", room.host + " didn't let you in", ToastKind::Error);
                return;
            }
            if (result.status != St::Accepted) {
                toast("Request failed", result.error, ToastKind::Error);
                return;
            }
            if (sm->inSession()) return;  // joined something else meanwhile
            auto address = room.address;  // the key the host sent, for this join only
            address.key = result.roomKey;
            std::string error;
            const auto code = session::encodeRoomCode(address);
            const bool ok = fromEditor && sm->m_editor ? sm->join(code, &error) : sm->joinFromMenu(code, &error);
            if (ok) toast("Request accepted", "Joining " + room.host + "'s room", ToastKind::Success);
            else toast("Could not join", error, ToastKind::Error);
        });
    }).detach();
}

void SessionManager::featuresTick() {
    enforceRoomExit(CCDirector::sharedDirector()->getDeltaTime());
    testRunTick(CCDirector::sharedDirector()->getDeltaTime());
    videoTick(CCDirector::sharedDirector()->getDeltaTime());
    cleanupTempLevel();
    // Lock saving for the level open in a player's editor (joined from the editor or the main menu).
    if (m_client && m_lastJoined) lockRoomLevel();  // not while still joining: the editor shows their own level
    const bool active = inSession();
    setMarker(active);
    if (!active) {
        m_wasViewOnly = false;
        return;
    }

    for (auto& p : peers()) {  // credits, chat and history keep the players who left
        m_knownNames[p.id] = p.name;
        m_knownAccounts[p.id] = p.accountId;
    }

    // Markers from the others: shown 8 seconds in the editor, and a notice.
    std::vector<session::Marker> incoming;
    if (m_host) incoming = m_host->takeMarkers();
    else if (m_client) incoming = m_client->takeMarkers();
    const auto nowT = std::chrono::steady_clock::now();
    for (auto& mk : incoming) {
        m_markers.push_back({mk.peer, mk.x, mk.y, nowT});
        playerToast(accountOf(mk.peer), peerName(mk.peer), peerName(mk.peer), "marked a spot - look for the circle", ToastKind::Info, true);
    }
    std::erase_if(m_markers, [&](auto& m) { return nowT - m.at > std::chrono::seconds(8); });

    // Public listing on the relay (host), refreshed every few seconds with the player count.
    if (m_host && m_visibility != Visibility::Hidden && nowT - m_lastListing > std::chrono::seconds(5)) {
        m_lastListing = nowT;
        std::string level = roomName();
        if (level.empty()) level = m_roomLevel ? std::string(m_roomLevel->m_levelName) : std::string("Level");
        const auto others = static_cast<std::uint8_t>(std::min<std::size_t>(playerCount(), 255));
        m_host->setPublicListing(relay::encodeListing(true, static_cast<std::uint8_t>(others + 1),
                                                      static_cast<std::uint8_t>(maxPlayers() + 1), m_host->roomKey(),
                                                      displayName(), level, m_visibility == Visibility::Private,
                                                      static_cast<std::uint8_t>(kProtocolVersion)));
    }
    joinRequestsTick();

    alertsTick();
    extrasTick();

    // Chat.
    std::vector<session::ChatMessage> lines;
    if (m_host) lines = m_host->takeChat();
    else if (m_client) lines = m_client->takeChat();
    const auto self = selfId();
    for (auto& l : lines) {
        ChatLine line{l.peer, peerName(l.peer), l.text, accountOf(l.peer)};
        const bool fromMe = self && l.peer == *self;
        if (!fromMe && isMuted(line.name)) continue;  // muted with /mute: not shown at all
        if (!fromMe && mentionsMe(line.text)) {
            playerToast(line.account, line.name, line.name + " mentioned you", line.text, ToastKind::Warning);  // even with the chat open
        } else if (!m_chatOpen && !fromMe) {
            playerToast(line.account, line.name, line.name, line.text, ToastKind::Chat);
        }
        if (!m_chatOpen && !fromMe) ++m_chatUnread;
        m_chatLog.push_back(std::move(line));
        ++m_chatTotal;
        while (m_chatLog.size() > kChatKeep) m_chatLog.pop_front();
    }

    // Told once when the host turns editing off/on for this player.
    if (m_client && self) {
        const bool viewOnly = isViewOnly(*self);
        if (viewOnly != m_wasViewOnly) {
            m_wasViewOnly = viewOnly;
            if (selfSpectator()) notify("Watching as a spectator", NotificationIcon::Info);
            else notify(viewOnly ? "The host turned off editing for you - you can still watch" : "You can edit again",
                   viewOnly ? NotificationIcon::Warning : NotificationIcon::Success);
        }
    }
}

void clearSessionMarker() { setMarker(false); }

// ---------------------------------------------------------------- alerts
void SessionManager::sendAlert(session::AlertKind kind, std::uint32_t count, sync::PeerId subject) {
    if (m_host) m_host->sendAlert(kind, count, subject);
    else if (m_client) m_client->sendAlert(kind, count, subject);
}

void SessionManager::alertsTick() {
    // A burst of deletes (one gesture, a Delete All...) ends when none came for a moment.
    const auto now = std::chrono::steady_clock::now();
    if (m_eraseBurst > 0 && now - m_lastErase > std::chrono::milliseconds(700)) {
        if (m_eraseBurst >= kMassDeleteAlert) sendAlert(session::AlertKind::MassDelete, static_cast<std::uint32_t>(m_eraseBurst));
        m_eraseBurst = 0;
    }
    std::vector<session::Alert> alerts;
    if (m_host) alerts = m_host->takeAlerts();
    else if (m_client) alerts = m_client->takeAlerts();
    for (const auto& a : alerts) {
        const auto who = peerName(a.peer);
        const auto n = std::to_string(a.count);
        switch (a.kind) {
            case session::AlertKind::MassDelete:
                toast("Mass delete", who + " deleted " + n + " objects", ToastKind::Warning);
                break;
            case session::AlertKind::CopyAttempt:
                toast("Copy attempt", a.count ? who + " copied " + n + " objects" : who + " tried to save a copy of the level",
                      ToastKind::Warning);
                break;
            case session::AlertKind::SettingsChanged:
                toast("Level settings", who + " changed the level settings", ToastKind::Warning);
                break;
            case session::AlertKind::UndoPlayer:
                toast("Work removed", who + " removed " + peerName(a.subject) + "'s work (" + n + " objects)", ToastKind::Warning);
                break;
            case session::AlertKind::ViewOnly:
                break;
        }
    }
}

} // namespace nexlevel::mod

// At the first main menu after a start: if GD closed during a room last time, offer to report it.
class $modify(NLCrashPromptMenuLayer, MenuLayer) {
    bool init() {
        if (!MenuLayer::init()) return false;
        static bool checked = false;
        if (checked) return true;
        checked = true;
        // Temporary room levels left behind by a crash: remove them.
        if (auto* levels = LocalLevelManager::sharedState()->m_localLevels) {
            std::vector<GJGameLevel*> leftovers;
            for (auto* l : CCArrayExt<GJGameLevel*>(levels)) {
                if (l && std::string(l->m_levelDesc) == "NexLevel room (temporary)") leftovers.push_back(l);
            }
            for (auto* l : leftovers) GameLevelManager::sharedState()->deleteLevel(l);
            if (!leftovers.empty()) nexlevel::mod::compat::saveLocalLevels();
        }
        std::error_code ec;
        const auto marker = nexlevel::mod::compat::stdPath(Mod::get()->getSaveDir()) / "in-room.marker";
        if (!std::filesystem::exists(marker, ec)) return true;
        std::filesystem::remove(marker, ec);
        geode::queueInMainThread([] {
            nexlevel::mod::ui::quickPopup(
                "NexLevel",
                "Geometry Dash <cr>closed unexpectedly</c> during a NexLevel room last time.\n"
                "Help fix it: send the newest file from the <cy>logs</c> folder with a short description.",
                "Open logs", "Report",
                [](FLAlertLayer*, bool report) {
                    if (report) {
                        web::openLinkInBrowser("https://github.com/MrPiatto/NexLevel/issues/new");
                    }
                    utils::file::openFolder(dirs::getGeodeLogDir());
                });
        });
        return true;
    }
};
