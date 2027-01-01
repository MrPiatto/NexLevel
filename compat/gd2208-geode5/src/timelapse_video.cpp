// The level builds itself again: objects appear in the order they were placed, while the camera follows who was
// building. Every frame is the real editor drawn into a picture (as in level_thumbs.cpp) with names and numbers
// on top, and goes to video_writer.cpp. Nothing in the level changes: objects are only hidden while it runs.
// GD: LevelEditorLayer (m_objectLayer, m_editorUI, m_drawGridLayer, updateVisibility), GameObject::setVisible.
#include "timelapse_video.hpp"

#include "geode_compat.hpp"
#include "quick_popup.hpp"
#include "session_manager.hpp"
#include "toast.hpp"
#include "ui_common.hpp"
#include "ui_kit.hpp"
#include "video_writer.hpp"

#include <nexlevel/core/sync/level_settings.hpp>
#include <nexlevel/core/sync/level_string.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <optional>
#include <unordered_map>

using namespace geode::prelude;

namespace nexlevel::mod {

namespace {

constexpr int kFps = 30;
constexpr float kMaxGap = 4.f;  // seconds without changes count as this much at most

struct Options {
    int shape = 0;  // vertical, wide, square
    int seconds = 15;
    bool names = true, counts = true, ending = true;
};
struct Size {
    int w, h;
};

// Everything a video needs, also when the room is over. Objects are found again by what and where they are.
struct Recording {
    struct Spot {
        std::int32_t id = 0;
        float x = 0.f, y = 0.f;  // as in the level string
    };
    bool own = false;  // this player hosted the room
    std::string title, level;  // level: compressed level string
    std::int32_t audioTrack = 0, songID = 0;
    std::string songIDs, sfxIDs;
    std::uint64_t objects = 0;
    std::vector<SessionManager::TimelineEntry> entries;
    std::unordered_map<std::uint64_t, Spot> spots;  // objects made in the session that are still there
    std::map<sync::PeerId, std::string> names;
};
using RecordingPtr = std::shared_ptr<const Recording>;

// The open room, now. nullptr: no room, or nothing in it yet.
RecordingPtr record() {
    auto* sm = SessionManager::get();
    const auto* room = sm->view();
    if (!room || sm->timeline().empty()) return nullptr;
    auto r = std::make_shared<Recording>();
    r->own = sm->hosting();
    r->entries = sm->timeline();
    r->objects = sm->objectCount();
    for (auto const& e : r->entries) {
        if (!r->names.contains(e.peer)) r->names[e.peer] = sm->peerName(e.peer);
        if (e.kind != static_cast<std::uint8_t>(sync::OpKind::Create) || !e.hasPos || r->spots.contains(e.target)) continue;
        sync::NetId id;
        id.value = e.target;
        const auto* state = room->find(id);
        if (!state) continue;  // deleted later
        auto number = [&](int key) {
            auto it = state->props.find(key);
            return it == state->props.end() ? 0.f : static_cast<float>(std::atof(std::string(it->second).c_str()));
        };
        r->spots[e.target] = {static_cast<std::int32_t>(number(1)), number(2), number(3)};
    }
    if (auto* level = sm->roomLevel(); r->own && level) {
        r->title = level->m_levelName;
        r->level = level->m_levelString;  // just saved
        r->audioTrack = level->m_audioTrack;
        r->songID = level->m_songID;
        r->songIDs = level->m_songIDs;
        r->sfxIDs = level->m_sfxIDs;
    } else {
        r->title = sm->peerName(session::SessionHost::kHostPeer) + "'s level";
        r->level = compat::compressLevel(sync::buildLevelString(*room, ""));
        if (const auto* settings = room->find(sync::kLevelSettingsId)) {
            auto song = sync::propsToLevelSettings(settings->props).song;
            r->audioTrack = song.audioTrack;
            r->songID = song.songID;
            r->songIDs = song.songIDs;
            r->sfxIDs = song.sfxIDs;
        }
    }
    return r;
}

// ---- the last session, on disk if it was this player's own room
std::filesystem::path lastFile() { return compat::stdPath(Mod::get()->getSaveDir()) / "last-session.bin"; }
constexpr char kMagic[8] = {'N', 'L', 'S', 'E', 'S', 'S', '0', '1'};

void saveRecording(Recording const& r) {
    std::error_code ec;
    const auto file = lastFile(), part = std::filesystem::path(file).concat(".part");
    {
        std::ofstream out(part, std::ios::binary);
        auto num = [&](auto v) { out.write(reinterpret_cast<const char*>(&v), sizeof v); };
        auto text = [&](std::string const& s) {
            num(static_cast<std::uint32_t>(s.size()));
            out.write(s.data(), static_cast<std::streamsize>(s.size()));
        };
        out.write(kMagic, sizeof kMagic);
        text(r.title);
        text(r.level);
        num(r.audioTrack);
        num(r.songID);
        text(r.songIDs);
        text(r.sfxIDs);
        num(r.objects);
        num(static_cast<std::uint32_t>(r.entries.size()));
        for (auto const& e : r.entries) {
            num(e.t);
            num(static_cast<std::uint32_t>(e.peer));
            num(static_cast<std::uint8_t>(e.kind));
            num(static_cast<std::uint8_t>(e.hasPos));
            num(e.x);
            num(e.y);
            num(static_cast<std::uint64_t>(e.target));
        }
        num(static_cast<std::uint32_t>(r.spots.size()));
        for (auto const& [target, s] : r.spots) {
            num(target);
            num(s.id);
            num(s.x);
            num(s.y);
        }
        num(static_cast<std::uint32_t>(r.names.size()));
        for (auto const& [peer, name] : r.names) {
            num(static_cast<std::uint32_t>(peer));
            text(name);
        }
        out.flush();
        if (!out) {
            log::warn("NexLevel: the last session couldn't be saved");
            out.close();
            std::filesystem::remove(part, ec);
            return;
        }
    }
    std::filesystem::rename(part, file, ec);
    if (ec) log::warn("NexLevel: the last session couldn't be saved ({})", ec.message());
}
RecordingPtr loadRecording() {
    std::ifstream in(lastFile(), std::ios::binary);
    if (!in) return nullptr;
    auto r = std::make_shared<Recording>();
    bool ok = true;
    auto num = [&](auto& v) {
        if (ok) ok = static_cast<bool>(in.read(reinterpret_cast<char*>(&v), sizeof v));
        return ok;
    };
    auto count = [&](std::uint32_t limit) -> std::uint32_t {
        std::uint32_t n = 0;
        if (!num(n) || n > limit) ok = false;
        return ok ? n : 0;
    };
    auto text = [&](std::string& s) {
        s.resize(count(200'000'000));
        if (ok && !s.empty()) ok = static_cast<bool>(in.read(s.data(), static_cast<std::streamsize>(s.size())));
    };
    char magic[sizeof kMagic] = {};
    in.read(magic, sizeof magic);
    if (!in || std::memcmp(magic, kMagic, sizeof magic) != 0) return nullptr;
    r->own = true;
    text(r->title);
    text(r->level);
    num(r->audioTrack);
    num(r->songID);
    text(r->songIDs);
    text(r->sfxIDs);
    num(r->objects);
    const auto entries = count(1'000'000);
    for (std::uint32_t i = 0; ok && i < entries; ++i) {
        SessionManager::TimelineEntry e;
        std::uint32_t peer = 0;
        std::uint8_t kind = 0, hasPos = 0;
        std::uint64_t target = 0;
        num(e.t), num(peer), num(kind), num(hasPos), num(e.x), num(e.y), num(target);
        e.peer = static_cast<sync::PeerId>(peer);
        e.kind = kind;
        e.hasPos = hasPos != 0;
        e.target = target;
        r->entries.push_back(e);
    }
    const auto spots = count(1'000'000);
    for (std::uint32_t i = 0; ok && i < spots; ++i) {
        std::uint64_t target = 0;
        Recording::Spot s;
        num(target), num(s.id), num(s.x), num(s.y);
        r->spots[target] = s;
    }
    const auto names = count(100'000);
    for (std::uint32_t i = 0; ok && i < names; ++i) {
        std::uint32_t peer = 0;
        num(peer);
        text(r->names[static_cast<sync::PeerId>(peer)]);
    }
    if (!ok || r->entries.empty()) {
        log::warn("NexLevel: the last session's file is damaged, ignored");
        return nullptr;
    }
    return r;
}
RecordingPtr g_last;
bool g_looked = false;  // for the file, once
RecordingPtr lastRecording() {
    if (!g_last && !g_looked) {
        g_looked = true;
        g_last = loadRecording();
    }
    return g_last;
}

// Level string positions and the editor's differ by the ground's height (y): measured on a real object.
float groundOffset(LevelEditorLayer* editor) {
    for (auto* o : CCArrayExt<GameObject*>(editor->m_objects)) {
        if (!o) continue;
        const std::string s = o->getSaveString(editor);
        if (auto props = sync::parseSaveString(s)) {
            if (auto it = props->find(3); it != props->end()) return std::round(static_cast<float>(o->getRealPosition().y - std::atof(std::string(it->second).c_str())));
        }
        break;
    }
    return 90.f;
}
std::uint64_t spotKey(int id, float x, float y) {
    const auto part = [](float v) { return static_cast<std::uint64_t>(std::llround(v * 2.f + .05f)); };
    return (static_cast<std::uint64_t>(id) << 50) ^ ((part(x) & 0x3FFFFFF) << 24) ^ (part(y) & 0xFFFFFF);
}
// The recording's objects in this editor.
std::unordered_map<std::uint64_t, GameObject*> findObjects(LevelEditorLayer* editor, Recording const& r, float ground) {
    std::unordered_map<std::uint64_t, std::vector<GameObject*>> at;
    for (auto* o : CCArrayExt<GameObject*>(editor->m_objects)) {
        if (o) at[spotKey(o->m_objectID, o->getRealPosition().x, o->getRealPosition().y - ground)].push_back(o);
    }
    std::unordered_map<std::uint64_t, GameObject*> found;
    for (auto const& [target, s] : r.spots) {
        auto it = at.find(spotKey(s.id, s.x, s.y));
        if (it == at.end() || it->second.empty()) continue;
        found[target] = it->second.back();
        it->second.pop_back();
    }
    return found;
}
// Is the open editor showing the level of this recording?
bool showsRecording(LevelEditorLayer* editor, Recording const& r) {
    if (!editor || !editor->m_objects || r.spots.empty()) return false;
    return findObjects(editor, r, groundOffset(editor)).size() * 10 >= r.spots.size() * 9;
}
Size sizeOf(int shape) {
    if (shape == 1) return {1920, 1080};
    if (shape == 2) return {1080, 1080};
    return {1080, 1920};
}
float ease(float t) {
    t = std::clamp(t, 0.f, 1.f);
    return t * t * (3.f - 2.f * t);
}
std::string grouped(std::size_t n) {
    std::string s = std::to_string(n);
    for (int i = static_cast<int>(s.size()) - 3; i > 0; i -= 3) s.insert(static_cast<std::size_t>(i), ",");
    return s;
}

// Draws any moment of the video.
class Recorder {
public:
    Recorder(LevelEditorLayer* editor, RecordingPtr recording, Options options) : m_editor(editor), m_rec(std::move(recording)), m_o(options) {}
    ~Recorder() { restore(); }

    bool prepare() {
        if (!alive() || !m_rec || m_rec->entries.empty()) return false;
        auto const& entries = m_rec->entries;
        const float ground = groundOffset(m_editor);
        const auto objects = findObjects(m_editor, *m_rec, ground);
        float clock = 0.f, last = entries.front().t;
        std::map<std::uint64_t, std::size_t> seen;  // one appearance for each object, the last time it was made
        for (auto const& e : entries) {
            clock += std::clamp(e.t - last, 0.f, kMaxGap);
            last = e.t;
            if (!e.hasPos || e.kind == static_cast<std::uint8_t>(sync::OpKind::Delete)) continue;
            m_steps.push_back({clock, e.x, e.y + ground, e.peer});
            if (e.kind != static_cast<std::uint8_t>(sync::OpKind::Create)) continue;
            auto found = objects.find(e.target);
            if (found == objects.end()) continue;  // deleted later: never shown
            auto* o = found->second;
            auto it = seen.find(e.target);
            if (it == seen.end()) {
                seen[e.target] = m_items.size();
                m_items.push_back({o, clock, e.peer});
            } else {
                m_items[it->second].at = clock;
            }
        }
        if (m_steps.empty()) return false;
        m_session = entries.back().t - entries.front().t;
        // from the session's clock to the video's
        const float end = m_o.ending ? 2.2f : 0.f;
        m_build = std::max(4.f, static_cast<float>(m_o.seconds) - end - 3.2f);
        m_total = static_cast<float>(m_o.seconds);
        const float span = std::max(.001f, clock);
        for (auto& s : m_steps) s.at = .3f + s.at / span * (m_build - .6f);
        for (auto& i : m_items) i.at = .3f + i.at / span * (m_build - .6f);
        std::stable_sort(m_items.begin(), m_items.end(), [](Item const& a, Item const& b) { return a.at < b.at; });
        const auto all = static_cast<std::size_t>(m_rec->objects);
        m_before = all > m_items.size() ? all - m_items.size() : 0;
        m_minX = 1e9f, m_maxX = -1e9f;
        for (auto const& s : m_steps) {
            m_minX = std::min(m_minX, s.x);
            m_maxX = std::max(m_maxX, s.x);
            auto& p = m_players[s.peer];
            p.steps.push_back(s);
        }
        for (auto& [peer, p] : m_players) {
            auto name = m_rec->names.find(peer);
            p.name = name == m_rec->names.end() ? "Player" : name->second;
            p.color = ui::peerColor(peer);
        }
        m_title = m_rec->title;
        m_cam = target(0.f);
        m_camAt = 0.f;
        m_pos0 = m_editor->m_objectLayer->getPosition();
        m_scale0 = m_editor->m_objectLayer->getScale();
        m_ready = true;
        return true;
    }
    float seconds() const { return m_total; }
    bool alive() const { return m_editor && LevelEditorLayer::get() == m_editor && m_editor->m_objectLayer; }

    // The video at `t` seconds: w * h * 4 bytes, bottom row first. Times must not go back (jump() for that).
    std::vector<std::uint8_t> frame(float t, int w, int h) {
        if (!m_ready || !alive()) return {};
        moveCamera(t);
        auto* objects = m_editor->m_objectLayer;
        const auto win = CCDirector::sharedDirector()->getWinSize();
        const auto full = sizeOf(m_o.shape);
        const float zoom = (m_o.shape == 1 ? .85f : .62f) * (1.f - .22f * ease((t - m_build) / 1.1f));
        objects->setScale(zoom);
        objects->setPosition({win.width / 2.f - m_cam.x * zoom, win.height * (m_o.shape == 0 ? .44f : .42f) - m_cam.y * zoom});
        m_editor->updateVisibility(1.f / kFps);
        showUntil(t);

        // as in captureLevelThumb: the screen is fitted over the picture, without the editor's own things
        const float csf = CCDirector::sharedDirector()->getContentScaleFactor();
        const float pw = static_cast<float>(w) / csf, ph = static_cast<float>(h) / csf;
        if (!m_target || m_targetW != w || m_targetH != h) {
            m_target = CCRenderTexture::create(static_cast<int>(std::ceil(pw)), static_cast<int>(std::ceil(ph)), kCCTexture2DPixelFormat_RGBA8888);
            m_targetW = w;
            m_targetH = h;
            m_hud = nullptr;
        }
        if (!m_target) return {};
        const float s = std::max(pw / win.width, ph / win.height);
        const CCPoint pos0 = m_editor->getPosition(), a = m_editor->getAnchorPointInPoints();
        const float scale0 = m_editor->getScale();
        std::vector<std::pair<CCNode*, bool>> hidden;
        auto hide = [&](CCNode* n) {
            if (!n) return;
            hidden.push_back({n, n->isVisible()});
            n->setVisible(false);
        };
        hide(m_editor->m_editorUI);
        hide(m_editor->m_drawGridLayer);
        hide(m_editor->getChildByIDRecursive("presence-overlay"_spr));
        m_editor->setScale(s);
        const CCPoint crop{(win.width * s - pw) / 2.f, (win.height * s - ph) / 2.f};
        if (m_editor->isIgnoreAnchorPointForPosition()) m_editor->setPosition(pos0 * s - a + a * s - crop);
        else m_editor->setPosition(pos0 * s - crop);
        drawHud(t, static_cast<float>(full.w) / pw, pw, ph);  // needs the level where it will be drawn
        m_target->beginWithClear(0.f, 0.f, 0.f, 1.f);
        m_editor->visit();
        if (m_hud) m_hud->visit();
        std::vector<std::uint8_t> out(static_cast<std::size_t>(w) * h * 4);
        glPixelStorei(GL_PACK_ALIGNMENT, 1);
        glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, out.data());
        m_target->end();
        m_editor->setScale(scale0);
        m_editor->setPosition(pos0);
        for (auto& [n, was] : hidden) n->setVisible(was);
        return out;
    }
    void jump(float t) {
        m_cam = target(t);
        m_camAt = t;
    }
    // Everything back as it was.
    void restore() {
        if (!m_ready) return;
        m_ready = false;
        for (auto& i : m_items) show(i, true);
        if (!alive()) return;
        m_editor->m_objectLayer->setScale(m_scale0);
        m_editor->m_objectLayer->setPosition(m_pos0);
        m_editor->updateVisibility(0.f);
    }

private:
    struct Step {
        float at, x, y;
        sync::PeerId peer;
    };
    struct Item {
        Ref<GameObject> object;
        float at;
        sync::PeerId peer;
        bool off = false, color = false, glow = false;  // hidden by us, and which of its extra sprites
    };
    struct Player {
        std::string name;
        ccColor3B color;
        std::vector<Step> steps;
        std::size_t placed = 0;
    };

    void show(Item& i, bool on) {
        auto* o = i.object.data();
        if (!o) return;
        if (on) {
            if (!i.off) return;
            i.off = false;
            o->setVisible(true);
            if (i.color && o->m_colorSprite) o->m_colorSprite->setVisible(true);
            if (i.glow && o->m_glowSprite) o->m_glowSprite->setVisible(true);
            i.color = i.glow = false;
            return;
        }
        i.off = true;  // every frame: GD shows what comes on screen
        if (o->isVisible()) o->setVisible(false);
        if (o->m_colorSprite && o->m_colorSprite->isVisible()) {
            o->m_colorSprite->setVisible(false);
            i.color = true;
        }
        if (o->m_glowSprite && o->m_glowSprite->isVisible()) {
            o->m_glowSprite->setVisible(false);
            i.glow = true;
        }
    }
    void showUntil(float t) {
        for (auto& [_, p] : m_players) p.placed = 0;
        m_shown = 0;
        for (auto& i : m_items) {
            const bool on = i.at <= t;
            show(i, on);
            if (!on) continue;
            ++m_shown;
            if (auto it = m_players.find(i.peer); it != m_players.end()) ++it->second.placed;
        }
    }

    // Where the camera wants to be: with who is building the most right now; at the end, along the level.
    CCPoint target(float t) const {
        if (t > m_build) {
            const float from = std::max(m_minX, m_maxX - 3600.f), k = ease((t - m_build) / 3.f);
            return {m_maxX + (from - m_maxX) * k, m_cam.y};
        }
        std::map<sync::PeerId, std::pair<CCPoint, int>> nearby;
        const auto first = std::lower_bound(m_steps.begin(), m_steps.end(), t - .5f, [](Step const& s, float at) { return s.at < at; });
        for (auto it = first; it != m_steps.end() && it->at < t + .5f; ++it) {
            auto& [sum, n] = nearby[it->peer];
            sum = sum + CCPoint{it->x, it->y};
            ++n;
        }
        if (nearby.empty()) {
            if (m_camAt < 0.f) return {m_steps.front().x, m_steps.front().y};
            return m_cam;
        }
        auto best = std::max_element(nearby.begin(), nearby.end(), [](auto const& a, auto const& b) { return a.second.second < b.second.second; });
        return best->second.first / static_cast<float>(best->second.second);
    }
    void moveCamera(float t) {
        const float dt = std::max(0.f, t - m_camAt);
        m_camAt = t;
        const float k = 1.f - std::exp(-dt * (t > m_build ? 5.f : 2.6f));
        m_cam = m_cam + (target(t) - m_cam) * k;
    }

    // Names, pointers and numbers. Lengths are pixels of the full-size video, `px` of them in a point.
    void drawHud(float t, float px, float pw, float ph) {
        const auto full = sizeOf(m_o.shape);
        const bool tall = m_o.shape == 0;
        auto P = [&](float x, float y) { return CCPoint{x / px, ph - y / px}; };  // from the top left
        const float left = 64.f, H = static_cast<float>(full.h), W = static_cast<float>(full.w);
        auto label = [&](const std::string& s, float size, ccColor3B c, int weight) {
            auto* box = CCNode::create();
            auto* shadow = kit::text(s, size / px, {0, 0, 0}, weight);
            shadow->setAnchorPoint({0.f, .5f});
            shadow->setPosition({3.f / px, -4.f / px});
            shadow->setOpacity(170);
            box->addChild(shadow);
            auto* text = kit::text(s, size / px, c, weight);
            text->setAnchorPoint({0.f, .5f});
            box->addChild(text, 1);
            return std::pair{box, text};
        };
        if (!m_hud) {
            m_hud = CCNode::create();
            m_players2.clear();
            m_cursors.clear();
            m_marks = CCDrawNode::create();
            m_hud->addChild(m_marks, 1);
            auto [title, text] = label(m_title, 84.f, {255, 255, 255}, 1);
            title->setPosition(P(left, tall ? 226.f : 86.f));
            const float room = (W - left * 2.f - (tall ? 0.f : 400.f)) / px;
            if (text->getContentSize().width > room) title->setScale(room / text->getContentSize().width);
            m_hud->addChild(title, 3);
            std::size_t n = m_players.size();
            auto sub = label(std::to_string(n) + (n == 1 ? " player" : " players") + ", 1 level", 44.f, {233, 220, 255}, 1).first;
            sub->setPosition(P(left, tall ? 312.f : 162.f));
            m_hud->addChild(sub, 3);
            if (auto* logo = CCSprite::create("wordmark.png"_spr)) {
                logo->setScale(340.f / px / logo->getContentSize().width);
                logo->setPosition(P(W - 234.f, 104.f));
                m_hud->addChild(logo, 3);
                m_logo = logo;
            }
            const float base = tall ? 1500.f : H - 190.f;
            m_numbers = label(" ", 58.f, {255, 255, 255}, 1);
            m_numbers.first->setPosition(P(left, base));
            m_hud->addChild(m_numbers.first, 3);
            m_clock = label(" ", 40.f, {233, 220, 255}, 1);
            m_clock.first->setPosition(P(left, base + 62.f));
            m_hud->addChild(m_clock.first, 3);
            for (auto& [peer, p] : m_players) {
                auto* dot = CCDrawNode::create();
                kit::fillCircle(dot, {0.f, 0.f}, 12.f / px, kit::rgba(p.color, 1.f));
                m_hud->addChild(dot, 3);
                auto text2 = label(" ", 34.f, {255, 255, 255}, 1);
                m_hud->addChild(text2.first, 3);
                m_players2[peer] = {dot, text2};
                // the pointer, with the name on a label
                auto* cursor = CCNode::create();
                auto* arrow = CCDrawNode::create();
                CCPoint shape[4] = {{0.f, 0.f}, {11.f / px, -46.f / px}, {22.f / px, -28.f / px}, {42.f / px, -26.f / px}};
                arrow->drawPolygon(shape, 4, kit::rgba(p.color, 1.f), 2.f / px, kit::rgba(12, 6, 32, 1.f));
                cursor->addChild(arrow, 1);
                auto* name = kit::text(p.name, 32.f / px, {12, 6, 32}, 1);
                const CCSize tag{name->getContentSize().width + 30.f / px, 48.f / px};
                auto* plate = CCDrawNode::create();
                CCPoint box[4] = {{0.f, 0.f}, {tag.width, 0.f}, {tag.width, tag.height}, {0.f, tag.height}};
                plate->drawPolygon(box, 4, kit::rgba(p.color, 1.f), 0.f, {0, 0, 0, 0});
                plate->setPosition({34.f / px, -90.f / px});
                cursor->addChild(plate);
                name->setPosition({34.f / px + tag.width / 2.f, -90.f / px + tag.height / 2.f});
                cursor->addChild(name, 2);
                m_hud->addChild(cursor, 2);
                m_cursors[peer] = cursor;
            }
            m_end = CCNode::create();
            m_end->setVisible(false);
            auto* dark = CCLayerColor::create({12, 6, 34, 190}, pw + 2.f, ph + 2.f);
            m_end->addChild(dark);
            m_endTop = CCNode::create();
            m_end->addChild(m_endTop, 1);
            if (auto* logo = CCSprite::create("wordmark.png"_spr)) {
                logo->setScale(880.f / px / logo->getContentSize().width);
                logo->setPosition(P(W / 2.f, H / 2.f - 110.f));
                m_endTop->addChild(logo);
            }
            auto* line = kit::text("Build together, for free", 62.f / px, {255, 255, 255}, 1);
            line->setPosition(P(W / 2.f, H / 2.f + 100.f));
            m_endTop->addChild(line);
            auto* made = kit::text("made with NexLevel", 42.f / px, {205, 185, 255}, 1);
            made->setPosition(P(W / 2.f, H / 2.f + 175.f));
            m_endTop->addChild(made);
            m_hud->addChild(m_end, 10);
        }
        auto set = [](std::pair<CCNode*, CCLabelTTF*> const& l, const std::string& s) {
            kit::setTextIfChanged(l.second, s);
            if (auto* shadow = typeinfo_cast<CCLabelTTF*>(l.first->getChildren()->objectAtIndex(0))) kit::setTextIfChanged(shadow, s);
        };
        set(m_numbers, grouped(m_before + m_shown) + " objects");
        const int secs = static_cast<int>(std::clamp(t / m_build, 0.f, 1.f) * m_session);
        char clock[48];
        if (secs >= 3600) std::snprintf(clock, sizeof clock, "%d:%02d:%02d of building", secs / 3600, secs / 60 % 60, secs % 60);
        else std::snprintf(clock, sizeof clock, "%d:%02d of building", secs / 60, secs % 60);
        set(m_clock, clock);
        float x = left + 12.f;
        const float y = tall ? 1628.f : H - 66.f;
        for (auto& [peer, n] : m_players2) {
            auto const& p = m_players[peer];
            n.first->setVisible(m_o.counts);
            n.second.first->setVisible(m_o.counts);
            set(n.second, p.name + " " + grouped(p.placed));
            const float width = n.second.second->getContentSize().width * px;
            const bool fits = x + 26.f + width < W - 40.f;
            if (!fits) n.first->setVisible(false), n.second.first->setVisible(false);
            n.first->setPosition(P(x, y));
            n.second.first->setPosition(P(x + 26.f, y));
            x += 26.f + width + 52.f;
        }
        // pointers, and a frame in the player's colour around what they just placed
        auto* objects = m_editor->m_objectLayer;
        const float out = ease((t - m_build) / .5f);
        for (auto& [peer, node] : m_cursors) {
            auto const& steps = m_players[peer].steps;
            auto next = std::lower_bound(steps.begin(), steps.end(), t, [](Step const& s, float at) { return s.at < at; });
            auto const& b = next == steps.end() ? steps.back() : *next;
            auto const& a = next == steps.begin() ? steps.front() : *(next - 1);
            const bool on = m_o.names && out < 1.f && (std::abs(a.at - t) < 1.5f || std::abs(b.at - t) < 1.5f);
            node->setVisible(on);
            if (!on) continue;
            const float k = ease((t - a.at) / std::max(.001f, b.at - a.at));
            auto at = objects->convertToWorldSpace({a.x + (b.x - a.x) * k, a.y + (b.y - a.y) * k});
            at.x = std::clamp(at.x, 24.f / px, pw - 170.f / px);
            at.y = std::clamp(at.y, 110.f / px, ph - 24.f / px);
            auto& old = m_cursorAt[peer];
            if (old.x == 0.f && old.y == 0.f) old = at;
            old = old + (at - old) * .35f;
            node->setPosition(old);
            node->setScale(1.f - out);
        }
        m_marks->clear();
        int drawn = 0;
        for (auto it = std::upper_bound(m_items.begin(), m_items.end(), t, [](float at, Item const& i) { return at < i.at; });
             m_o.names && it != m_items.begin() && drawn < 400;) {
            --it;
            const float age = t - it->at;
            if (age > .45f) break;
            ++drawn;
            auto const c = ui::peerColor(it->peer);
            const auto box = it->object->boundingBox();
            const auto lo = objects->convertToWorldSpace({box.getMinX() - 2.f, box.getMinY() - 2.f});
            const auto hi = objects->convertToWorldSpace({box.getMaxX() + 2.f, box.getMaxY() + 2.f});
            CCPoint v[4] = {lo, {hi.x, lo.y}, hi, {lo.x, hi.y}};
            m_marks->drawPolygon(v, 4, {0, 0, 0, 0}, 2.2f / px, kit::rgba(c, 1.f - age / .45f));
        }
        const float e = m_o.ending ? ease((t - (m_total - 2.2f)) / .45f) : 0.f;
        m_end->setVisible(e > 0.f);
        if (e > 0.f) {
            if (auto* dark = typeinfo_cast<CCLayerColor*>(m_end->getChildren()->objectAtIndex(0))) dark->setOpacity(static_cast<GLubyte>(190.f * e));
            for (auto* n : CCArrayExt<CCNode*>(m_endTop->getChildren())) {
                if (auto* c = typeinfo_cast<CCRGBAProtocol*>(n)) c->setOpacity(static_cast<GLubyte>(255.f * e));
            }
            if (m_logo) m_logo->setVisible(false);
        } else if (m_logo) {
            m_logo->setVisible(true);
        }
    }

    LevelEditorLayer* m_editor;
    RecordingPtr m_rec;
    Options m_o;
    bool m_ready = false;
    std::vector<Step> m_steps;
    std::vector<Item> m_items;
    std::map<sync::PeerId, Player> m_players;
    std::string m_title;
    std::size_t m_before = 0, m_shown = 0;
    float m_session = 0.f, m_build = 10.f, m_total = 15.f, m_minX = 0.f, m_maxX = 0.f;
    CCPoint m_cam{0.f, 0.f}, m_pos0{0.f, 0.f};
    float m_camAt = -1.f, m_scale0 = 1.f;
    Ref<CCRenderTexture> m_target;
    int m_targetW = 0, m_targetH = 0;
    Ref<CCNode> m_hud;
    CCDrawNode* m_marks = nullptr;
    CCNode *m_end = nullptr, *m_endTop = nullptr, *m_logo = nullptr;
    std::pair<CCNode*, CCLabelTTF*> m_numbers{}, m_clock{};
    std::map<sync::PeerId, std::pair<CCNode*, std::pair<CCNode*, CCLabelTTF*>>> m_players2;
    std::map<sync::PeerId, CCNode*> m_cursors;
    std::map<sync::PeerId, CCPoint> m_cursorAt;
};

std::filesystem::path videoDir() { return compat::stdPath(Mod::get()->getSaveDir()) / "videos"; }
std::filesystem::path newVideoFile(const std::string& level) {
    std::string name;
    for (char c : level) {
        if (std::isalnum(static_cast<unsigned char>(c))) name += c;
        else if (!name.empty() && name.back() != '-') name += '-';
    }
    while (!name.empty() && name.back() == '-') name.pop_back();
    if (name.empty()) name = "level";
    const auto now = std::time(nullptr);
    char stamp[32] = "";
    if (const auto* tm = std::localtime(&now)) std::strftime(stamp, sizeof stamp, "%Y-%m-%d %H-%M-%S", tm);
    return videoDir() / (name.substr(0, 40) + " " + stamp + ".mp4");
}
void openVideoDir() {
    std::error_code ec;
    std::filesystem::create_directories(videoDir(), ec);
    geode::utils::file::openFolder(Mod::get()->getSaveDir() / "videos");
}

// While the video is made: a bar and Cancel, over everything so that nobody edits meanwhile.
class MakingPopup : public geode::Popup {
public:
    static MakingPopup* create(RecordingPtr recording, Options o) {
        auto* ret = new MakingPopup();
        ret->m_recording = std::move(recording);
        ret->m_options = o;
        if (ret->init()) {
            ret->autorelease();
            return ret;
        }
        delete ret;
        return nullptr;
    }

private:
    static constexpr float kW = 250.f, kH = 104.f;
    RecordingPtr m_recording;
    Options m_options;
    std::unique_ptr<Recorder> m_recorder;
    VideoWriter m_writer;
    std::filesystem::path m_file;
    int m_frame = 0, m_frames = 0;
    bool m_over = false, m_waiting = false;
    CCDrawNode* m_bar = nullptr;
    CCLabelTTF* m_text = nullptr;

    bool init() override {
        if (!Popup::init(kW, kH, "square02b_001.png", {0, 0, 80, 80})) return false;
        m_bgSprite->setVisible(false);
        if (m_closeBtn) m_closeBtn->setVisible(false);
        auto* editor = LevelEditorLayer::get();
        m_recorder = std::make_unique<Recorder>(editor, m_recording, m_options);
        if (!m_recorder->prepare()) return false;
        const auto size = sizeOf(m_options.shape);
        std::error_code ec;
        std::filesystem::create_directories(videoDir(), ec);
        m_file = newVideoFile(m_recording->title);
        if (!m_writer.open(m_file, size.w, size.h, kFps, 14'000'000)) return false;
        m_frames = static_cast<int>(m_recorder->seconds() * kFps);
        this->setOpacity(240);  // the level moves around behind
        auto* panel = kit::card({kW, kH}, 14.f, kit::rgba(16, 18, 38, .98f), kit::rgba(kit::kViolet, .9f), 1.f);
        m_mainLayer->addChildAtPosition(panel, Anchor::Center);
        panel->setZOrder(-10);
        m_mainLayer->addChildAtPosition(kit::text("Making your video", 11.f, kit::kText, 1), Anchor::Top, {0.f, -18.f});
        m_bar = CCDrawNode::create();
        m_mainLayer->addChildAtPosition(m_bar, Anchor::Center, {-(kW - 40.f) / 2.f, 4.f});
        m_text = kit::text("0%", 7.5f, kit::kMuted);
        m_mainLayer->addChildAtPosition(m_text, Anchor::Center, {0.f, -9.f});
        m_buttonMenu->addChildAtPosition(kit::button("Cancel", {70.f, 18.f}, kit::Style::Secondary, this, menu_selector(MakingPopup::onCancelVideo), 7.5f),
                                         Anchor::Bottom, {0.f, 18.f});
        this->schedule(schedule_selector(MakingPopup::step));
        return true;
    }
    void step(float) {
        if (m_over) return;
        Ref<MakingPopup> keep = this;
        if (const auto e = m_writer.error(); !e.empty()) {
            log::error("NexLevel: the video couldn't be written ({})", e);
            end("Couldn't make the video", "Windows said no: " + e, ToastKind::Error);
            return;
        }
        if (m_waiting) {
            if (m_writer.done()) {
                log::info("NexLevel: video saved to {}", m_file.string());
                end("Your video is ready", "The folder is open: " + m_file.filename().string(), ToastKind::Success);
                openVideoDir();
            }
            return;
        }
        if (!m_recorder->alive()) {
            end("Video cancelled", "The editor was closed", ToastKind::Warning);
            return;
        }
        // as many frames as fit in a few hundredths of a second, so the bar moves and Cancel works
        const auto begin = std::chrono::steady_clock::now();
        while (m_frame < m_frames && !m_writer.full() && std::chrono::steady_clock::now() - begin < std::chrono::milliseconds(40)) {
            const auto size = sizeOf(m_options.shape);
            auto pixels = m_recorder->frame(static_cast<float>(m_frame) / kFps, size.w, size.h);
            if (pixels.empty()) {
                end("Couldn't make the video", "The level couldn't be drawn", ToastKind::Error);
                return;
            }
            m_writer.add(std::move(pixels));
            ++m_frame;
        }
        const float p = static_cast<float>(m_frame) / static_cast<float>(std::max(1, m_frames));
        m_bar->clear();
        const float w = kW - 40.f;
        auto bar = [&](float to, ccColor4F c) {
            CCPoint v[4] = {{0.f, 0.f}, {to, 0.f}, {to, 6.f}, {0.f, 6.f}};
            m_bar->drawPolygon(v, 4, c, 0.f, {0, 0, 0, 0});
        };
        bar(w, kit::rgba(255, 255, 255, .12f));
        bar(w * p, kit::rgba(kit::kViolet, 1.f));
        kit::setTextIfChanged(m_text, m_frame >= m_frames ? "Saving..." : std::to_string(static_cast<int>(p * 100.f)) + "%");
        if (m_frame >= m_frames) {
            m_waiting = true;
            m_recorder->restore();
            m_writer.finish();
        }
    }
    void end(const std::string& title, const std::string& text, ToastKind kind) {
        m_over = true;
        m_recorder->restore();
        m_writer.cancel();  // a finished file stays
        toast(title, text, kind);
        this->onClose(nullptr);
    }
    void onCancelVideo(CCObject*) {
        if (!m_over) end("Video cancelled", "", ToastKind::Info);
    }
    void keyBackClicked() override { onCancelVideo(nullptr); }
    void onExit() override {
        if (m_recorder) m_recorder->restore();
        SessionManager::get()->endVideoRun();  // an editor opened only for this closes by itself
        Popup::onExit();
    }
};

// ---- a video of the last session, from the menus: its level opens, is filmed and closes
struct Waiting {
    RecordingPtr recording;
    Options options;
    float time = 0.f;
};
std::optional<Waiting> g_waiting;

void film(RecordingPtr const& recording, Options o) {
    if (auto* p = MakingPopup::create(recording, o)) {
        p->show();
        return;
    }
    SessionManager::get()->endVideoRun();
    toast("Couldn't make the video", "Close the menu, wait a second and try again", ToastKind::Error);
}
void start(RecordingPtr const& recording, Options o) {
    auto* sm = SessionManager::get();
    if (auto* editor = LevelEditorLayer::get()) {
        if (showsRecording(editor, *recording)) film(recording, o);
        else toast("Exit this level first", "The session's level opens by itself to make the video", ToastKind::Info);
        return;
    }
    if (!sm->openVideoEditor(recording->level, recording->audioTrack, recording->songID, recording->songIDs, recording->sfxIDs)) {
        toast("Couldn't make the video", "Go back to the main menu and try again", ToastKind::Error);
        return;
    }
    g_waiting = Waiting{recording, o};
}

class ExportPopup : public geode::Popup {
public:
    static ExportPopup* create(RecordingPtr recording) {
        auto* ret = new ExportPopup();
        ret->m_recording = std::move(recording);
        if (ret->init()) {
            ret->autorelease();
            return ret;
        }
        delete ret;
        return nullptr;
    }

private:
    static constexpr float kW = 440.f, kH = 280.f;
    RecordingPtr m_recording;
    Options m_options;
    std::vector<CCNode*> m_dyn;
    CCNode* m_preview = nullptr;

    bool init() override {
        if (!Popup::init(kW, kH, "square02b_001.png", {0, 0, 80, 80})) return false;
        m_bgSprite->setVisible(false);
        if (m_closeBtn) m_closeBtn->setVisible(false);
        m_options.shape = static_cast<int>(std::clamp<int64_t>(Mod::get()->getSavedValue<int64_t>("video-shape", 0), 0, 2));
        m_options.seconds = static_cast<int>(Mod::get()->getSavedValue<int64_t>("video-seconds", 15));
        if (m_options.seconds != 30 && m_options.seconds != 60) m_options.seconds = 15;
        auto* panel = kit::card({kW, kH}, 14.f, kit::rgba(16, 18, 38, .98f), kit::rgba(kit::kViolet, .9f), 1.f);
        m_mainLayer->addChildAtPosition(panel, Anchor::Center);
        panel->setZOrder(-10);
        if (auto* icon = kit::icon("history", 11.f, kit::kText)) m_mainLayer->addChildAtPosition(icon, Anchor::TopLeft, {22.f, -19.f});
        auto* title = kit::text("Export the timelapse", 11.f, kit::kText, 1);
        title->setAnchorPoint({0.f, .5f});
        m_mainLayer->addChildAtPosition(title, Anchor::TopLeft, {32.f, -19.f});
        m_buttonMenu->addChildAtPosition(kit::button("", {20.f, 16.f}, kit::Style::Secondary, this, menu_selector(ExportPopup::onDone), 8.f, "close"), Anchor::TopRight,
                                         {-22.f, -19.f});
        m_mainLayer->addChildAtPosition(kit::card({266.f, 232.f}, 9.f, kit::rgba(30, 34, 66, .85f), kit::rgba(kit::kViolet, .3f), .7f), Anchor::BottomLeft, {295.f, 128.f});
        m_buttonMenu->addChildAtPosition(kit::button("Open the folder", {92.f, 22.f}, kit::Style::Secondary, this, menu_selector(ExportPopup::onFolder), 8.f),
                                         Anchor::BottomLeft, {220.f, 30.f});
        m_buttonMenu->addChildAtPosition(kit::button("Export video", {92.f, 22.f}, kit::Style::Primary, this, menu_selector(ExportPopup::onExport), 8.5f),
                                         Anchor::BottomLeft, {370.f, 30.f});
        rebuild();
        return true;
    }
    void put(CCNode* n, CCPoint at, bool button = false) {
        if (button) m_buttonMenu->addChildAtPosition(n, Anchor::BottomLeft, at);
        else m_mainLayer->addChildAtPosition(n, Anchor::BottomLeft, at);
        m_dyn.push_back(n);
    }
    void label(const std::string& s, float size, CCPoint at, ccColor3B c, int weight) {
        auto* l = kit::text(s, size, c, weight);
        l->setAnchorPoint({0.f, .5f});
        put(l, at);
    }
    void chips(std::initializer_list<const char*> names, int chosen, ccColor3B c, SEL_MenuHandler sel, float y) {
        float x = 176.f;
        int i = 0;
        for (auto* name : names) {
            auto* text = kit::text(name, 7.5f, i == chosen ? ccColor3B{255, 255, 255} : c, 1);
            const CCSize size{text->getContentSize().width + 20.f, 17.f};
            auto* face = kit::pill(size, i == chosen ? kit::rgba(c, .75f) : kit::rgba(20, 22, 46, 1.f), kit::rgba(c, 1.f));
            text->setPosition(size / 2.f);
            face->addChild(text, 3);
            auto* item = CCMenuItemSpriteExtra::create(face, this, sel);
            item->setTag(i++);
            put(item, {x + size.width / 2.f, y}, true);
            x += size.width + 6.f;
        }
    }
    void rebuild() {
        for (auto* n : m_dyn) n->removeFromParent();
        m_dyn.clear();
        label("Shape", 8.f, {176.f, 230.f}, kit::kText, 1);
        chips({"Vertical", "Wide", "Square"}, m_options.shape, kit::kViolet, menu_selector(ExportPopup::onShape), 212.f);
        label("Length", 8.f, {176.f, 190.f}, kit::kText, 1);
        chips({"15 s", "30 s", "60 s"}, m_options.seconds == 60 ? 2 : m_options.seconds == 30 ? 1 : 0, kit::kTeal, menu_selector(ExportPopup::onLength), 172.f);
        const std::pair<const char*, bool> flags[] = {{"Show players' names and pointers", m_options.names},
                                                      {"Show who placed how much", m_options.counts},
                                                      {"Ending with the NexLevel logo", m_options.ending}};
        for (int i = 0; i < 3; ++i) {
            const float y = 146.f - static_cast<float>(i) * 21.f;
            label(flags[i].first, 7.6f, {176.f, y}, kit::kText, 0);
            auto* t = CCMenuItemSpriteExtra::create(kit::Toggle::create(flags[i].second), this, menu_selector(ExportPopup::onFlag));
            t->setTag(i);
            put(t, {402.f, y}, true);
        }
        label("No music inside: add it in TikTok or Shorts.", 6.5f, {176.f, 76.f}, kit::kMuted, 0);
        label(SessionManager::get()->inSession() ? "It shows this session, with the level as it is now." : "It shows your last session: the level opens by itself for a moment.",
              6.5f, {176.f, 64.f}, kit::kMuted, 0);
        // the picture: a real frame of the video
        Ref<ExportPopup> self = this;
        queueInMainThread([self] { if (self->getParent()) self->preview(); });
    }
    void preview() {
        if (m_preview) m_preview->removeFromParent();
        m_preview = nullptr;
        const auto full = sizeOf(m_options.shape);
        const int w = full.w / 4, h = full.h / 4;
        std::vector<std::uint8_t> pixels;
        if (auto* editor = LevelEditorLayer::get(); showsRecording(editor, *m_recording)) {
            Recorder r(editor, m_recording, m_options);
            if (r.prepare()) {
                const float t = r.seconds() * .55f;
                r.jump(t);
                pixels = r.frame(t, w, h);
            }
        }
        if (pixels.empty()) {  // the level isn't open: where everyone built
            const float k = std::min(132.f / static_cast<float>(w), 232.f / static_cast<float>(h));
            const CCSize size{static_cast<float>(w) * k, static_cast<float>(h) * k};
            auto* box = kit::card(size, 4.f, kit::rgba(8, 9, 20, 1.f), kit::rgba(kit::kViolet, .8f), .8f);
            float x0 = 1e9f, x1 = -1e9f, y0 = 1e9f, y1 = -1e9f;
            for (auto const& [_, s] : m_recording->spots) {
                x0 = std::min(x0, s.x), x1 = std::max(x1, s.x);
                y0 = std::min(y0, s.y), y1 = std::max(y1, s.y);
            }
            std::unordered_map<std::uint64_t, sync::PeerId> who;
            for (auto const& e : m_recording->entries) {
                if (e.kind == static_cast<std::uint8_t>(sync::OpKind::Create)) who[e.target] = e.peer;
            }
            auto* dots = CCDrawNode::create();
            const float fit = std::min({(size.width - 14.f) / std::max(1.f, x1 - x0), (size.height - 70.f) / std::max(1.f, y1 - y0), .5f});
            std::size_t n = 0;
            const std::size_t every = m_recording->spots.size() / 2500 + 1;
            for (auto const& [target, s] : m_recording->spots) {
                if (n++ % every) continue;
                dots->drawDot({size.width / 2.f + (s.x - (x0 + x1) / 2.f) * fit, size.height / 2.f + (s.y - (y0 + y1) / 2.f) * fit}, 1.1f,
                              kit::rgba(ui::peerColor(who[target]), 1.f));
            }
            box->addChild(dots, 3);
            auto* name = kit::text(m_recording->title, 9.f, kit::kText, 1);
            if (name->getContentSize().width > size.width - 12.f) name->setScale((size.width - 12.f) / name->getContentSize().width);
            name->setPosition({size.width / 2.f, size.height - 14.f});
            box->addChild(name, 4);
            m_mainLayer->addChildAtPosition(box, Anchor::BottomLeft, {86.f, 128.f});
            m_preview = box;
            return;
        }
        std::vector<std::uint8_t> top(pixels.size());
        const std::size_t row = static_cast<std::size_t>(w) * 4;
        for (int y = 0; y < h; ++y) std::copy_n(pixels.begin() + static_cast<std::ptrdiff_t>(row * (h - 1 - y)), row, top.begin() + static_cast<std::ptrdiff_t>(row * y));
        for (std::size_t i = 3; i < top.size(); i += 4) top[i] = 255;
        auto* tex = new CCTexture2D();
        if (!tex->initWithData(top.data(), kCCTexture2DPixelFormat_RGBA8888, w, h, {static_cast<float>(w), static_cast<float>(h)})) {
            tex->release();
            return;
        }
        auto* sprite = CCSprite::createWithTexture(tex);
        tex->release();
        const auto s = sprite->getContentSize();
        const float k = std::min(132.f / s.width, 232.f / s.height);
        auto* box = kit::card({s.width * k + 3.f, s.height * k + 3.f}, 4.f, kit::rgba(8, 9, 20, 1.f), kit::rgba(kit::kViolet, .8f), .8f);
        sprite->setScale(k);
        sprite->setPosition(box->getContentSize() / 2.f);
        box->addChild(sprite, 3);
        m_mainLayer->addChildAtPosition(box, Anchor::BottomLeft, {86.f, 128.f});
        m_preview = box;
    }
    void later() {
        Ref<ExportPopup> self = this;
        queueInMainThread([self] { self->rebuild(); });
    }
    void onShape(CCObject* s) {
        m_options.shape = std::clamp(static_cast<CCNode*>(s)->getTag(), 0, 2);
        Mod::get()->setSavedValue<int64_t>("video-shape", m_options.shape);
        later();
    }
    void onLength(CCObject* s) {
        static const int lengths[] = {15, 30, 60};
        m_options.seconds = lengths[std::clamp(static_cast<CCNode*>(s)->getTag(), 0, 2)];
        Mod::get()->setSavedValue<int64_t>("video-seconds", m_options.seconds);
        later();
    }
    void onFlag(CCObject* s) {
        bool* flags[] = {&m_options.names, &m_options.counts, &m_options.ending};
        auto& f = *flags[std::clamp(static_cast<CCNode*>(s)->getTag(), 0, 2)];
        f = !f;
        later();
    }
    void onFolder(CCObject*) { openVideoDir(); }
    void onExport(CCObject*) {
        const auto o = m_options;
        const auto recording = m_recording;
        this->onClose(nullptr);
        queueInMainThread([o, recording] { start(recording, o); });  // after this window is gone
    }
    void onDone(CCObject*) { this->onClose(nullptr); }
};

} // namespace

bool canExportTimelapse() { return VideoWriter::available(); }

bool hasLastSession() { return lastRecording() != nullptr; }

std::vector<SessionManager::TimelineEntry> const& sessionTimeline() {
    auto* sm = SessionManager::get();
    if (!sm->inSession()) {
        if (lastRecording()) return g_last->entries;
    }
    return sm->timeline();
}

namespace {
bool g_ask = false;
float g_askIn = 0.f;
}

void keepLastSession(bool ask) {
    g_ask = false;
    auto r = record();
    if (!r || r->level.empty() || r->spots.size() < 10) return;  // a room opened by mistake doesn't replace the last real one
    g_last = r;
    g_looked = true;
    if (r->own) saveRecording(*r);
    g_ask = ask && canExportTimelapse();
    g_askIn = 1.f;
    log::info("NexLevel: kept the session for its video ({} objects, {} changes)", r->spots.size(), r->entries.size());
}

void videoTick(float dt) {
    if (!g_waiting && !g_ask) return;
    auto* sm = SessionManager::get();
    auto* scene = CCDirector::sharedDirector()->getRunningScene();
    if (!scene || typeinfo_cast<CCTransitionScene*>(scene)) return;
    auto* editor = LevelEditorLayer::get();
    if (g_waiting) {
        g_waiting->time += dt;
        const bool open = editor && sm->saveLocked(editor->m_level);
        if (open ? g_waiting->time < .5f : g_waiting->time < 10.f) return;  // the editor settles first
        const auto w = *g_waiting;
        g_waiting.reset();
        sm->hideVideoLevel();  // the editor has it: nothing to open in "My Levels"
        if (open) {
            film(w.recording, w.options);
        } else {
            sm->endVideoRun();
            toast("Couldn't make the video", "The level didn't open", ToastKind::Error);
        }
        return;
    }
    if (sm->inSession()) {  // already in another room
        g_ask = false;
        return;
    }
    // once a player's room has closed and nobody is playing
    if (PlayLayer::get() || sm->closingRoomLevel() || (editor && editor->m_playbackMode != PlaybackMode::Not)) {
        g_askIn = 1.f;
        return;
    }
    if ((g_askIn -= dt) > 0.f) return;
    g_ask = false;
    ui::quickPopup("Want a video of this session?", "Your level building itself, ready for TikTok and Shorts. You can also make it later: NexLevel > History.", "Not now",
                   "Make the video", [](FLAlertLayer*, bool yes) {
                       if (yes) showTimelapseExport();
                   });
}

void showTimelapseExport() {
    auto* sm = SessionManager::get();
    auto* editor = LevelEditorLayer::get();
    RecordingPtr r;
    if (sm->inSession()) {
        if (!editor || editor->m_playbackMode != PlaybackMode::Not) {
            toast("Open the room's level first", "Or close the room: the video can be made afterwards too", ToastKind::Info);
            return;
        }
        r = record();
    } else {
        r = lastRecording();
    }
    if (!r || r->spots.empty()) {
        toast("Nothing to show yet", "Build something in a room first", ToastKind::Info);
        return;
    }
    if (auto* p = ExportPopup::create(r)) p->show();
}

} // namespace nexlevel::mod
