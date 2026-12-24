// cocos2d APIs: CCLayer touch dispatcher, CCSprite::setTextureRect, CCLayerGradient, CCRepeat/CCMoveBy.
#include "intro_anim.hpp"

#include "ui_kit.hpp"

#include <algorithm>
#include <cmath>

using namespace geode::prelude;

namespace nexlevel::mod {

namespace {

constexpr float kW = 460.f, kH = 290.f;
// Seconds: the old menu alone, the shake, the beam, the greeting, the end.
constexpr float kShakeAt = 1.3f, kBeamAt = 2.2f, kBeamFor = .75f, kTextAt = 3.05f, kEnd = 5.6f;

float ease(float t) {
    t = std::clamp(t, 0.f, 1.f);
    return t * t * (3.f - 2.f * t);
}

class MenuIntro : public CCLayer {
public:
    static MenuIntro* create(CCNode* panel, float scale, std::function<void()> done) {
        auto* ret = new MenuIntro();
        ret->m_panel = panel;
        ret->m_scale = scale;
        ret->m_done = std::move(done);
        if (ret->init()) {
            ret->autorelease();
            return ret;
        }
        delete ret;
        return nullptr;
    }

private:
    Ref<CCNode> m_panel;
    float m_scale = 1.f, m_time = 0.f;
    std::function<void()> m_done;
    CCNode* m_stage = nullptr;  // the menu's box, origin at its bottom left
    CCSprite* m_old = nullptr;
    CCSize m_oldSize;  // of the whole picture, in its own points
    CCNode* m_beam = nullptr;
    CCNode* m_hello = nullptr;
    std::vector<CCNode*> m_helloParts;

    bool init() override {
        if (!CCLayer::init()) return false;
        m_old = CCSprite::create((std::string(GEODE_MOD_ID) + "/old_menu.png").c_str());
        if (!m_old || m_old->getContentSize().width <= 0.f || !m_panel) return false;
        m_oldSize = m_old->getContentSize();
        m_stage = CCNode::create();
        m_stage->setContentSize({kW, kH});
        m_stage->setAnchorPoint({.5f, .5f});
        m_stage->setPosition(m_panel->getPosition());
        m_stage->setScale(m_scale);
        addChild(m_stage);

        // The picture keeps its right edge while the beam eats it from the left.
        m_old->setAnchorPoint({1.f, .5f});
        m_old->setPosition({kW, kH / 2.f});
        m_old->setScaleX(kW / m_oldSize.width);
        m_old->setScaleY(kH / m_oldSize.height);
        m_stage->addChild(m_old);

        m_beam = CCNode::create();
        const ccColor4B clear{165, 95, 255, 0}, violet{165, 95, 255, 235}, white{255, 240, 255, 255};
        auto strip = [this](ccColor4B a, ccColor4B b, float x, float w) {
            auto* g = CCLayerGradient::create(a, b, {1.f, 0.f});
            g->setContentSize({w, kH + 34.f});
            g->setPosition({x, -17.f});
            g->setBlendFunc({GL_SRC_ALPHA, GL_ONE});
            m_beam->addChild(g);
        };
        strip(clear, violet, -46.f, 46.f);
        strip(violet, clear, 0.f, 18.f);
        strip(white, white, -1.2f, 2.4f);
        m_beam->setVisible(false);
        m_stage->addChild(m_beam, 2);

        m_hello = CCNode::create();
        m_hello->setContentSize({300.f, 62.f});
        m_hello->setAnchorPoint({.5f, .5f});
        m_hello->setPosition({kW / 2.f, kH / 2.f - 8.f});
        auto* bg = kit::card({300.f, 62.f}, 16.f, kit::rgba(16, 18, 38, 1.f), kit::rgba(kit::kViolet, 1.f), 1.2f);
        bg->setPosition({150.f, 31.f});
        m_hello->addChild(bg);
        auto* title = kit::text("Welcome to NexLevel 2.1", 16.f, kit::kText, 1);
        title->setPosition({150.f, 40.f});
        m_hello->addChild(title);
        auto* text = kit::text("New look, friends, teams, private chats, Showcase, Forum", 7.5f, kit::kMuted);
        text->setPosition({150.f, 20.f});
        m_hello->addChild(text);
        m_hello->setVisible(false);
        m_stage->addChild(m_hello, 3);

        m_panel->setVisible(false);
        setTouchEnabled(true);
        scheduleUpdate();
        return true;
    }

    void registerWithTouchDispatcher() override { CCDirector::sharedDirector()->getTouchDispatcher()->addTargetedDelegate(this, -90000, true); }
    bool ccTouchBegan(CCTouch*, CCEvent*) override {
        if (m_time > .4f) finish();  // not with the very tap that opened the menu
        return true;
    }

    void update(float dt) override {
        m_time += std::min(dt, .05f);
        const float t = m_time;
        // The old menu: a small pop in, then a shake that grows.
        if (t < .25f) m_stage->setScale(m_scale * (.92f + .08f * ease(t / .25f)));
        else m_stage->setScale(m_scale);
        const CCPoint home = m_panel->getPosition();
        if (t > kShakeAt && t < kBeamAt + .15f) {
            const float power = 3.2f * ease((t - kShakeAt) / (kBeamAt - kShakeAt)) * m_scale;
            m_stage->setPosition({home.x + std::sin(t * 71.f) * power, home.y + std::sin(t * 53.f + 1.f) * power * .6f});
            m_old->setRotation(std::sin(t * 47.f) * .5f * power / 3.2f);
        } else {
            m_stage->setPosition(home);
            m_old->setRotation(0.f);
        }
        if (t >= kBeamAt) {
            m_panel->setVisible(true);
            const float gone = ease((t - kBeamAt) / kBeamFor);
            m_beam->setVisible(gone < 1.f);
            m_beam->setPositionX(kW * gone);
            m_old->setVisible(gone < 1.f);
            m_old->setTextureRect({m_oldSize.width * gone, 0.f, m_oldSize.width * (1.f - gone), m_oldSize.height});
        }
        if (t >= kTextAt) {
            m_hello->setVisible(true);
            const float in = std::clamp((t - kTextAt) / .3f, 0.f, 1.f), out = std::clamp((t - (kEnd - .2f)) / .2f, 0.f, 1.f);
            const float pop = 1.f + .06f * std::sin(in * 3.14159f);
            m_hello->setScale(std::max(.01f, ease(in) * pop * (1.f - ease(out))));
        }
        if (t >= kEnd) finish();
    }

    void finish() {
        if (!getParent()) return;
        Ref<MenuIntro> self = this;
        m_panel->setVisible(true);
        unscheduleUpdate();
        auto done = std::exchange(m_done, nullptr);
        queueInMainThread([self, done = std::move(done)] {
            // closed with Esc meanwhile: nothing to go on with
            const bool open = self->getParent() && self->getParent()->getParent();
            self->removeFromParent();
            if (open && done) done();
        });
    }
};

} // namespace

void playMenuIntro(CCNode* popup, CCNode* panel, float scale, std::function<void()> done) {
    if (auto* intro = MenuIntro::create(panel, scale, done)) popup->addChild(intro, 1000);
    else if (done) done();
}

} // namespace nexlevel::mod
