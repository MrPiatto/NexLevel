// Geode: ScrollLayer, web (creators.json, profile pictures), openLinkInBrowser.
#include "creators.hpp"

#include "community_client.hpp"
#include "geode_compat.hpp"
#include "toast.hpp"
#include "ui_common.hpp"
#include "ui_kit.hpp"

#include <Geode/ui/ScrollLayer.hpp>
#include <Geode/utils/web.hpp>

#include <optional>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <string>
#include <vector>

using namespace geode::prelude;

namespace nexlevel::mod {

namespace {

constexpr const char* kCreatorsUrl = "https://raw.githubusercontent.com/MrPiatto/NexLevel/main/creators.json";

struct Creator {
    std::string name;    // shown name
    std::string handle;  // TikTok username, without @
    std::string note;    // why we thank them (short)
};

// Built-in copy of creators.json (used until the online list arrives, or if it can't be read).
std::vector<Creator> builtIn() {
    return {
        {"KingZac", "kingzac6374", ""},
    };
}

std::vector<Creator> g_creators = builtIn();
bool g_loaded = false;
arc::TaskHandle<void> g_fetch;

// "https://www.tiktok.com/@user?lang=en" -> "user". Only TikTok profile links are accepted.
std::string handleFrom(const std::string& link) {
    const std::string prefixes[] = {"https://www.tiktok.com/@", "https://tiktok.com/@"};
    for (const auto& p : prefixes) {
        if (link.rfind(p, 0) != 0) continue;
        std::string h = link.substr(p.size());
        h = h.substr(0, h.find_first_of("/?#"));
        for (char c : h) {
            if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '.')) return {};
        }
        return h.size() <= 32 ? h : std::string{};
    }
    return {};
}

std::string profileUrl(const Creator& c) { return "https://www.tiktok.com/@" + c.handle; }
// Profile pictures: first the PNG that the "Creators" GitHub workflow refreshes from TikTok every day
// (creators/avatars/<handle>.png, always a PNG the game can open), then straight from unavatar.io.
std::string repoPictureUrl(const Creator& c) {
    return "https://raw.githubusercontent.com/MrPiatto/NexLevel/main/creators/avatars/" + c.handle + ".png";
}
std::string directPictureUrl(const Creator& c) { return "https://unavatar.io/tiktok/" + c.handle + "?ttl=1h&fallback=false"; }

// Image format from the first bytes (the game opens PNG and JPEG; WebP may work depending on the game).
std::optional<CCImage::EImageFormat> sniffFormat(const std::vector<std::uint8_t>& d) {
    if (d.size() > 8 && d[0] == 0x89 && d[1] == 'P' && d[2] == 'N' && d[3] == 'G') return CCImage::kFmtPng;
    if (d.size() > 3 && d[0] == 0xFF && d[1] == 0xD8) return CCImage::kFmtJpg;
    if (d.size() > 12 && d[0] == 'R' && d[1] == 'I' && d[2] == 'F' && d[3] == 'F' && d[8] == 'W' && d[9] == 'E' && d[10] == 'B' && d[11] == 'P')
        return CCImage::kFmtWebp;
    return std::nullopt;
}

// The pictures, kept for the whole game: from the disk at once, then refreshed once a day. When the
// download fails it is tried again (5, 10, 20... s) while the column is on screen.
struct Picture {
    Ref<CCTexture2D> texture;
    bool started = false, busy = false, fresh = false;
    int tries = 0;
    std::chrono::steady_clock::time_point next{};
};
std::map<std::string, Picture> g_pictures;  // by handle
std::vector<arc::TaskHandle<void>> g_downloads;

std::filesystem::path pictureFile(const std::string& handle) {
    return compat::stdPath(Mod::get()->getSaveDir()) / "pictures" / ("creator_" + handle + ".img");
}
void download(const Creator& c, int source) {
    auto& p = g_pictures[c.handle];
    p.busy = true;
    g_downloads.push_back(geode::async::spawn(
        web::WebRequest().timeout(compat::seconds(15)).followRedirects(true).header("User-Agent", "Mozilla/5.0 (NexLevel)").get(source == 0 ? repoPictureUrl(c) : directPictureUrl(c)),
        [c, source](web::WebResponse res) {
            std::vector<std::uint8_t> data;
            if (res.ok()) data.assign(res.data().begin(), res.data().end());
            geode::queueInMainThread([c, source, data = std::move(data), code = res.code()] {
                auto& pic = g_pictures[c.handle];
                pic.busy = false;
                const auto format = sniffFormat(data);
                auto* tex = format ? community::roundTexture(data, *format) : nullptr;
                if (tex) {
                    pic.texture = tex;
                    pic.fresh = true;
                    std::error_code ec;
                    std::filesystem::create_directories(pictureFile(c.handle).parent_path(), ec);
                    std::ofstream(pictureFile(c.handle), std::ios::binary).write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
                    return;
                }
                log::info("NexLevel: profile picture of @{} not at source {} (HTTP {})", c.handle, source, code);
                if (source == 0) {
                    download(c, 1);
                    return;
                }
                pic.next = std::chrono::steady_clock::now() + std::chrono::seconds(5 << std::min(pic.tries++, 6));
            });
        }));
}
// The picture if it's here; otherwise (or when it's old) asks for it.
CCTexture2D* creatorPicture(const Creator& c) {
    auto& p = g_pictures[c.handle];
    if (!p.started) {
        p.started = true;
        const auto file = pictureFile(c.handle);
        std::ifstream in(file, std::ios::binary);
        const std::vector<std::uint8_t> bytes{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
        if (const auto format = sniffFormat(bytes)) p.texture = community::roundTexture(bytes, *format);
        std::error_code ec;
        const auto written = std::filesystem::last_write_time(file, ec);
        p.fresh = p.texture && !ec && std::filesystem::file_time_type::clock::now() - written < std::chrono::hours(24);
    }
    if (!p.fresh && !p.busy && std::chrono::steady_clock::now() >= p.next) download(c, 0);
    return p.texture;
}

// A scrolling column of creators: round profile picture, name, @handle, TikTok button.
class CreatorsColumn : public CCNode {
public:
    static CreatorsColumn* create(CCSize size) {
        auto* ret = new CreatorsColumn();
        if (ret->init(size)) {
            ret->autorelease();
            return ret;
        }
        delete ret;
        return nullptr;
    }

    void rebuild() {
        auto* content = m_scroll->m_contentLayer;
        content->removeAllChildren();
        m_rings.clear();
        m_faces.clear();
        const CCSize view = m_scroll->getContentSize();
        constexpr float kItem = 88.f;
        const float total = std::max(view.height, kItem * static_cast<float>(g_creators.size()));
        content->setContentSize({view.width, total});
        if (g_creators.empty()) {
            auto* t = kit::text(g_loaded ? "Coming soon" : "Loading...", 7.f, kit::kMuted);
            t->setPosition({view.width / 2.f, total - 20.f});
            content->addChild(t);
        }
        auto* menu = CCMenu::create();
        menu->setPosition({0.f, 0.f});
        menu->setContentSize({view.width, total});
        content->addChild(menu, 2);
        for (std::size_t i = 0; i < g_creators.size(); ++i) {
            const auto& c = g_creators[i];
            const float top = total - static_cast<float>(i) * kItem;
            const float cx = view.width / 2.f;
            auto* card = kit::card({view.width - 4.f, 80.f}, 9.f, kit::rgba(30, 34, 66, .85f), kit::rgba(kit::kViolet, .3f), .6f);
            card->setPosition({cx, top - 43.f});
            content->addChild(card);
            // Round profile picture (the letter shows until it loads, or if it can't).
            const float r = 13.f, py = top - 21.f;
            auto* fallback = kit::avatar(c.name, kit::kViolet, r);
            fallback->setPosition({cx, py});
            content->addChild(fallback, 1);
            m_faces.push_back({c, fallback, r, nullptr});
            // Animated TikTok-coloured ring around the picture (drawn by drawFrame).
            auto* ring = CCDrawNode::create();
            ring->setPosition({cx, py});
            content->addChild(ring, 2);
            m_rings.push_back(ring);
            auto* name = kit::text(c.name, 7.5f, kit::kText, 1);
            if (name->getContentSize().width > view.width - 12.f) name->setScale((view.width - 12.f) / name->getContentSize().width);
            name->setPosition({cx, top - 42.f});
            content->addChild(name, 1);
            auto* handle = kit::text("@" + c.handle, 5.5f, kit::kMuted);
            if (handle->getContentSize().width > view.width - 12.f) handle->setScale((view.width - 12.f) / handle->getContentSize().width);
            handle->setPosition({cx, top - 51.f});
            content->addChild(handle, 1);
            auto* open = kit::button("TikTok", {56.f, 15.f}, kit::Style::Primary, this, menu_selector(CreatorsColumn::onOpen), 6.5f);
            open->setTag(static_cast<int>(i));
            open->setPosition({cx, top - 68.f});
            menu->addChild(open);
        }
        m_scroll->scrollToTop();
        updatePictures(0.f);
        updateArrow(0.f);
    }

private:
    ScrollLayer* m_scroll = nullptr;
    struct Face {
        Creator creator;
        CCNode* letter;  // children of the scroll content
        float radius;
        CCTexture2D* shown;
    };
    std::vector<Face> m_faces;

    // Puts each picture over its letter as soon as it is here (or when a newer one arrives).
    void updatePictures(float) {
        for (auto& f : m_faces) {
            auto* tex = creatorPicture(f.creator);
            if (!tex || tex == f.shown) continue;
            f.shown = tex;
            auto* content = f.letter->getParent();
            const std::string id = "picture-" + f.creator.handle;
            if (auto* old = content->getChildByID(id)) old->removeFromParent();
            auto* pic = CCSprite::createWithTexture(tex);
            const auto size = pic->getContentSize();
            pic->setScale(f.radius * 2.f / std::max(1.f, std::min(size.width, size.height)));
            pic->setPosition(f.letter->getPosition());
            pic->setID(id);
            content->addChild(pic, 1);
            f.letter->setVisible(false);
        }
    }
    CCMenuItemSpriteExtra* m_arrow = nullptr;
    CCDrawNode* m_frame = nullptr;
    std::vector<CCDrawNode*> m_rings;  // around the profile pictures (children of the scroll content)
    float m_time = 0.f;

    // Animated border in TikTok's colours: cyan and pink chasing each other around the column.
    void drawFrame(float dt) {
        m_time += dt;
        m_frame->clear();
        const CCSize s = this->getContentSize();
        const float r = 11.4f, inset = .6f;  // on the panel edge (it has no other outline)
        // Points along the rounded rectangle, evenly spaced.
        std::vector<CCPoint> pts;
        const float x0 = inset, y0 = inset, x1 = s.width - inset, y1 = s.height - inset;
        auto arc = [&](float cx, float cy, float a0) {
            for (int k = 0; k <= 8; ++k) {
                const float a = a0 + k / 8.f * 1.5707963f;
                pts.push_back({cx + std::cos(a) * r, cy + std::sin(a) * r});
            }
        };
        auto line = [&](CCPoint a, CCPoint b) {
            const int n = std::max(2, static_cast<int>(std::hypot(b.x - a.x, b.y - a.y) / 6.f));
            for (int k = 1; k < n; ++k) pts.push_back(a + (b - a) * (static_cast<float>(k) / n));
        };
        arc(x1 - r, y1 - r, 0.f);
        line({x1 - r, y1}, {x0 + r, y1});
        arc(x0 + r, y1 - r, 1.5707963f);
        line({x0, y1 - r}, {x0, y0 + r});
        arc(x0 + r, y0 + r, 3.1415926f);
        line({x0 + r, y0}, {x1 - r, y0});
        arc(x1 - r, y0 + r, 4.712389f);
        line({x1, y0 + r}, {x1, y1 - r});
        const ccColor3B cyan{37, 244, 238}, pink{254, 44, 85};
        const std::size_t n = pts.size();
        for (std::size_t i = 0; i < n; ++i) {
            const float u = static_cast<float>(i) / n;
            const float w = .5f + .5f * std::sin((u * 2.f - m_time * .35f) * 6.2831853f);  // 0 = cyan, 1 = pink
            const float shine = .75f + .25f * std::sin((u * 4.f + m_time * .8f) * 6.2831853f);
            const ccColor4F col{(cyan.r + (pink.r - cyan.r) * w) / 255.f * shine + (1.f - shine) * .9f,
                                (cyan.g + (pink.g - cyan.g) * w) / 255.f * shine + (1.f - shine) * .9f,
                                (cyan.b + (pink.b - cyan.b) * w) / 255.f * shine + (1.f - shine) * .9f, 1.f};
            const CCPoint a = pts[i], b = pts[(i + 1) % n];
            m_frame->drawSegment(a, b, .8f, col);
        }
        // Rings around the profile pictures: the same colours, turning.
        constexpr int kSeg = 48;
        constexpr float kR = 13.3f;  // centred on the picture's edge (picture radius 13)
        for (std::size_t k = 0; k < m_rings.size(); ++k) {
            auto* ring = m_rings[k];
            ring->clear();
            const float phase = m_time * .6f + static_cast<float>(k) * .37f;
            for (int i = 0; i < kSeg; ++i) {
                const float a0 = i * 6.2831853f / kSeg, a1 = (i + 1) * 6.2831853f / kSeg;
                const float w = .5f + .5f * std::sin(a0 + phase * 6.2831853f);
                const ccColor4F col{(cyan.r + (pink.r - cyan.r) * w) / 255.f, (cyan.g + (pink.g - cyan.g) * w) / 255.f,
                                    (cyan.b + (pink.b - cyan.b) * w) / 255.f, 1.f};
                const CCPoint a{std::cos(a0) * kR, std::sin(a0) * kR}, b{std::cos(a1) * kR, std::sin(a1) * kR};
                ring->drawSegment(a, b, .75f, col);
            }
        }
    }
    static constexpr float kStep = 88.f;  // one creator

    // The little arrow at the bottom shows while there are more creators below (mouse wheel scrolls;
    // tapping the arrow goes down one creator).
    void updateArrow(float) {
        if (!m_arrow) return;
        const float y = m_scroll->m_contentLayer->getPositionY();  // 0 = scrolled to the bottom
        const bool more = y < -1.f;
        m_arrow->setVisible(more);
        m_arrow->setEnabled(more);
    }
    void onArrow(CCObject*) {
        auto* content = m_scroll->m_contentLayer;
        content->stopAllActions();
        const float target = std::min(0.f, content->getPositionY() + kStep);
        content->runAction(CCEaseOut::create(CCMoveTo::create(.18f, {content->getPositionX(), target}), 2.f));
    }

    bool init(CCSize size) {
        if (!CCNode::init()) return false;
        this->setContentSize(size);
        this->setAnchorPoint({.5f, .5f});
        // Plain background without an outline: the animated TikTok border is the outline.
        auto* bg = CCDrawNode::create();
        const auto shape = kit::roundedRectPoints(size.width, size.height, 12.f, 10);
        bg->drawPolygon(const_cast<CCPoint*>(shape.data()), static_cast<unsigned int>(shape.size()), kit::rgba(16, 18, 38, .97f), 0.f,
                        kit::rgba(0, 0, 0, 0.f));
        this->addChild(bg, -1);
        if (auto* ic = kit::icon("players", 9.f, kit::kText)) {
            ic->setPosition({size.width / 2.f, size.height - 14.f});
            this->addChild(ic);
        }
        auto* title = kit::text("CREATORS", 8.f, kit::kText, 1);
        title->setPosition({size.width / 2.f, size.height - 27.f});
        this->addChild(title);
        auto* sub = kit::text("thanks for the videos!", 5.5f, kit::kMuted);
        sub->setPosition({size.width / 2.f, size.height - 37.f});
        this->addChild(sub);
        m_scroll = ScrollLayer::create(CCSize{size.width - 10.f, size.height - 60.f});
        m_scroll->ignoreAnchorPointForPosition(false);  // place it by its bottom-left corner
        m_scroll->setAnchorPoint({0.f, 0.f});
        m_scroll->setPosition({5.f, 16.f});
        m_scroll->setTouchEnabled(false);  // no dragging: the mouse wheel and the arrow scroll it
        this->addChild(m_scroll);
        // Down arrow (a small chevron) under the list.
        auto* chevron = CCDrawNode::create();
        chevron->setContentSize({16.f, 10.f});
        const ccColor4F c = kit::rgba(200, 180, 255, 1.f);
        chevron->drawSegment({3.f, 7.f}, {8.f, 2.5f}, .9f, c);
        chevron->drawSegment({8.f, 2.5f}, {13.f, 7.f}, .9f, c);
        auto* holder = CCNode::create();
        holder->setContentSize({16.f, 10.f});
        holder->addChild(chevron);
        m_arrow = CCMenuItemSpriteExtra::create(holder, this, menu_selector(CreatorsColumn::onArrow));
        auto* arrowMenu = CCMenu::create();
        arrowMenu->setPosition({0.f, 0.f});
        arrowMenu->addChild(m_arrow);
        m_arrow->setPosition({size.width / 2.f, 9.f});
        this->addChild(arrowMenu, 5);
        this->schedule(schedule_selector(CreatorsColumn::updateArrow), 0.f);
        this->schedule(schedule_selector(CreatorsColumn::updatePictures), .25f);
        m_frame = CCDrawNode::create();
        this->addChild(m_frame, 4);
        this->schedule(schedule_selector(CreatorsColumn::drawFrame), 0.f);
        drawFrame(0.f);
        rebuild();
        return true;
    }

    void onOpen(CCObject* sender) {
        const auto i = static_cast<std::size_t>(static_cast<CCNode*>(sender)->getTag());
        if (i >= g_creators.size()) return;
        geode::utils::web::openLinkInBrowser(profileUrl(g_creators[i]));
        toast("Browser opened", "@" + g_creators[i].handle + " on TikTok", ToastKind::Success);
    }
};

// The online list (once per game). Entries: {"name": "...", "tiktok": "https://www.tiktok.com/@user", "note": "..."}
void fetchCreators(Ref<CreatorsColumn> column) {
    if (g_loaded) return;
    g_fetch = geode::async::spawn(
        web::WebRequest().timeout(compat::seconds(10)).header("User-Agent", "NexLevel-mod").get(kCreatorsUrl),
        [column](web::WebResponse res) {
            g_loaded = true;
            if (res.ok()) {
                if (auto json = res.json(); json.isOk()) {
                    const matjson::Value root = std::move(json).unwrap();
                    if (auto list = root["creators"].asArray(); list.isOk()) {
                        std::vector<Creator> out;
                        for (const auto& e : list.unwrap()) {
                            Creator c;
                            c.name = e["name"].asString().unwrapOr("");
                            c.handle = handleFrom(e["tiktok"].asString().unwrapOr(""));
                            c.note = e["note"].asString().unwrapOr("");
                            if (c.name.size() > 32) c.name.resize(32);
                            if (c.note.size() > 48) c.note.resize(48);
                            if (!c.name.empty() && !c.handle.empty()) out.push_back(std::move(c));
                            if (out.size() >= 50) break;
                        }
                        g_creators = std::move(out);
                    }
                }
            }
            if (column->getParent()) {
                column->rebuild();
                handleTouchPriority(column);
            }
        });
}

} // namespace

CCNode* createCreatorsColumn(CCSize size) {
    auto* column = CreatorsColumn::create(size);
    if (column) fetchCreators(column);
    return column;
}

} // namespace nexlevel::mod
