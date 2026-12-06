// cocos2d APIs: CCMenu, CCMoveTo/CCEaseOut actions, CCDrawNode, CCLabelBMFont. GD: CCMenuItemSpriteExtra.
#include "editor_bar.hpp"

#include "community_stats.hpp"
#include "nexmenu.hpp"
#include "ping_hud.hpp"
#include "presence_overlay.hpp"
#include "session_manager.hpp"
#include "toast.hpp"
#include "ui_common.hpp"
#include "ui_kit.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <optional>
#include <string>

using namespace geode::prelude;

namespace nexlevel::mod {

namespace {

constexpr float kPanelH = 34.f;
float panelWidth(bool inSession) { return inSession ? (kCollabFeatures ? 390.f : 330.f) : 190.f; }

// True if any popup (NexLevel's or GD's) is open over the editor.
bool popupOpen() {
    auto* scene = CCDirector::sharedDirector()->getRunningScene();
    if (!scene) return true;
    for (auto* child : CCArrayExt<CCNode*>(scene->getChildren())) {
        if (typeinfo_cast<FLAlertLayer*>(child)) return true;
    }
    return false;
}

void openMenu(NexMenu::Tab tab) {
    if (popupOpen()) return;
    if (auto* menu = NexMenu::create(true)) {
        menu->show();
        menu->openTab(tab);
    }
}

// Where this game is: green online, red offline, coloured by ping in a room.
enum class Status { Online, Offline, InRoom };
Status currentStatus() {
    if (SessionManager::get()->inSession()) return Status::InRoom;
    return relayReachable().value_or(true) ? Status::Online : Status::Offline;
}
std::optional<int> ownPing() {
    auto* sm = SessionManager::get();
    if (sm->role() != Role::Client) return std::nullopt;
    if (auto self = sm->selfId()) return sm->pingOf(*self);
    return std::nullopt;
}
ccColor3B statusColor(Status s) {
    if (s == Status::Offline) return kit::kDanger;
    if (auto ms = ownPing(); s == Status::InRoom && ms) return ui::pingColor(*ms);
    return kit::kGood;
}

// Screen box of a node (all of GD's editor buttons sit in unscaled, unrotated menus).
CCRect worldBox(CCNode* n) {
    const auto bb = n->boundingBox();
    auto* p = n->getParent();
    const auto a = p->convertToWorldSpace(bb.origin);
    const auto b = p->convertToWorldSpace({bb.getMaxX(), bb.getMaxY()});
    return {a.x, a.y, b.x - a.x, b.y - a.y};
}
void collectButtons(CCNode* n, int depth, CCNode* skip, std::vector<CCRect>& out) {
    if (!n || n == skip || depth > 5 || !n->isVisible()) return;
    if (auto* item = typeinfo_cast<CCMenuItem*>(n)) {
        // A pressed button is scaled up by GD's press animation: its box is not where it sits.
        if (n->getParent() && !item->isSelected()) out.push_back(worldBox(n));
        return;
    }
    for (auto* c : CCArrayExt<CCNode*>(n->getChildren())) collectButtons(c, depth + 1, skip, out);
}
// GD's row of round buttons at the top right (Grid, wrench, settings, pause), right to left.
std::vector<CCRect> topRightRow(EditorUI* ui, CCNode* skip) {
    const auto win = CCDirector::sharedDirector()->getWinSize();
    std::vector<CCRect> all;
    collectButtons(ui, 0, skip, all);
    std::vector<CCRect> row;
    const CCRect* pause = nullptr;
    for (const auto& r : all) {
        if (r.getMidY() < win.height * .75f || r.size.width < 8.f || r.size.width > 90.f) continue;
        if (!pause || r.getMaxX() > pause->getMaxX()) pause = &r;
    }
    if (!pause) return row;
    row.push_back(*pause);
    while (true) {
        const auto cur = row.back();
        const CCRect* next = nullptr;
        for (const auto& r : all) {
            if (std::abs(r.getMidY() - cur.getMidY()) > cur.size.height * .35f) continue;
            if (r.size.width < 8.f || r.size.width > 90.f || r.getMaxX() > cur.getMinX()) continue;
            if (cur.getMinX() - r.getMaxX() > std::max(cur.size.width, r.size.width) * 1.6f) continue;
            if (!next || r.getMaxX() > next->getMaxX()) next = &r;
        }
        if (!next || row.size() >= 8) break;
        row.push_back(*next);
    }
    return row;
}

class EditorBar : public CCNode {
public:
    static EditorBar* create(EditorUI* ui) {
        auto* ret = new EditorBar();
        ret->m_ui = ui;
        if (ret->init()) {
            ret->autorelease();
            return ret;
        }
        delete ret;
        return nullptr;
    }

    bool init() override {
        if (!CCNode::init()) return false;

        // Drop-down strip (built when opened), below the icon.
        m_panel = CCNode::create();
        m_panel->setVisible(false);
        this->addChild(m_panel, 0);

        m_iconMenu = CCMenu::create();
        m_iconMenu->setPosition({0.f, 0.f});
        this->addChild(m_iconMenu, 1);
        m_face = CCNode::create();
        m_face->setContentSize({28.f, 28.f});
        m_iconItem = CCMenuItemSpriteExtra::create(m_face, this, menu_selector(EditorBar::onIcon));
        m_iconMenu->addChild(m_iconItem);

        // "42 ms" left of the icon: coloured, GD's outlined font, no background.
        m_ping = CCLabelBMFont::create("", "bigFont.fnt");
        m_ping->setAnchorPoint({1.f, .5f});
        this->addChild(m_ping, 1);
        m_note = CCLabelBMFont::create("", "bigFont.fnt");
        m_note->setAnchorPoint({1.f, 1.f});
        m_note->setScale(.22f);
        this->addChild(m_note, 1);

        layout(true);
        return true;
    }

    void refreshBar(bool playtesting) {
        this->setVisible(!playtesting);
        if (playtesting && m_open) close(false);
        if (m_open && popupOpen()) close(false);  // a GD popup over the strip: it must not catch its touches
        // Placed once GD's buttons are found, then again only if the window size changes (re-measuring
        // every second made the icon jump while GD animated a button, e.g. Copy + Paste).
        ++m_frames;
        const auto win = CCDirector::sharedDirector()->getWinSize();
        if (win.width != m_layoutWin.width || win.height != m_layoutWin.height || (!m_found && m_frames % 30 == 0 && m_frames < 900) ||
            m_frames == 30 || m_frames == 120) {  // other mods may still move GD's buttons in the first frames
            layout(false);
        }

        auto* sm = SessionManager::get();
        const auto status = currentStatus();
        const auto color = statusColor(status);
        const std::string sig = std::to_string(static_cast<int>(status)) + "|" + std::to_string(color.r) + "," +
                                std::to_string(color.g) + "|" + std::to_string(sm->chatUnread()) + "|" + std::to_string(m_side);
        if (sig != m_sig) {
            m_sig = sig;
            drawIcon(color);
        }
        // Joined / left a room while the strip is open: close it (its buttons are rebuilt on the next open).
        if (m_open && sm->inSession() != m_panelInSession) close(true);
        if (m_open && m_statusLabel) {
            kit::setTextIfChanged(m_statusLabel, statusWord(status));
            m_statusLabel->setColor(color);
            if (m_statusDot) {
                m_statusDot->clear();
                kit::fillCircle(m_statusDot, {0.f, 0.f}, 2.6f, kit::rgba(color, 1.f));
            }
            if (m_detailLabel) kit::setTextIfChanged(m_detailLabel, detailText());
        }
        updatePing();
    }

private:
    EditorUI* m_ui = nullptr;
    CCMenu* m_iconMenu = nullptr;
    CCMenuItemSpriteExtra* m_iconItem = nullptr;
    CCNode* m_face = nullptr;
    CCLabelBMFont* m_ping = nullptr;
    CCLabelBMFont* m_note = nullptr;
    CCPoint m_iconPos{};
    float m_side = 0.f;
    int m_frames = 0;
    bool m_found = false;    // GD's top-right buttons were found (else a fixed fallback position)
    CCSize m_layoutWin{};    // window size the icon was placed for
    bool m_panelInSession = false;
    CCNode* m_panel = nullptr;
    CCLabelTTF* m_statusLabel = nullptr;
    CCLabelTTF* m_detailLabel = nullptr;
    CCDrawNode* m_statusDot = nullptr;
    bool m_open = false;
    std::string m_sig;

    // Left of GD's Grid button, a little bigger than it, as far from it as Grid is from the wrench.
    void layout(bool first) {
        const auto win = CCDirector::sharedDirector()->getWinSize();
        const auto row = topRightRow(m_ui, this);
        m_layoutWin = win;
        m_found = row.size() >= 2;
        CCPoint pos;
        float side;
        if (row.size() >= 2) {
            const auto& grid = row.back();
            const float gap = std::clamp(row[row.size() - 2].getMinX() - grid.getMaxX(), 2.f, 30.f);
            side = grid.size.height * 1.1f;
            pos = this->convertToNodeSpace({grid.getMinX() - gap - side / 2.f, grid.getMidY()});
        } else {  // not found: where Grid sits in GD 2.208
            side = win.width * .046f;
            pos = CCPoint(win.width * .8f, win.height - win.height * .0625f - 4.f);
        }
        side = std::clamp(side, 18.f, 40.f);
        if (!first && std::abs(side - m_side) < .5f && ccpDistance(pos, m_iconPos) < .5f) return;
        m_side = side;
        m_iconPos = pos;
        m_face->setContentSize({side, side});
        m_face->setAnchorPoint({.5f, .5f});
        m_face->setPosition({side / 2.f, side / 2.f});
        m_iconItem->setContentSize({side, side});
        m_iconItem->setPosition(pos);
        m_ping->setScale(side / 70.f);
        m_ping->setPosition({pos.x - side / 2.f - 4.f, pos.y});
        m_note->setPosition({pos.x + side / 2.f, pos.y - side / 2.f - 3.f});
        m_sig.clear();
        if (m_open) close(false);
    }

    void drawIcon(ccColor3B dot) {
        m_face->removeAllChildren();
        const float s = m_side;
        auto* bg = kit::card({s, s}, s * .24f, kit::rgba(16, 14, 34, .96f), kit::rgba(kit::kViolet, 1.f), std::max(1.f, s * .045f));
        bg->setPosition({s / 2.f, s / 2.f});
        m_face->addChild(bg);
        if (auto* logo = CCSprite::create((std::string(GEODE_MOD_ID) + "/icon_nex.png").c_str()); logo && logo->getContentSize().width > 0.f) {
            logo->setScale(s * .74f / logo->getContentSize().width);
            logo->setPosition({s / 2.f, s / 2.f});
            m_face->addChild(logo);
        } else {
            auto* n = kit::text("N", s * .5f, kit::kText, 1);
            n->setPosition({s / 2.f, s / 2.f});
            m_face->addChild(n);
        }
        auto* marks = CCDrawNode::create();
        const float r = s * .13f;
        kit::fillCircle(marks, {s - r * .55f, s - r * .55f}, r + 1.2f, kit::rgba(16, 14, 34, 1.f));  // dark ring
        kit::fillCircle(marks, {s - r * .55f, s - r * .55f}, r, kit::rgba(dot, 1.f));
        m_face->addChild(marks);
        if (const auto unread = SessionManager::get()->chatUnread(); unread > 0) {  // unread chat messages
            auto* badge = CCDrawNode::create();
            const CCPoint at{s - r * .55f, r * .55f};
            kit::fillCircle(badge, at, r * 1.25f, kit::rgba(196, 60, 255, 1.f));
            m_face->addChild(badge);
            auto* n = kit::text(unread > 9 ? "9+" : std::to_string(unread), r * 1.3f, {255, 255, 255}, 1);
            n->setPosition(at);
            m_face->addChild(n);
        }
    }

    void updatePing() {
        auto* sm = SessionManager::get();
        std::string text, note;
        ccColor3B color = kit::kMuted;
        if (sm->inSession() && Mod::get()->getSettingValue<bool>("show-ping")) {
            if (sm->role() == Role::Client) {
                if (auto ms = ownPing()) {
                    text = std::to_string(*ms) + " ms";
                    color = ui::pingColor(*ms);
                } else {
                    text = "... ms";
                }
            }
        }
        if (sm->inSession()) {
            if (auto self = sm->selfId(); self && sm->isViewOnly(*self)) note = "View only";
            if (const auto creator = selectionCreator(); creator != 0) {
                note += (note.empty() ? "" : "  -  ") + ("Placed by " + sm->peerName(creator));
            }
        }
        if (m_ping->getString() != text) m_ping->setString(text.c_str());
        m_ping->setColor(color);
        m_ping->setVisible(!text.empty());
        if (m_note->getString() != note) m_note->setString(note.c_str());
        m_note->setVisible(!note.empty() && !m_open);
    }

    static std::string statusWord(Status s) {
        switch (s) {
            case Status::Online: return "ONLINE";
            case Status::Offline: return "OFFLINE";
            case Status::InRoom: return "IN ROOM";
        }
        return "";
    }

    static std::string detailText() {
        auto* sm = SessionManager::get();
        if (!sm->inSession()) return relayReachable().value_or(true) ? "Not in a room" : "Can't reach the server";
        const auto n = sm->playerCount();
        std::string s = sm->role() == Role::Host ? "Hosting" : sm->peerName(session::SessionHost::kHostPeer) + "'s room";
        s += "  -  " + std::to_string(n + 1) + (n == 0 ? " player" : " players");
        if (auto ms = ownPing()) s += "  -  " + std::to_string(*ms) + " ms";
        return s;
    }

    void addPanelButton(CCMenu* menu, const std::string& caption, kit::Style style, SEL_MenuHandler sel, float x, int tag = 0) {
        auto* b = kit::button(caption, {54.f, 18.f}, style, this, sel, 7.f);
        b->setTag(tag);
        b->setPosition({x, 0.f});
        menu->addChild(b);
    }

    // Only called from open(), i.e. from the icon's own button (never while a strip button is pressed).
    void buildPanel() {
        m_panel->removeAllChildren();
        auto* sm = SessionManager::get();
        m_panelInSession = sm->inSession();
        const float w = panelWidth(m_panelInSession);
        auto* card = kit::card({w, kPanelH}, 9.f, kit::rgba(16, 14, 34, .95f), kit::rgba(kit::kViolet, 1.f), .9f);
        m_panel->addChild(card);
        const auto status = currentStatus();
        const auto color = statusColor(status);
        const float left = -w / 2.f + 12.f;
        m_statusDot = CCDrawNode::create();
        m_statusDot->setPosition({left, 5.f});
        kit::fillCircle(m_statusDot, {0.f, 0.f}, 2.6f, kit::rgba(color, 1.f));
        m_panel->addChild(m_statusDot);
        m_statusLabel = kit::text(statusWord(status), 7.f, color, 1);
        m_statusLabel->setAnchorPoint({0.f, .5f});
        m_statusLabel->setPosition({left + 6.f, 5.f});
        m_panel->addChild(m_statusLabel);
        m_detailLabel = kit::text(detailText(), 6.f, kit::kMuted, 0);
        m_detailLabel->setAnchorPoint({0.f, .5f});
        m_detailLabel->setPosition({left - 3.f, -6.f});
        const float maxW = m_panelInSession ? (kCollabFeatures ? 92.f : 120.f) : 100.f;  // the Lock button needs the room
        if (m_detailLabel->getContentSize().width > maxW) m_detailLabel->setScale(maxW / m_detailLabel->getContentSize().width);
        m_panel->addChild(m_detailLabel);
        auto* menu = CCMenu::create();
        menu->setPosition({0.f, 0.f});
        m_panel->addChild(menu);
        menu->setTouchPriority(-510);  // GD's own buttons lie under the strip: it gets the touch first
        const float right = w / 2.f - 32.f;
        if (!sm->inSession()) {  // joining is done from the main menu (it needs the level download)
            addPanelButton(menu, "Host", kit::Style::Primary, menu_selector(EditorBar::onMenu), right);
            return;
        }
        if (auto self = sm->selfId(); kCollabFeatures && self && !sm->isViewOnly(*self)) {
            addPanelButton(menu, "Lock", kit::Style::Ghost, menu_selector(EditorBar::onLock), right - 232.f);
        }
        addPanelButton(menu, "Look here", kit::Style::Secondary, menu_selector(EditorBar::onLookHere), right - 174.f);
        addPanelButton(menu, "Players", kit::Style::Secondary, menu_selector(EditorBar::onPlayers), right - 116.f);
        addPanelButton(menu, "Chat", kit::Style::Secondary, menu_selector(EditorBar::onChat), right - 58.f);
        addPanelButton(menu, "Menu", kit::Style::Primary, menu_selector(EditorBar::onMenu), right);
    }

    // The strip hangs under the icon, its right end lined up with the icon's (kept on screen).
    CCPoint panelPos(float dy) const {
        const auto win = CCDirector::sharedDirector()->getWinSize();
        const float w = panelWidth(m_panelInSession);
        const float x = std::clamp(m_iconPos.x + m_side / 2.f - w / 2.f, w / 2.f + 6.f, win.width - w / 2.f - 6.f);
        return {x, m_iconPos.y - m_side / 2.f - kPanelH / 2.f - 5.f + dy};
    }

    void open() {
        m_open = true;
        buildPanel();
        m_panel->setVisible(true);
        m_panel->stopAllActions();
        m_panel->setPosition(panelPos(8.f));
        m_panel->runAction(CCEaseOut::create(CCMoveTo::create(.14f, panelPos(0.f)), 2.f));
        m_sig.clear();
    }

    void close(bool animate) {
        m_open = false;
        m_panel->stopAllActions();
        if (animate) {
            m_panel->runAction(CCSequence::create(CCEaseIn::create(CCMoveTo::create(.1f, panelPos(8.f)), 2.f), CCHide::create(), nullptr));
        } else {
            m_panel->setVisible(false);
        }
        m_sig.clear();
    }

    void onIcon(CCObject*) {
        if (m_open) close(true);
        else open();
    }
    void onMenu(CCObject*) {
        close(true);
        openMenu(NexMenu::Tab::Room);
    }
    void onPlayers(CCObject*) {
        close(true);
        openMenu(NexMenu::Tab::Players);
    }
    void onChat(CCObject*) {
        close(true);
        openMenu(NexMenu::Tab::Chat);
    }
    void onLookHere(CCObject*) {
        close(true);
        SessionManager::get()->sendMarker();
    }
    // Locks the selected objects (or unlocks them if they are all already locked by this player).
    void onLock(CCObject*) {
        close(true);
        auto* sm = SessionManager::get();
        const auto ids = selectedNetIds();
        if (ids.empty()) {
            toast("Lock", "Select the objects to lock first", ToastKind::Info);
            return;
        }
        const auto self = sm->selfId();
        bool allMine = true, someoneElse = false;
        for (auto id : ids) {
            auto owner = sm->lockOwner(id);
            allMine = allMine && owner && owner == self;
            someoneElse = someoneElse || (owner && owner != self);
        }
        if (someoneElse && !sm->hosting()) {
            toast("Lock", "Some of these are locked by someone else", ToastKind::Warning);
            return;
        }
        sm->lockObjects(ids, !allMine);
        toast(allMine ? "Unlocked" : "Locked",
              std::to_string(ids.size()) + (ids.size() == 1 ? " object" : " objects") + (allMine ? " - everyone can edit again" : " - only you can edit them"),
              ToastKind::Success);
    }
};

} // namespace

void updateEditorBar(EditorUI* ui, bool playtesting) {
    if (!ui) return;
    auto* bar = typeinfo_cast<EditorBar*>(ui->getChildByID("editor-bar"_spr));
    if (!bar) {
        bar = EditorBar::create(ui);
        if (!bar) return;
        bar->setID("editor-bar"_spr);
        ui->addChild(bar, 1002);
    }
    bar->refreshBar(playtesting);
}

bool editorBarKey(enumKeyCodes key) {
    auto setting = Mod::get()->getSettingValue<std::string>("chat-key");
    if (setting.empty()) return false;
    const char letter = static_cast<char>(std::toupper(static_cast<unsigned char>(setting[0])));
    if (letter < 'A' || letter > 'Z' || static_cast<int>(key) != static_cast<int>(letter)) return false;
    if (auto* kb = CCKeyboardDispatcher::get(); kb && (kb->getControlKeyPressed() || kb->getAltKeyPressed() || kb->getShiftKeyPressed())) {
        return false;  // Ctrl/Alt/Shift + letter stay GD's shortcuts
    }
    auto* sm = SessionManager::get();
    if (!sm->inSession()) return false;  // the key does what it normally does outside a room
    openMenu(NexMenu::Tab::Chat);
    return true;
}

} // namespace nexlevel::mod
