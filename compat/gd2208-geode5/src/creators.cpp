// Geode: ScrollLayer, web (creators.json, profile pictures), openLinkInBrowser.
#include "creators.hpp"

#include "community_client.hpp"
#include "geode_compat.hpp"
#include "toast.hpp"
#include "ui_common.hpp"
#include "ui_kit.hpp"
#include "ui_list.hpp"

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
    std::int64_t image = 0;  // on the community server; 0: the TikTok one
};

// Built-in copy of creators.json (used until the online list arrives, or if it can't be read).
std::vector<Creator> builtIn() {
    return {
        {"KingZac", "kingzac6374"},
    };
}

std::vector<Creator> g_creators = builtIn();
bool g_loaded = false;
std::string g_line = "They make videos about NexLevel", g_discord, g_site;
bool g_invite = true;
int g_changes = 0;                                 // goes up when any of these change
std::chrono::steady_clock::time_point g_nextAsk{};  // the server is asked again at most once a minute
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
    if (c.image > 0) {
        if (auto* tex = community::roundPictureById(c.image)) return tex;
    }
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

// The picture (the letter until it's here) with a ring in TikTok's colours, turning.
class CreatorFace : public CCNode {
public:
    static CreatorFace* create(const Creator& c, float radius) {
        auto* ret = new CreatorFace();
        ret->init();
        ret->autorelease();
        ret->m_creator = c;
        ret->m_radius = radius;
        ret->setContentSize({radius * 2.f, radius * 2.f});
        ret->setAnchorPoint({.5f, .5f});
        ret->m_face = kit::avatar(c.name, kit::kViolet, radius);
        ret->m_face->setAnchorPoint({.5f, .5f});
        ret->m_face->setPosition({radius, radius});
        ret->addChild(ret->m_face);
        ret->m_ring = CCDrawNode::create();
        ret->m_ring->setPosition({radius, radius});
        ret->addChild(ret->m_ring, 2);
        ret->schedule(schedule_selector(CreatorFace::look), .25f);
        ret->schedule(schedule_selector(CreatorFace::turn), 0.f);
        ret->look(0.f);
        ret->turn(0.f);
        return ret;
    }

private:
    Creator m_creator;
    float m_radius = 0.f, m_time = 0.f;
    CCNode* m_face = nullptr;
    CCDrawNode* m_ring = nullptr;
    CCTexture2D* m_shown = nullptr;

    void look(float) {
        auto* tex = creatorPicture(m_creator);
        if (!tex || tex == m_shown) return;
        m_shown = tex;
        auto* pic = CCSprite::createWithTexture(tex);
        const auto size = pic->getContentSize();
        pic->setScale(m_radius * 2.f / std::max(1.f, std::min(size.width, size.height)));
        pic->setPosition({m_radius, m_radius});
        m_face->removeFromParent();
        m_face = pic;
        addChild(pic);
    }
    void turn(float dt) {
        m_time += dt;
        m_ring->clear();
        constexpr int kSeg = 48;
        const float r = m_radius + .3f;  // on the picture's edge
        const ccColor3B cyan{37, 244, 238}, pink{254, 44, 85};
        for (int i = 0; i < kSeg; ++i) {
            const float a0 = i * 6.2831853f / kSeg, a1 = (i + 1) * 6.2831853f / kSeg;
            const float w = .5f + .5f * std::sin(a0 + m_time * .6f * 6.2831853f);
            const ccColor4F col{(cyan.r + (pink.r - cyan.r) * w) / 255.f, (cyan.g + (pink.g - cyan.g) * w) / 255.f, (cyan.b + (pink.b - cyan.b) * w) / 255.f, 1.f};
            m_ring->drawSegment({std::cos(a0) * r, std::sin(a0) * r}, {std::cos(a1) * r, std::sin(a1) * r}, .75f, col);
        }
    }
};

// The first creator on a big card, the others in rows; each one opens their TikTok. At the bottom,
// an invitation for who wants to be there.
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

private:
    std::vector<CCNode*> m_parts;  // made again when the list changes
    int m_seen = -1;
    CCDrawNode* m_frame = nullptr;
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
        m_frame = CCDrawNode::create();
        this->addChild(m_frame, 4);
        this->schedule(schedule_selector(CreatorsColumn::drawFrame), 0.f);
        this->schedule(schedule_selector(CreatorsColumn::look), .25f);
        drawFrame(0.f);
        look(0.f);
        return true;
    }
    void add(CCNode* n, float x, float y, int z = 0) {
        n->setPosition({x, y});
        this->addChild(n, z);
        m_parts.push_back(n);
    }
    void look(float) {
        if (m_seen == g_changes) return;
        m_seen = g_changes;
        build();
        if (this->getParent()) handleTouchPriority(this);
    }
    static void fit(CCNode* n, float width) {
        if (n->getContentSize().width > width) n->setScale(width / n->getContentSize().width);
    }

    void build() {
        for (auto* n : m_parts) n->removeFromParent();
        m_parts.clear();
        const CCSize s = this->getContentSize();
        const float cx = s.width / 2.f, inner = s.width - 10.f;
        auto* title = kit::text("Creators", 8.6f, kit::kText, 1);
        const float titleW = title->getContentSize().width;
        add(title, cx + 6.f, s.height - 15.f);
        if (auto* star = kit::icon("star", 9.f, kit::kText)) add(star, cx + 6.f - titleW / 2.f - 8.f, s.height - 15.f);
        auto* line = kit::text(g_line, 5.6f, kit::kMuted);
        fit(line, inner - 2.f);
        add(line, cx, s.height - 27.f);

        // the invitation
        float bottom = 7.f;
        if (g_invite) {
            const bool link = !g_discord.empty();
            const float h = link ? 57.f : 38.f;
            add(dashedBox({inner, h}), cx, bottom + h / 2.f);
            auto* ask = kit::text("Want to be here?", 7.f, kit::kText, 1);
            fit(ask, inner - 8.f);
            add(ask, cx, bottom + h - 12.f, 1);
            const char* how[] = {"Make a video about NexLevel", "and tell us on Discord"};
            for (int i = 0; i < 2; ++i) {
                auto* t = kit::text(how[i], 5.4f, kit::kMuted);
                fit(t, inner - 6.f);
                add(t, cx, bottom + h - 21.5f - static_cast<float>(i) * 7.f, 1);
            }
            if (link) {
                auto* menu = CCMenu::create();
                menu->addChild(kit::button("Discord", {42.f, 13.f}, kit::Style::Secondary, this, menu_selector(CreatorsColumn::onDiscord), 6.f));
                add(menu, cx, bottom + 11.f, 3);
            }
            bottom += h + 4.f;
        }

        const float top = s.height - 36.f;
        if (g_creators.empty()) {
            add(kit::text(g_loaded ? "Coming soon" : "Loading...", 7.f, kit::kMuted), cx, top - 20.f);
            return;
        }
        // the bar of the list goes into the margin on the right
        auto* list = ScrollList::create({inner + 5.f, top - bottom}, nullptr);
        add(list, 5.f, bottom, 1);
        const float w = list->rowWidth();
        for (std::size_t i = 0; i < g_creators.size(); ++i) {
            const auto& c = g_creators[i];
            const bool big = i == 0;
            const float h = big ? 80.f : 27.f;
            auto r = list->row(h, big ? 4.f : 3.f);
            r.put(kit::card({w, h}, big ? 9.f : 7.f, kit::rgba(30, 34, 66, 1.f), kit::rgba(kit::kViolet, .3f), .6f), w / 2.f, h / 2.f);
            r.put(HoverCard::create({w, h}, big ? 9.f : 7.f, list), w / 2.f, h / 2.f);
            if (big) {
                r.put(CreatorFace::create(c, 15.5f), w / 2.f, h - 23.f);
                r.text(c.name, 8.f, w / 2.f, 33.5f, kit::kText, 1, w - 8.f, {.5f, .5f});
                r.text("@" + c.handle, 5.6f, w / 2.f, 23.5f, kit::kMuted, 0, w - 8.f, {.5f, .5f});
                const ccColor3B cyan{37, 244, 238};
                auto* watch = r.text("Watch on TikTok", 5.8f, w / 2.f + 4.f, 11.5f, cyan, 1, w - 20.f, {.5f, .5f});
                if (auto* play = kit::icon("play", 5.6f, cyan)) {
                    r.put(play, w / 2.f + 4.f - watch->getContentSize().width * watch->getScale() / 2.f - 5.5f, 11.5f);
                }
            } else {
                r.put(CreatorFace::create(c, 8.f), 14.f, h / 2.f);
                r.text(c.name, 6.8f, 27.f, 18.f, kit::kText, 1, w - 39.f);
                r.text("@" + c.handle, 5.2f, 27.f, 8.8f, kit::kMuted, 0, w - 39.f);
                if (auto* play = kit::icon("play", 6.f, kit::kText)) r.put(play, w - 7.5f, h / 2.f);
            }
            auto* area = CCNode::create();
            area->setContentSize({w, h});
            auto* open = CCMenuItemSpriteExtra::create(area, this, menu_selector(CreatorsColumn::onOpen));
            open->setTag(static_cast<int>(i));
            r.button(open, w / 2.f, h / 2.f);
        }
        list->finish();
    }
    static CCNode* dashedBox(CCSize size) {
        auto* n = CCDrawNode::create();
        n->setContentSize(size);
        n->setAnchorPoint({.5f, .5f});
        const auto pts = kit::roundedRectPoints(size.width, size.height, 8.f, 8);
        const auto color = kit::rgba(107, 72, 200, 1.f);
        float walked = 0.f;  // 3 points of line, 2.2 of gap, along the edge
        for (std::size_t i = 0; i < pts.size(); ++i) {
            const CCPoint a = pts[i], b = pts[(i + 1) % pts.size()];
            const float len = std::hypot(b.x - a.x, b.y - a.y);
            for (float at = 0.f; at < len;) {
                const float phase = std::fmod(walked, 5.2f);
                const bool on = phase < 3.f;
                const float step = std::max(.05f, std::min(len - at, (on ? 3.f : 5.2f) - phase));
                if (on) n->drawSegment(a + (b - a) * (at / len), a + (b - a) * ((at + step) / len), .35f, color);
                at += step;
                walked += step;
            }
        }
        return n;
    }

    void onOpen(CCObject* sender) {
        const auto i = static_cast<std::size_t>(static_cast<CCNode*>(sender)->getTag());
        if (i >= g_creators.size()) return;
        geode::utils::web::openLinkInBrowser(profileUrl(g_creators[i]));
        toast("Browser opened", "@" + g_creators[i].handle + " on TikTok", ToastKind::Success);
    }
    void onDiscord(CCObject*) {
        geode::utils::web::openLinkInBrowser(g_discord);
        toast("Browser opened", "The NexLevel Discord", ToastKind::Success);
    }
};

// Entries of the server ("handle") or of creators.json ("tiktok": "https://www.tiktok.com/@user").
bool readList(matjson::Value const& root) {
    auto list = root["creators"].asArray();
    if (list.isErr()) return false;
    std::vector<Creator> out;
    for (const auto& e : list.unwrap()) {
        Creator c;
        c.name = e["name"].asString().unwrapOr("");
        c.handle = handleFrom(e.contains("handle") ? "https://www.tiktok.com/@" + e["handle"].asString().unwrapOr("") : e["tiktok"].asString().unwrapOr(""));
        c.image = e["image_id"].asInt().unwrapOr(0);
        if (c.name.size() > 40) c.name.resize(40);
        if (!c.name.empty() && !c.handle.empty()) out.push_back(std::move(c));
        if (out.size() >= 50) break;
    }
    g_creators = std::move(out);
    return true;
}
void fetchFile() {  // the community server didn't answer
    g_fetch = geode::async::spawn(web::WebRequest().timeout(compat::seconds(10)).header("User-Agent", "NexLevel-mod").get(kCreatorsUrl), [](web::WebResponse res) {
        g_loaded = true;
        if (res.ok()) {
            if (auto json = res.json(); json.isOk()) readList(json.unwrap());
        }
        ++g_changes;
    });
}
void fetchCreators() {
    const auto now = std::chrono::steady_clock::now();
    if (now < g_nextAsk) return;
    g_nextAsk = now + std::chrono::seconds(60);
    community::get("/v1/creators", [](int status, matjson::Value const& body) {
        if (status == 200) setCreators(body);
        else if (!g_loaded) fetchFile();
    });
}

} // namespace

CCNode* createCreatorsColumn(CCSize size) {
    fetchCreators();
    return CreatorsColumn::create(size);
}
CCNode* creatorFace(std::string const& name, std::string const& handle, std::int64_t imageId, float radius) {
    return CreatorFace::create({name, handle, imageId}, radius);
}
std::string discordLink() { return g_discord; }
void setCreators(matjson::Value const& body) {
    static std::string shown;
    std::string now = body.dump(matjson::NO_INDENTATION);
    if (now == shown || !readList(body)) return;
    shown = std::move(now);
    g_loaded = true;
    g_line = body["line"].asString().unwrapOr(g_line);
    g_invite = body["invite"].asBool().unwrapOr(true);
    const auto link = body["discord"].asString().unwrapOr("");
    g_discord = link.rfind("https://discord.gg/", 0) == 0 || link.rfind("https://discord.com/invite/", 0) == 0 ? link : "";
    const auto site = body["site"].asString().unwrapOr("");
    g_site = site.rfind("https://", 0) == 0 ? site : "";
    ++g_changes;
}
std::string roomLink(std::string const& code) { return g_site.empty() ? "" : g_site + "/join#" + code; }

} // namespace nexlevel::mod
