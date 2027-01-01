// Geode: Popup. cocos2d: CCDrawNode (drawPolygon/drawDot), schedule.
// Plays SessionManager::timeline(): each object appears where it was placed, in the colour of the
// player who placed it, and disappears when deleted. The whole session lasts kPlaySeconds.
#include "timelapse.hpp"
#include "timelapse_video.hpp"

#include "session_manager.hpp"
#include "ui_common.hpp"
#include "ui_kit.hpp"

#include <algorithm>
#include <cstdio>
#include <unordered_map>

using namespace geode::prelude;

namespace nexlevel::mod {

namespace {

constexpr float kW = 440.f, kH = 270.f;
constexpr float kCanvasW = 400.f, kCanvasH = 170.f;
constexpr float kPlaySeconds = 15.f;
constexpr std::size_t kMaxDots = 15000;  // drawn per frame (more objects: every n-th one)

struct Dot {
    float x = 0, y = 0;
    sync::PeerId peer = 0;
};

class TimelapsePanel : public geode::Popup {
public:
    static TimelapsePanel* create() {
        auto* ret = new TimelapsePanel();
        if (ret->init()) {
            ret->autorelease();
            return ret;
        }
        delete ret;
        return nullptr;
    }

private:
    std::vector<SessionManager::TimelineEntry> m_entries;
    std::unordered_map<std::uint64_t, Dot> m_live;
    std::size_t m_next = 0;
    float m_clock = 0.f;  // playback time, 0..kPlaySeconds
    float m_span = 1.f;   // session seconds covered
    float m_minX = 0, m_minY = 0, m_scale = 1;
    bool m_playing = true;
    CCDrawNode* m_draw = nullptr;
    CCLabelTTF* m_time = nullptr;
    CCDrawNode* m_bar = nullptr;
    float m_redrawIn = 0.f;

    bool init() override {
        if (!Popup::init(kW, kH, "square02b_001.png", {0, 0, 80, 80})) return false;
        m_bgSprite->setVisible(false);
        if (m_closeBtn) m_closeBtn->setVisible(false);
        auto* panel = kit::card({kW, kH}, 14.f, kit::rgba(16, 18, 38, .97f), kit::rgba(kit::kViolet, 1.f), 1.f);
        m_mainLayer->addChildAtPosition(panel, Anchor::Center);
        panel->setZOrder(-10);
        m_mainLayer->addChildAtPosition(kit::text("Session timelapse", 13.f, kit::kText, 1), Anchor::Top, {0.f, -20.f});
        auto* sm = SessionManager::get();
        m_mainLayer->addChildAtPosition(
            kit::text(!sm->inSession() ? "Your last session" : sm->hosting() ? "Every change since the room opened" : "Every change since you joined", 7.f, kit::kMuted), Anchor::Top,
            {0.f, -36.f});
        auto* canvas = kit::card({kCanvasW + 10.f, kCanvasH + 10.f}, 8.f, kit::rgba(8, 9, 20, 1.f), kit::rgba(kit::kViolet, .3f), .6f);
        m_mainLayer->addChildAtPosition(canvas, Anchor::Center, {0.f, 4.f});
        m_draw = CCDrawNode::create();
        m_mainLayer->addChildAtPosition(m_draw, Anchor::Center, {-kCanvasW / 2.f, 4.f - kCanvasH / 2.f});
        m_bar = CCDrawNode::create();
        m_mainLayer->addChildAtPosition(m_bar, Anchor::Bottom, {-kCanvasW / 2.f, 46.f});
        m_time = kit::text("", 7.f, kit::kMuted);
        m_mainLayer->addChildAtPosition(m_time, Anchor::Bottom, {0.f, 36.f});

        m_entries = sessionTimeline();
        // Position-less ops (level settings, colour changes...) only matter for deletes.
        float minX = 1e9f, minY = 1e9f, maxX = -1e9f, maxY = -1e9f;
        for (const auto& e : m_entries) {
            if (!e.hasPos) continue;
            minX = std::min(minX, e.x);
            maxX = std::max(maxX, e.x);
            minY = std::min(minY, e.y);
            maxY = std::max(maxY, e.y);
        }
        if (m_entries.empty() || minX > maxX) {
            m_mainLayer->addChildAtPosition(kit::text("No changes yet - build something first", 9.f, kit::kMuted), Anchor::Center, {0.f, 4.f});
            m_playing = false;
        } else {
            const float w = std::max(60.f, maxX - minX), h = std::max(60.f, maxY - minY);
            m_scale = std::min(kCanvasW / w, kCanvasH / h);
            m_minX = minX - (kCanvasW / m_scale - (maxX - minX)) / 2.f;
            m_minY = minY - (kCanvasH / m_scale - (maxY - minY)) / 2.f;
            m_span = std::max(1.f, m_entries.back().t - m_entries.front().t);
        }
        const bool video = canExportTimelapse() && !m_entries.empty();
        auto* replay = kit::button("Replay", {80.f, 22.f}, kit::Style::Secondary, this, menu_selector(TimelapsePanel::onReplay), 8.5f);
        m_buttonMenu->addChildAtPosition(replay, Anchor::Bottom, {video ? -100.f : -50.f, 18.f});
        if (video) {
            m_buttonMenu->addChildAtPosition(kit::button("Export video", {96.f, 22.f}, kit::Style::Primary, this, menu_selector(TimelapsePanel::onExport), 8.5f, "play"),
                                             Anchor::Bottom, {0.f, 18.f});
        }
        auto* close = kit::button("Close", {80.f, 22.f}, video ? kit::Style::Secondary : kit::Style::Primary, this, menu_selector(TimelapsePanel::onDone), 8.5f);
        m_buttonMenu->addChildAtPosition(close, Anchor::Bottom, {video ? 100.f : 50.f, 18.f});
        this->schedule(schedule_selector(TimelapsePanel::step));
        return true;
    }

    void step(float dt) {
        if (!m_playing) return;
        m_clock = std::min(kPlaySeconds, m_clock + dt);
        const float sessionT = m_entries.front().t + m_clock / kPlaySeconds * m_span;
        bool changed = false;
        while (m_next < m_entries.size() && m_entries[m_next].t <= sessionT + 1e-3f) {
            const auto& e = m_entries[m_next++];
            changed = true;
            apply(e);
        }
        if (m_clock >= kPlaySeconds) {
            while (m_next < m_entries.size()) apply(m_entries[m_next++]), changed = true;
            m_playing = false;
        }
        m_redrawIn -= dt;
        if (changed && m_redrawIn <= 0.f) {
            m_redrawIn = .05f;
            redraw();
        }
        drawBar();
    }

    void apply(const SessionManager::TimelineEntry& e) {
        if (e.kind == static_cast<std::uint8_t>(sync::OpKind::Delete)) {
            m_live.erase(e.target);
        } else if (e.hasPos) {
            auto it = m_live.find(e.target);
            if (it == m_live.end()) m_live.emplace(e.target, Dot{e.x, e.y, e.peer});
            else it->second.x = e.x, it->second.y = e.y;  // moved: keeps the colour of who placed it
        }
    }

    void redraw() {
        m_draw->clear();
        const std::size_t every = std::max<std::size_t>(1, m_live.size() / kMaxDots + 1);
        std::size_t i = 0;
        const float r = std::clamp(m_scale * 12.f, .8f, 3.f);
        for (const auto& [_, d] : m_live) {
            if (i++ % every) continue;
            const auto c = ui::peerColor(d.peer);
            const float x = (d.x - m_minX) * m_scale, y = (d.y - m_minY) * m_scale;
            CCPoint v[4] = {{x - r, y - r}, {x + r, y - r}, {x + r, y + r}, {x - r, y + r}};
            m_draw->drawPolygon(v, 4, ccColor4F{c.r / 255.f, c.g / 255.f, c.b / 255.f, .9f}, 0.f, ccColor4F{0, 0, 0, 0});
        }
    }

    void drawBar() {
        m_bar->clear();
        const float p = m_clock / kPlaySeconds;
        CCPoint back[4] = {{0, 0}, {kCanvasW, 0}, {kCanvasW, 3}, {0, 3}};
        m_bar->drawPolygon(back, 4, kit::rgba(255, 255, 255, .12f), 0.f, ccColor4F{0, 0, 0, 0});
        CCPoint fill[4] = {{0, 0}, {kCanvasW * p, 0}, {kCanvasW * p, 3}, {0, 3}};
        m_bar->drawPolygon(fill, 4, kit::rgba(kit::kViolet, 1.f), 0.f, ccColor4F{0, 0, 0, 0});
        const int secs = static_cast<int>(p * m_span);
        char buf[64];
        std::snprintf(buf, sizeof buf, "%d:%02d  -  %zu objects", secs / 60, secs % 60, m_live.size());
        m_time->setString(buf);
    }

    void onReplay(CCObject*) {
        if (m_entries.empty()) return;
        m_live.clear();
        m_next = 0;
        m_clock = 0.f;
        m_playing = true;
        redraw();
    }
    void onExport(CCObject*) { showTimelapseExport(); }
    void onDone(CCObject*) { this->onClose(nullptr); }
};

} // namespace

void showTimelapse() {
    if (auto* panel = TimelapsePanel::create()) panel->show();
}

} // namespace nexlevel::mod
