// cocos2d APIs: CCLayer touch dispatcher, CCDrawNode::drawSegment. Everything is worked out from the time, so there
// is nothing to keep between frames. GD: FMODAudioEngine::playEffect.
#include "new_year.hpp"

#include "ui_kit.hpp"

#include <algorithm>
#include <cmath>
#include <ctime>

using namespace geode::prelude;

namespace nexlevel::mod {

namespace {

constexpr std::time_t kUntil = 1799409600;  // 8 January 2027, 12:00 UTC (as the 2027 frame)
constexpr float kOut = 6.9f, kOutFor = .5f, kLife = 1.9f;
constexpr int kSparks = 56;

struct Burst {
    float at, x, y, size;  // seconds, screen 0..1, points
    int color;
};
const Burst kBursts[] = {{.75f, .20f, .72f, 105.f, 0}, {1.05f, .82f, .76f, 112.f, 1}, {1.25f, .50f, .80f, 150.f, 2}, {1.9f, .33f, .50f, 80.f, 3},
                         {2.2f, .70f, .45f, 84.f, 0},  {2.75f, .12f, .50f, 96.f, 1},  {3.1f, .90f, .55f, 98.f, 2},   {3.55f, .42f, .84f, 120.f, 0},
                         {3.9f, .63f, .80f, 110.f, 3}, {4.5f, .22f, .78f, 118.f, 2},  {4.8f, .80f, .80f, 118.f, 0},  {5.3f, .08f, .72f, 90.f, 3},
                         {5.55f, .93f, .74f, 92.f, 1}, {5.9f, .50f, .86f, 140.f, 1},  {6.15f, .30f, .66f, 96.f, 0},  {6.35f, .71f, .66f, 96.f, 2}};
const ccColor3B kColors[] = {{255, 79, 180}, {61, 232, 212}, {255, 205, 80}, {176, 110, 255}};

float ease(float t) {
    t = std::clamp(t, 0.f, 1.f);
    return t * t * (3.f - 2.f * t);
}
float noise(int a, int b) {
    const double v = std::sin(a * 127.1 + b * 311.7) * 43758.5453;
    return static_cast<float>(v - std::floor(v));
}
// Light adds up: colours already multiplied by their strength.
ccColor4F light(ccColor3B c, float a) {
    a = std::clamp(a, 0.f, 1.f);
    return {c.r / 255.f * a, c.g / 255.f * a, c.b / 255.f * a, a};
}

class NewYear : public CCLayer {
public:
    static NewYear* create(CCNode* panel, std::function<void()> done) {
        auto* ret = new NewYear();
        ret->m_panel = panel;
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
    std::function<void()> m_done;
    float m_time = 0.f, m_end = kOut;
    CCSize m_win;
    CCLayerColor* m_sky = nullptr;
    CCDrawNode* m_lights = nullptr;
    CCSprite* m_title = nullptr;
    struct Line {
        CCLabelTTF* label;
        float at;
    };
    std::vector<Line> m_lines;

    bool init() override {
        if (!CCLayer::init() || !m_panel) return false;
        m_title = CCSprite::create("new_year.png"_spr);
        if (!m_title || m_title->getContentSize().width <= 0.f) return false;
        m_win = CCDirector::sharedDirector()->getWinSize();
        m_sky = CCLayerColor::create({7, 4, 24, 0}, m_win.width, m_win.height);
        addChild(m_sky);
        m_lights = CCDrawNode::create();
        m_lights->setBlendFunc({GL_ONE, GL_ONE});
        addChild(m_lights, 1);
        m_title->setPosition({m_win.width / 2.f, m_win.height * .58f});
        m_title->setVisible(false);
        addChild(m_title, 2);
        auto line = [&](const char* s, float size, ccColor3B c, int weight, float y, float at) {
            auto* l = kit::text(s, size, c, weight);
            l->setPosition({m_win.width / 2.f, y});
            l->setOpacity(0);
            addChild(l, 2);
            m_lines.push_back({l, at});
        };
        line("Thank you for building with NexLevel", 13.f, {255, 255, 255}, 1, m_win.height * .25f, 1.9f);
        line("Your 2027 frame is waiting in Edit profile", 8.5f, {255, 217, 120}, 0, m_win.height * .195f, 2.3f);
        line("Tap to continue", 7.f, {169, 163, 207}, 0, 20.f, 2.9f);
        m_panel->setVisible(false);
        setTouchEnabled(true);
        scheduleUpdate();
        return true;
    }

    void registerWithTouchDispatcher() override { CCDirector::sharedDirector()->getTouchDispatcher()->addTargetedDelegate(this, -90000, true); }
    bool ccTouchBegan(CCTouch*, CCEvent*) override {
        if (m_time > 1.f) m_end = std::min(m_end, m_time);  // not with the very tap that opened the menu
        return true;
    }

    CCPoint spark(Burst const& b, int i, int j, float t) const {
        const float angle = static_cast<float>(j) / kSparks * 6.2832f + noise(i, j) * .16f;
        const float reach = b.size * (j % 3 == 0 ? .55f : 1.f) * (.82f + noise(j, i) * .25f) * (1.f - std::exp(-2.6f * t));
        return {b.x * m_win.width + std::cos(angle) * reach, b.y * m_win.height + std::sin(angle) * reach - 26.f * t * t};
    }
    void drawLights(float t, float all) {
        m_lights->clear();
        for (int i = 0; i < static_cast<int>(std::size(kBursts)); ++i) {
            auto const& b = kBursts[i];
            const auto color = kColors[b.color];
            const float rise = (t - (b.at - .55f)) / .55f;
            if (rise > 0.f && rise < 1.f) {  // the rocket
                const float x = b.x * m_win.width;
                auto y = [&](float p) { return b.y * m_win.height * (1.f - (1.f - p) * (1.f - p)); };
                for (int s = 0; s < 6; ++s) {
                    const float f = static_cast<float>(s);
                    m_lights->drawSegment({x, y(std::max(0.f, rise - f * .05f))}, {x, y(std::max(0.f, rise - (f + 1.f) * .05f))}, 1.3f - f * .15f,
                                          light({255, 225, 170}, (.9f - f * .15f) * all));
                }
            }
            const float d = t - b.at;
            if (d < 0.f || d > kLife) continue;
            if (d < .25f) {  // the flash
                for (int k = 1; k <= 7; ++k) {
                    m_lights->drawDot({b.x * m_win.width, b.y * m_win.height}, b.size * .45f * static_cast<float>(k) / 7.f, light(color, .1f * (1.f - d / .25f) * all));
                }
            }
            const float fade = std::max(0.f, 1.f - std::pow(d / kLife, 2.2f)) * all;
            for (int j = 0; j < kSparks; ++j) {
                const float shine = fade * (d > 1.f ? .45f + .55f * noise(j, static_cast<int>(t * 16.f)) : 1.f);
                if (shine < .02f) continue;
                const auto c = j % 3 == 0 ? ccColor3B{255, 255, 255} : color;
                auto p = spark(b, i, j, d);
                for (int s = 1; s <= 5; ++s) {  // the tail
                    const float f = static_cast<float>(s);
                    const auto q = spark(b, i, j, std::max(0.f, d - f * .055f));
                    m_lights->drawSegment(q, p, 1.2f - f * .15f, light(c, shine * (1.f - f * .16f)));
                    p = q;
                }
            }
        }
    }

    void update(float dt) override {
        const float before = m_time;
        m_time += std::min(dt, .05f);
        const float t = m_time, out = ease((t - m_end) / kOutFor), all = ease(t / .35f) * (1.f - out);
        m_panel->setVisible(t >= m_end);
        m_sky->setOpacity(static_cast<GLubyte>(240.f * all));
        drawLights(t, all);
        const float in = t - 1.15f;
        m_title->setVisible(in > 0.f);
        if (in > 0.f) {
            const float p = ease(in / .28f);
            const float pop = (.55f + .45f * p) * (1.f + .07f * std::sin(std::min(1.f, in / .45f) * 3.1416f)) * (1.f + .012f * std::sin(t * 2.f));
            m_title->setScale(pop * std::min(300.f, m_win.width * .8f) / m_title->getContentSize().width);
            m_title->setOpacity(static_cast<GLubyte>(255.f * p * (1.f - out)));
        }
        for (auto& l : m_lines) l.label->setOpacity(static_cast<GLubyte>(255.f * ease((t - l.at) / .4f) * (1.f - out)));
        if (before <= 1.15f && t > 1.15f) {
            if (auto* audio = FMODAudioEngine::sharedEngine()) audio->playEffect("achievement_01.ogg", 1.f, 0.f, .5f);
        }
        if (t >= m_end + kOutFor) finish();
    }

    void finish() {
        if (!getParent()) return;
        Ref<NewYear> self = this;
        m_panel->setVisible(true);
        unscheduleUpdate();
        auto done = std::exchange(m_done, nullptr);
        queueInMainThread([self, done = std::move(done)] {
            const bool open = self->getParent() && self->getParent()->getParent();  // not closed with Esc meanwhile
            self->removeFromParent();
            if (open && done) done();
        });
    }
};

} // namespace

bool playNewYear(CCNode* popup, CCNode* panel, std::function<void()> done) {
    if (std::time(nullptr) >= kUntil || Mod::get()->getSavedValue<bool>("new-year-2027-seen", false)) return false;
    auto* layer = NewYear::create(panel, std::move(done));
    if (!layer) return false;
    Mod::get()->setSavedValue<bool>("new-year-2027-seen", true);
    popup->addChild(layer, 1000);
    return true;
}

} // namespace nexlevel::mod
