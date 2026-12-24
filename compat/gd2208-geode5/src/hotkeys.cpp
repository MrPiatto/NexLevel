// The player's own keys: open NexLevel, Look here, room chat. They are Geode keybind settings, so any
// key or combination can be picked in the mod's settings (and Geode skips them while typing).
// Geode: listenForKeybindSettingPresses, KeybindSettingV3.
#include "editor_bar.hpp"
#include "nexmenu.hpp"
#include "session_manager.hpp"

#include <Geode/Geode.hpp>

using namespace geode::prelude;
using namespace nexlevel::mod;

namespace {

NexMenu* openNexMenu(CCNode* scene) {
    for (auto* child : CCArrayExt<CCNode*>(scene->getChildren())) {
        if (auto* menu = typeinfo_cast<NexMenu*>(child)) return menu;
    }
    return nullptr;
}
bool anyPopup(CCNode* scene) {
    for (auto* child : CCArrayExt<CCNode*>(scene->getChildren())) {
        if (typeinfo_cast<FLAlertLayer*>(child)) return true;
    }
    return false;
}

// The scene if keys may do something now: not between two scenes, not while a level is played.
CCScene* usableScene() {
    auto* scene = CCDirector::sharedDirector()->getRunningScene();
    if (!scene || typeinfo_cast<CCTransitionScene*>(scene) || PlayLayer::get() || pickingKey()) return nullptr;
    if (auto* editor = LevelEditorLayer::get(); editor && editor->m_playbackMode != PlaybackMode::Not) return nullptr;
    return scene;
}

bool onMenuKey() {
    auto* scene = usableScene();
    if (!scene) return false;
    if (auto* menu = openNexMenu(scene)) {
        menu->keyBackClicked();  // the same key closes it
        return true;
    }
    if (anyPopup(scene)) return false;
    if (LevelEditorLayer::get()) return editorOpenMenu(false);
    if (!scene->getChildByType<MenuLayer>(0)) return false;
    if (auto* menu = NexMenu::create(false)) menu->show();
    return true;
}
bool onLookKey() {
    auto* scene = usableScene();
    if (!scene || !LevelEditorLayer::get() || anyPopup(scene) || !SessionManager::get()->inSession()) return false;
    SessionManager::get()->sendMarker(true);
    return true;
}
bool onChatKey() {
    auto* scene = usableScene();
    if (!scene || !LevelEditorLayer::get() || anyPopup(scene) || !SessionManager::get()->inSession()) return false;
    return editorOpenMenu(true);
}

void listen(const char* setting, bool (*action)()) {
    // Not handled: the key does what it normally does.
    listenForKeybindSettingPresses(setting, [action](Keybind const&, bool down, bool repeat, double) {
        return down && !repeat && action() ? ListenerResult::Stop : ListenerResult::Propagate;
    });
}

} // namespace

$on_mod(Loaded) {
    listen("key-menu", &onMenuKey);
    listen("key-look", &onLookKey);
    listen("key-chat", &onChatKey);
}
