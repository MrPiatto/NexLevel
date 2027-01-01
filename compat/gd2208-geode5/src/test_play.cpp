// Playing the room's level as a player (not the host): the editor makes way for the level, the room stays
// connected, and nothing is ever saved. Esc shows GD's pause with "Back to editor" and "Quit room".
// The level played is the player's temporary one (session_manager.cpp: prepareRoomLevel); GD's own "play" and
// "edit" steps do the scene changes, so music, timers and the player are cleaned up the way GD wants.
#include "session_manager.hpp"
#include "geode_compat.hpp"
#include "ui_kit.hpp"

#include <Geode/modify/PauseLayer.hpp>
#include <Geode/modify/PlayLayer.hpp>

#include <algorithm>

using namespace geode::prelude;

namespace nexlevel::mod {

bool SessionManager::startTestRun(EditorPauseLayer* pause) {
    auto* editor = pause ? pause->m_editorLayer : nullptr;
    if (!editor || !m_client || !m_editor || !saveLocked(editor->m_level) || m_testRun) return false;
    if (m_client->state() != session::ClientState::Joined || !view()) {
        notify("Wait until you're connected to the room", NotificationIcon::Warning);
        return false;
    }
    if (objectCount() == 0) {
        notify("There is nothing to play yet", NotificationIcon::Info);
        return false;
    }
    // From the editor: with the level's colours and settings, and this player's own start positions.
    if (!prepareRoomLevel(std::string(editor->getLevelString()))) {
        notify("Could not open the level", NotificationIcon::Error);
        return false;
    }
    if (editor->m_objectLayer) {  // the editor opens again where it was
        m_tempLevel->m_lastCameraPos = editor->m_objectLayer->getPosition();
        m_tempLevel->m_lastEditorZoom = editor->m_objectLayer->getScale();
    }
    if (editor->m_level != m_tempLevel) {  // joined from one of the player's own levels: that one is never touched
        m_tempLevel->retain();             // the editor holds its level
        m_editor->switchLevel(m_tempLevel);
        if (m_noSaveLevel) m_noSaveLevel->release();
        m_noSaveLevel = m_tempLevel;
        m_noSaveLevel->retain();
    }
    m_testRun = true;
    m_testLost = 0.f;
    log::info("NexLevel: playing the room's level");
    pause->playStep2();  // GD's "Save and Play" after the saving: music, then playStep3 opens the level
    return true;
}

void SessionManager::quitTestRun() { leave(); }  // enforceRoomExit closes the level on the next frame

void SessionManager::hideTestLevel() {
    if (testRun() && m_tempLevel && PlayLayer::get()) m_tempLevel->m_levelString = "";  // filled again before the editor opens
}

// The level didn't open, or the player ended up in a menu without the level or the editor.
void SessionManager::testRunTick(float dt) {
    if (!testRun()) return;
    auto* scene = CCDirector::sharedDirector()->getRunningScene();
    if (!scene || typeinfo_cast<CCTransitionScene*>(scene) || PlayLayer::get() || scene->getChildByType<GJGameLoadingLayer>(0)) {
        m_testLost = 0.f;
        return;
    }
    m_testLost += std::min(dt, .1f);  // a big level stops the game for seconds while it loads
    if (m_testLost < 3.f) return;
    m_testLost = 0.f;
    if (LevelEditorLayer::get()) m_testRun = false;
    else leave();
}

} // namespace nexlevel::mod

using nexlevel::mod::SessionManager;
namespace kit = nexlevel::mod::kit;

namespace {

bool testing() {
    auto* sm = SessionManager::get();
    auto* play = PlayLayer::get();
    return sm->testRun() && play && sm->isTestLevel(play->m_level);
}
bool g_goingBack = false;

bool showsSprite(CCNode* node, const char* frame, int depth = 0) {
    if (!node || depth > 4) return false;
    if (isSpriteFrameName(node, frame)) return true;
    if (auto* ch = node->getChildren()) {
        for (auto* c : CCArrayExt<CCNode*>(ch)) {
            if (showsSprite(c, frame, depth + 1)) return true;
        }
    }
    return false;
}
// The menu with GD's big Resume button.
CCMenu* findMainMenu(CCNode* node, CCNode*& resume, int depth = 0) {
    if (!node || depth > 4) return nullptr;
    auto* ch = node->getChildren();
    if (!ch) return nullptr;
    if (auto* menu = typeinfo_cast<CCMenu*>(node)) {
        for (auto* c : CCArrayExt<CCNode*>(ch)) {
            if (typeinfo_cast<CCMenuItem*>(c) && showsSprite(c, "GJ_playBtn2_001.png")) {
                resume = c;
                return menu;
            }
        }
        return nullptr;
    }
    for (auto* c : CCArrayExt<CCNode*>(ch)) {
        if (auto* found = findMainMenu(c, resume, depth + 1)) return found;
    }
    return nullptr;
}

} // namespace

class $modify(NLTestPauseLayer, PauseLayer) {
    void customSetup() {
        PauseLayer::customSetup();
        if (!testing() || g_goingBack) return;
        const auto win = CCDirector::sharedDirector()->getWinSize();
        CCPoint at{win.width / 2.f, win.height / 2.f - 10.f};
        CCNode* resume = nullptr;
        CCNode* to = this;
        int z = 10;
        if (auto* menu = findMainMenu(this, resume)) {
            to = menu->getParent();
            z = menu->getZOrder() + 1;
            at.y = to->convertToNodeSpace(menu->convertToWorldSpace(resume->getPosition())).y;
            for (auto* c : CCArrayExt<CCNode*>(menu->getChildren())) {
                c->setVisible(false);
                if (auto* item = typeinfo_cast<CCMenuItem*>(c)) item->setEnabled(false);
            }
        }
        auto* row = CCMenu::create();
        row->setPosition({0.f, 0.f});
        row->setID("test-run-menu"_spr);
        to->addChild(row, z);
        struct B {
            const char* sprite;
            const char* text;
            SEL_MenuHandler sel;
            float size;
        };
        const B buttons[] = {{"GJ_editBtn_001.png", "Back to editor", menu_selector(NLTestPauseLayer::onBackToEditor), 50.f},
                             {"GJ_replayBtn_001.png", "Restart", menu_selector(NLTestPauseLayer::onTestRestart), 50.f},
                             {"GJ_playBtn2_001.png", "Resume", menu_selector(NLTestPauseLayer::onTestResume), 68.f},
                             {"GJ_menuBtn_001.png", "Quit room", menu_selector(NLTestPauseLayer::onQuitRoom), 50.f}};
        for (int i = 0; i < 4; ++i) {
            auto const& b = buttons[i];
            const float x = at.x + (static_cast<float>(i) - 1.5f) * 92.f;
            CCNode* face = CCSprite::createWithSpriteFrameName(b.sprite);
            if (!face) face = ButtonSprite::create(b.text);
            const auto s = face->getContentSize();
            if (s.width > 0.f && s.height > 0.f) face->setScale(b.size / std::max(s.width, s.height));
            auto* item = CCMenuItemSpriteExtra::create(face, this, b.sel);
            item->setPosition({x, at.y});
            row->addChild(item);
            auto* label = CCLabelBMFont::create(b.text, "bigFont.fnt");
            label->setScale(std::min(.4f, 84.f / std::max(1.f, label->getContentSize().width)));
            label->setPosition({x, at.y - 46.f});
            to->addChild(label, z);
        }
        auto* note = kit::card({268.f, 18.f}, 8.f, kit::rgba(22, 14, 44, .95f), kit::rgba(kit::kViolet, 1.f), .8f);
        auto* text = kit::text("Nothing is saved here. The others keep building while you play", 7.f, kit::kText, 1);
        text->setPosition(note->getContentSize() / 2.f);
        note->addChild(text);
        note->setPosition({at.x, at.y - 70.f});
        to->addChild(note, z);
    }
    void onTestResume(CCObject* s) { PauseLayer::onResume(s); }
    void onTestRestart(CCObject* s) { PauseLayer::onRestart(s); }
    void onBackToEditor(CCObject*) {
        if (g_goingBack) return;
        g_goingBack = true;
        PauseLayer::goEdit();
        g_goingBack = false;
    }
    void onQuitRoom(CCObject*) { SessionManager::get()->quitTestRun(); }
    // GD's own ways out (a key, another mod's button): back to the editor, never to the level's page.
    void tryQuit(CCObject* s) {
        if (testing()) onBackToEditor(s);
        else PauseLayer::tryQuit(s);
    }
};

class $modify(NLTestPlayLayer, PlayLayer) {
    // Also from the "Level complete" screen.
    void onQuit() {
        if (!testing() || g_goingBack) {
            PlayLayer::onQuit();
            return;
        }
        g_goingBack = true;
        Ref<PauseLayer> pause = PauseLayer::create(false);
        if (pause) pause->goEdit();
        else PlayLayer::onQuit();
        g_goingBack = false;
    }
};
