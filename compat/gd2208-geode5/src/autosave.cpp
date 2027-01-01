// Autosave: nobody loses work in a NexLevel room.
//  - Host: the room is written into the level it was opened from every kInterval (when something
//    changed), when the host leaves the editor, when the room closes and when GD saves/quits. This also
//    works while the host is in the menus and the others keep building (the level string is rebuilt
//    from the shared room state).
//  - Players: nothing is saved. The room belongs to the host (see features.cpp: saving is locked for
//    players, and the level used to open a room from the main menu is deleted afterwards).
#include "quick_popup.hpp"
#include "session_manager.hpp"
#include "geode_compat.hpp"

#include <Geode/modify/AppDelegate.hpp>
#include <Geode/modify/MenuLayer.hpp>

#include <nexlevel/core/sync/level_settings.hpp>
#include <nexlevel/core/sync/level_string.hpp>

#include <string_view>

using namespace geode::prelude;

namespace nexlevel::mod {

namespace {

constexpr auto kInterval = std::chrono::seconds(90);
constexpr auto kIntervalBig = std::chrono::minutes(5);  // huge levels: each save takes a while
constexpr std::size_t kBigLevelBytes = 4u << 20;
std::size_t g_lastSaveBytes = 0;
bool g_saving = false;

std::string plainLevelString(const compat::GdString& stored) {
    std::string s = stored;
    if (s.rfind("H4sI", 0) == 0) return std::string(ZipUtils::decompressString(stored, false, 0));
    return s;
}

// Start positions are personal while "Share start positions" is off: the host's level keeps the
// host's own ones (from the level as it was saved; a level rebuilt from the room alone lost them)
// and none of the room's. keep = true: only the start positions; false: everything else.
std::string filterStartPositions(const std::string& level, bool keep, bool withHeader) {
    std::string out;
    std::size_t start = level.find(';');
    if (start == std::string::npos) return keep ? std::string() : level;
    if (withHeader) out.append(level, 0, start + 1);
    ++start;  // after the header
    while (start < level.size()) {
        std::size_t end = level.find(';', start);
        if (end == std::string::npos) end = level.size();
        const std::string_view obj(level.data() + start, end - start);
        start = end + 1;
        if (obj.empty()) continue;
        // Key 1 (object id) comes first in GD's object strings and in the room's (ascending keys).
        const bool isStartPos = obj.starts_with("1,31,") || obj == "1,31";
        if (isStartPos == keep) {
            out.append(obj);
            out += ';';
        }
    }
    return out;
}

} // namespace

std::size_t SessionManager::playerCount() const {
    auto list = peers();
    auto self = selfId();
    std::size_t n = 0;
    for (auto& p : list) {
        if (!self || p.id != *self) ++n;
    }
    return n;
}

void SessionManager::shutdownForQuit() {
    // Quitting: do as little as possible. The room goes into the level in memory only (GD writes
    // its save file itself on exit), and the room closes without notices or summaries.
    m_quitting = true;
    saveNow(false, "closing the game");
    leave();
}

void SessionManager::saveNow(bool toDisk, const char* reason) {
    if (m_quitting) toDisk = false;
    if (g_saving) return;
    g_saving = true;
    struct Reset { ~Reset() { g_saving = false; } } reset;

    const sync::Replica* room = view();
    // Only the host keeps the level: players never get a saved copy of someone else's room.
    GJGameLevel* target = m_host ? m_roomLevel : nullptr;
    if (!room || !target) return;

    std::string str;
    auto* editor = m_host && m_editor ? LevelEditorLayer::get() : nullptr;
    if (editor && editor->m_level == target) {
        str = editor->getLevelString();  // the host's editor is the room, with every local setting
    } else {
        auto before = plainLevelString(target->m_levelString);
        str = sync::buildLevelString(*room, sync::levelStringHeader(before));
        if (!Mod::get()->getSettingValue<bool>("share-start-pos")) {
            str = filterStartPositions(str, false, true) + filterStartPositions(before, true, false);
        }
        if (const auto* settings = room->find(sync::kLevelSettingsId)) {
            auto song = sync::propsToLevelSettings(settings->props).song;
            target->m_audioTrack = song.audioTrack;
            target->m_songID = song.songID;
            target->m_songIDs = song.songIDs;
            target->m_sfxIDs = song.sfxIDs;
        }
    }
    if (str.size() <= 1) return;  // nothing to save (never overwrite a level with an empty one)
    target->m_levelString = nexlevel::mod::compat::compressLevel(str);
    snapshotIfDue(std::string(target->m_levelString));  // restore point every few minutes
    target->m_isVerified = 0;  // content changed: has to be verified again before uploading
    target->m_isVerifiedRaw = false;
    if (toDisk) nexlevel::mod::compat::saveLocalLevels();
    m_roomDirty = false;
    m_lastSave = std::chrono::steady_clock::now();
    g_lastSaveBytes = str.size();
    log::info("NexLevel: autosaved '{}' ({}, {} bytes)", std::string(target->m_levelName), reason, str.size());
}

void SessionManager::autosaveTick() {
    if (!m_roomDirty || !inSession()) return;
    const auto interval = g_lastSaveBytes > kBigLevelBytes ? std::chrono::duration_cast<std::chrono::seconds>(kIntervalBig) : kInterval;
    if (std::chrono::steady_clock::now() - m_lastSave < interval) return;
    // Saving a big level takes a moment: never in the middle of a drag or Shift-building
    // (it would stutter right under the player's hand); it happens as soon as they let go.
    if (editorInUse()) return;
    saveNow(true, "autosave");
}

} // namespace nexlevel::mod

using nexlevel::mod::SessionManager;

// GD saves the game when it closes, is minimised on some platforms, or the player saves manually:
// put the room into the level first so the save file has the latest version.
class $modify(NLAppDelegate, AppDelegate) {
    void trySaveGame(bool force) {
        auto* sm = SessionManager::get();
        if (sm->inSession()) sm->saveNow(false, "game save");
        sm->hideTestLevel();
        nexlevel::mod::clearSessionMarker();  // a save on exit = a normal close
        AppDelegate::trySaveGame(force);
    }
};

// Closing GD while hosting ends the room for everyone: say so before quitting.
class $modify(NLMenuLayer, MenuLayer) {
    void onQuit(CCObject* sender) {
        auto* sm = SessionManager::get();
        if (!sm->hosting()) {
            MenuLayer::onQuit(sender);
            return;
        }
        const auto others = sm->playerCount();
        std::string body = "You are <cg>hosting a NexLevel room</c>";
        if (others > 0) body += " with <cy>" + std::to_string(others) + (others == 1 ? " player" : " players") + "</c>";
        body += ".\nClosing Geometry Dash <cr>ends the room for everyone</c>.\nThe level is saved first, nothing is lost.";
        nexlevel::mod::ui::quickPopup("Stop hosting?", body, "Cancel", "Close GD", [](FLAlertLayer*, bool close) {
            if (!close) return;
            SessionManager::get()->shutdownForQuit();  // room into the level (GD's exit save writes it)
            if (auto* menu = MenuLayer::get()) menu->endGame();
        });
    }
};
