// cocos2d APIs used: CCDrawNode::create/clear/drawPolygon/drawSegment, CCLabelBMFont,
// CCNode::convertToNodeSpace, CCDirector::getWinSize.
// GD (bindings 2.2081): GJBaseGameLayer::m_objectLayer, SimplePlayer::create / updatePlayerFrame / setColor.
#include "presence_overlay.hpp"

#include "session_manager.hpp"
#include "ui_common.hpp"
#include "ui_kit.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <map>
#include <vector>

using namespace geode::prelude;

namespace nexlevel::mod {

namespace {

constexpr int kOverlayTag = 0x4E584C;  // "NXL"

ccColor3B colorFor(sync::PeerId peer) { return ui::peerColor(peer); }

// One playtesting player as seen from the editor: their trail and their icon(s).
struct TrailView {
    CCDrawNode* draw = nullptr;
    SimplePlayer* icon1 = nullptr;
    SimplePlayer* icon2 = nullptr;
    CCLabelBMFont* name = nullptr;
    std::uint16_t session = 0xFFFF;
    std::size_t drawn1 = 0, drawn2 = 0;
    int mode1 = -1, mode2 = -1;
    int icon1Id = -1, icon2Id = -1;
};

struct Shown {
    float x = 0, y = 0, zoom = 1;
    bool init = false;
};

class PresenceOverlay : public CCNode {
public:
    static PresenceOverlay* create() {
        auto* ret = new PresenceOverlay();
        if (ret->init()) {
            ret->autorelease();
            return ret;
        }
        delete ret;
        return nullptr;
    }

    bool init() override {
        if (!CCNode::init()) return false;
        m_trailLayer = CCNode::create();
        this->addChild(m_trailLayer, 0);
        m_frameLayer = CCNode::create();
        this->addChild(m_frameLayer, 1);
        m_draw = CCDrawNode::create();
        m_frameLayer->addChild(m_draw);
        m_collabLayer = CCNode::create();
        this->addChild(m_collabLayer, 2);
        m_collabDraw = CCDrawNode::create();
        m_collabLayer->addChild(m_collabDraw, 0);
        return true;
    }

    // Others' selections ("editing" outlines), object locks and mouse pointers.
    void redrawCollab(float myZoom, bool showCursors) {
        auto* sm = SessionManager::get();
        m_collabDraw->clear();
        const auto win = CCDirector::sharedDirector()->getWinSize();
        // What this player can see, in level coordinates (generous margin).
        CCRect view;
        if (auto* parent = this->getParent()) {
            auto a = this->convertToNodeSpace(CCPoint{-60.f, -60.f});
            auto b = this->convertToNodeSpace(CCPoint{win.width + 60.f, win.height + 60.f});
            view = CCRect(std::min(a.x, b.x), std::min(a.y, b.y), std::abs(b.x - a.x), std::abs(b.y - a.y));
            (void)parent;
        }
        const float px = 1.f / myZoom;
        auto rgba = [](ccColor3B c, float a) { return ccColor4F{c.r / 255.f, c.g / 255.f, c.b / 255.f, a}; };
        auto drawRect = [&](const CCRect& r, ccColor4F fill, ccColor4F line, float width) {
            CCPoint v[4] = {{r.getMinX(), r.getMinY()}, {r.getMaxX(), r.getMinY()}, {r.getMaxX(), r.getMaxY()}, {r.getMinX(), r.getMaxY()}};
            m_collabDraw->drawPolygon(v, 4, fill, width, line);
        };

        // Selections: an outline in the player's colour, their name over the first object.
        std::map<sync::PeerId, bool> labelled;
        for (const auto& [peer, ids] : sm->selections()) {
            const auto c = colorFor(peer);
            std::optional<CCRect> first;
            for (auto id : ids) {
                auto r = objectRectOf(id);
                if (!r || !view.intersectsRect(*r)) continue;
                const CCRect grown(r->origin.x - 1.5f * px, r->origin.y - 1.5f * px, r->size.width + 3.f * px, r->size.height + 3.f * px);
                drawRect(grown, rgba(c, .10f), rgba(c, .95f), 1.f * px);
                if (!first) first = grown;
            }
            if (!first) continue;
            labelled[peer] = true;
            auto*& label = m_editLabels[peer];
            if (!label) {
                label = CCLabelBMFont::create((sm->peerName(peer) + " editing").c_str(), "bigFont.fnt");
                label->setAnchorPoint({0.f, 0.f});
                label->setColor(c);
                m_collabLayer->addChild(label, 2);
            }
            label->setVisible(true);
            label->setScale(.26f * px);
            label->setPosition({first->getMinX(), first->getMaxY() + 1.f * px});
        }
        for (auto& [peer, label] : m_editLabels) {
            if (!labelled.contains(peer)) label->setVisible(false);
        }

        // Locks: a dimmed box in the owner's colour and a padlock (only on screen, at most 120).
        std::size_t lockShown = 0;
        const auto self = sm->selfId();
        for (const auto& [id, owner] : sm->locksList()) {
            if (lockShown >= 120) break;
            auto r = objectRectOf(id);
            if (!r || !view.intersectsRect(*r)) continue;
            const auto c = colorFor(owner);
            const bool mine = self && owner == *self;
            drawRect(*r, rgba(c, mine ? .08f : .22f), rgba(c, .7f), .7f * px);
            if (lockShown >= m_lockIcons.size()) {
                auto* icon = kit::icon("lock", 8.f, {255, 255, 255});
                if (!icon) break;
                m_collabLayer->addChild(icon, 3);
                m_lockIcons.push_back(icon);
            }
            auto* icon = m_lockIcons[lockShown++];
            icon->setVisible(true);
            icon->setColor(c);
            if (icon->getContentSize().width > 0.f) icon->setScale(7.f * px / icon->getContentSize().width);
            icon->setPosition({r->getMaxX(), r->getMaxY()});
        }
        for (std::size_t i = lockShown; i < m_lockIcons.size(); ++i) m_lockIcons[i]->setVisible(false);

        // Mouse pointers: a small arrow in the player's colour with their name.
        std::map<sync::PeerId, bool> pointed;
        if (showCursors) {
            const auto& trails = sm->playTrails();
            const auto now = std::chrono::steady_clock::now();
            for (const auto& p : sm->presences()) {
                if (!p.cursor) continue;
                if (auto t = trails.find(p.peer); t != trails.end() && t->second.last.playing() &&
                                                  now - t->second.updated < std::chrono::milliseconds(1500)) {
                    continue;
                }
                auto& s = m_cursorShown[p.peer];
                s = {p.cx, p.cy, 1.f, true};  // exactly where it was sent, no easing
                if (!view.containsPoint({s.x, s.y})) continue;
                pointed[p.peer] = true;
                const auto c = colorFor(p.peer);
                // A quarter of a block (30 units) in the level: grows and shrinks with the zoom,
                // never smaller than a few pixels. The tip is the exact point.
                const float k = std::max(7.5f, 5.f * px);
                CCPoint arrow[4] = {{s.x, s.y}, {s.x + .30f * k, s.y - 1.f * k}, {s.x + .48f * k, s.y - .58f * k}, {s.x + .9f * k, s.y - .52f * k}};
                m_collabDraw->drawPolygon(arrow, 4, rgba(c, 1.f), std::min(.6f * px, k * .08f), ccColor4F{0.f, 0.f, 0.f, .85f});
                auto*& label = m_cursorLabels[p.peer];
                if (!label) {
                    label = CCLabelBMFont::create(sm->peerName(p.peer).c_str(), "bigFont.fnt");
                    label->setAnchorPoint({0.f, 1.f});
                    label->setColor(c);
                    m_collabLayer->addChild(label, 4);
                }
                label->setVisible(true);
                label->setScale(std::min(.22f * px, k * .05f));
                label->setPosition({s.x + .8f * k, s.y - .9f * k});
            }
        }
        for (auto it = m_cursorLabels.begin(); it != m_cursorLabels.end(); ++it) {
            if (!pointed.contains(it->first)) it->second->setVisible(false);
        }
        for (auto it = m_cursorShown.begin(); it != m_cursorShown.end();) {
            it = pointed.contains(it->first) ? std::next(it) : m_cursorShown.erase(it);
        }
    }

    void showFrames(bool on) { m_frameLayer->setVisible(on); }
    void showTrails(bool on) { m_trailLayer->setVisible(on); }

    // Other players' playtests: trails grow incrementally (only new segments are drawn).
    void redrawPlaytests(float myZoom) {
        auto* sm = SessionManager::get();
        const auto& trails = sm->playTrails();
        const auto now = std::chrono::steady_clock::now();
        for (auto& [peer, t] : trails) {
            auto& v = m_trails[peer];
            const auto c = colorFor(peer);
            if (!v.draw) {
                v.draw = CCDrawNode::create();
                m_trailLayer->addChild(v.draw, 0);
                v.name = CCLabelBMFont::create(sm->peerName(peer).c_str(), "bigFont.fnt");
                v.name->setColor(c);
                v.name->setAnchorPoint({.5f, 0.f});
                m_trailLayer->addChild(v.name, 2);
            }
            if (v.session != t.last.session || t.points1.size() < v.drawn1 || t.points2.size() < v.drawn2) {
                v.draw->clear();  // new test (or trimmed trail): redraw from scratch
                v.session = t.last.session;
                v.drawn1 = v.drawn2 = 0;
            }
            auto drawNew = [&](const std::vector<std::pair<float, float>>& pts, std::size_t& drawn) {
                for (std::size_t i = std::max<std::size_t>(drawn, 1); i < pts.size(); ++i) {
                    CCPoint a{pts[i - 1].first, pts[i - 1].second}, b{pts[i].first, pts[i].second};
                    // Same look as GD's own playtest path, in the player's colour.
                    v.draw->drawSegment(a, b, 1.f, ccColor4F{c.r / 255.f, c.g / 255.f, c.b / 255.f, 1.f});
                }
                drawn = std::max(drawn, pts.size());
            };
            drawNew(t.points1, v.drawn1);
            drawNew(t.points2, v.drawn2);

            // Icons only while they are actually playing (and updates keep coming).
            const bool live = t.last.playing() && now - t.updated < std::chrono::milliseconds(1500);
            // Each player's own icon in their own colour; the trail and name use their room colour.
            const ccColor3B iconColor{t.last.r, t.last.g, t.last.b};
            auto placeIcon = [&](SimplePlayer*& icon, int& mode, int& iconId, bool show, int newMode, int newIcon, float x, float y, float rot,
                                 float scale, bool upside) {
                if (!show) {
                    if (icon) icon->setVisible(false);
                    return;
                }
                // Data from another player: only game modes and icon ids this game actually has
                // (an unknown IconType or an icon past the last one has no texture to load).
                newMode = std::clamp(newMode, 0, 7);  // cube .. swing
                const int maxIcon = std::max(1, GameManager::get()->countForType(static_cast<IconType>(newMode)));
                newIcon = std::clamp(newIcon, 1, maxIcon);
                if (!icon) {
                    icon = SimplePlayer::create(std::clamp(newIcon, 1, std::max(1, GameManager::get()->countForType(IconType::Cube))));
                    if (!icon) return;
                    m_trailLayer->addChild(icon, 1);
                }
                if (mode != newMode || iconId != newIcon) {
                    icon->updatePlayerFrame(newIcon, static_cast<IconType>(newMode));
                    mode = newMode;
                    iconId = newIcon;
                }
                icon->setColor(iconColor);
                icon->setVisible(true);
                icon->setPosition({x, y});
                icon->setRotation(rot);
                const float sc = scale > 0.05f ? scale : 1.f;
                icon->setScaleX(sc);
                icon->setScaleY(upside ? -sc : sc);
            };
            using PS = session::PlayerState;
            placeIcon(v.icon1, v.mode1, v.icon1Id, live, t.last.mode1, t.last.icon1, t.last.x1, t.last.y1, t.last.rot1, t.last.scale1,
                      t.last.flags & PS::UpsideDown1);
            placeIcon(v.icon2, v.mode2, v.icon2Id, live && (t.last.flags & PS::Dual), t.last.mode2, t.last.icon2, t.last.x2, t.last.y2,
                      t.last.rot2, t.last.scale2, t.last.flags & PS::UpsideDown2);
            // Small name just above the icon's head.
            v.name->setVisible(live);
            v.name->setScale(.28f / myZoom);
            const float iconScale = t.last.scale1 > 0.05f ? t.last.scale1 : 1.f;
            v.name->setPosition({t.last.x1, t.last.y1 + 17.f * iconScale + 2.f / myZoom});
        }
        // "Look here" markers: a pulsing ring in the player's colour, with their name.
        const auto nowM = std::chrono::steady_clock::now();
        for (const auto& mk : sm->markers()) {
            const float age = std::chrono::duration<float>(nowM - mk.at).count();
            const float pulse = 1.f + 0.25f * std::sin(age * 6.f);
            const float radius = 28.f * pulse / myZoom;
            const auto c = colorFor(mk.peer);
            CCPoint ring[40];
            for (int i = 0; i < 40; ++i) {
                const float a = static_cast<float>(i) / 40.f * 6.2831853f;
                ring[i] = CCPoint(mk.x + std::cos(a) * radius, mk.y + std::sin(a) * radius);
            }
            const float alpha = std::max(0.f, 1.f - age / 8.f);
            m_draw->drawPolygon(ring, 40, ccColor4F{c.r / 255.f, c.g / 255.f, c.b / 255.f, .12f * alpha}, 2.f / myZoom,
                                ccColor4F{c.r / 255.f, c.g / 255.f, c.b / 255.f, alpha});
        }
        // Players who left.
        for (auto it = m_trails.begin(); it != m_trails.end();) {
            if (!trails.contains(it->first)) {
                for (CCNode* n : {static_cast<CCNode*>(it->second.draw), static_cast<CCNode*>(it->second.icon1),
                                  static_cast<CCNode*>(it->second.icon2), static_cast<CCNode*>(it->second.name)}) {
                    if (n) n->removeFromParent();
                }
                it = m_trails.erase(it);
            } else {
                ++it;
            }
        }
    }

    void redraw(float myZoom) {
        auto* sm = SessionManager::get();
        auto list = sm->presences();
        m_draw->clear();
        std::map<sync::PeerId, bool> seen;
        const auto win = CCDirector::sharedDirector()->getWinSize();
        const auto& trails = sm->playTrails();
        const auto now = std::chrono::steady_clock::now();
        for (auto& p : list) {
            // A player who is playtesting isn't looking at the editor: no frame until they stop.
            if (auto t = trails.find(p.peer); t != trails.end() && t->second.last.playing() &&
                                              now - t->second.updated < std::chrono::milliseconds(1500)) {
                continue;
            }
            seen[p.peer] = true;
            auto& s = m_shown[p.peer];
            if (!s.init) { s = {p.x, p.y, p.zoom, true}; }
            // Ease towards the latest position so movement looks smooth at 10 updates per second.
            s.x += (p.x - s.x) * .35f;
            s.y += (p.y - s.y) * .35f;
            s.zoom += (p.zoom - s.zoom) * .35f;

            const float hw = win.width / 2.f / s.zoom, hh = win.height / 2.f / s.zoom;
            CCPoint verts[4] = {{s.x - hw, s.y - hh}, {s.x + hw, s.y - hh}, {s.x + hw, s.y + hh}, {s.x - hw, s.y + hh}};
            const auto c = colorFor(p.peer);
            ccColor4F border{c.r / 255.f, c.g / 255.f, c.b / 255.f, .9f};
            ccColor4F fill{0.f, 0.f, 0.f, 0.f};  // outline only: the view itself stays clear
            m_draw->drawPolygon(verts, 4, fill, 0.6f / myZoom, border);  // thin outline

            auto*& label = m_labels[p.peer];
            if (!label) {
                label = CCLabelBMFont::create(sm->peerName(p.peer).c_str(), "bigFont.fnt");
                label->setAnchorPoint({0.f, 0.f});
                label->setColor(c);
                m_frameLayer->addChild(label);
            }
            label->setScale(.45f / myZoom);
            label->setPosition({s.x - hw + 4.f / myZoom, s.y + hh + 2.f / myZoom});
        }
        // Players who left.
        for (auto it = m_labels.begin(); it != m_labels.end();) {
            if (!seen.contains(it->first)) {
                it->second->removeFromParent();
                m_shown.erase(it->first);
                it = m_labels.erase(it);
            } else {
                ++it;
            }
        }
    }

private:
    CCNode* m_trailLayer = nullptr;
    CCNode* m_frameLayer = nullptr;
    std::map<sync::PeerId, TrailView> m_trails;
    CCDrawNode* m_draw = nullptr;
    CCNode* m_collabLayer = nullptr;
    CCDrawNode* m_collabDraw = nullptr;
    std::map<sync::PeerId, CCLabelBMFont*> m_editLabels;
    std::map<sync::PeerId, CCLabelBMFont*> m_cursorLabels;
    std::map<sync::PeerId, Shown> m_cursorShown;
    std::vector<CCSprite*> m_lockIcons;
    std::map<sync::PeerId, CCLabelBMFont*> m_labels;
    std::map<sync::PeerId, Shown> m_shown;
};

} // namespace

namespace {

// Puts `node` (a child of `parent`) exactly over `objectLayer`: same origin, zoom and rotation, so
// it can draw in level coordinates without being inside the level.
void matchTransform(CCNode* node, CCNode* parent, CCNode* objectLayer) {
    const auto o = parent->convertToNodeSpace(objectLayer->convertToWorldSpace({0.f, 0.f}));
    const auto ax = parent->convertToNodeSpace(objectLayer->convertToWorldSpace({100.f, 0.f}));
    const auto ay = parent->convertToNodeSpace(objectLayer->convertToWorldSpace({0.f, 100.f}));
    const CCPoint vx = ax - o, vy = ay - o;
    const float sx = std::sqrt(vx.x * vx.x + vx.y * vx.y) / 100.f;
    const float sy = std::sqrt(vy.x * vy.x + vy.y * vy.y) / 100.f;
    const bool flipped = vx.x * vy.y - vx.y * vy.x < 0.f;
    node->setAnchorPoint({0.f, 0.f});
    node->setPosition(o);
    node->setScaleX(sx);
    node->setScaleY(flipped ? -sy : sy);
    node->setRotation(-std::atan2(vx.y, vx.x) * 57.29578f);
}

// Exactly one overlay: find it by type under `parent` (and drop duplicates, whose frames and names
// would otherwise stay frozen on screen).
PresenceOverlay* findOverlay(CCNode* parent, bool keep) {
    PresenceOverlay* overlay = nullptr;
    if (!parent) return nullptr;
    if (auto* children = parent->getChildren()) {
        std::vector<PresenceOverlay*> found;
        for (auto* child : CCArrayExt<CCNode*>(children)) {
            if (auto* o = typeinfo_cast<PresenceOverlay*>(child)) found.push_back(o);
        }
        for (std::size_t i = 0; i < found.size(); ++i) {
            if (i == 0 && keep) overlay = found[i];
            else found[i]->removeFromParent();
        }
    }
    return overlay;
}

} // namespace

void updatePresence(LevelEditorLayer* layer, bool paused, bool linked) {
    if (!layer || !layer->m_objectLayer) return;
    auto* sm = SessionManager::get();
    auto* objectLayer = layer->m_objectLayer;
    // The overlay lives under the editor UI (below its buttons), not inside the level: camera and
    // shader effects (bulge, shockwave...) render the level into a texture and would distort and
    // repeat anything drawn in it.
    CCNode* parent = layer->m_editorUI ? static_cast<CCNode*>(layer->m_editorUI) : static_cast<CCNode*>(layer);
    findOverlay(objectLayer, false);  // older versions drew inside the level
    PresenceOverlay* overlay = findOverlay(parent, true);
    if (!sm->inSession() || !linked) {
        if (overlay) overlay->removeFromParent();
        return;
    }
    const bool showFrames = Mod::get()->getSettingValue<bool>("show-frames");
    const bool showTrails = Mod::get()->getSettingValue<bool>("show-trails");
    const float zoom = objectLayer->getScale();
    if (!paused) {
        const auto win = CCDirector::sharedDirector()->getWinSize();
        auto centre = objectLayer->convertToNodeSpace(CCPoint{win.width / 2.f, win.height / 2.f});
        // The mouse pointer, while it is over the level (not over the editor's bottom toolbar).
        // Phones and tablets have no mouse: the finger, while it touches the editor.
        std::optional<std::pair<float, float>> cursor;
#ifdef GEODE_IS_DESKTOP
        const auto mouse = geode::cocos::getMousePos();
#else
        const auto mouse = editorTouchPoint().value_or(CCPoint{-1.f, -1.f});
#endif
        const float toolbar = layer->m_editorUI ? layer->m_editorUI->m_toolbarHeight : 0.f;
        if (kCollabFeatures && mouse.x >= 0.f && mouse.y > toolbar && mouse.x <= win.width && mouse.y <= win.height) {
            auto at = objectLayer->convertToNodeSpace(mouse);
            cursor = std::pair{at.x, at.y};
        }
        sm->setLocalPresence(centre.x, centre.y, zoom, cursor);
    }
    if (!overlay) {
        overlay = PresenceOverlay::create();
        if (!overlay) return;
        overlay->setTag(kOverlayTag);
        overlay->setID("presence-overlay"_spr);
        parent->addChild(overlay, -1000);
    }
    // While this player is playtesting the overlay is hidden; everyone else's view keeps updating.
    overlay->setVisible(!paused);
    if (paused) return;
    matchTransform(overlay, parent, objectLayer);
    const float z = zoom > 0.01f ? zoom : 1.f;
    overlay->showFrames(showFrames);
    overlay->showTrails(showTrails);
    if (showFrames) overlay->redraw(z);
    if constexpr (kCollabFeatures) overlay->redrawCollab(z, Mod::get()->getSettingValue<bool>("show-cursors"));
    overlay->redrawPlaytests(z);  // keeps trails complete even while hidden
}

bool focusOnPlayer(std::uint16_t peer) {
    auto* layer = LevelEditorLayer::get();
    if (!layer || !layer->m_objectLayer) return false;
    for (auto& p : SessionManager::get()->presences()) {
        if (p.peer != peer) continue;
        // Inverse of updatePresence: the view centre (p.x, p.y) goes to the middle of the screen.
        auto* objectLayer = layer->m_objectLayer;
        const float scale = objectLayer->getScale();
        const auto win = CCDirector::sharedDirector()->getWinSize();
        const auto parentCentre = objectLayer->getParent()
                                      ? objectLayer->getParent()->convertToNodeSpace(CCPoint{win.width / 2.f, win.height / 2.f})
                                      : CCPoint{win.width / 2.f, win.height / 2.f};
        objectLayer->setPosition({parentCentre.x - p.x * scale, parentCentre.y - p.y * scale});
        if (auto* ui = EditorUI::get()) ui->constrainGameLayerPosition();
        return true;
    }
    return false;
}

} // namespace nexlevel::mod
