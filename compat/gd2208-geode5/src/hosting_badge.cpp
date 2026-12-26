// Geode: OverlayManager. GD: LevelEditorLayer::scene(level, noUI), CCTransitionFade.
#include "hosting_badge.hpp"

#include "community_client.hpp"
#include "nexmenu.hpp"
#include "quick_popup.hpp"
#include "session_manager.hpp"
#include "toast.hpp"
#include "ui_common.hpp"
#include "ui_kit.hpp"

#include <Geode/ui/OverlayManager.hpp>

#include <algorithm>
#include <string>
#include <vector>

using namespace geode::prelude;

namespace nexlevel::mod {

namespace {

constexpr float kW = 160.f, kMargin = 6.f, kPad = 7.f, kRow = 17.5f;
constexpr std::size_t kMaxRows = 4;

bool popupOpen(CCScene* scene) {
    for (auto* child : CCArrayExt<CCNode*>(scene->getChildren())) {
        if (child->isVisible() && typeinfo_cast<FLAlertLayer*>(child)) return true;
    }
    return false;
}
// Hosting, but not in the editor and not playing.
bool wanted() {
    auto* sm = SessionManager::get();
    if (!sm->hosting() || sm->quitting() || LevelEditorLayer::get() || PlayLayer::get()) return false;
    auto* scene = CCDirector::sharedDirector()->getRunningScene();
    return scene && !popupOpen(scene);
}

// Its buttons are above the scene: they get the touch first.
class HostingMenu : public CCMenu {
public:
    static HostingMenu* create() {
        auto* ret = new HostingMenu();
        if (ret->init()) {
            ret->autorelease();
            return ret;
        }
        delete ret;
        return nullptr;
    }
    void registerWithTouchDispatcher() override {
        CCDirector::sharedDirector()->getTouchDispatcher()->addTargetedDelegate(this, -99000, true);
    }
    // What isn't on a button stops here too: the game's buttons under the card must not be pressed.
    bool ccTouchBegan(CCTouch* touch, CCEvent* event) override {
        if (CCMenu::ccTouchBegan(touch, event)) {
            m_onButton = true;
            return true;
        }
        m_onButton = false;
        for (CCNode* n = this; n; n = n->getParent()) {
            if (!n->isVisible()) return false;
        }
        const auto at = convertTouchToNodeSpace(touch);
        const auto size = getParent()->getContentSize();
        return at.x >= 0.f && at.y >= 0.f && at.x <= size.width && at.y <= size.height;
    }
    void ccTouchMoved(CCTouch* touch, CCEvent* event) override {
        if (m_onButton) CCMenu::ccTouchMoved(touch, event);
    }
    void ccTouchEnded(CCTouch* touch, CCEvent* event) override {
        if (m_onButton) CCMenu::ccTouchEnded(touch, event);
    }
    void ccTouchCancelled(CCTouch* touch, CCEvent* event) override {
        if (m_onButton) CCMenu::ccTouchCancelled(touch, event);
    }

private:
    bool m_onButton = false;
};

class HostingCard : public CCNode {
public:
    static HostingCard* find() {
        auto* overlay = OverlayManager::get();
        return overlay ? typeinfo_cast<HostingCard*>(overlay->getChildByID("hosting-badge"_spr)) : nullptr;
    }
    static HostingCard* get() {
        if (auto* card = find()) return card;
        auto* overlay = OverlayManager::get();
        if (!overlay) return nullptr;
        auto* card = new HostingCard();
        card->init();
        card->autorelease();
        card->setID("hosting-badge"_spr);
        card->setAnchorPoint({1.f, 1.f});
        card->m_small = Mod::get()->getSavedValue<bool>("hosting-card-small", false);
        overlay->addChild(card, 990);  // under the notifications
        card->schedule(schedule_selector(HostingCard::step), 0.f);
        return card;
    }

    void refresh() {
        auto now = state();
        if (now != m_state) {
            m_state = std::move(now);
            build();
        }
        auto* sm = SessionManager::get();
        for (auto& [peer, label] : m_pings) {
            const auto ms = sm->pingOf(peer);
            kit::setTextIfChanged(label, ms ? std::to_string(*ms) + " ms" : "...");
            label->setColor(ms ? ui::pingColor(*ms) : kit::kMuted);
        }
    }

private:
    bool m_small = false;
    std::string m_state;
    std::vector<std::pair<sync::PeerId, CCLabelTTF*>> m_pings;
    CCMenu* m_menu = nullptr;

    void step(float) {  // every frame, so it goes at once when a level or a popup opens
        setVisible(wanted());
        const auto win = CCDirector::sharedDirector()->getWinSize();
        setPosition({win.width - kMargin, win.height - kMargin});
    }

    static std::string roomName() {
        auto name = SessionManager::roomName();
        if (name.empty()) {
            if (auto* level = SessionManager::get()->roomLevel()) name = std::string(level->m_levelName);
        }
        return name;
    }
    static std::string doing(session::PeerInfo const& p) {
        if (p.id == session::SessionHost::kHostPeer) return "Out of the editor";
        if (p.role == session::PeerRole::Spectator) return "Watching";
        return SessionManager::get()->isTesting(p.id) ? "Testing the level" : p.viewOnly ? "Watching (view only)" : "Editing";
    }
    // Everything the card shows except the pings: drawn again only when it changes.
    std::string state() const {
        auto* sm = SessionManager::get();
        std::string s = (m_small ? "s|" : "b|") + roomName() + "|" + sm->roomCode().value_or("") + "|" + std::to_string(sm->maxPlayers());
        for (auto const& p : sm->peers()) s += "|" + std::to_string(p.id) + p.name + std::to_string(static_cast<int>(p.role)) + doing(p);
        return s;
    }

    void text(const std::string& s, float size, float x, float y, ccColor3B c, int weight, float maxW, CCPoint anchor = {0.f, .5f}) {
        auto* l = kit::text(s, size, c, weight);
        l->setAnchorPoint(anchor);
        if (l->getContentSize().width > maxW) l->setScale(maxW / l->getContentSize().width);
        l->setPosition({x, y});
        addChild(l, 1);
    }
    void put(CCNode* n, float x, float y) {
        n->setAnchorPoint({.5f, .5f});
        n->setPosition({x, y});
        addChild(n, 1);
    }
    void button(CCMenuItemSpriteExtra* b, float x, float y) {
        b->setPosition({x, y});
        m_menu->addChild(b);
    }
    CCNode* face(session::PeerInfo const& p, float r) { return community::accountAvatar(p.accountId, p.name, ui::peerColor(p.id), r); }
    // Green, breathing: the room is open.
    void live(float x, float y) {
        auto* dot = CCDrawNode::create();
        kit::fillCircle(dot, {0.f, 0.f}, 2.7f, kit::rgba(kit::kGood));
        dot->setPosition({x, y});
        dot->runAction(CCRepeatForever::create(CCSequence::create(CCEaseSineInOut::create(CCScaleTo::create(.8f, .68f)),
                                                                  CCEaseSineInOut::create(CCScaleTo::create(.8f, 1.f)), nullptr)));
        addChild(dot, 1);
    }

    void build() {
        removeAllChildren();
        m_pings.clear();
        m_menu = HostingMenu::create();
        m_menu->setPosition({0.f, 0.f});
        if (m_small) buildSmall();
        else buildFull();
        addChild(m_menu, 3);
        if (auto* bg = kit::card(getContentSize(), m_small ? getContentSize().height / 2.f : 9.f, kit::rgba(16, 18, 38, .97f), kit::rgba(kit::kViolet, 1.f), 1.f)) {
            put(bg, getContentSize().width / 2.f, getContentSize().height / 2.f);
            bg->setZOrder(-1);
        }
    }

    void buildSmall() {
        const auto peers = SessionManager::get()->peers();
        const std::size_t shown = std::min<std::size_t>(peers.size(), 5);
        auto* title = kit::text("Hosting", 7.f, kit::kText, 1);
        auto* count = kit::text(std::to_string(peers.size()), 6.6f, kit::kText, 1);
        const float faces = static_cast<float>(shown) * 12.5f;
        const CCSize size{16.f + title->getContentSize().width + 6.f + faces + 3.f + count->getContentSize().width + 8.f, 19.f};
        setContentSize(size);
        live(9.f, size.height / 2.f);
        title->setAnchorPoint({0.f, .5f});
        title->setPosition({16.f, size.height / 2.f});
        addChild(title, 1);
        float x = 16.f + title->getContentSize().width + 6.f;
        for (std::size_t i = 0; i < shown; ++i, x += 12.5f) put(face(peers[i], 5.6f), x + 6.f, size.height / 2.f);
        count->setAnchorPoint({0.f, .5f});
        count->setPosition({x + 3.f, size.height / 2.f});
        addChild(count, 1);
        auto* area = CCNode::create();
        area->setContentSize(size);
        button(CCMenuItemSpriteExtra::create(area, this, menu_selector(HostingCard::onSize)), size.width / 2.f, size.height / 2.f);
    }

    void buildFull() {
        auto* sm = SessionManager::get();
        const auto peers = sm->peers();
        const std::size_t rows = peers.size() > kMaxRows ? kMaxRows - 1 : peers.size();
        const bool more = peers.size() > rows, alone = peers.size() < 2;
        const float h = 38.f + static_cast<float>(rows) * kRow + (more ? 16.f : 0.f) + (alone ? 11.f : 0.f) + 25.f;
        setContentSize({kW, h});
        const float right = kW - kPad;

        float y = h - 11.5f;
        live(kPad + 3.f, y);
        text("Hosting", 8.f, 16.f, y, kit::kText, 1, 40.f);
        text(roomName(), 6.6f, 52.f, y, kit::kMuted, 0, right - 15.f - 52.f);
        button(kit::button("-", {12.5f, 11.5f}, kit::Style::Ghost, this, menu_selector(HostingCard::onSize), 8.f), right - 6.f, y);

        y -= 15.f;
        if (auto* ic = kit::icon("players", 6.5f, kit::kMuted)) put(ic, kPad + 3.5f, y);
        // maxPlayers doesn't count the host
        text(std::to_string(peers.size()) + "/" + std::to_string(sm->maxPlayers() + 1), 6.f, kPad + 10.f, y, kit::kMuted, 0, 30.f);
        const auto code = sm->roomCode();
        if (code) button(kit::button("Copy", {25.f, 12.f}, kit::Style::Secondary, this, menu_selector(HostingCard::onCopy), 6.f), right - 12.5f, y);
        text(code ? *code : "Preparing the code...", 6.2f, code ? right - 29.f : right, y, code ? kit::kText : kit::kMuted, 1, 76.f, {1.f, .5f});
        y -= 9.f;
        auto* line = kit::pill({kW - kPad * 2.f, .8f}, kit::rgba(44, 48, 96, 1.f), ccColor4F{0, 0, 0, 0}, 0.f);
        put(line, kW / 2.f, y);

        y -= 2.5f;
        for (std::size_t i = 0; i < rows; ++i, y -= kRow) {
            auto const& p = peers[i];
            const float mid = y - kRow / 2.f;
            put(face(p, 6.4f), kPad + 6.4f, mid);
            const bool isHost = p.id == session::SessionHost::kHostPeer, coHost = p.role == session::PeerRole::CoHost, spectator = p.role == session::PeerRole::Spectator;
            auto* name = kit::text(p.name, 6.7f, kit::kText, 1);
            name->setAnchorPoint({0.f, .5f});
            if (name->getContentSize().width > 62.f) name->setScale(62.f / name->getContentSize().width);
            name->setPosition({24.f, mid + 3.8f});
            addChild(name, 1);
            auto* chip = kit::chip(isHost ? "Host" : coHost ? "Co-host" : spectator ? "Spectator" : "Player", isHost ? kit::kViolet : coHost ? kit::kTeal : spectator ? kit::kWarn : kit::kMuted, 4.4f);
            put(chip, 27.f + name->getContentSize().width * name->getScale() + chip->getContentSize().width / 2.f, mid + 3.8f);
            text(doing(p), 5.4f, 24.f, mid - 4.f, kit::kMuted, 0, 90.f);
            if (isHost) continue;
            auto* ping = kit::text("...", 5.6f, kit::kMuted, 1);
            ping->setAnchorPoint({1.f, .5f});
            ping->setPosition({right, mid});
            addChild(ping, 1);
            m_pings.push_back({p.id, ping});
        }
        if (more) {
            const float mid = y - 8.f;
            float x = kPad + 5.4f;
            for (std::size_t i = rows; i < peers.size() && i < rows + 3; ++i, x += 11.5f) put(face(peers[i], 5.2f), x, mid);
            auto* all = CCMenuItemSpriteExtra::create(kit::text("+" + std::to_string(peers.size() - rows) + " more - see all", 6.f, {200, 160, 255}, 1), this,
                                                      menu_selector(HostingCard::onAll));
            button(all, x + all->getContentSize().width / 2.f, mid);
            y -= 16.f;
        }
        if (alone) text("Nobody else yet - send them the code", 5.6f, kW / 2.f, y - 5.f, kit::kMuted, 0, kW - 20.f, {.5f, .5f});

        const float bw = (kW - kPad * 2.f - 5.f) / 2.f;
        button(kit::button("Editor", {bw, 15.f}, kit::Style::Primary, this, menu_selector(HostingCard::onEditor), 7.f), kPad + bw / 2.f, 14.f);
        button(kit::button("Close room", {bw, 15.f}, kit::Style::Danger, this, menu_selector(HostingCard::onCloseRoom), 7.f), right - bw / 2.f, 14.f);
    }

    // The buttons act on the next frame: they rebuild the card or change scene.
    void onSize(CCObject*) {
        Ref<HostingCard> self = this;
        queueInMainThread([self] {
            self->m_small = !self->m_small;
            Mod::get()->setSavedValue("hosting-card-small", self->m_small);
            self->refresh();
        });
    }
    void onCopy(CCObject*) {
        if (auto code = SessionManager::get()->roomCode()) {
            utils::clipboard::write(*code);
            toast("Room code copied", "", ToastKind::Success);
        }
    }
    void onAll(CCObject*) {
        queueInMainThread([] {
            if (!wanted()) return;
            if (auto* menu = NexMenu::create(false)) {
                menu->show();
                menu->openTab(NexMenu::Tab::Players);
            }
        });
    }
    void onEditor(CCObject*) {
        queueInMainThread([] {
            auto* level = SessionManager::get()->roomLevel();
            if (!wanted() || !level || typeinfo_cast<CCTransitionScene*>(CCDirector::sharedDirector()->getRunningScene())) return;
            CCDirector::sharedDirector()->replaceScene(CCTransitionFade::create(.3f, LevelEditorLayer::scene(level, false)));
        });
    }
    void onCloseRoom(CCObject*) {
        queueInMainThread([] {
            if (!wanted()) return;
            ui::quickPopup("Close room?", "Everyone in the room will be disconnected.", "Cancel", "Close", [](FLAlertLayer*, bool close) {
                if (close && SessionManager::get()->hosting()) SessionManager::get()->leave();
            });
        });
    }
};

} // namespace

void updateHostingBadge() {
    if (!wanted()) return;  // the card hides by itself
    if (auto* card = HostingCard::get()) card->refresh();
}

float hostingCardSpace() {
    auto* card = HostingCard::find();
    return card && card->isVisible() && wanted() ? card->getContentSize().height + 4.f : 0.f;
}

} // namespace nexlevel::mod
