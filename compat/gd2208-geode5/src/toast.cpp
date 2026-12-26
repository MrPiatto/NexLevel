// cocos2d APIs: CCLabelTTF (wrapped text), CCDrawNode, CCMenu, CCLayerColor, CCMoveTo/CCSequence actions.
// Geode: OverlayManager (a node drawn above every scene), queueInMainThread.
// GD (bindings 2.2091): FMODAudioEngine::playEffect(path, speed, unknown, volume).
#include "toast.hpp"
#include "community_client.hpp"
#include "hosting_badge.hpp"

#include "session_manager.hpp"

#include "ui_kit.hpp"

#include <Geode/ui/OverlayManager.hpp>

#include <algorithm>
#include <deque>
#include <vector>

using namespace geode::prelude;

namespace nexlevel::mod {

namespace {

constexpr float kWidth = 186.f;
constexpr float kMargin = 6.f;
constexpr float kGap = 4.f;
constexpr float kTextX = 31.f;
constexpr std::size_t kMaxShown = 4;
constexpr std::size_t kMaxKept = 40;
constexpr float kStay = 5.f;
constexpr float kStayWithButtons = 12.f;

ccColor3B accentFor(ToastKind kind) {
    switch (kind) {
        case ToastKind::Success: return kit::kGood;
        case ToastKind::Warning: return kit::kWarn;
        case ToastKind::Error: return kit::kDanger;
        case ToastKind::Chat: return kit::kViolet;
        case ToastKind::Info: break;
    }
    return kit::kTeal;
}

const char* iconFor(ToastKind kind) {
    switch (kind) {
        case ToastKind::Success: return "check";
        case ToastKind::Warning: return "warning";
        case ToastKind::Error: return "error";
        case ToastKind::Chat: return "chat";
        case ToastKind::Info: break;
    }
    return "info";
}

const char* soundFor(ToastKind kind) {
    switch (kind) {
        case ToastKind::Warning:
        case ToastKind::Error: return "chestClick.ogg";
        default: return "counter003.ogg";
    }
}

// Cuts at a whole UTF-8 character.
std::string cut(std::string s, std::size_t max) {
    if (s.size() <= max) return s;
    std::size_t n = max - 3;
    while (n > 0 && (static_cast<unsigned char>(s[n]) & 0xC0) == 0x80) --n;
    return s.substr(0, n) + "...";
}

// The cards' buttons are above everything, popups included: they get the touch first.
class ToastMenu : public CCMenu {
public:
    static ToastMenu* create() {
        auto* ret = new ToastMenu();
        if (ret->init()) {
            ret->autorelease();
            return ret;
        }
        delete ret;
        return nullptr;
    }
    void registerWithTouchDispatcher() override {
        CCDirector::sharedDirector()->getTouchDispatcher()->addTargetedDelegate(this, -100000, true);
    }
};

class ToastCard : public CCNode {
public:
    static ToastCard* create(Toast t, std::function<void(ToastCard*)> close) {
        auto* ret = new ToastCard();
        ret->m_toast = std::move(t);
        ret->m_close = std::move(close);
        if (ret->init()) {
            ret->autorelease();
            return ret;
        }
        delete ret;
        return nullptr;
    }

    // The time left goes down. True: time to go.
    bool step(float dt) {
        m_left -= std::min(dt, .1f);  // a long loading frame doesn't eat it
        if (m_bar) m_bar->setScaleX(std::clamp(m_left / m_total, 0.f, 1.f));
        return m_left <= 0.f;
    }

private:
    Toast m_toast;
    std::function<void(ToastCard*)> m_close;
    float m_total = kStay, m_left = kStay;
    CCLayerColor* m_bar = nullptr;

    bool init() override {
        if (!CCNode::init()) return false;
        const auto accent = accentFor(m_toast.kind);
        const float textW = kWidth - kTextX - 10.f;
        auto* title = kit::text(cut(m_toast.title, 90), 8.f, kit::kText, 1);
        if (title->getContentSize().width > textW) title->setScale(textW / title->getContentSize().width);
        const float titleH = title->getContentSize().height * title->getScale();
        CCLabelTTF* body = nullptr;
        float textH = titleH;
        if (!m_toast.text.empty()) {
            // long texts are cut so the card never grows off screen
            body = kit::wrappedText(cut(m_toast.text, 180), 6.5f, textW, kit::kMuted);
            textH += body->getContentSize().height + 1.f;
        }
        const bool buttons = !m_toast.actions.empty();
        m_total = m_left = buttons ? kStayWithButtons : kStay;
        const float h = std::max(29.f, textH + 13.f) + (buttons ? 18.f : 0.f);
        setContentSize({kWidth, h});

        auto* bg = kit::toastBackground({kWidth, h});
        bg->setPosition({kWidth / 2.f, h / 2.f});
        addChild(bg);
        auto* edge = kit::pill({2.4f, h - 10.f}, kit::rgba(accent), kit::rgba(accent), 0.f);
        edge->setPosition({4.4f, h / 2.f + .5f});
        addChild(edge);

        const CCPoint faceAt{19.f, h - 15.f};
        CCNode* face = m_toast.face ? m_toast.face() : nullptr;
        if (face) {
            face->setAnchorPoint({.5f, .5f});
            face->setPosition(faceAt);
            addChild(face);
        } else {
            auto* box = kit::card({17.f, 17.f}, 5.f, kit::rgba(accent, .16f), kit::rgba(accent, .0f), 0.f);
            box->setPosition(faceAt);
            addChild(box);
            if (auto* ic = kit::icon(iconFor(m_toast.kind), 10.f, accent)) {
                ic->setPosition(faceAt);
                addChild(ic);
            }
        }

        // one line only: level with the picture
        const float top = body || buttons ? h - 5.5f : h / 2.f + titleH / 2.f + .5f;
        title->setAnchorPoint({0.f, 1.f});
        title->setPosition({kTextX, top});
        addChild(title);
        if (body) {
            body->setAnchorPoint({0.f, 1.f});
            body->setPosition({kTextX, top - titleH - 1.f});
            addChild(body);
        }
        if (buttons) {
            auto* menu = ToastMenu::create();
            menu->setPosition({0.f, 0.f});
            addChild(menu, 2);
            float x = kTextX;
            for (std::size_t i = 0; i < m_toast.actions.size() && i < 2; ++i) {
                auto* b = kit::button(m_toast.actions[i].caption, {50.f, 14.f}, i > 0 ? kit::Style::Secondary : m_toast.kind == ToastKind::Chat ? kit::Style::Primary : kit::Style::Good,
                                      this, menu_selector(ToastCard::onAction), 6.8f);
                b->setTag(static_cast<int>(i));
                b->setPosition({x + 25.f, 13.5f});
                menu->addChild(b);
                x += 54.f;
            }
        }
        m_bar = CCLayerColor::create({accent.r, accent.g, accent.b, 230}, kWidth - 18.f, 1.3f);
        m_bar->ignoreAnchorPointForPosition(false);
        m_bar->setAnchorPoint({0.f, 0.f});
        m_bar->setPosition({9.f, 2.f});
        addChild(m_bar, 1);
        return true;
    }

    void onAction(CCObject* sender) {
        const auto i = static_cast<std::size_t>(static_cast<CCNode*>(sender)->getTag());
        if (i >= m_toast.actions.size() || !m_close) return;
        auto run = m_toast.actions[i].run;
        auto close = std::exchange(m_close, nullptr);  // one answer per card
        close(this);
        if (run) geode::queueInMainThread(run);  // not from inside the touch: it may open a popup or change scene
    }
};

// Holds the cards; lives in the OverlayManager so it stays on screen when the scene changes.
class ToastStack : public CCNode {
public:
    static ToastStack* get() {
        auto* overlay = OverlayManager::get();
        if (!overlay) return nullptr;
        if (auto* existing = typeinfo_cast<ToastStack*>(overlay->getChildByID("toasts"_spr))) return existing;
        auto* stack = new ToastStack();
        if (!stack->init()) {
            delete stack;
            return nullptr;
        }
        stack->autorelease();
        stack->setID("toasts"_spr);
        overlay->addChild(stack, 1000);
        stack->schedule(schedule_selector(ToastStack::step), 0.f);
        return stack;
    }

    void push(Toast t, bool sound) {
        const auto win = CCDirector::sharedDirector()->getWinSize();
        const auto kind = t.kind;
        auto* card = ToastCard::create(std::move(t), [this](ToastCard* c) { dismiss(c); });
        if (!card) return;
        this->addChild(card);
        m_cards.insert(m_cards.begin(), card);
        while (m_cards.size() > kMaxShown) {
            m_cards.back()->removeFromParent();
            m_cards.pop_back();
        }
        card->setPosition({win.width + 4.f, win.height - kMargin - m_space - card->getContentSize().height});
        layout();

        if (sound && Mod::get()->getSettingValue<bool>("toast-sound")) {
            if (auto* audio = FMODAudioEngine::sharedEngine()) audio->playEffect(soundFor(kind), 1.f, 0.f, .45f);
        }
    }

private:
    std::vector<ToastCard*> m_cards;  // newest first; owned as children
    float m_space = 0.f;              // taken by the Hosting card, above them

    void step(float dt) {
        setVisible(!playingQuietly());  // cards already up when a level starts wait too
        if (!isVisible()) return;
        if (const float space = hostingCardSpace(); space != m_space) {
            m_space = space;
            layout();
        }
        std::vector<ToastCard*> gone;
        for (auto* c : m_cards) {
            if (c->step(dt)) gone.push_back(c);
        }
        for (auto* c : gone) dismiss(c);
    }

    void layout() {
        const auto win = CCDirector::sharedDirector()->getWinSize();
        float y = win.height - kMargin - m_space;
        for (auto* card : m_cards) {
            const auto size = card->getContentSize();
            card->stopActionByTag(7);
            auto* move = CCEaseOut::create(CCMoveTo::create(.18f, {win.width - kMargin - size.width, y - size.height}), 2.f);
            move->setTag(7);
            card->runAction(move);
            y -= size.height + kGap;
        }
    }

    void dismiss(ToastCard* card) {
        auto it = std::find(m_cards.begin(), m_cards.end(), card);
        if (it == m_cards.end()) return;
        m_cards.erase(it);
        const auto win = CCDirector::sharedDirector()->getWinSize();
        card->stopActionByTag(7);
        card->runAction(CCSequence::create(CCEaseIn::create(CCMoveTo::create(.18f, {win.width + 4.f, card->getPositionY()}), 2.f),
                                           CCCallFunc::create(card, callfunc_selector(CCNode::removeFromParent)), nullptr));
        layout();
    }
};

std::deque<Toast> g_kept;  // arrived while playing (main thread only)

void keep(Toast t) {
    if (t.stale) return;
    // Several messages from the same person: only the last one, with how many.
    if (t.kind == ToastKind::Chat) {
        std::erase_if(g_kept, [&](Toast const& k) { return k.kind == ToastKind::Chat && k.title == t.title; });
    }
    g_kept.push_back(std::move(t));
    if (g_kept.size() > kMaxKept) g_kept.pop_front();
}

} // namespace

bool playingQuietly() {
    if (!Mod::get()->getSettingValue<bool>("quiet-playing")) return false;
    if (PlayLayer::get()) return true;
    auto* editor = LevelEditorLayer::get();
    return editor && editor->m_playbackMode == PlaybackMode::Playing;
}

void toast(Toast t) {
    if (SessionManager::get()->quitting()) return;  // the game is closing: nothing to show
    log::info("NexLevel notice: {}{}{}", t.title, t.text.empty() ? "" : " - ", t.text);
    // Next frame, and only with a running scene: notices can come while cocos2d tears a scene
    // down (e.g. quitting the game), where adding nodes is not safe.
    geode::queueInMainThread([t = std::move(t)]() mutable {
        if (!CCDirector::sharedDirector()->getRunningScene()) return;
        if (playingQuietly()) {
            keep(std::move(t));
            return;
        }
        if (auto* stack = ToastStack::get()) stack->push(std::move(t), true);
    });
}

void toast(const std::string& title, const std::string& text, ToastKind kind) {
    Toast t;
    t.title = title;
    t.text = text;
    t.kind = kind;
    toast(std::move(t));
}

void toastsTick() {
    if (g_kept.empty() || playingQuietly()) return;
    auto* scene = CCDirector::sharedDirector()->getRunningScene();
    if (!scene || typeinfo_cast<CCTransitionScene*>(scene)) return;
    auto* stack = ToastStack::get();
    if (!stack) return;
    auto kept = std::exchange(g_kept, {});
    // The newest ones, and how many more: they would push each other off the screen.
    const std::size_t shown = kept.size() <= kMaxShown ? kept.size() : kMaxShown - 1;
    if (kept.size() > shown) {
        Toast more;
        more.title = "While you were playing";
        more.text = std::to_string(kept.size() - shown) + " more notification(s)";
        stack->push(std::move(more), false);
    }
    for (std::size_t i = kept.size() - shown; i < kept.size(); ++i) stack->push(std::move(kept[i]), i + 1 == kept.size());
}

void playerToast(std::uint32_t account, const std::string& name, const std::string& title, const std::string& text, ToastKind kind, bool stale) {
    Toast t;
    t.title = title;
    t.text = text;
    t.kind = kind;
    t.stale = stale;
    t.face = [account, name] { return community::accountAvatar(account, name, kit::kViolet, 8.5f); };
    toast(std::move(t));
}

} // namespace nexlevel::mod
