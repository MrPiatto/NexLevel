// cocos2d APIs used: CCDrawNode::create/clear/drawPolygon/drawSegment, CCSprite, CCLabelTTF,
// CCNode::convertToNodeSpace, CCDirector::getWinSize.
// GD (bindings 2.2091): GJBaseGameLayer::m_objectLayer, SimplePlayer::create / updatePlayerFrame / setColor.
#include "presence_overlay.hpp"

#include "community_client.hpp"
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
ccColor4F tint(ccColor3B c, float a) { return {c.r / 255.f, c.g / 255.f, c.b / 255.f, a}; }

constexpr int kArrowTag = 77;
CCSprite* part(const char* file, ccColor3B color = {255, 255, 255}) {
    auto* s = CCSprite::create((std::string(GEODE_MOD_ID) + "/" + file).c_str());
    if (s) s->setColor(color);
    return s;
}

// A dark label with a coloured edge: the player's picture, their name and what they are doing.
// Its size is in screen points; the caller scales it by 1/zoom so it stays readable.
CCNode* nameTag(std::uint32_t account, const std::string& name, const std::string& doing, ccColor3B color) {
    constexpr float h = 12.f;
    auto* label = kit::text(name, 6.3f, kit::kText, 1);
    auto* extra = doing.empty() ? nullptr : kit::text(doing, 6.f, color, 1);
    const float nameW = label->getContentSize().width;
    const float w = 13.5f + nameW + (extra ? 3.f + extra->getContentSize().width : 0.f) + 5.f;
    auto* node = kit::pill({w, h}, kit::rgba(16, 18, 38, .97f), kit::rgba(color, 1.f), .8f);
    auto* face = community::accountAvatar(account, name, color, 4.3f);
    face->setAnchorPoint({.5f, .5f});
    face->setPosition({6.4f, h / 2.f});
    node->addChild(face, 3);
    label->setAnchorPoint({0.f, .5f});
    label->setPosition({13.f, h / 2.f});
    node->addChild(label, 3);
    if (extra) {
        extra->setAnchorPoint({0.f, .5f});
        extra->setPosition({16.f + nameW, h / 2.f});
        node->addChild(extra, 3);
    }
    return node;
}

// A label kept from frame to frame, made again only when its text or colour changes.
struct Tag {
    CCNode* node = nullptr;
    std::string key;
    bool used = false;
    void show(CCNode* parent, int z, std::uint32_t account, const std::string& name, const std::string& doing, ccColor3B color, CCPoint at, CCPoint anchor, float scale) {
        std::string now = std::to_string(account) + name + "\n" + doing + "\n" + std::to_string(color.r * 65536 + color.g * 256 + color.b);
        if (!node || key != now) {
            if (node) node->removeFromParent();
            node = nameTag(account, name, doing, color);
            parent->addChild(node, z);
            key = std::move(now);
        }
        used = true;
        node->setVisible(true);
        node->setAnchorPoint(anchor);
        node->setScale(scale);
        node->setPosition(at);
    }
};

// Four rounded corners around an area.
struct Corners {
    CCSprite* at[4] = {};
    bool make(CCNode* parent, int z) {
        for (auto*& s : at) {
            if (s) continue;
            s = part("ov_corner.png");
            if (!s) return false;
            s->setAnchorPoint({2.4f / 16.f, 1.f - 2.4f / 16.f});  // the bend of the line, not the picture's edge
            parent->addChild(s, z);
        }
        return true;
    }
    void place(const CCRect& r, ccColor3B color, float size) {
        const CCPoint p[4] = {{r.getMinX(), r.getMaxY()}, {r.getMaxX(), r.getMaxY()}, {r.getMaxX(), r.getMinY()}, {r.getMinX(), r.getMinY()}};
        for (int i = 0; i < 4; ++i) {
            const float s = size / std::max(1.f, at[i]->getContentSize().width);
            at[i]->setVisible(true);
            at[i]->setColor(color);
            at[i]->setPosition(p[i]);
            at[i]->setScaleX(i == 1 || i == 2 ? -s : s);
            at[i]->setScaleY(i >= 2 ? -s : s);
        }
    }
    void hide() {
        for (auto* s : at) if (s) s->setVisible(false);
    }
};
// Things drawn a different number of times each frame: taken in order, the rest hidden.
template <class T>
struct Pool {
    std::vector<T> items;
    std::size_t used = 0;
};

struct Pointer {
    CCNode* node = nullptr;
    CCPoint at;
    std::chrono::steady_clock::time_point moved{};
};
struct Pin {
    CCNode* node = nullptr;   // the pin itself, tip at (0, 0)
    CCSprite* ring[3] = {};
    CCSprite* beam = nullptr;
    CCNode* bubble = nullptr;  // at the edge of the screen while the spot is out of view
    CCNode* bubbleArrow = nullptr;
};

// Rectangles close to each other become one group (a player can lock things in different places).
struct Group {
    CCRect box;
    std::size_t count = 0;
};
CCRect unite(const CCRect& a, const CCRect& b) {
    const float x = std::min(a.getMinX(), b.getMinX()), y = std::min(a.getMinY(), b.getMinY());
    return {x, y, std::max(a.getMaxX(), b.getMaxX()) - x, std::max(a.getMaxY(), b.getMaxY()) - y};
}
void addToGroups(std::vector<Group>& groups, CCRect r) {
    constexpr float kNear = 32.f;  // about one block
    Group g{r, 1};
    for (bool again = true; again;) {  // the bigger group may now reach others
        again = false;
        for (std::size_t i = 0; i < groups.size(); ++i) {
            const CCRect wide{g.box.origin.x - kNear, g.box.origin.y - kNear, g.box.size.width + kNear * 2.f, g.box.size.height + kNear * 2.f};
            if (!wide.intersectsRect(groups[i].box)) continue;
            g.box = unite(g.box, groups[i].box);
            g.count += groups[i].count;
            groups.erase(groups.begin() + static_cast<std::ptrdiff_t>(i));
            again = true;
            break;
        }
    }
    groups.push_back(g);
}

// Diagonal stripes over a rectangle, lined up from one object to the next.
void drawStripes(CCDrawNode* draw, const CCRect& r, ccColor4F color) {
    float step = 7.f;
    const float across = r.size.width + r.size.height;
    if (across / step > 26.f) step = across / 26.f;  // huge objects: wider stripes instead of hundreds
    const float thick = step * .4f;
    const float lo = r.getMinX() - r.getMaxY(), hi = r.getMaxX() - r.getMinY();  // x - y over the rectangle
    for (float c = std::floor(lo / step) * step; c < hi; c += step) {
        // the part of the rectangle between x - y = c and x - y = c + thick
        std::vector<CCPoint> poly{{r.getMinX(), r.getMinY()}, {r.getMaxX(), r.getMinY()}, {r.getMaxX(), r.getMaxY()}, {r.getMinX(), r.getMaxY()}};
        auto clip = [&](float limit, float sign) {
            std::vector<CCPoint> out;
            for (std::size_t i = 0; i < poly.size(); ++i) {
                const CCPoint a = poly[i], b = poly[(i + 1) % poly.size()];
                const float da = sign * (a.x - a.y - limit), db = sign * (b.x - b.y - limit);
                if (da >= 0.f) out.push_back(a);
                if ((da > 0.f && db < 0.f) || (da < 0.f && db > 0.f)) {
                    const float t = da / (da - db);
                    out.push_back({a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t});
                }
            }
            poly = std::move(out);
        };
        clip(c, 1.f);
        if (poly.size() >= 3) clip(c + thick, -1.f);
        if (poly.size() >= 3) draw->drawPolygon(poly.data(), static_cast<unsigned int>(poly.size()), color, 0.f, color);
    }
}

// One playtesting player as seen from the editor: their trail and their icon(s).
struct TrailView {
    CCDrawNode* draw = nullptr;
    SimplePlayer* icon1 = nullptr;
    SimplePlayer* icon2 = nullptr;
    CCNode* name = nullptr;
    std::uint16_t session = 0xFFFF;
    std::size_t drawn1 = 0, drawn2 = 0;
    int mode1 = -1, mode2 = -1;
    int icon1Id = -1, icon2Id = -1;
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
        // GD's draw node expects colours already multiplied by their alpha: a light tint came out solid.
        m_draw->setBlendFunc({GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA});
        m_boardLayer = CCNode::create();
        this->addChild(m_boardLayer, 1);
        m_boardDraw = CCDrawNode::create();
        m_boardDraw->setBlendFunc({GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA});
        m_boardLayer->addChild(m_boardDraw, 0);
        m_collabLayer = CCNode::create();
        this->addChild(m_collabLayer, 2);
        m_collabDraw = CCDrawNode::create();
        m_collabLayer->addChild(m_collabDraw, 0);
        m_collabDraw->setBlendFunc({GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA});
        m_markerLayer = CCNode::create();
        this->addChild(m_markerLayer, 3);
        return true;
    }

    // What this player can see, in level coordinates (with a margin in screen points).
    CCRect visibleArea(float margin) {
        const auto win = CCDirector::sharedDirector()->getWinSize();
        const auto a = this->convertToNodeSpace(CCPoint{-margin, -margin});
        const auto b = this->convertToNodeSpace(CCPoint{win.width + margin, win.height + margin});
        return {std::min(a.x, b.x), std::min(a.y, b.y), std::abs(b.x - a.x), std::abs(b.y - a.y)};
    }

    void fillRect(const CCRect& r, ccColor4F fill, ccColor4F line, float width) {
        CCPoint v[4] = {{r.getMinX(), r.getMinY()}, {r.getMaxX(), r.getMinY()}, {r.getMaxX(), r.getMaxY()}, {r.getMinX(), r.getMaxY()}};
        m_collabDraw->drawPolygon(v, 4, fill, width, line);
    }
    // Corners around a group of objects, a little outside of it.
    CCRect frameGroup(const CCRect& box, ccColor3B color, float px) {
        const float out = 3.f * px;
        const CCRect r{box.origin.x - out, box.origin.y - out, box.size.width + out * 2.f, box.size.height + out * 2.f};
        if (m_frames.used == m_frames.items.size()) m_frames.items.emplace_back();
        auto& f = m_frames.items[m_frames.used++];
        // corners never meet: on tiny groups they get smaller
        if (f.make(m_collabLayer, 2)) f.place(r, color, std::min(13.f * px, std::min(r.size.width, r.size.height) * .62f));
        return r;
    }

    // Others' selections, object locks and mouse pointers.
    void redrawCollab(float myZoom, bool showCursors) {
        auto* sm = SessionManager::get();
        const auto now = std::chrono::steady_clock::now();
        const float px = 1.f / myZoom;  // one screen point in the level
        const CCRect view = visibleArea(60.f);
        m_collabDraw->clear();
        m_frames.used = 0;
        for (auto& [_, tag] : m_editTags) tag.used = false;

        // Selections: a soft fill on each object, one frame around them all and who it is.
        for (const auto& [peer, ids] : sm->selections()) {
            const auto c = colorFor(peer);
            std::optional<CCRect> box;
            std::size_t filled = 0;
            for (auto id : ids) {
                auto r = objectRectOf(id);
                if (!r) continue;
                box = box ? unite(*box, *r) : *r;
                if (filled < 300 && view.intersectsRect(*r)) {
                    fillRect(*r, tint(c, .22f), tint(c, .6f), .5f * px);
                    ++filled;
                }
            }
            if (!box || !view.intersectsRect(*box)) continue;
            const CCRect r = frameGroup(*box, c, px);
            m_editTags[peer].show(m_collabLayer, 5, sm->accountOf(peer), sm->peerName(peer), "editing " + std::to_string(ids.size()), c, {r.getMinX(), r.getMaxY() + 2.f * px}, {0.f, 0.f},
                                  px);
        }
        for (auto it = m_editTags.begin(); it != m_editTags.end();) {
            if (it->second.used) {
                ++it;
                continue;
            }
            if (it->second.node) it->second.node->removeFromParent();
            it = m_editTags.erase(it);
        }

        // Locks: stripes on the objects, one frame and one padlock for each group (only on screen,
        // at most 120 objects). Red for a moment when this player tried to change one.
        const auto self = sm->selfId();
        const auto tried = sm->lockTried();
        std::map<sync::PeerId, std::vector<Group>> groups;
        std::optional<CCRect> triedBox;
        sync::PeerId triedOwner = 0;
        std::size_t shown = 0;
        for (const auto& [id, owner] : sm->locksList()) {
            if (shown >= 120) break;
            auto r = objectRectOf(id);
            if (!r || !view.intersectsRect(*r)) continue;
            ++shown;
            const auto c = colorFor(owner);
            const bool mine = self && owner == *self;
            if (!mine) fillRect(*r, {.04f, .05f, .13f, .5f}, tint(c, 0.f), 0.f);
            if (px < 2.5f) drawStripes(m_collabDraw, *r, tint(c, mine ? .22f : .42f));
            else fillRect(*r, tint(c, .25f), tint(c, 0.f), 0.f);  // zoomed far out: stripes would only flicker
            addToGroups(groups[owner], *r);
            if (!mine && tried && *tried == id) {
                triedBox = *r;
                triedOwner = owner;
            }
        }
        std::size_t icons = 0;
        bool told = false;
        for (auto& [owner, list] : groups) {
            for (auto& g : list) {
                const bool red = !told && triedBox && owner == triedOwner && g.box.intersectsRect(*triedBox);
                const ccColor3B c = red ? ccColor3B{255, 75, 99} : colorFor(owner);
                const CCRect r = frameGroup(g.box, c, px);
                if (icons == m_lockIcons.size()) {
                    auto* badge = kit::pill({14.f, 14.f}, kit::rgba(16, 18, 38, 1.f), kit::rgba(255, 255, 255, 1.f), 1.f);
                    auto* icon = kit::icon("lock", 7.6f, {255, 255, 255});
                    if (!icon) break;
                    icon->setPosition({7.f, 7.f});
                    badge->addChild(icon, 3);
                    m_collabLayer->addChild(badge, 4);
                    m_lockIcons.push_back({badge, icon});
                }
                auto& [badge, icon] = m_lockIcons[icons++];
                badge->setVisible(true);
                icon->setColor(c);
                badge->setScale(px);
                badge->setPosition({r.getMaxX(), r.getMaxY()});
                if (red) {
                    told = true;
                    m_lockTag.show(m_collabLayer, 6, sm->accountOf(owner), sm->peerName(owner), "locked this", c, {r.getMidX(), r.getMinY() - 3.f * px}, {.5f, 1.f}, px);
                }
            }
        }
        for (std::size_t i = icons; i < m_lockIcons.size(); ++i) m_lockIcons[i].first->setVisible(false);
        if (!told && m_lockTag.node) m_lockTag.node->setVisible(false);
        for (std::size_t i = m_frames.used; i < m_frames.items.size(); ++i) m_frames.items[i].hide();

        // Mouse pointers: an arrow in the player's colour with a white edge, their name on a label.
        std::map<sync::PeerId, bool> pointed;
        if (showCursors) {
            const auto& trails = sm->playTrails();
            for (const auto& p : sm->presences()) {
                if (!p.cursor) continue;
                if (auto t = trails.find(p.peer); t != trails.end() && t->second.last.playing() && now - t->second.updated < std::chrono::milliseconds(1500)) continue;
                if (!view.containsPoint({p.cx, p.cy})) continue;
                auto& ptr = m_pointers[p.peer];
                if (!ptr.node) ptr.node = makePointer(sm->accountOf(p.peer), sm->peerName(p.peer), colorFor(p.peer));
                if (!ptr.node) continue;
                pointed[p.peer] = true;
                if (auto* arrow = typeinfo_cast<CCSprite*>(ptr.node->getChildByTag(kArrowTag))) arrow->setColor(community::pointerColor(sm->accountOf(p.peer)).value_or(colorFor(p.peer)));
                ptr.node->setVisible(true);
                // Positions come about 16 times a second: it glides to the newest one (within a tenth of a
                // second), and jumps when it is new or far away. It grows a little with the zoom, never tiny.
                const CCPoint to{p.cx, p.cy};
                const float gone = std::chrono::duration<float>(now - ptr.moved).count();
                ptr.at = gone > .5f || to.getDistance(ptr.at) > 600.f ? to : ptr.at + (to - ptr.at) * (1.f - std::exp(-gone * 22.f));
                ptr.moved = now;
                ptr.node->setPosition(ptr.at);
                ptr.node->setScale(std::max(.75f, px));
            }
        }
        for (auto it = m_pointers.begin(); it != m_pointers.end();) {
            if (pointed.contains(it->first)) {
                ++it;
                continue;
            }
            if (it->second.node) it->second.node->removeFromParent();
            it = m_pointers.erase(it);
        }
    }

    // The tip of the arrow is at (0, 0).
    CCNode* makePointer(std::uint32_t account, const std::string& name, ccColor3B color) {
        auto* node = CCNode::create();
        constexpr float size = 14.f, tip = 2.f / 16.f;
        for (const char* file : {"ov_cursor.png", "ov_cursor_edge.png"}) {
            auto* s = part(file, std::string(file) == "ov_cursor.png" ? color : ccColor3B{255, 255, 255});
            if (!s) return nullptr;
            s->setAnchorPoint({tip, 1.f - tip});
            s->setScale(size / std::max(1.f, s->getContentSize().width));
            node->addChild(s);
            if (std::string(file) == "ov_cursor.png") s->setTag(kArrowTag);  // its colour can come from the shop
        }
        auto* label = kit::text(name, 5.8f, {16, 18, 43}, 1);
        const CCSize box{label->getContentSize().width + 15.f, 10.f};
        auto* back = kit::pill(box, kit::rgba(color, 1.f), kit::rgba(color, 1.f), 0.f);
        back->setAnchorPoint({0.f, 1.f});
        back->setPosition({8.5f, -11.f});
        label->setAnchorPoint({0.f, .5f});
        label->setPosition({11.f, box.height / 2.f});
        back->addChild(label, 3);
        auto* face = community::accountAvatar(account, name, color, 4.f);
        face->setAnchorPoint({.5f, .5f});
        face->setPosition({5.2f, box.height / 2.f});
        back->addChild(face, 3);
        node->addChild(back);
        m_collabLayer->addChild(node, 7);
        return node;
    }

    // Zones (a tint over their part of the level, dashed edges, whose it is) and notes (a bubble with its tip on the spot).
    void redrawBoard(float myZoom) {
        auto* sm = SessionManager::get();
        const auto* board = sm->board();
        const float px = 1.f / myZoom;
        const CCRect view = visibleArea(10.f), screen = visibleArea(0.f);
        m_boardDraw->clear();
        std::map<int, bool> shown;
        if (board) {
            const auto self = sm->selfId();
            const auto here = sm->peers();
            for (auto const& z : board->zones) {
                if (z.x1 < view.getMinX() || z.x0 > view.getMaxX()) continue;
                const bool mine = self && z.owner == *self;
                const bool awake = mine || std::any_of(here.begin(), here.end(), [&](auto const& p) { return p.id == z.owner; });
                const ccColor3B c = !awake ? ccColor3B{150, 156, 190} : mine ? ccColor3B{255, 200, 80} : colorFor(z.owner);
                const float x0 = std::max(z.x0, view.getMinX()), x1 = std::min(z.x1, view.getMaxX());
                CCPoint band[4] = {{x0, view.getMinY()}, {x1, view.getMinY()}, {x1, view.getMaxY()}, {x0, view.getMaxY()}};
                m_boardDraw->drawPolygon(band, 4, kit::rgba(c, awake ? .09f : .04f), 0.f, ccColor4F{0, 0, 0, 0});
                for (float x : {z.x0, z.x1}) {
                    if (x < view.getMinX() || x > view.getMaxX()) continue;
                    const float step = 11.f * px, from = std::floor(view.getMinY() / step) * step;
                    for (float y = from; y < view.getMaxY(); y += step) m_boardDraw->drawSegment({x, y}, {x, y + step * .55f}, .8f * px, kit::rgba(c, .95f));
                }
                // the label stays in the middle of the part on screen, under the editor's top buttons
                const int key = z.id;
                const std::string text = mine ? "Your zone" : z.name + "'s zone" + (awake ? "" : " (not here)");
                auto* tag = boardNode(key, text + std::to_string(c.r) + std::to_string(c.g), [&] {
                    const bool bright = (c.r * 299 + c.g * 587 + c.b * 114) / 1000 > 120;
                    auto* l = kit::text(text, 7.5f, bright ? ccColor3B{16, 18, 38} : kit::kText, 1);
                    const CCSize size{l->getContentSize().width + 14.f, 15.f};
                    auto* p = kit::pill(size, kit::rgba(c, 1.f), kit::rgba(c, 1.f), 0.f);
                    p->setAnchorPoint({.5f, .5f});
                    l->setPosition({size.width / 2.f, size.height / 2.f});
                    p->addChild(l, 3);
                    return p;
                });
                shown[key] = true;
                const float a = std::max(z.x0, screen.getMinX()), b = std::min(z.x1, screen.getMaxX());
                tag->setVisible(b > a);
                tag->setPosition({(a + b) / 2.f, screen.getMaxY() - 46.f * px});
                tag->setScale(px);
            }
            for (auto const& n : board->notes) {
                if (!view.containsPoint({n.x, n.y})) continue;
                const ccColor3B c = n.done ? ccColor3B{90, 230, 150} : self && n.author == *self ? ccColor3B{255, 200, 80} : ui::peerColor(n.author);
                const int key = 100000 + n.id;
                auto* bubble = boardNode(key, n.text + (n.done ? "1" : "0") + std::to_string(c.r), [&]() -> CCNode* {
                    auto* body = kit::wrappedText(n.text, 7.f, 112.f, n.done ? kit::kMuted : kit::kText);
                    auto* who = kit::text(n.name, 6.2f, c, 1);
                    auto* done = n.done ? kit::text("Done", 6.2f, kit::kGood, 1) : nullptr;
                    const float w = std::max({body->getContentSize().width, who->getContentSize().width + (done ? 30.f : 0.f), 44.f}) + 14.f, h = body->getContentSize().height + 20.f;
                    auto* node = CCNode::create();
                    auto* arrow = CCDrawNode::create();
                    CCPoint tip[3] = {{-5.f, 7.f}, {5.f, 7.f}, {0.f, 0.f}};
                    arrow->drawPolygon(tip, 3, kit::rgba(c, 1.f), 0.f, ccColor4F{0, 0, 0, 0});
                    node->addChild(arrow);
                    auto* back = kit::card({w, h}, 5.f, kit::rgba(16, 18, 38, .95f), kit::rgba(c, 1.f), .9f);
                    back->setAnchorPoint({.5f, 0.f});
                    back->setPosition({0.f, 6.5f});
                    node->addChild(back);
                    who->setAnchorPoint({0.f, .5f});
                    who->setPosition({7.f, h - 8.f});
                    back->addChild(who, 3);
                    if (done) {
                        done->setAnchorPoint({1.f, .5f});
                        done->setPosition({w - 7.f, h - 8.f});
                        back->addChild(done, 3);
                    }
                    body->setAnchorPoint({0.f, 1.f});
                    body->setPosition({7.f, h - 14.f});
                    back->addChild(body, 3);
                    return node;
                });
                shown[key] = true;
                bubble->setPosition({n.x, n.y});
                bubble->setScale(std::max(.6f, px * (n.done ? .75f : .95f)));
            }
        }
        std::erase_if(m_boardNodes, [&](auto& it) {
            if (shown.contains(it.first)) return false;
            it.second.second->removeFromParent();
            return true;
        });
    }
    // The node drawn for this zone or note, made again only when what it says changes.
    CCNode* boardNode(int key, const std::string& sig, std::function<CCNode*()> const& make) {
        auto& kept = m_boardNodes[key];
        if (kept.second && kept.first == sig) return kept.second;
        if (kept.second) kept.second->removeFromParent();
        kept = {sig, make()};
        m_boardLayer->addChild(kept.second, key >= 100000 ? 2 : 1);
        return kept.second;
    }

    // "Look here": a pin with the player's picture, a beam of light and rings on the ground. While
    // the spot is off the screen, a bubble at the edge points to it.
    void redrawMarkers(float myZoom) {
        auto* sm = SessionManager::get();
        const auto now = std::chrono::steady_clock::now();
        const float px = 1.f / myZoom;
        const auto win = CCDirector::sharedDirector()->getWinSize();
        const auto self = sm->selfId();
        std::map<std::pair<sync::PeerId, std::int64_t>, bool> alive;
        float bubbleY = 0.f;
        for (const auto& mk : sm->markers()) {
            const auto key = std::pair{mk.peer, static_cast<std::int64_t>(mk.at.time_since_epoch().count())};
            const float age = std::chrono::duration<float>(now - mk.at).count();
            if (age >= 8.f) continue;
            auto& pin = m_pins[key];
            const auto c = colorFor(mk.peer);
            if (!pin.node && !makePin(pin, sm->accountOf(mk.peer), sm->peerName(mk.peer), c)) {
                m_pins.erase(key);
                continue;
            }
            alive[key] = true;
            // drops in with a small bounce, fades at the end
            const float in = std::clamp(age / .35f, 0.f, 1.f), out = std::clamp((8.f - age) / .8f, 0.f, 1.f);
            const float bounce = 1.f + .12f * std::sin(in * 3.14159f) * (1.f - in * .3f);
            pin.node->setPosition({mk.x, mk.y + (1.f - in) * 40.f * px + std::sin(age * 3.f) * 1.2f * px});
            pin.node->setScale(std::max(.01f, px * in * bounce * out));
            pin.beam->setPosition({mk.x, mk.y});
            pin.beam->setScaleX(px * 24.f / std::max(1.f, pin.beam->getContentSize().width));
            pin.beam->setScaleY(px * 120.f / std::max(1.f, pin.beam->getContentSize().height));
            pin.beam->setOpacity(static_cast<GLubyte>(200.f * in * out));
            for (int i = 0; i < 3; ++i) {
                const float phase = std::fmod(age * .55f + static_cast<float>(i) / 3.f, 1.f);
                pin.ring[i]->setPosition({mk.x, mk.y});
                pin.ring[i]->setScale(px * (14.f + 48.f * phase) / std::max(1.f, pin.ring[i]->getContentSize().width));
                pin.ring[i]->setOpacity(static_cast<GLubyte>(255.f * (1.f - phase) * in * out));
            }

            // the bubble (not for this player's own spot)
            const auto screen = this->convertToWorldSpace({mk.x, mk.y});
            const bool off = screen.x < 0.f || screen.x > win.width || screen.y < 95.f || screen.y > win.height;  // 95: the editor's toolbar
            pin.bubble->setVisible(off && !(self && mk.peer == *self));
            if (!pin.bubble->isVisible()) continue;
            const CCPoint centre{win.width / 2.f, (win.height + 95.f) / 2.f};
            const float hw = win.width / 2.f - pin.bubble->getContentSize().width / 2.f - 8.f, hh = (win.height - 95.f) / 2.f - 46.f;
            const float dx = screen.x - centre.x, dy = screen.y - centre.y;
            const float k = 1.f / std::max({std::abs(dx) / hw, std::abs(dy) / hh, 1.f});
            const CCPoint at{centre.x + dx * k, centre.y + dy * k + bubbleY};
            bubbleY -= 24.f;  // two spots at once: one under the other
            pin.bubble->setPosition(this->convertToNodeSpace(at));
            pin.bubble->setScale(px * (.96f + .04f * std::sin(age * 7.f)) * std::max(.01f, out));
            pin.bubbleArrow->setRotation(-std::atan2(dy, dx) * 57.29578f);
        }
        for (auto it = m_pins.begin(); it != m_pins.end();) {
            if (alive.contains(it->first)) {
                ++it;
                continue;
            }
            for (CCNode* n : {it->second.node, static_cast<CCNode*>(it->second.beam), static_cast<CCNode*>(it->second.ring[0]), static_cast<CCNode*>(it->second.ring[1]),
                              static_cast<CCNode*>(it->second.ring[2]), it->second.bubble}) {
                if (n) n->removeFromParent();
            }
            it = m_pins.erase(it);
        }
    }
    bool makePin(Pin& pin, std::uint32_t account, const std::string& name, ccColor3B color) {
        auto *fill = part("ov_pin.png", color), *edge = part("ov_pin_edge.png");
        pin.beam = part("ov_beam.png", color);
        for (auto*& r : pin.ring) r = part("ov_ring.png", color);
        if (!fill || !edge || !pin.beam || !pin.ring[0] || !pin.ring[1] || !pin.ring[2]) return false;
        pin.beam->setAnchorPoint({.5f, 0.f});
        pin.beam->setBlendFunc({GL_SRC_ALPHA, GL_ONE});
        m_markerLayer->addChild(pin.beam, 0);
        for (auto* r : pin.ring) m_markerLayer->addChild(r, 1);
        // 32 x 44 with the tip 2 points above the bottom
        pin.node = CCNode::create();
        constexpr float w = 30.f, k = w / 32.f;
        for (auto* s : {fill, edge}) {
            s->setAnchorPoint({.5f, 2.f / 44.f});
            s->setScale(w / std::max(1.f, s->getContentSize().width));
            pin.node->addChild(s);
        }
        auto* face = community::accountAvatar(account, name, color, 9.f);
        face->setAnchorPoint({.5f, .5f});
        face->setPosition({0.f, 26.4f * k});
        pin.node->addChild(face, 2);
        auto* text = kit::text("Look here!", 7.f, kit::kText, 1);
        const CCSize box{text->getContentSize().width + 12.f, 13.f};
        auto* label = kit::pill(box, kit::rgba(16, 18, 38, .97f), kit::rgba(color, 1.f), .9f);
        text->setPosition({box.width / 2.f, box.height / 2.f});
        label->addChild(text, 3);
        label->setPosition({0.f, 51.f});
        pin.node->addChild(label, 2);
        m_markerLayer->addChild(pin.node, 2);

        auto* say = kit::text("Look here!", 7.f, kit::kText, 1);
        const CCSize size{say->getContentSize().width + 39.f, 20.f};
        pin.bubble = kit::pill(size, kit::rgba(16, 18, 38, .97f), kit::rgba(color, 1.f), 1.f);
        pin.bubble->setAnchorPoint({.5f, .5f});
        auto* who = community::accountAvatar(account, name, color, 7.6f);
        who->setAnchorPoint({.5f, .5f});
        who->setPosition({10.f, 10.f});
        pin.bubble->addChild(who, 3);
        say->setAnchorPoint({0.f, .5f});
        say->setPosition({20.5f, 10.f});
        pin.bubble->addChild(say, 3);
        pin.bubbleArrow = kit::icon("play", 9.f, color);
        if (!pin.bubbleArrow) pin.bubbleArrow = CCNode::create();
        pin.bubbleArrow->setPosition({size.width - 10.f, 10.f});
        pin.bubble->addChild(pin.bubbleArrow, 3);
        m_markerLayer->addChild(pin.bubble, 5);
        return true;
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
                v.name = nameTag(sm->accountOf(peer), sm->peerName(peer), "testing", c);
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
            v.name->setScale(1.f / myZoom);
            const float iconScale = t.last.scale1 > 0.05f ? t.last.scale1 : 1.f;
            v.name->setPosition({t.last.x1, t.last.y1 + 17.f * iconScale + 2.f / myZoom});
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

    // Other players' views: rounded corners, a light dotted line between them and who it is.
    void redraw(float myZoom) {
        auto* sm = SessionManager::get();
        m_draw->clear();
        std::map<sync::PeerId, bool> seen;
        const float px = 1.f / myZoom;
        const auto win = CCDirector::sharedDirector()->getWinSize();
        const auto& trails = sm->playTrails();
        const auto now = std::chrono::steady_clock::now();
        for (auto& p : sm->presences()) {
            // A player who is playtesting isn't looking at the editor: no frame until they stop.
            if (auto t = trails.find(p.peer); t != trails.end() && t->second.last.playing() &&
                                              now - t->second.updated < std::chrono::milliseconds(1500)) {
                continue;
            }
            seen[p.peer] = true;
            auto& v = m_views[p.peer];
            if (!v.init) {
                v.x = p.x;
                v.y = p.y;
                v.zoom = p.zoom;
                v.init = true;
            }
            // Ease towards the latest position so movement looks smooth at 10 updates per second.
            v.x += (p.x - v.x) * .35f;
            v.y += (p.y - v.y) * .35f;
            v.zoom += (p.zoom - v.zoom) * .35f;

            const float hw = win.width / 2.f / v.zoom, hh = win.height / 2.f / v.zoom;
            const CCRect r{v.x - hw, v.y - hh, hw * 2.f, hh * 2.f};
            const auto c = colorFor(p.peer);
            // dots: at most 60 on each side, however far the view is zoomed out
            const CCPoint corner[5] = {{r.getMinX(), r.getMinY()}, {r.getMaxX(), r.getMinY()}, {r.getMaxX(), r.getMaxY()}, {r.getMinX(), r.getMaxY()}, {r.getMinX(), r.getMinY()}};
            for (int side = 0; side < 4; ++side) {
                const CCPoint a = corner[side], b = corner[side + 1];
                const float len = std::abs(b.x - a.x) + std::abs(b.y - a.y);
                const int n = std::clamp(static_cast<int>(len / (7.f * px)), 1, 60);
                const float dash = std::min(2.f * px, len / static_cast<float>(n) * .4f) / len;
                for (int i = 1; i < n; ++i) {
                    const float t0 = static_cast<float>(i) / static_cast<float>(n);
                    m_draw->drawSegment({a.x + (b.x - a.x) * t0, a.y + (b.y - a.y) * t0}, {a.x + (b.x - a.x) * (t0 + dash), a.y + (b.y - a.y) * (t0 + dash)}, .35f * px,
                                        tint(c, .55f));
                }
            }
            if (v.corners.make(m_frameLayer, 1)) v.corners.place(r, c, std::min(22.f * px, hh * .7f));
            v.tag.show(m_frameLayer, 2, sm->accountOf(p.peer), sm->peerName(p.peer), "view", c, {r.getMinX() + 9.f * px, r.getMaxY()}, {0.f, .5f}, px);
        }
        // Players who left.
        for (auto it = m_views.begin(); it != m_views.end();) {
            if (seen.contains(it->first)) {
                ++it;
                continue;
            }
            for (auto* s : it->second.corners.at) if (s) s->removeFromParent();
            if (it->second.tag.node) it->second.tag.node->removeFromParent();
            it = m_views.erase(it);
        }
    }

private:
    struct View {
        float x = 0, y = 0, zoom = 1;
        bool init = false;
        Corners corners;
        Tag tag;
    };
    CCNode* m_trailLayer = nullptr;
    CCNode* m_frameLayer = nullptr;
    CCNode* m_collabLayer = nullptr;
    CCNode* m_markerLayer = nullptr;
    CCNode* m_boardLayer = nullptr;
    CCDrawNode* m_boardDraw = nullptr;
    std::map<int, std::pair<std::string, CCNode*>> m_boardNodes;
    CCDrawNode* m_draw = nullptr;
    CCDrawNode* m_collabDraw = nullptr;
    std::map<sync::PeerId, TrailView> m_trails;
    std::map<sync::PeerId, View> m_views;
    std::map<sync::PeerId, Tag> m_editTags;
    Tag m_lockTag;
    std::map<sync::PeerId, Pointer> m_pointers;
    Pool<Corners> m_frames;
    std::vector<std::pair<CCNode*, CCSprite*>> m_lockIcons;
    std::map<std::pair<sync::PeerId, std::int64_t>, Pin> m_pins;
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
        if (mouse.x >= 0.f && mouse.y > toolbar && mouse.x <= win.width && mouse.y <= win.height) {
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
    overlay->redrawCollab(z, Mod::get()->getSettingValue<bool>("show-cursors"));
    overlay->redrawBoard(z);
    overlay->redrawMarkers(z);
    overlay->redrawPlaytests(z);  // keeps trails complete even while hidden
}

// Inverse of updatePresence: this spot of the level goes to the middle of the screen.
bool focusOnSpot(float x, float y) {
    auto* layer = LevelEditorLayer::get();
    if (!layer || !layer->m_objectLayer) return false;
    auto* objectLayer = layer->m_objectLayer;
    const float scale = objectLayer->getScale();
    const auto win = CCDirector::sharedDirector()->getWinSize();
    const CCPoint middle{win.width / 2.f, win.height / 2.f};
    const auto centre = objectLayer->getParent() ? objectLayer->getParent()->convertToNodeSpace(middle) : middle;
    objectLayer->setPosition({centre.x - x * scale, centre.y - y * scale});
    if (auto* ui = EditorUI::get()) ui->constrainGameLayerPosition();
    return true;
}

bool focusOnPlayer(std::uint16_t peer) {
    for (auto& p : SessionManager::get()->presences()) {
        if (p.peer == peer) return focusOnSpot(p.x, p.y);
    }
    return false;
}

} // namespace nexlevel::mod
