// GD 2.2091 / Geode v6 - editor adapter.
// Detects local edits and, while in a NexLevel session, turns them into ops;
// applies remote changes to GD objects without re-sending them (m_applyingRemote guard).
// Signatures copied from geode-sdk/bindings 2.2091/GeometryDash.bro.
// Windows-inline (not hookable): EditorUI::deleteObject, LevelEditorLayer::undoLastAction/redoLastAction,
// so deletion is confirmed at end of frame and undo/redo is caught at LevelEditorLayer::handleAction.
#include <Geode/Geode.hpp>
#include <Geode/modify/CustomizeObjectLayer.hpp>
#include <Geode/modify/DrawGridLayer.hpp>
#include <Geode/modify/EditorUI.hpp>
#include <Geode/modify/GJBaseGameLayer.hpp>
#include <Geode/modify/LevelEditorLayer.hpp>

#include <nexlevel/core/sync/object_props.hpp>

#include "community_client.hpp"
#include "editor_bar.hpp"
#include "geode_compat.hpp"
#include "level_settings_adapter.hpp"
#include "nexmenu.hpp"
#include "ping_hud.hpp"
#include "presence_overlay.hpp"
#include "session_manager.hpp"
#include "ui_common.hpp"

#include <algorithm>
#include <chrono>
#include <deque>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

using namespace geode::prelude;
namespace nls = nexlevel::sync;
using nexlevel::mod::SessionManager;

#ifdef GEODE_IS_WINDOWS
extern "C" __declspec(dllimport) short __stdcall GetAsyncKeyState(int vKey);
#endif

namespace {

// Is it really held down right now? GD only counts key and mouse events: when the window loses the
// focus in the middle (Alt+Tab with Shift down) the release never arrives, and the editor would look
// busy - holding back what the others delete, while their new objects kept appearing.
bool reallyDown([[maybe_unused]] std::initializer_list<int> keys) {
#ifdef GEODE_IS_WINDOWS
    for (int k : keys) if (GetAsyncKeyState(k) & 0x8000) return true;
    return false;
#else
    return true;
#endif
}

constexpr std::size_t kMaxLogLinesPerKind = 20;  // per tick, so a big paste can't flood the log

// The exit (yellow) half of a teleport portal (object 749) is owned by its entry portal (747):
// GD creates and deletes it together with the entry, and the entry keeps a pointer to it
// (TeleportPortalObject::m_orangePortal). NexLevel syncs only the entry; touching the exit on its
// own breaks that link, makes GD create another exit, and can crash.
bool isPortalCompanion(CCNode* node) {
    auto* tp = typeinfo_cast<TeleportPortalObject*>(node);
    return tp && tp->m_isYellowPortal;
}

// Editor UI previews (build tab buttons) are GameObjects too; they live under EditorUI, not in the level.
// Companion objects GD manages itself are treated the same way: never synced on their own.
bool isUnderEditorUI(CCNode* node) {
    if (isPortalCompanion(node)) return true;
    for (auto* n = node ? node->getParent() : nullptr; n; n = n->getParent()) {
        if (typeinfo_cast<EditorUI*>(n)) return true;
    }
    return false;
}

template <class F>
void forEachObject(CCArray* objects, F&& f) {
    if (!objects) return;
    for (auto* o : CCArrayExt<GameObject*>(objects)) f(o);
}

// Touches currently held on the editor (EditorUI::ccTouchBegan..Ended hooks below).
int g_editorTouches = 0;
std::optional<CCPoint> g_touchPoint;  // last finger position while touching (screen space)

// True while the local player is in the middle of an edit: a touch/click is held, swipe is running,
// or Shift (continuous building) is held. GD keeps raw pointers to the objects it is placing,
// dragging and swiping until the gesture ends, so remote changes that remove or replace objects
// must wait until then (doing it mid-gesture corrupts the heap), and local changes are sent as
// one batch when the gesture ends.
// Any GD popup open over the editor (trigger settings, Edit Object, colour picker, group IDs...)
// keeps pointers to the objects it edits until it closes. NexLevel's own menu doesn't count.
bool editPopupOpen() {
    auto* scene = CCDirector::sharedDirector()->getRunningScene();
    if (!scene) return false;
    for (auto* child : CCArrayExt<CCNode*>(scene->getChildren())) {
        if (!child || !child->isVisible()) continue;
        if (typeinfo_cast<FLAlertLayer*>(child) && !typeinfo_cast<nexlevel::mod::NexMenu*>(child)) return true;
    }
    return false;
}

bool editorBusy(EditorUI* ui) {
    if (g_editorTouches > 0) {
        if (reallyDown({1, 2, 4})) return true;  // left, right, middle mouse button
        g_editorTouches = 0;
    }
    if (ui && ui->m_swipeActive) return true;
    if (auto* kb = CCKeyboardDispatcher::get(); kb && kb->getShiftKeyPressed() && reallyDown({0x10})) return true;
    return false;
}

class EditorTracker : public nexlevel::mod::IEditorBridge {
public:
    explicit EditorTracker(LevelEditorLayer* layer) : m_layer(layer) {}
    ~EditorTracker() override {
        dropAll();
        dropNotes();
        for (auto& [o, _] : m_graveyard) o->release();
    }

    void setPaused(bool paused) { m_paused = paused; }

    // ---------- playtest spectating ----------
    void beginPlaytest() {
        ++m_playSession;
        m_playtesting = true;
    }
    void endPlaytest() {
        if (!m_playtesting) return;
        m_playtesting = false;
        auto st = playerState();
        st.flags = 0;  // stopped: the others keep the trail and hide the icon
        SessionManager::get()->setLocalPlayerState(st);
    }

    void playtestTick() {
        if (m_playtesting && linked()) SessionManager::get()->setLocalPlayerState(playerState());
    }

    static std::uint8_t modeOf(PlayerObject* p) {
        if (p->m_isShip) return 1;
        if (p->m_isBall) return 2;
        if (p->m_isBird) return 3;
        if (p->m_isDart) return 4;
        if (p->m_isRobot) return 5;
        if (p->m_isSpider) return 6;
        if (p->m_isSwing) return 7;
        return 0;
    }

    nexlevel::session::PlayerState playerState() {
        nexlevel::session::PlayerState st;
        st.session = m_playSession;
        auto* p1 = m_layer->m_player1;
        if (!p1) return st;
        st.flags = nexlevel::session::PlayerState::Playing;
        // The player's own icons and colour (GameManager::activeIconForType / colorForIdx).
        auto* gm = GameManager::sharedState();
        const auto col = gm->colorForIdx(gm->m_playerColor);
        st.r = col.r;
        st.g = col.g;
        st.b = col.b;
        if (p1->m_isDead) st.flags |= nexlevel::session::PlayerState::Dead;
        if (p1->m_isUpsideDown) st.flags |= nexlevel::session::PlayerState::UpsideDown1;
        st.mode1 = modeOf(p1);
        st.icon1 = static_cast<std::uint16_t>(std::clamp(gm->activeIconForType(static_cast<IconType>(st.mode1)), 1, 1999));
        st.x1 = p1->getPositionX();
        st.y1 = p1->getPositionY();
        st.rot1 = p1->getRotation();
        st.scale1 = p1->m_vehicleSize;
        auto* p2 = m_layer->m_player2;
        if (p2 && m_layer->m_gameState.m_isDualMode) {
            st.flags |= nexlevel::session::PlayerState::Dual;
            if (p2->m_isUpsideDown) st.flags |= nexlevel::session::PlayerState::UpsideDown2;
            st.mode2 = modeOf(p2);
            st.icon2 = static_cast<std::uint16_t>(std::clamp(gm->activeIconForType(static_cast<IconType>(st.mode2)), 1, 1999));
            st.x2 = p2->getPositionX();
            st.y2 = p2->getPositionY();
            st.rot2 = p2->getRotation();
            st.scale2 = p2->m_vehicleSize;
        }
        return st;
    }
    LevelEditorLayer* layer() const { return m_layer; }
    GJGameLevel* level() const override { return m_layer->m_level; }
    void switchLevel(GJGameLevel* level) override { m_layer->m_level = level; }
    GameObject* objectOf(nls::NetId id) const override {
        auto it = m_idToObj.find(id);
        return it == m_idToObj.end() ? nullptr : it->second;
    }
    std::string levelString() const override { return std::string(m_layer->getLevelString()); }

    // ---------- local edit detection (ignored while applying remote changes) ----------

    bool ignoring() const { return m_paused || m_applyingRemote; }
    // This editor is the one linked to the room (not another level opened while hosting).
    bool linked() const { return SessionManager::get()->isAttached(this); }

    void snapshotIfUnknown(GameObject* o) {
        if (!o || ignoring() || m_cache.contains(o)) return;
        if (isUnderEditorUI(o)) {
            if (isPortalCompanion(o)) markEntryOf(o);
            return;
        }
        // In a room every object is known. One that isn't is either a leftover on this screen only
        // (it goes: moving it used to send it to everyone as a new object) or really new.
        if (linked() && m_armed && !localOnly(o)) {
            if (m_new.contains(o)) onCreated(o, "selection");  // made in this same frame (a paste): never a leftover
            else if (m_buried.contains(o) || isLeftoverCopy(o)) addGhost(o);
            else onCreated(o, "selection");
            return;
        }
        cachePut(o, read(o));
    }
    void markDirty(GameObject* o) {
        if (!o || ignoring()) return;
        if (isPortalCompanion(o)) { markEntryOf(o); return; }
        m_dirty.insert(o);
    }
    // The entry portal whose exit this is (its save string holds the exit's offset).
    void markEntryOf(GameObject* exit) {
        if (auto it = m_portalEntry.find(exit); it != m_portalEntry.end() && m_cache.contains(it->second)) {
            auto* tp = typeinfo_cast<TeleportPortalObject*>(it->second);
            if (tp && tp->m_orangePortal == exit) {
                m_dirty.insert(it->second);
                return;
            }
            m_portalEntry.erase(it);
        }
        for (auto& [o, _] : m_cache) {
            auto* tp = o->m_objectID == 747 ? typeinfo_cast<TeleportPortalObject*>(o) : nullptr;
            if (tp && tp->m_orangePortal == exit) {
                m_portalEntry[exit] = o;
                m_dirty.insert(o);
                return;
            }
        }
    }
    void markAllDirty() {
        if (ignoring()) return;
        for (auto& [o, _] : m_cache) m_dirty.insert(o);
    }
    void maybeRemoved(GameObject* o) {
        if (o && !ignoring() && m_armed) m_pendingRemoval.insert(o);
    }
    void cancelRemoval(GameObject* o) {
        if (!ignoring()) m_pendingRemoval.erase(o);
    }

    // GD or another mod just made this object. Whether it is part of the level is only known at the end
    // of the frame: other mods also make objects to draw them in their own menus and take them out of
    // the level at once (Object Workshop's previews: thousands each time a page opens). Those are not
    // edits: they used to be sent, deleted again, and then pulled out of that mod's menu.
    void onMade(GameObject* o) {
        if (!o || ignoring() || !m_armed || m_cache.contains(o) || isUnderEditorUI(o)) return;
        if (m_buried.contains(o)) {
            addGhost(o);
            return;
        }
        if (m_new.insert(o).second) {
            o->retain();
            m_newOrder.push_back(o);
        }
    }
    void publishMade() {
        if (m_newOrder.empty()) return;
        auto list = std::exchange(m_newOrder, {});
        std::unordered_set<GameObject*> live;
        if (m_layer->m_objects) for (auto* x : CCArrayExt<GameObject*>(m_layer->m_objects)) live.insert(x);
        for (auto* o : list) {
            if (m_new.erase(o) && live.contains(o)) onCreated(o, "made");
            o->release();
        }
    }

    // GD renumbers key 155 by itself, on many objects at once (each time the level is saved): alone it
    // is not an edit. Sending it made the others replace those objects for nothing.
    static constexpr int kOrderKey = 155;
    static bool onlyOrder(const nls::PropDiff& d) {
        return std::all_of(d.changed.begin(), d.changed.end(), [](auto const& c) { return c.first == kOrderKey; }) &&
               std::all_of(d.removed.begin(), d.removed.end(), [](int k) { return k == kOrderKey; });
    }
    static nls::PropMap withoutOrder(nls::PropMap p) {
        p.erase(kOrderKey);
        return p;
    }
    static std::string contentOf(nls::PropMap const& p) { return nls::toSaveString(withoutOrder(p)); }

    // Idempotent: createObject also goes through addToSection, so a known object is ignored.
    void onCreated(GameObject* o, const char* via) {
        if (!o || ignoring() || !m_armed || m_cache.contains(o) || isUnderEditorUI(o)) return;
        // An object a remote change already replaced, put back by GD (undo/redo): it is not new,
        // and sending it would duplicate it. It leaves the level again at the end of the frame.
        if (m_buried.contains(o)) {
            addGhost(o);
            return;
        }
        auto props = read(o);
        if (m_createdLogged++ < kMaxLogLinesPerKind) {
            log::debug("NexLevel diff: created uid={} id={} ({} props, via {})", o->m_uniqueID, o->m_objectID, props.size(), via);
        }
        publishCreate(o, props);
        nexlevel::mod::community::countPlacedObject();  // profile stat "objects placed"
        cachePut(o, std::move(props));
        m_dirty.erase(o);
    }

    // GD put an object in a section of the level. Not always a new one: it also re-adds objects that
    // were moved and then deleted, which are not in the level any more. Sorted out once per frame.
    void onSectioned(GameObject* o) {
        if (!o || m_cache.contains(o)) return;
        const bool dead = m_buried.contains(o) || m_gone.contains(o);
        if (!dead && (ignoring() || !m_armed)) return;  // the level loading, or a remote change
        if (isUnderEditorUI(o)) return;
        if (m_sectioned.insert(o).second) o->retain();
    }
    void sortSectioned() {
        if (m_sectioned.empty()) return;
        auto list = std::move(m_sectioned);
        m_sectioned.clear();
        std::optional<std::unordered_set<GameObject*>> live;
        for (auto* o : list) {
            if (!m_cache.contains(o)) {
                if (!live) {
                    live.emplace();
                    if (m_layer->m_objects) for (auto* x : CCArrayExt<GameObject*>(m_layer->m_objects)) live->insert(x);
                }
                if (m_buried.contains(o)) addGhost(o);
                else if (live->contains(o)) onCreated(o, "addToSection");
                else if (m_gone.contains(o)) addGhost(o);
            }
            o->release();
        }
    }

    void onRemoved(GameObject* o) {
        if (!o || ignoring() || !m_armed) return;
        // removeObject and the end-of-frame section check can both report the same removal.
        if (!m_removedThisFrame.insert(o).second) return;
        if (m_new.erase(o) && !m_cache.contains(o)) return;  // made and taken out in one frame: never was in the room
        if (m_removedLogged++ < kMaxLogLinesPerKind) {
            // The object may already be freed: log from the cache, never dereference it.
            auto c = m_cache.find(o);
            const std::string kind = c != m_cache.end() && c->second.contains(1) ? c->second.at(1) : "?";
            log::debug("NexLevel diff: removed object id={}", kind);
        }
        if (auto it = m_objToId.find(o); it != m_objToId.end()) {
            const auto id = it->second;
            remember(o, id);
            send(nls::Op::erase(id));
            unmap(o);
        }
        forget(o);
    }

    // Re-read every cached object without logging (after playtest, GD restores object state).
    void resyncSilently() {
        for (auto& [o, props] : m_cache) props = read(o);
        m_dirty.clear();
        m_settingsCache = nexlevel::mod::readLevelSettings(m_layer);
    }

    // Level settings have no hookable "changed" event for every screen that edits them
    // (settings layer, colour list, song picker), so they are compared a few times per second.
    void checkLevelSettings() {
        if (++m_settingsTick < 20) return;
        m_settingsTick = 0;
        // While a settings or song screen is open nothing is read or applied: GD keeps the choice
        // on the screen until it closes, and changing the level under it (song picker) crashed GD
        // or put the old song back. Everything is sent / taken once the screens are closed.
        if (settingsScreenOpen()) {
            m_settingsDeferred = true;
            return;
        }
        if (m_settingsDeferred) {
            // Publish what the player changed on the screen first, then take the room's values.
            auto mine = nexlevel::mod::readLevelSettings(m_layer);
            auto* sm = SessionManager::get();
            auto d = nls::diffProps(m_settingsCache, mine);
            if (m_settingsKnown && !d.empty() && linked() && sm->view()) {
                if (sm->view()->find(nls::kLevelSettingsId)) sm->submitLocal(nls::Op::setProps(nls::kLevelSettingsId, d));
                else if (sm->role() == nexlevel::mod::Role::Host) sm->submitLocal(nls::Op::create(nls::kLevelSettingsId, mine));
                log::info("NexLevel: level settings changed: {}", nls::describe(d));
            }
            if (auto* view = sm->view(); view && linked()) {
                RemoteScope scope(*this);
                applySettingsFromView(*view);
            } else {  // not the room's editor: just remember the values
                m_settingsDeferred = false;
                m_settingsCache = std::move(mine);
                m_settingsKnown = !m_settingsCache.empty();
            }
            return;
        }
        auto now = nexlevel::mod::readLevelSettings(m_layer);
        if (now.empty()) return;
        if (!m_settingsKnown) {
            m_settingsCache = std::move(now);
            m_settingsKnown = true;
            return;
        }
        if (now == m_settingsCache) return;
        auto d = nls::diffProps(m_settingsCache, now);
        m_settingsCache = std::move(now);
        auto* sm = SessionManager::get();
        if (!linked() || d.empty()) return;
        log::info("NexLevel: level settings changed: {}", nls::describe(d));
        auto* view = sm->view();
        if (view && view->find(nls::kLevelSettingsId)) sm->submitLocal(nls::Op::setProps(nls::kLevelSettingsId, d));
        else if (sm->role() == nexlevel::mod::Role::Host) sm->submitLocal(nls::Op::create(nls::kLevelSettingsId, m_settingsCache));
    }

    // While the local player has the level settings screen open, its stale values would be written
    // back on close; apply remote settings once it is closed.
    static bool settingsScreenOpen() {
        auto* scene = CCDirector::sharedDirector()->getRunningScene();
        if (!scene) return false;
        for (auto* child : CCArrayExt<CCNode*>(scene->getChildren())) {
            if (typeinfo_cast<LevelSettingsLayer*>(child) || typeinfo_cast<CustomSongLayer*>(child) ||
                typeinfo_cast<MusicBrowser*>(child) || typeinfo_cast<GJSongBrowser*>(child)) {
                return true;
            }
        }
        return false;
    }

    void applySettingsFromView(const nls::Replica& view) {
        if (settingsScreenOpen()) {
            m_settingsDeferred = true;
            return;
        }
        m_settingsDeferred = false;
        if (const auto* st = view.find(nls::kLevelSettingsId)) {
            // Already the same (e.g. this player's own change coming back): GD is not disturbed.
            if (nexlevel::mod::readLevelSettings(m_layer) != st->props) nexlevel::mod::applyLevelSettings(m_layer, st->props);
        }
        m_settingsCache = nexlevel::mod::readLevelSettings(m_layer);
        m_settingsKnown = true;
    }

    void tick(CCArray* selected, GameObject* single) {
        if (!m_armed) {  // first frame: the level has finished loading
            m_armed = true;
            SessionManager::get()->attachEditor(this);
            return;
        }
        const bool wasBusy = m_busy;
        m_busy = editorBusy(EditorUI::get());
        // Safety net: a touch-end or key-up that never arrives (focus lost mid-gesture) must not
        // hold the room back forever. (An open popup has no time limit: it really is in use.)
        if (m_busy) {
            if (!wasBusy) m_busySince = std::chrono::steady_clock::now();
            else if (std::chrono::steady_clock::now() - m_busySince > std::chrono::seconds(30)) {
                log::warn("NexLevel: editor looked busy for 30 s, releasing held changes");
                g_editorTouches = 0;
                m_busy = false;
            }
        }
        if (editPopupOpen()) m_busy = true;
        if (wasBusy && !m_busy) flushOutbox();  // before this frame's own changes, to keep the order
        playtestTick();  // rate limited to ~30/s inside
        if (!ignoring()) {
            reconcileRemovals();
            publishMade();
            sortSectioned();
            removeGhosts();
            if (selected) {
                for (auto* o : CCArrayExt<GameObject*>(selected)) {
                    snapshotIfUnknown(o);
                    m_dirty.insert(o);
                }
            }
            // A single selection lives in EditorUI::m_selectedObject, not in the selection array.
            if (single) {
                snapshotIfUnknown(single);
                m_dirty.insert(single);
            }
            std::size_t changedLogged = 0, changedTotal = 0;
            for (auto* o : m_dirty) {
                auto it = m_cache.find(o);
                if (it == m_cache.end()) continue;
                auto now = read(o);
                auto d = nls::diffProps(it->second, now);
                if (onlyOrder(d)) {
                    it->second = std::move(now);
                    continue;
                }
                ++changedTotal;
                if (changedLogged++ < kMaxLogLinesPerKind) {
                    log::debug("NexLevel diff: changed uid={} id={}: {}", o->m_uniqueID, o->m_objectID, nls::describe(d));
                }
                publishChange(o, now, d);
                it->second = std::move(now);
            }
            flushSummary("changed", changedTotal);
            checkLevelSettings();
            if (linked()) sweep();
        }
        flushSummary("created", m_createdLogged);
        flushSummary("removed", m_removedLogged);
        m_createdLogged = m_removedLogged = 0;
        m_dirty.clear();
        m_removedThisFrame.clear();

        // "Placed by" in the editor label for a single selected object (its id says who created it).
        {
            GameObject* only = single;
            if (!only && selected && selected->count() == 1) only = static_cast<GameObject*>(selected->objectAtIndex(0));
            std::uint16_t creator = 0;
            if (only && linked()) {
                if (auto it = m_objToId.find(only); it != m_objToId.end()) creator = it->second.peer();
            }
            nexlevel::mod::setSelectionCreator(creator);
            // Shown to the others as "editing" outlines.
            if (linked() && !m_paused) SessionManager::get()->setLocalSelection(selectedIds(selected, single));
        }
        // Following another player's view: the camera stays on them until you touch the editor.
        if (auto follow = SessionManager::get()->following(); follow && linked() && !m_paused) {
            if (g_editorTouches > 0 || !nexlevel::mod::focusOnPlayer(*follow)) {
                SessionManager::get()->setFollow(std::nullopt);
                nexlevel::mod::notify("Stopped following", NotificationIcon::Info);
            }
        }
        nexlevel::mod::updatePresence(m_layer, m_paused, linked());

        // Remote changes held back while the local user had the object selected or was mid-gesture.
        if (!m_deferred.empty() && !m_paused && !m_busy) {
            std::vector<nls::NetId> retry(m_deferred.begin(), m_deferred.end());
            m_deferred.clear();
            applyRemote(retry);
        }
    }

    void detach() { SessionManager::get()->detachEditor(this); }

    std::vector<nls::NetId> selectedIds(CCArray* selected, GameObject* single, std::size_t max = nexlevel::session::kMaxSelection) {
        std::vector<nls::NetId> ids;
        auto add = [&](GameObject* o) {
            if (ids.size() >= max) return;
            if (auto it = m_objToId.find(o); it != m_objToId.end()) ids.push_back(it->second);
        };
        if (single) add(single);
        forEachObject(selected, [&](GameObject* o) { if (o != single) add(o); });
        return ids;
    }
    std::optional<CCRect> rectOf(nls::NetId id) {
        auto it = m_idToObj.find(id);
        if (it == m_idToObj.end() || !it->second || !it->second->getParent()) return std::nullopt;
        return it->second->getObjectRect();
    }

    // Safety net for edits made by paths no hook sees (some tools, triggers' settings screens,
    // other mods): a few objects per frame are re-read and compared, and after each full pass
    // anything that left the level unnoticed is reported. Reading an object (its save string) is
    // slow, so at most kSweepPerFrame objects or ~0.6 ms per frame: a 50k-object level is fully
    // checked in about half a minute.
    void sweep() {
        auto* arr = m_layer->m_objects;
        if (!arr) return;
        const unsigned n = arr->count();
        const auto started = std::chrono::steady_clock::now();
        unsigned end = std::min(n, m_sweepIndex + kSweepPerFrame);
        for (unsigned i = m_sweepIndex; i < end; ++i) {
            if ((i & 7) == 7 && std::chrono::steady_clock::now() - started > std::chrono::microseconds(600)) {
                end = i;
                break;
            }
            auto* o = static_cast<GameObject*>(arr->objectAtIndex(i));
            if (!o || o->m_isSelected || isUnderEditorUI(o)) continue;  // selected ones are diffed every frame already
            auto it = m_cache.find(o);
            if (it == m_cache.end()) {
                // An object no hook saw. If it is an exact copy of one the room already has, it is a
                // leftover of a remote change (a duplicate on this screen only): it goes, never sent.
                if (isLeftoverCopy(o)) {
                    m_leftovers.push_back(o);
                    continue;
                }
                onCreated(o, "sweep");
                continue;
            }
            auto now = read(o);
            auto d = nls::diffProps(it->second, now);
            if (onlyOrder(d)) {
                it->second = std::move(now);
                continue;
            }
            log::debug("NexLevel diff: sweep found a change uid={} id={}: {}", o->m_uniqueID, o->m_objectID, nls::describe(d));
            publishChange(o, now, d);
            it->second = std::move(now);
        }
        m_sweepIndex = end;
        removeLeftovers();
        if (m_sweepIndex < n) return;
        m_sweepIndex = 0;
        m_cacheStrings.clear();  // rebuilt next pass, only if needed
        // Full pass done: objects we know about that are no longer in the level.
        std::unordered_set<GameObject*> live;
        live.reserve(n);
        for (unsigned i = 0; i < n; ++i) live.insert(static_cast<GameObject*>(arr->objectAtIndex(i)));
        std::vector<GameObject*> gone;
        for (auto& [o, _] : m_cache) {
            if (!live.contains(o)) gone.push_back(o);
        }
        for (auto* o : gone) onRemoved(o);
        m_removedThisFrame.clear();
        audit();
    }

    // After each full pass: this editor must show exactly the room's objects. What differs twice in
    // a row is put right here, whatever caused it (a lost connection, something no hook saw).
    void audit() {
        const auto* view = SessionManager::get()->view();
        if (!view || m_busy || !m_outbox.empty() || !m_deferred.empty()) return;
        std::unordered_set<nls::NetId, nls::NetIdHash> odd;
        std::vector<nls::NetId> fix;
        auto check = [&](nls::NetId id) {
            odd.insert(id);
            if (m_odd.contains(id)) fix.push_back(id);
        };
        for (const auto& [o, id] : m_objToId) {
            if (!view->find(id)) check(id);  // still on this screen, deleted in the room
        }
        for (const auto& [id, state] : view->objects()) {
            if (nls::isLevelSettings(id) || m_idToObj.contains(id) || m_hopeless.contains(id)) continue;
            if (spawnable(state.props) && !skipIncoming(state.props)) check(id);  // in the room, not here
        }
        m_odd = std::move(odd);
        findStrays();
        if (fix.empty()) return;
        log::warn("NexLevel: {} object(s) didn't match the room, putting them right", fix.size());
        applyRemote(fix);
        for (auto id : fix) {
            m_odd.erase(id);
            if (view->find(id) && !m_idToObj.contains(id)) m_hopeless.insert(id);  // GD can't make it: don't try forever
        }
    }

    // ---------- IEditorBridge: session -> editor ----------

    void seedSession() override {
        auto* sm = SessionManager::get();
        std::size_t n = 0;
        forEachLevelObject([&](GameObject* o) {
            auto props = read(o);
            if (localOnly(o)) {  // the host's own start positions stay the host's
                cachePut(o, std::move(props));
                return;
            }
            auto id = sm->newId();
            if (!id || props.empty()) return;
            map(o, *id);
            sm->submitLocal(nls::Op::create(*id, props));
            cachePut(o, std::move(props));
            ++n;
        });
        log::info("NexLevel: published {} existing objects to the room", n);
        m_settingsCache = nexlevel::mod::readLevelSettings(m_layer);
        m_settingsKnown = true;
        if (!m_settingsCache.empty()) sm->submitLocal(nls::Op::create(nls::kLevelSettingsId, m_settingsCache));
    }

    // Make the editor match the room (joining, or the host restarted). Objects that are already
    // identical are kept and paired (adoptFromSession), so only real differences cost anything.
    void rebuildFromSession() override {
        auto* view = SessionManager::get()->view();
        if (!view) return;
        if (auto* ui = EditorUI::get()) ui->deselectAll();  // no selection may point at removed objects
        // Old undo/redo entries point at objects that may no longer be part of the shared level.
        if (m_layer->m_undoObjects) m_layer->m_undoObjects->removeAllObjects();
        if (m_layer->m_redoObjects) m_layer->m_redoObjects->removeAllObjects();
        dropAll();
        dropNotes();
        m_outbox.clear();  // about objects as they were before
        m_dirty.clear();
        m_pendingRemoval.clear();
        m_deferred.clear();
        adoptFromSession();
    }

    // The editor just loaded a level string written from the room state (host coming back into the
    // editor, or a player who joined from the main menu): GD's own loader already built everything,
    // so instead of removing and re-creating the whole level, pair each object with its room id by
    // content. Only what differs (changes that arrived meanwhile) is removed or created.
    void adoptFromSession() override {
        auto* view = SessionManager::get()->view();
        if (!view) return;
        RemoteScope scope(*this);
        std::unordered_map<std::string, std::vector<nls::NetId>> byContent;
        byContent.reserve(view->objects().size());
        for (const auto& [id, state] : view->objects()) {
            if (nls::isLevelSettings(id) || !spawnable(state.props) || skipIncoming(state.props)) continue;
            byContent[contentOf(state.props)].push_back(id);
        }
        std::vector<GameObject*> extras;
        std::size_t matched = 0;
        forEachLevelObject([&](GameObject* o) {
            auto props = read(o);
            if (localOnly(o)) {  // this player's own start positions are kept, not matched
                cachePut(o, std::move(props));
                return;
            }
            auto it = byContent.find(contentOf(props));
            if (it == byContent.end() || it->second.empty()) {
                extras.push_back(o);
                return;
            }
            map(o, it->second.back());
            it->second.pop_back();
            cachePut(o, std::move(props));
            ++matched;
        });
        for (auto* o : extras) o->retain();
        // GD's editor only keeps the objects near the camera on screen (the others have no parent
        // until you scroll to them), so "on screen" is not a test for "in the level": checking it
        // left far-away extras in place while their room copies were created again (duplicates).
        std::unordered_set<GameObject*> present;
        forEachLevelObject([&](GameObject* o) { present.insert(o); });
        for (auto* o : extras) {
            if (present.contains(o)) removeForRemote(o);
        }
        for (auto* o : extras) o->release();
        std::vector<std::pair<nls::NetId, const nls::PropMap*>> missing;
        for (auto& [_, ids] : byContent) {
            for (auto id : ids) {
                if (const auto* st = view->find(id)) missing.emplace_back(id, &st->props);
            }
        }
        spawnList(missing);
        applySettingsFromView(*view);
        log::info("NexLevel: editor matched to the room: {} objects kept, {} created, {} removed", matched, missing.size(),
                  extras.size());
    }

    void applyRemote(const std::vector<nls::NetId>& ids) override {
        auto* view = SessionManager::get()->view();
        // While playtesting nothing is touched: GD is running the level, and changing it mid-test
        // is not safe. Everything the others did is applied as soon as the test ends.
        if (!view || m_paused) {
            for (auto id : ids) m_deferred.insert(id);
            return;
        }
        reconcileRemovals();  // objects GD removed this frame (undo...) must not be removed a second time
        sortSectioned();
        // Deleted here a moment ago, in the middle of a gesture: the room doesn't know yet, so a
        // change from someone else must not bring them back.
        std::unordered_set<nls::NetId, nls::NetIdHash> erasing;
        for (const auto& op : m_outbox) if (op.kind == nls::OpKind::Delete) erasing.insert(op.target);
        RemoteScope scope(*this);
        log::debug("NexLevel: applying {} remote change(s)", ids.size());
        const std::size_t buriedBefore = m_graveyard.size();
        // New and replaced objects are created together at the end (one GD call per 2000 objects,
        // instead of one per object: a mass edit from someone else no longer freezes the editor).
        std::vector<std::pair<nls::NetId, const nls::PropMap*>> toSpawn;
        // The same id can come several times in one batch (created, then moved, in the same frame):
        // each id is handled once, against the room's latest state. Handling it twice created it twice.
        std::unordered_set<nls::NetId, nls::NetIdHash> seen;
        auto queueSpawn = [&](nls::NetId id, const nls::PropMap& props) {
            if (skipIncoming(props)) return;
            if (!spawnable(props)) {
                log::warn("NexLevel: skipped an object that GD cannot create (net id {})", id.value);
                return;
            }
            toSpawn.emplace_back(id, &props);
        };
        for (auto id : ids) {
            if (!seen.insert(id).second) continue;
            if (nls::isLevelSettings(id)) {  // not a GameObject: level-wide settings
                if (view->find(id)) applySettingsFromView(*view);
                continue;
            }
            const auto* state = view->find(id);
            auto it = m_idToObj.find(id);
            GameObject* obj = it == m_idToObj.end() ? nullptr : it->second;
            if (obj && m_busy) {  // never remove/replace an object while GD is mid-gesture
                m_deferred.insert(id);
                continue;
            }
            if (!state) {
                if (obj) {
                    removeForRemote(obj);  // kept alive in the graveyard
                    unmap(obj);
                    forget(obj);
                }
                continue;
            }
            if (!obj) {
                if (erasing.contains(id)) continue;
                retireGone(id);
                queueSpawn(id, state->props);
                continue;
            }
            auto cached = m_cache.find(obj);
            if (cached != m_cache.end() && onlyOrder(nls::diffProps(cached->second, state->props))) continue;  // already up to date
            if (obj->m_isSelected) {  // don't yank an object out from under the local user
                m_deferred.insert(id);
                continue;
            }
            if (cached != m_cache.end() && moveInPlace(obj, cached->second, state->props)) continue;
            removeForRemote(obj);
            unmap(obj);
            forget(obj);
            queueSpawn(id, state->props);
        }
        if (!toSpawn.empty()) spawnList(toSpawn);
        if (m_graveyard.size() != buriedBefore) purgeUndo(buriedBefore);
    }

    // GD's undo/redo after a remote change: anything it put back that the room had already
    // replaced or deleted is taken out again (never sent), and removals it made are confirmed now.
    void afterUndoRedo() {
        reconcileRemovals();
        publishMade();
        sortSectioned();
        removeGhosts();
    }
    void removeGhosts() {
        if (m_ghosts.empty() || m_busy) return;
        auto ghosts = std::move(m_ghosts);
        m_ghosts.clear();
        RemoteScope scope(*this);
        for (auto* o : ghosts) {
            if (!m_cache.contains(o)) {  // put back for good meanwhile (undo of the player's own delete)
                releaseFromEditor(o);
                removeFromLevel(o);
            }
            o->release();
        }
        log::info("NexLevel: took {} replaced or deleted object(s) back out", ghosts.size());
    }

private:
    void addGhost(GameObject* o) {
        if (m_ghosts.insert(o).second) o->retain();
    }
    // Objects this player deleted, with the id they had: the room may refuse (locked, view only) and
    // give them back, and GD may re-add them to a section.
    void remember(GameObject* o, nls::NetId id) {
        if (m_gone.size() > 20000) dropGone();
        auto [it, inserted] = m_gone.try_emplace(o, id);
        if (inserted) o->retain();
        else m_goneById.erase(it->second);
        it->second = id;
        m_goneById[id] = o;
    }
    void dropGone() {
        for (auto& [o, _] : m_gone) o->release();
        m_gone.clear();
        m_goneById.clear();
    }
    void dropNotes() {
        dropGone();
        for (auto* o : m_ghosts) o->release();
        m_ghosts.clear();
        for (auto* o : m_sectioned) o->release();
        m_sectioned.clear();
        for (auto* o : m_newOrder) o->release();
        m_newOrder.clear();
        m_new.clear();
        m_leftovers.clear();
        m_odd.clear();
        m_hopeless.clear();
    }
    // The room gives back an object this player deleted: the deleted one must never return next to
    // it (undo would make two).
    void retireGone(nls::NetId id) {
        auto it = m_goneById.find(id);
        if (it == m_goneById.end()) return;
        auto* old = it->second;
        if (auto now = m_objToId.find(old); now != m_objToId.end()) {  // already undone: it went out as a new object
            SessionManager::get()->submitLocal(nls::Op::erase(now->second));
            removeForRemote(old);
            unmap(old);
            forget(old);
        } else {
            bury(old);
        }
        m_goneById.erase(id);
        m_gone.erase(old);
        old->release();
    }

    // Undo/redo entries holding objects removed by remote changes would put stale copies back
    // (duplicates) or remove them a second time (crash): they are dropped.
    void purgeUndo(std::size_t firstNew) {
        std::unordered_set<GameObject*> gone;
        for (std::size_t i = firstNew; i < m_graveyard.size(); ++i) gone.insert(m_graveyard[i].first);
        auto holdsGone = [&](UndoObject* u) {
            if (!u) return false;
            if (u->m_objectCopy && gone.contains(u->m_objectCopy->m_object)) return true;
            if (u->m_objects) {
                for (auto* item : CCArrayExt<CCObject*>(u->m_objects)) {
                    if (auto* g = typeinfo_cast<GameObject*>(item); g && gone.contains(g)) return true;
                    if (auto* c = typeinfo_cast<GameObjectCopy*>(item); c && gone.contains(c->m_object)) return true;
                }
            }
            return false;
        };
        std::size_t dropped = 0;
        for (auto* list : {m_layer->m_undoObjects, m_layer->m_redoObjects}) {
            if (!list) continue;
            for (unsigned i = list->count(); i-- > 0;) {
                if (holdsGone(typeinfo_cast<UndoObject*>(list->objectAtIndex(i)))) {
                    list->removeObjectAtIndex(i);
                    ++dropped;
                }
            }
        }
        if (dropped) log::debug("NexLevel: dropped {} undo/redo step(s) about objects changed by others", dropped);
    }

    // Drawn inside the editor's level, not in a menu on top of it.
    bool underLayer(GameObject* o) const {
        for (CCNode* n = o->getParent(); n; n = n->getParent()) {
            if (n == m_layer) return true;
            if (typeinfo_cast<EditorUI*>(n) || typeinfo_cast<FLAlertLayer*>(n)) return false;
        }
        return false;
    }
    // In GD's list of the level's objects.
    bool inLevel(GameObject* o) const {
        return o && m_layer->m_objects && m_layer->m_objects->containsObject(o);
    }
    // The object really sits where its section indexes say (checked against GD's section lists and
    // their sizes, so nothing out of range is ever read).
    bool inOwnSection(GameObject* o) const {
        if (!o) return false;
        const int a = o->m_outerSectionIndex, b = o->m_middleSectionIndex, c = o->m_innerSectionIndex;
        const auto& secs = m_layer->m_sections;
        const auto& sizes = m_layer->m_sectionSizes;
        if (a < 0 || b < 0 || c < 0) return false;
        if (static_cast<std::size_t>(a) >= secs.size() || static_cast<std::size_t>(a) >= sizes.size() || !secs[a] || !sizes[a]) return false;
        if (static_cast<std::size_t>(b) >= secs[a]->size() || static_cast<std::size_t>(b) >= sizes[a]->size()) return false;
        auto* vec = (*secs[a])[b];
        const int count = (*sizes[a])[b];
        return vec && c < count && static_cast<std::size_t>(c) < vec->size() && (*vec)[c] == o;
    }
    // Where the object really is in GD's sections, wherever its own indexes point (they can be reset
    // while a section still holds it). Only compares pointers. False: in none.
    bool fixSectionIndex(GameObject* o) {
        const auto& secs = m_layer->m_sections;
        const auto& sizes = m_layer->m_sectionSizes;
        for (std::size_t a = 0; a < secs.size() && a < sizes.size(); ++a) {
            if (!secs[a] || !sizes[a]) continue;
            for (std::size_t b = 0; b < secs[a]->size() && b < sizes[a]->size(); ++b) {
                auto* vec = (*secs[a])[b];
                if (!vec) continue;
                const std::size_t count = std::min(vec->size(), static_cast<std::size_t>(std::max(0, (*sizes[a])[b])));
                for (std::size_t c = 0; c < count; ++c) {
                    if ((*vec)[c] != o) continue;
                    o->m_outerSectionIndex = static_cast<int>(a);
                    o->m_middleSectionIndex = static_cast<int>(b);
                    o->m_innerSectionIndex = static_cast<int>(c);
                    return true;
                }
            }
        }
        return false;
    }
    // Replaced or deleted objects that a section still holds: GD draws them again (a duplicate on this
    // screen only, gone as soon as it is touched).
    void findStrays() {
        if (m_buried.empty() && m_gone.empty()) return;
        const auto& secs = m_layer->m_sections;
        const auto& sizes = m_layer->m_sectionSizes;
        for (std::size_t a = 0; a < secs.size() && a < sizes.size(); ++a) {
            if (!secs[a] || !sizes[a]) continue;
            for (std::size_t b = 0; b < secs[a]->size() && b < sizes[a]->size(); ++b) {
                auto* vec = (*secs[a])[b];
                if (!vec) continue;
                const std::size_t count = std::min(vec->size(), static_cast<std::size_t>(std::max(0, (*sizes[a])[b])));
                for (std::size_t c = 0; c < count; ++c) {
                    auto* o = (*vec)[c];
                    if (o && !m_cache.contains(o) && (m_buried.contains(o) || m_gone.contains(o))) addGhost(o);
                }
            }
        }
    }
    // Takes an object out of the level and off the screen, whatever state GD left it in. An object
    // GD had already taken out of the level list but left in a section stayed visible (a duplicate
    // on this screen) and GD kept adding it back every frame.
    void removeFromLevel(GameObject* o) {
        if (!o) return;
        const bool listed = inLevel(o);
        const bool sectioned = inOwnSection(o) || fixSectionIndex(o);
        // Out of the level already, and shown somewhere else: it belongs to another mod's menu now.
        if (!listed && !sectioned && !underLayer(o)) return;
        if (listed && (sectioned || (o->m_outerSectionIndex >= 0 && o->m_middleSectionIndex >= 0 && o->m_innerSectionIndex >= 0))) {
            m_layer->removeObject(o, true);  // GD's full removal (groups, sections, screen)
            return;
        }
        o->retain();
        if (sectioned) m_layer->removeObjectFromSection(o);
        if (listed) m_layer->m_objects->removeObject(o, false);
        if (o->getParent()) o->removeFromParentAndCleanup(false);
        o->release();
        if (m_byHandLogged++ < 50) log::warn("NexLevel: object {} removed by hand (in list: {}, in section: {})", o->m_objectID, listed, sectioned);
    }

    // Exact copy (same save string) of an object this editor tracks for the room.
    bool isLeftoverCopy(GameObject* o) {
        if (!linked() || localOnly(o)) return false;
        if (m_cacheStrings.empty() && !m_cache.empty()) {
            for (const auto& [obj, props] : m_cache) {
                if (m_objToId.contains(obj)) m_cacheStrings.insert(contentOf(props));
            }
        }
        return m_cacheStrings.contains(contentOf(read(o)));
    }
    void removeLeftovers() {
        if (m_leftovers.empty()) return;
        RemoteScope scope(*this);
        for (auto* o : m_leftovers) {
            releaseFromEditor(o);
            removeFromLevel(o);
        }
        log::info("NexLevel: removed {} duplicated object(s) left over by remote changes", m_leftovers.size());
        m_leftovers.clear();
    }

    struct RemoteScope {
        EditorTracker& t;
        bool before;  // scopes can nest (spawnList inside applyRemote): restore, don't clear
        explicit RemoteScope(EditorTracker& tracker) : t(tracker), before(tracker.m_applyingRemote) { t.m_applyingRemote = true; }
        ~RemoteScope() { t.m_applyingRemote = before; }
    };

    template <class F>
    void forEachLevelObject(F&& f) {
        if (!m_layer->m_objects) return;
        for (auto* o : CCArrayExt<GameObject*>(m_layer->m_objects)) {
            if (!isUnderEditorUI(o)) f(o);
        }
    }

    // Start positions are personal by default (each player tests from where they like): they are
    // neither sent nor taken from the room unless the "Share start positions" setting is on.
    static bool shareStartPositions() { return Mod::get()->getSettingValue<bool>("share-start-pos"); }
    static bool localOnly(GameObject* o) { return o && o->m_objectID == 31 && !shareStartPositions(); }
    static bool skipIncoming(const nls::PropMap& props) {
        if (shareStartPositions()) return false;
        auto it = props.find(1);
        return it != props.end() && it->second == "31";
    }

    // Only the position changed (the most common remote edit): the object is moved where it is,
    // like GD's own move, instead of being deleted and created again.
    bool moveInPlace(GameObject* o, const nls::PropMap& was, const nls::PropMap& is) {
        const auto before = withoutOrder(was), after = withoutOrder(is);
        if (before.size() != after.size()) return false;
        for (auto b = before.begin(), a = after.begin(); b != before.end(); ++b, ++a) {
            if (b->first != a->first) return false;
            if (b->first != 2 && b->first != 3 && b->second != a->second) return false;
        }
        auto num = [](const nls::PropMap& m, int key) -> std::optional<float> {
            auto it = m.find(key);
            if (it == m.end()) return std::nullopt;
            try { return std::stof(it->second); } catch (...) { return std::nullopt; }
        };
        const auto bx = num(before, 2), by = num(before, 3), ax = num(after, 2), ay = num(after, 3);
        auto* ui = EditorUI::get();
        if (!ui || !bx || !by || !ax || !ay) return false;
        ui->moveObject(o, {*ax - *bx, *ay - *by});
        cachePut(o, read(o));
        return true;
    }

    // Objects from the network must be something GD can build: a known object id (key 1).
    static bool spawnable(const nls::PropMap& props) {
        auto it = props.find(1);
        if (it == props.end()) return false;
        int objectId = 0;
        try { objectId = std::stoi(it->second); } catch (...) { return false; }
        return objectId > 0 && objectId < 10000 && objectId != 749;  // 749: portal exit, created by its 747
    }

    void spawn(nls::NetId id, const nls::PropMap& props) {
        if (!spawnable(props)) {
            log::warn("NexLevel: skipped an object that GD cannot create (net id {})", id.value);
            return;
        }
        auto str = nls::toSaveString(props) + ";";
        auto* objs = m_layer->createObjectsFromString(str, true, true);
        if (!objs || objs->count() == 0) {
            log::warn("NexLevel: could not create object for net id {}", id.value);
            return;
        }
        auto* o = static_cast<GameObject*>(objs->objectAtIndex(0));
        afterSpawn(o, props);
        m_layer->updateObjectColors(objs);
        map(o, id);
        cachePut(o, read(o));
    }

    // GD puts objects created from a string on the editor layer this player is currently viewing
    // (as for a paste). A remote object must keep the layers its author gave it (keys 20 and 61).
    static void afterSpawn(GameObject* o, const nls::PropMap& props) {
        auto layerOf = [&](int key) -> short {
            auto it = props.find(key);
            if (it == props.end()) return 0;
            try { return static_cast<short>(std::stoi(it->second)); } catch (...) { return 0; }
        };
        o->m_editorLayer = layerOf(20);
        o->m_editorLayer2 = layerOf(61);
    }

    // Whole level at once (join / rebuild): one createObjectsFromString call per batch is far
    // faster than one per object. Batches map back to ids by order; if GD skipped any object in a
    // batch, that batch is redone one object at a time so every id still gets its object.
    void spawnList(const std::vector<std::pair<nls::NetId, const nls::PropMap*>>& todo) {
        constexpr std::size_t kBatch = 2000;
        // An id that still has an object (should not happen): that object goes first, so an id never
        // ends up with two objects in the level.
        for (const auto& [id, _] : todo) {
            if (auto it = m_idToObj.find(id); it != m_idToObj.end() && it->second) {
                RemoteScope scope(*this);
                auto* old = it->second;
                log::warn("NexLevel: net id {} already had an object, replacing it", id.value);
                removeForRemote(old);
                unmap(old);
                forget(old);
            }
        }
        for (std::size_t start = 0; start < todo.size(); start += kBatch) {
            const std::size_t end = std::min(todo.size(), start + kBatch);
            std::string str;
            for (std::size_t i = start; i < end; ++i) str += nls::toSaveString(*todo[i].second) + ";";
            auto* objs = m_layer->createObjectsFromString(str, true, true);
            // Batches map back to ids by order: only if GD made exactly one object per entry, of the right kind.
            bool aligned = objs && objs->count() == end - start;
            for (std::size_t i = start; aligned && i < end; ++i) {
                auto* o = static_cast<GameObject*>(objs->objectAtIndex(static_cast<unsigned>(i - start)));
                auto key = todo[i].second->find(1);
                aligned = o && key != todo[i].second->end() && key->second == std::to_string(o->m_objectID);
            }
            if (aligned) {
                for (std::size_t i = start; i < end; ++i) {
                    auto* o = static_cast<GameObject*>(objs->objectAtIndex(static_cast<unsigned>(i - start)));
                    afterSpawn(o, *todo[i].second);
                    map(o, todo[i].first);
                    cachePut(o, read(o));
                }
                m_layer->updateObjectColors(objs);
                continue;
            }
            log::warn("NexLevel: batch spawn created {} of {} objects, retrying one by one", objs ? objs->count() : 0, end - start);
            if (objs) {
                for (auto* o : CCArrayExt<GameObject*>(objs)) {
                    removeForRemote(o);  // a portal's exit too
                }
            }
            for (std::size_t i = start; i < end; ++i) spawn(todo[i].first, *todo[i].second);
        }
    }

    // Local object ops: queued while the player is mid-gesture, sent in order when it ends.
    void send(nls::Op op) {
        auto* sm = SessionManager::get();
        if (!linked()) return;
        if (m_busy) m_outbox.push_back(std::move(op));
        else sm->submitLocal(std::move(op));
    }
    void flushOutbox() {
        if (m_outbox.empty()) return;
        auto* sm = SessionManager::get();
        log::debug("NexLevel: sending {} change(s) made during the gesture", m_outbox.size());
        if (linked()) {
            for (auto& op : m_outbox) sm->submitLocal(std::move(op));
        }
        m_outbox.clear();
    }

    void publishCreate(GameObject* o, const nls::PropMap& props) {
        auto* sm = SessionManager::get();
        if (!linked() || m_objToId.contains(o) || localOnly(o)) return;
        auto id = sm->newId();
        if (!id) return;
        map(o, *id);
        send(nls::Op::create(*id, props));
    }

    void publishChange(GameObject* o, const nls::PropMap& now, const nls::PropDiff& d) {
        auto* sm = SessionManager::get();
        if (!linked()) return;
        auto it = m_objToId.find(o);
        if (it == m_objToId.end()) {
            publishCreate(o, now);  // touched for the first time since joining
            return;
        }
        send(nls::Op::setProps(it->second, d));
    }

    // Every object NexLevel tracks is retained (cache and id maps hold one reference each), so no
    // pointer we keep can ever point at freed memory, whatever path GD uses to delete objects.
    void cachePut(GameObject* o, nls::PropMap props) {
        auto [it, inserted] = m_cache.try_emplace(o);
        if (inserted) o->retain();
        it->second = std::move(props);
    }
    void map(GameObject* o, nls::NetId id) {
        if (auto old = m_idToObj.find(id); old != m_idToObj.end() && old->second != o) unmap(old->second);
        if (auto prev = m_objToId.find(o); prev != m_objToId.end()) {
            if (prev->second == id) return;
            m_idToObj.erase(prev->second);
            prev->second = id;
        } else {
            m_objToId.emplace(o, id);
            o->retain();
        }
        m_idToObj[id] = o;
    }
    void dropAll() {
        for (auto& [o, _] : m_objToId) o->release();
        for (auto& [o, _] : m_cache) o->release();
        m_objToId.clear();
        m_idToObj.clear();
        m_cache.clear();
        m_portalEntry.clear();
    }
    // The editor UI keeps raw pointers to the selection: an object removed by a remote change must
    // leave the selection first, or the next frame touches a freed object.
    // Also leave its linked (sticky) group, like GD's own delete does (EditorUI::deleteTypeFromObjects).
    // Removes an object for a remote change. A teleport entry takes its exit with it (if GD didn't).
    void removeForRemote(GameObject* o) {
        GameObject* exit = nullptr;
        if (auto* tp = typeinfo_cast<TeleportPortalObject*>(o); tp && !tp->m_isYellowPortal && tp->m_orangePortal) {
            exit = tp->m_orangePortal;
            exit->retain();
            releaseFromEditor(exit);
        }
        releaseFromEditor(o);
        bury(o);
        removeFromLevel(o);
        if (exit) {
            removeFromLevel(exit);  // on screen or not, if GD didn't already
            m_graveyard.emplace_back(exit, std::chrono::steady_clock::now());  // takes the reference above
            m_buried.insert(exit);
        }
    }
    void bury(GameObject* o) {
        o->retain();
        const auto now = std::chrono::steady_clock::now();
        m_graveyard.emplace_back(o, now);
        m_buried.insert(o);
        // Very long sessions: let go of the oldest once there are many (minutes old by then).
        while (m_graveyard.size() > 40000 && now - m_graveyard.front().second > std::chrono::minutes(2)) {
            m_buried.erase(m_graveyard.front().first);
            m_graveyard.front().first->release();
            m_graveyard.pop_front();
        }
    }

    void releaseFromEditor(GameObject* o) {
        if (!o) return;
        if (o->m_isSelected) {
            if (auto* ui = EditorUI::get()) ui->deselectObject(o);
        }
        if (o->m_linkedGroup > 0) {
            if (auto* group = m_layer->getStickyGroup(o->m_linkedGroup)) group->removeObject(o, true);
        }
    }
    // unmap/forget may drop the last reference: callers must not use `o` afterwards except as a key.
    void unmap(GameObject* o) {
        if (auto it = m_objToId.find(o); it != m_objToId.end()) {
            m_idToObj.erase(it->second);
            m_objToId.erase(it);
            o->release();
        }
    }
    void forget(GameObject* o) {
        m_dirty.erase(o);
        m_pendingRemoval.erase(o);
        if (auto it = m_cache.find(o); it != m_cache.end()) {
            m_cache.erase(it);
            o->release();
        }
    }

    void reconcileRemovals() {
        if (m_pendingRemoval.empty()) return;
        std::unordered_set<GameObject*> inLevel;
        if (m_layer->m_objects) {
            for (auto* o : CCArrayExt<GameObject*>(m_layer->m_objects)) inLevel.insert(o);
        }
        auto pending = std::move(m_pendingRemoval);
        m_pendingRemoval.clear();
        for (auto* o : pending) {
            if (!inLevel.contains(o)) onRemoved(o);
        }
    }

    static void flushSummary(const char* kind, std::size_t total) {
        if (total > kMaxLogLinesPerKind) {
            log::debug("NexLevel diff: ... {} more {} this frame", total - kMaxLogLinesPerKind, kind);
        }
    }

    nls::PropMap read(GameObject* o) {
        std::string s = o->getSaveString(m_layer);
        auto p = nls::parseSaveString(s);
        if (!p) {
            // Once per object: this runs every frame for selected objects (the log used to fill up).
            static std::unordered_set<int> warned;
            if (warned.size() < 200 && warned.insert(o->m_uniqueID).second) {
                log::warn("NexLevel diff: unparsable save string for uid={} id={}", o->m_uniqueID, o->m_objectID);
            }
            return {};
        }
        return std::move(*p);
    }

    LevelEditorLayer* m_layer;
    std::unordered_map<GameObject*, nls::PropMap> m_cache;
    std::unordered_map<GameObject*, nls::NetId> m_objToId;
    std::unordered_map<nls::NetId, GameObject*, nls::NetIdHash> m_idToObj;
    std::unordered_set<GameObject*> m_dirty;
    std::unordered_set<GameObject*> m_new;   // made in this frame, not sorted out yet: see onMade()
    std::vector<GameObject*> m_newOrder;     // the same in order (one reference each)
    std::size_t m_byHandLogged = 0;
    std::unordered_set<GameObject*> m_pendingRemoval;
    std::unordered_set<GameObject*> m_removedThisFrame;
    std::unordered_set<nls::NetId, nls::NetIdHash> m_deferred;
    std::size_t m_createdLogged = 0, m_removedLogged = 0;
    bool m_paused = false;
    bool m_armed = false;
    bool m_applyingRemote = false;
    std::unordered_map<GameObject*, GameObject*> m_portalEntry;  // exit -> entry (lookup cache)
    bool m_busy = false;              // local gesture in progress (editorBusy)
    std::vector<nls::Op> m_outbox;    // local ops held during the gesture
    std::chrono::steady_clock::time_point m_busySince{};
    nls::PropMap m_settingsCache;
    int m_settingsTick = 0;
    bool m_settingsKnown = false;
    bool m_settingsDeferred = false;
    bool m_playtesting = false;
    unsigned m_sweepIndex = 0;
    static constexpr unsigned kSweepPerFrame = 40;
    // Objects removed by remote changes stay alive until the editor closes: GD can still hold raw
    // pointers to them for a while (its own delete keeps them in the undo list), and freeing them
    // early crashed the editor after big remote edits.
    std::deque<std::pair<GameObject*, std::chrono::steady_clock::time_point>> m_graveyard;
    std::unordered_set<GameObject*> m_buried;  // same objects, for lookups
    std::unordered_set<GameObject*> m_ghosts;  // on screen but not in the room any more, to take out (one reference each)
    std::unordered_map<GameObject*, nls::NetId> m_gone;  // deleted by this player (one reference each)
    std::unordered_map<nls::NetId, GameObject*, nls::NetIdHash> m_goneById;
    std::unordered_set<GameObject*> m_sectioned;  // put in a section by GD this frame (one reference each)
    std::unordered_set<nls::NetId, nls::NetIdHash> m_odd, m_hopeless;  // see audit()
    std::unordered_set<std::string> m_cacheStrings;  // save strings of tracked objects (built when the sweep needs them)
    std::vector<GameObject*> m_leftovers;           // duplicates found by the sweep, removed after it
    std::uint16_t m_playSession = 0;
};

// Owned by the active EditorUI's fields; null outside the editor.
EditorTracker* g_tracker = nullptr;

} // namespace

namespace nexlevel::mod {
// The local player is in the middle of an edit (touch/click held, swipe, Shift building).
bool editorInUse() { return editorBusy(EditorUI::get()); }
std::optional<cocos2d::CCPoint> editorTouchPoint() { return g_editorTouches > 0 ? g_touchPoint : std::nullopt; }

std::optional<cocos2d::CCRect> objectRectOf(sync::NetId id) {
    if (!g_tracker || !SessionManager::get()->isAttached(g_tracker)) return std::nullopt;
    return g_tracker->rectOf(id);
}
std::vector<sync::NetId> selectedNetIds() {
    auto* ui = EditorUI::get();
    if (!g_tracker || !ui || !SessionManager::get()->isAttached(g_tracker)) return {};
    return g_tracker->selectedIds(ui->getSelectedObjects(), ui->m_selectedObject, session::kMaxLockBatch);
}
} // namespace nexlevel::mod

class $modify(NLEditorUI, EditorUI) {
    struct Fields {
        std::unique_ptr<EditorTracker> tracker;
        ~Fields() {
            if (tracker) {
                tracker->detach();
                if (g_tracker == tracker.get()) g_tracker = nullptr;
            }
        }
    };

    bool init(LevelEditorLayer* editorLayer) {
        if (!EditorUI::init(editorLayer)) return false;
        m_fields->tracker = std::make_unique<EditorTracker>(editorLayer);
        g_tracker = m_fields->tracker.get();
        g_editorTouches = 0;
        this->schedule(schedule_selector(NLEditorUI::nlTick));
        log::info("NexLevel editor tracker active");
        return true;
    }

    bool ccTouchBegan(CCTouch* touch, CCEvent* event) {
        const bool claimed = EditorUI::ccTouchBegan(touch, event);
        if (claimed && touch) g_touchPoint = touch->getLocation();
        if (claimed) ++g_editorTouches;
        return claimed;
    }
    void ccTouchMoved(CCTouch* touch, CCEvent* event) {
        EditorUI::ccTouchMoved(touch, event);
        if (touch && g_editorTouches > 0) g_touchPoint = touch->getLocation();
    }
    void ccTouchEnded(CCTouch* touch, CCEvent* event) {
        EditorUI::ccTouchEnded(touch, event);
        if (g_editorTouches <= 1) g_touchPoint.reset();
        g_editorTouches = std::max(0, g_editorTouches - 1);
    }
    void ccTouchCancelled(CCTouch* touch, CCEvent* event) {
        EditorUI::ccTouchCancelled(touch, event);
        if (g_editorTouches <= 1) g_touchPoint.reset();
        g_editorTouches = std::max(0, g_editorTouches - 1);
    }

    void nlTick(float) {
        if (g_tracker) g_tracker->tick(this->getSelectedObjects(), m_selectedObject);
        nexlevel::mod::updateEditorBar(this, m_editorLayer && m_editorLayer->m_playbackMode != PlaybackMode::Not);
    }

    void onDeleteSelected(CCObject* sender) {
        if (g_tracker) forEachObject(this->getSelectedObjects(), [](GameObject* o) { g_tracker->maybeRemoved(o); });
        if (g_tracker && m_selectedObject) g_tracker->maybeRemoved(m_selectedObject);
        EditorUI::onDeleteSelected(sender);
    }

    // Copying a big part of the room is worth telling everyone about.
    void onCopy(CCObject* sender) {
        EditorUI::onCopy(sender);
        if (!g_tracker || !SessionManager::get()->isAttached(g_tracker)) return;
        auto* selected = getSelectedObjects();
        const unsigned n = selected ? selected->count() : 0;
        if (n >= 100) SessionManager::get()->sendAlert(nexlevel::session::AlertKind::CopyAttempt, n);
    }

    void moveObject(GameObject* object, CCPoint offset) {
        if (g_tracker) g_tracker->snapshotIfUnknown(object);
        EditorUI::moveObject(object, offset);
        if (g_tracker) g_tracker->markDirty(object);
    }

    void transformObject(GameObject* object, EditCommand command, bool noOffset) {
        if (g_tracker) g_tracker->snapshotIfUnknown(object);
        EditorUI::transformObject(object, command, noOffset);
        if (g_tracker) g_tracker->markDirty(object);
    }

    void rotateObjects(CCArray* objects, float rotation, CCPoint pivotPoint, bool lock) {
        if (g_tracker) forEachObject(objects, [](GameObject* o) { g_tracker->snapshotIfUnknown(o); });
        EditorUI::rotateObjects(objects, rotation, pivotPoint, lock);
        if (g_tracker) forEachObject(objects, [](GameObject* o) { g_tracker->markDirty(o); });
    }

    void scaleObjects(CCArray* objects, float scaleX, float scaleY, CCPoint pivotPoint, ObjectScaleType type, bool lockMove) {
        if (g_tracker) forEachObject(objects, [](GameObject* o) { g_tracker->snapshotIfUnknown(o); });
        EditorUI::scaleObjects(objects, scaleX, scaleY, pivotPoint, type, lockMove);
        if (g_tracker) forEachObject(objects, [](GameObject* o) { g_tracker->markDirty(o); });
    }

    void flipObjectsX(CCArray* objects) {
        if (g_tracker) forEachObject(objects, [](GameObject* o) { g_tracker->snapshotIfUnknown(o); });
        EditorUI::flipObjectsX(objects);
        if (g_tracker) forEachObject(objects, [](GameObject* o) { g_tracker->markDirty(o); });
    }

    void flipObjectsY(CCArray* objects) {
        if (g_tracker) forEachObject(objects, [](GameObject* o) { g_tracker->snapshotIfUnknown(o); });
        EditorUI::flipObjectsY(objects);
        if (g_tracker) forEachObject(objects, [](GameObject* o) { g_tracker->markDirty(o); });
    }
};

class $modify(NLLevelEditorLayer, LevelEditorLayer) {
    bool init(GJGameLevel* level, bool noUI) {
        nexlevel::mod::SessionManager::get()->beforeEditorLoads(level);  // before GD reads the level
        return LevelEditorLayer::init(level, noUI);
    }

    GameObject* createObject(int key, CCPoint position, bool noUndo) {
        auto obj = LevelEditorLayer::createObject(key, position, noUndo);
        if (g_tracker) g_tracker->onMade(obj);
        return obj;
    }

    CCArray* createObjectsFromString(nexlevel::mod::compat::GdString const& str, bool noUndo, bool noLimit) {
        auto objs = LevelEditorLayer::createObjectsFromString(str, noUndo, noLimit);
        if (g_tracker) forEachObject(objs, [](GameObject* o) { g_tracker->onMade(o); });
        return objs;
    }

    void removeObject(GameObject* object, bool noUndo) {
        if (g_tracker) g_tracker->onRemoved(object);
        LevelEditorLayer::removeObject(object, noUndo);
    }

    void handleAction(bool undo, CCArray* undoObjects) {
        LevelEditorLayer::handleAction(undo, undoObjects);
        if (g_tracker) {
            log::debug("NexLevel diff: {} applied", undo ? "undo" : "redo");
            g_tracker->afterUndoRedo();
            g_tracker->markAllDirty();
        }
    }

    // Runs every frame while playtesting (physics), even if the editor UI is paused.
    void postUpdate(float dt) {
        LevelEditorLayer::postUpdate(dt);
        if (g_tracker && static_cast<LevelEditorLayer*>(g_tracker->layer()) == this) g_tracker->playtestTick();
    }

    void onPlaytest() {
        if (g_tracker) {
            g_tracker->setPaused(true);
            g_tracker->beginPlaytest();
        }
        LevelEditorLayer::onPlaytest();
    }

    void onStopPlaytest() {
        if (g_tracker) g_tracker->endPlaytest();  // before GD resets the player
        LevelEditorLayer::onStopPlaytest();
        if (g_tracker) {
            g_tracker->setPaused(false);
            g_tracker->resyncSilently();
        }
    }
};

// GD's own playtest path (the line left where the player went) in this player's room colour, the same
// colour the others see it in. Drawn over GD's line, in the same space (the grid layer's draw).
class $modify(NLDrawGridLayer, DrawGridLayer) {
    void draw() {
        DrawGridLayer::draw();
        auto* layer = m_editorLayer;
        if (!g_tracker || !layer || static_cast<LevelEditorLayer*>(g_tracker->layer()) != layer) return;
        auto* sm = SessionManager::get();
        if (!sm->isAttached(g_tracker)) return;
        auto self = sm->selfId();
        if (!self) return;
        const auto c = nexlevel::mod::ui::peerColor(*self);
        ccDrawColor4B(c.r, c.g, c.b, 255);
        glLineWidth(3.f);
        auto drawPath = [](const auto& pts) {
            if (pts.size() < 2) return;
            ccDrawPoly(pts.data(), static_cast<unsigned>(pts.size()), false);
        };
        drawPath(layer->m_playerPoints);
        for (const auto& part : layer->m_player2Points) drawPath(part);
        glLineWidth(1.f);
    }
};

// Catch-all for objects entering/leaving the level by paths that skip createObject/removeObject.
class $modify(NLGJBaseGameLayer, GJBaseGameLayer) {
    void addToSection(GameObject* object) {
        GJBaseGameLayer::addToSection(object);
        if (g_tracker && static_cast<GJBaseGameLayer*>(g_tracker->layer()) == this && !isUnderEditorUI(object)) {
            g_tracker->cancelRemoval(object);
            g_tracker->onSectioned(object);
        }
    }

    void removeObjectFromSection(GameObject* object) {
        if (g_tracker && static_cast<GJBaseGameLayer*>(g_tracker->layer()) == this) {
            g_tracker->maybeRemoved(object);
        }
        GJBaseGameLayer::removeObjectFromSection(object);
    }
};

// Edit Object popup (colours, HSV, channels). Snapshot targets when it opens, diff them when it closes.
class $modify(NLCustomizeObjectLayer, CustomizeObjectLayer) {
    static void forTargets(GameObject* single, CCArray* many, bool snapshot) {
        if (!g_tracker) return;
        auto visit = [snapshot](GameObject* o) {
            if (snapshot) g_tracker->snapshotIfUnknown(o);
            else g_tracker->markDirty(o);
        };
        if (single) visit(single);
        forEachObject(many, visit);
    }

    bool init(GameObject* object, CCArray* objects) {
        if (!CustomizeObjectLayer::init(object, objects)) return false;
        forTargets(m_targetObject, m_targetObjects, true);
        return true;
    }

    void onClose(CCObject* sender) {
        forTargets(m_targetObject, m_targetObjects, false);
        CustomizeObjectLayer::onClose(sender);
    }

    void keyBackClicked() {
        forTargets(m_targetObject, m_targetObjects, false);
        CustomizeObjectLayer::keyBackClicked();
    }
};
