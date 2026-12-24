// The community tabs of the NexLevel menu (main menu only): Recruit, Forum, Showcase, Profile, plus
// the header chip (GD-verified player), the Support popup and the small forms (new request, new post,
// show your work, apply, reply, edit profile, admin notice).
// Data comes from the community server (community_client); lists are cached here and the menu redraws
// when community::dataVersion() changes (see NexMenu::structure).
// Geode: Popup, TextInput, Ref, web::openLinkInBrowser. GD: GJSearchObject, LevelBrowserLayer.
#include "nexmenu.hpp"

#include "community_client.hpp"
#include "geode_compat.hpp"
#include "level_thumbs.hpp"
#include "toast.hpp"
#include "ui_common.hpp"

#include <Geode/utils/base64.hpp>
#include <Geode/utils/file.hpp>
#include <Geode/utils/web.hpp>
#include <Geode/modify/ProfilePage.hpp>
#include <Geode/modify/MenuLayer.hpp>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <functional>
#include <map>
#include <optional>
#include <typeinfo>
#include <set>
#include <span>
#include <deque>
#include <sstream>

using namespace geode::prelude;
namespace kit = nexlevel::mod::kit;

namespace nexlevel::mod {

namespace {

constexpr float W = 460.f, H = 290.f;
constexpr float kTop = H - 84.f;  // first row of content, below the tab bar

const ccColor3B kPink{255, 90, 150};
const ccColor3B kGold{255, 200, 60};
const ccColor3B kGreyChip{150, 156, 190};

// ---------------------------------------------------------------- data

struct Feed {
    std::vector<matjson::Value> items;
    std::string path;  // what was asked (filters included)
    bool loading = false;
    bool loaded = false;
    std::string error;
};
Feed g_recruit, g_forum, g_showcase;

void load(Feed& f, const std::string& path, const std::string& key) {
    if (f.path == path && (f.loading || f.loaded)) return;
    f.path = path;
    f.loading = true;
    f.loaded = false;
    f.error.clear();
    community::get(path, [&f, path, key](int status, matjson::Value const& body) {
        if (f.path != path) return;  // filters changed meanwhile
        f.loading = false;
        f.loaded = true;
        f.items.clear();
        if (status == 200) {
            if (auto list = body[key].asArray(); list.isOk()) f.items = list.unwrap();
        } else {
            f.error = status == 0 ? "Can't reach the community server" : body["error"].asString().unwrapOr("Error " + std::to_string(status));
        }
        community::bump();
    });
}
void invalidate(Feed& f) {
    f.path.clear();
    f.loaded = false;
    community::bump();
}

std::string str(matjson::Value const& v, const char* key) { return v[key].asString().unwrapOr(""); }
std::int64_t num(matjson::Value const& v, const char* key) { return v[key].asInt().unwrapOr(0); }
bool isDevAccount(matjson::Value const& badges) {
    if (auto list = badges.asArray(); list.isOk()) {
        for (auto const& b : list.unwrap()) {
            if (b.asString().unwrapOr("") == "dev") return true;
        }
    }
    return false;
}
std::vector<std::string> strings(matjson::Value const& v) {
    std::vector<std::string> out;
    if (auto list = v.asArray(); list.isOk()) {
        for (auto const& s : list.unwrap()) out.push_back(s.asString().unwrapOr(""));
    }
    return out;
}
std::int64_t parseId(const std::string& s) {
    if (s.empty()) return 0;
    char* end = nullptr;
    const long long v = std::strtoll(s.c_str(), &end, 10);
    return (end && *end == 0 && v > 0) ? v : 0;
}
std::string ago(std::int64_t created) {
    const auto d = static_cast<std::int64_t>(std::time(nullptr)) - created;
    if (d < 60) return "just now";
    if (d < 3600) return std::to_string(d / 60) + " min ago";
    if (d < 86400) return std::to_string(d / 3600) + " h ago";
    return std::to_string(d / 86400) + " d ago";
}
std::string grouped(std::int64_t n) {  // 18402 -> "18 402"
    std::string s = std::to_string(n), out;
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (i > 0 && (s.size() - i) % 3 == 0) out += ' ';
        out += s[i];
    }
    return out;
}
std::string shorten(std::string s, std::size_t max) {
    if (s.size() > max) s = s.substr(0, max - 3) + "...";
    return s;
}

// Liked works (the server doesn't say which ones we liked: kept on this PC).
std::set<std::int64_t>& liked() {
    static std::set<std::int64_t> set;
    static bool loaded = false;
    if (!loaded) {
        loaded = true;
        std::stringstream ss(Mod::get()->getSavedValue<std::string>("liked-works", ""));
        std::string part;
        while (std::getline(ss, part, ',')) {
            if (auto id = parseId(part)) set.insert(id);
        }
    }
    return set;
}
void saveLiked() {
    std::string s;
    for (auto id : liked()) s += (s.empty() ? "" : ",") + std::to_string(id);
    Mod::get()->setSavedValue<std::string>("liked-works", s);
}

// ---------------------------------------------------------------- look

ccColor3B roleColor(const std::string& role) {
    if (role == "decorator" || role == "deco") return kPink;
    if (role == "layout") return kit::kTeal;
    if (role == "playtester" || role == "playtesting") return kGold;
    if (role == "effects") return kit::kViolet;
    if (role == "gameplay") return {255, 150, 70};
    return kit::kViolet;
}
std::string roleName(const std::string& role) {
    if (role == "decorator") return "Decorator";
    if (role == "layout") return "Layout builder";
    if (role == "playtester") return "Playtester";
    return role;
}
ccColor3B categoryColor(const std::string& c) {
    if (c == "help") return kit::kTeal;
    if (c == "feedback") return kGold;
    if (c == "showoff") return kPink;
    return kGreyChip;
}
std::string categoryName(const std::string& c) {
    if (c == "help") return "Help";
    if (c == "feedback") return "Feedback";
    if (c == "showoff") return "Showoff";
    if (c == "offtopic") return "Off-topic";
    return c;
}
// Thumbnail colours for a level (no screenshot): picked from its name.
std::pair<ccColor3B, ccColor3B> thumbColors(const std::string& name) {
    static const std::pair<ccColor3B, ccColor3B> sets[] = {
        {{130, 20, 40}, {230, 60, 80}},  {{80, 30, 150}, {170, 70, 230}}, {{20, 90, 170}, {50, 170, 230}},
        {{15, 110, 90}, {40, 200, 160}}, {{140, 30, 80}, {240, 80, 130}}, {{150, 90, 10}, {240, 170, 50}},
    };
    std::size_t h = 0;
    for (char c : name) h = h * 31 + static_cast<unsigned char>(c);
    return sets[h % 6];
}
// Level pictures from the server, kept for the session (downloaded once each).
std::map<std::int64_t, Ref<CCTexture2D>> g_pictures;
std::set<std::int64_t> g_picturesAsked;  // being downloaded now
struct PictureRetry {
    int tries = 0;
    std::chrono::steady_clock::time_point next;
};
std::map<std::int64_t, PictureRetry> g_pictureRetries;  // failed: asked again a bit later (2, 4, 8... s)
std::deque<arc::TaskHandle<void>> g_pictureTasks;
std::map<std::int64_t, std::vector<std::uint8_t>> g_pictureBytes;
std::map<std::int64_t, Ref<CCTexture2D>> g_roundPictures;

// A texture from PNG/JPG bytes, with mipmaps (smooth when drawn small, never jagged). round: the
// picture is cut to a circle with a soft edge, in the pixels themselves (no stencil, so no jaggies).
CCTexture2D* makeTexture(std::vector<std::uint8_t> const& bytes, bool round) {
    if (bytes.empty()) return nullptr;
    auto* image = new CCImage();
    auto copy = bytes;
    if (!image->initWithImageData(copy.data(), static_cast<int>(copy.size()))) {
        image->release();
        return nullptr;
    }
    const int w = image->getWidth(), h = image->getHeight();
    const unsigned char* src = image->getData();
    if (!src || w <= 0 || h <= 0 || image->getBitsPerComponent() != 8) {
        image->release();
        return nullptr;
    }
    const bool alpha = image->hasAlpha(), pre = image->isPremultipliedAlpha();
    const int step = alpha ? 4 : 3;
    std::vector<unsigned char> rgba(static_cast<std::size_t>(w) * h * 4);
    const float cx = w / 2.f, cy = h / 2.f, radius = std::min(w, h) / 2.f - .5f, edge = std::max(1.2f, radius / 60.f);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const unsigned char* px = src + (static_cast<std::size_t>(y) * w + x) * step;
            float a = alpha ? px[3] / 255.f : 1.f;
            float rgb[3] = {static_cast<float>(px[0]), static_cast<float>(px[1]), static_cast<float>(px[2])};
            if (alpha && pre && a > 0.f) {
                for (auto& c : rgb) c = std::min(255.f, c / a);
            }
            if (round) {
                const float d = std::hypot(x + .5f - cx, y + .5f - cy);
                a *= std::clamp((radius - d) / edge + .5f, 0.f, 1.f);
            }
            auto* out = &rgba[(static_cast<std::size_t>(y) * w + x) * 4];
            out[0] = static_cast<unsigned char>(rgb[0]);
            out[1] = static_cast<unsigned char>(rgb[1]);
            out[2] = static_cast<unsigned char>(rgb[2]);
            out[3] = static_cast<unsigned char>(a * 255.f + .5f);
        }
    }
    image->release();
    auto* tex = new CCTexture2D();
    if (!tex->initWithData(rgba.data(), kCCTexture2DPixelFormat_RGBA8888, static_cast<unsigned int>(w), static_cast<unsigned int>(h),
                           CCSize(static_cast<float>(w), static_cast<float>(h)))) {
        tex->release();
        return nullptr;
    }
    if (w == h && (w & (w - 1)) == 0) {
        tex->generateMipmap();
        ccTexParams params{GL_LINEAR_MIPMAP_LINEAR, GL_LINEAR, GL_CLAMP_TO_EDGE, GL_CLAMP_TO_EDGE};
        tex->setTexParameters(&params);
    } else {
        ccTexParams params{GL_LINEAR, GL_LINEAR, GL_CLAMP_TO_EDGE, GL_CLAMP_TO_EDGE};
        tex->setTexParameters(&params);
    }
    tex->autorelease();
    return tex;
}

CCTexture2D* picture(std::int64_t id);
// Profile picture: round, smooth edge (downloaded once, like the level pictures).
CCTexture2D* roundPicture(std::int64_t id) {
    if (auto it = g_roundPictures.find(id); it != g_roundPictures.end()) return it->second;
    if (auto it = g_pictureBytes.find(id); it != g_pictureBytes.end()) {
        if (auto* tex = makeTexture(it->second, true)) {
            g_roundPictures[id] = tex;
            return tex;
        }
        return nullptr;
    }
    picture(id);  // starts the download (a redraw follows)
    return nullptr;
}

CCTexture2D* picture(std::int64_t id) {
    if (id <= 0 || std::string(community::kServerUrl).empty()) return nullptr;
    if (auto it = g_pictures.find(id); it != g_pictures.end()) return it->second;
    if (auto it = g_pictureRetries.find(id); it != g_pictureRetries.end() && std::chrono::steady_clock::now() < it->second.next) return nullptr;
    if (!g_picturesAsked.insert(id).second) return nullptr;
    // kept on disk for a day (a picture never changes: a new one has a new ID)
    const std::filesystem::path file = compat::stdPath(Mod::get()->getSaveDir()) / "pictures" / (std::to_string(id) + ".png");
    std::error_code ec;
    if (const auto written = std::filesystem::last_write_time(file, ec); !ec && std::filesystem::file_time_type::clock::now() - written < std::chrono::hours(24)) {
        std::ifstream in(file, std::ios::binary);
        std::vector<std::uint8_t> bytes{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
        if (auto* tex = makeTexture(bytes, false)) {
            g_picturesAsked.erase(id);
            g_pictureBytes[id] = std::move(bytes);
            g_pictures[id] = tex;
            return tex;
        }
    }
    g_pictureTasks.push_back(geode::async::spawn(
        [&] {
            auto req = web::WebRequest();
            req.timeout(compat::seconds(15)).header("User-Agent", "NexLevel-mod");
            if (auto auth = community::authorization(); !auth.empty()) req.header("Authorization", auth);  // own picture before approval
            return req.get(std::string(community::kServerUrl) + "/v1/image/" + std::to_string(id));
        }(),
        [id, file](web::WebResponse res) {
            if (!res.ok()) {  // no connection, or your own waiting picture asked before the login was done
                queueInMainThread([id] {
                    g_picturesAsked.erase(id);
                    auto& r = g_pictureRetries[id];
                    r.next = std::chrono::steady_clock::now() + std::chrono::seconds(2 << std::min(r.tries++, 6));
                });
                return;
            }
            std::vector<std::uint8_t> data(res.data().begin(), res.data().end());
            queueInMainThread([id, file, data = std::move(data)]() mutable {
                g_picturesAsked.erase(id);
                auto& r = g_pictureRetries[id];
                r.next = std::chrono::steady_clock::now() + std::chrono::seconds(2 << std::min(r.tries++, 6));  // if it can't be read
                if (auto* tex = makeTexture(data, false)) {
                    g_pictureRetries.erase(id);
                    std::error_code err;
                    std::filesystem::create_directories(file.parent_path(), err);
                    std::ofstream(file, std::ios::binary).write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
                    g_pictureBytes[id] = std::move(data);
                    g_pictures[id] = tex;  // the LivePicture nodes on screen show it by themselves
                }
            });
        }));
    while (g_pictureTasks.size() > 200) g_pictureTasks.pop_front();
    return nullptr;
}

// A level picture cut to this box's shape (aspect + rounded corners) in its own pixels: smooth
// corners, no stencil. Cached per picture and shape.
std::map<std::pair<std::int64_t, int>, Ref<CCTexture2D>> g_boxPictures;
CCTexture2D* boxPicture(std::int64_t id, CCSize size, float cornerRadius) {
    if (size.width <= 0.f || size.height <= 0.f) return nullptr;
    const int key = static_cast<int>(size.width / size.height * 1000.f) * 100 + static_cast<int>(cornerRadius / size.height * 99.f);
    if (auto it = g_boxPictures.find({id, key}); it != g_boxPictures.end()) return it->second;
    auto it = g_pictureBytes.find(id);
    if (it == g_pictureBytes.end()) {
        picture(id);
        return nullptr;
    }
    auto* image = new CCImage();
    auto copy = it->second;
    if (!image->initWithImageData(copy.data(), static_cast<int>(copy.size())) || image->getBitsPerComponent() != 8) {
        image->release();
        return nullptr;
    }
    const int sw = image->getWidth(), sh = image->getHeight();
    const bool alpha = image->hasAlpha(), pre = image->isPremultipliedAlpha();
    const int step = alpha ? 4 : 3;
    // cover: the largest box of this aspect in the middle of the picture
    const float aspect = size.width / size.height;
    int w = sw, h = static_cast<int>(sw / aspect);
    if (h > sh) {
        h = sh;
        w = static_cast<int>(sh * aspect);
    }
    const int ox = (sw - w) / 2, oy = (sh - h) / 2;
    const float rad = cornerRadius / size.height * static_cast<float>(h), edge = std::max(1.f, static_cast<float>(h) / 160.f);
    std::vector<unsigned char> rgba(static_cast<std::size_t>(w) * h * 4);
    const unsigned char* src = image->getData();
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const unsigned char* px = src + (static_cast<std::size_t>(y + oy) * sw + (x + ox)) * step;
            float a = alpha ? px[3] / 255.f : 1.f;
            float rgb[3] = {static_cast<float>(px[0]), static_cast<float>(px[1]), static_cast<float>(px[2])};
            if (alpha && pre && a > 0.f) {
                for (auto& c : rgb) c = std::min(255.f, c / a);
            }
            // rounded corners: distance to the corner's circle
            const float fx = x + .5f, fy = y + .5f;
            const float qx = std::max(0.f, std::max(rad - fx, fx - (w - rad))), qy = std::max(0.f, std::max(rad - fy, fy - (h - rad)));
            if (qx > 0.f && qy > 0.f) a *= std::clamp((rad - std::hypot(qx, qy)) / edge + .5f, 0.f, 1.f);
            auto* out = &rgba[(static_cast<std::size_t>(y) * w + x) * 4];
            out[0] = static_cast<unsigned char>(rgb[0]);
            out[1] = static_cast<unsigned char>(rgb[1]);
            out[2] = static_cast<unsigned char>(rgb[2]);
            out[3] = static_cast<unsigned char>(a * 255.f + .5f);
        }
    }
    image->release();
    auto* tex = new CCTexture2D();
    if (!tex->initWithData(rgba.data(), kCCTexture2DPixelFormat_RGBA8888, static_cast<unsigned int>(w), static_cast<unsigned int>(h),
                           CCSize(static_cast<float>(w), static_cast<float>(h)))) {
        tex->release();
        return nullptr;
    }
    ccTexParams params{GL_LINEAR, GL_LINEAR, GL_CLAMP_TO_EDGE, GL_CLAMP_TO_EDGE};
    tex->setTexParameters(&params);
    tex->autorelease();
    g_boxPictures[{id, key}] = tex;
    return tex;
}

// Shows a stand-in (letter, colours) and swaps to the picture as soon as it's here, wherever it is:
// lists, popups, the staff panel, GD's own pages. Nothing else has to be redrawn.
class LivePicture : public CCNode {
public:
    static LivePicture* create(CCSize size, CCNode* standIn, std::function<CCNode*()> picture) {
        auto* ret = new LivePicture();
        ret->init();
        ret->autorelease();
        ret->setContentSize(size);
        ret->setAnchorPoint({.5f, .5f});
        ret->m_picture = std::move(picture);
        ret->show(standIn);
        ret->schedule(schedule_selector(LivePicture::check), .15f);
        return ret;
    }

private:
    std::function<CCNode*()> m_picture;
    void show(CCNode* n) {
        removeAllChildren();
        n->setAnchorPoint({.5f, .5f});
        n->setPosition({getContentSize().width / 2.f, getContentSize().height / 2.f});
        addChild(n);
    }
    void check(float) {
        if (auto* n = m_picture()) {
            unschedule(schedule_selector(LivePicture::check));
            show(n);
        }
    }
};

// Picture of a level: the real one when there is one (taken in its editor), otherwise colours.
CCNode* thumbnail(const std::string& name, CCSize size, std::int64_t pictureId = 0) {
    if (pictureId > 0) {
        auto real = [pictureId, size]() -> CCNode* {
            auto* tex = boxPicture(pictureId, size, 6.f);
            if (!tex) return nullptr;
            auto* node = CCNode::create();
            node->setContentSize(size);
            node->setAnchorPoint({.5f, .5f});
            auto* sprite = CCSprite::createWithTexture(tex);
            const CCSize ts = sprite->getContentSize();
            if (ts.width > 0.f && ts.height > 0.f) {
                sprite->setScaleX(size.width / ts.width);
                sprite->setScaleY(size.height / ts.height);
            }
            sprite->setPosition({size.width / 2.f, size.height / 2.f});
            node->addChild(sprite);
            return node;
        };
        if (auto* node = real()) return node;
        return LivePicture::create(size, thumbnail(name, size), real);
    }
    auto [a, b] = thumbColors(name);
    auto* node = kit::gradientPill(size, 6.f, a, b, 235);
    // a few "blocks" along the bottom, like a level
    auto* draw = CCDrawNode::create();
    const float s = std::max(4.f, size.height / 6.f);
    std::size_t h = name.size() * 7 + 3;
    const auto none = ccColor4F{0, 0, 0, 0};
    for (float x = 2.f; x + s < size.width - 2.f; x += s + 1.f) {
        h = h * 1103515245 + 12345;
        const int rows = 1 + static_cast<int>((h >> 16) % 3);
        for (int r = 0; r < rows; ++r) {
            CCPoint q[4] = {{x, 2.f + r * (s + 1.f)}, {x + s, 2.f + r * (s + 1.f)}, {x + s, 2.f + r * (s + 1.f) + s}, {x, 2.f + r * (s + 1.f) + s}};
            draw->drawPolygon(q, 4, kit::rgba(255, 255, 255, .13f), 0.f, none);
        }
    }
    node->addChild(draw);
    return node;
}
// The developer's gold star (a smooth icon, upright and centred).
CCNode* goldStar(float r) {
    if (auto* star = kit::icon("star", r * 2.2f, kGold)) return star;
    auto* draw = CCDrawNode::create();  // fallback if the icon is missing
    kit::fillCircle(draw, {0.f, 0.f}, r * .8f, kit::rgba(kGold, 1.f));
    return draw;
}
// "Name ✓ ★" on one line, vertically centred on y = 0, starting at x = 0. Content size = its width.
CCNode* nameRow(const std::string& name, bool dev, float size, ccColor3B color, float maxW = 160.f, bool verified = true) {
    auto* row = CCNode::create();
    auto* label = kit::text(name, size, color, 1);
    label->setAnchorPoint({0.f, .5f});
    float w = label->getContentSize().width;
    if (w > maxW) {
        label->setScale(maxW / w);
        w = maxW;
    }
    row->addChild(label);
    float x = w + size * .45f;
    if (verified) {
        if (auto* check = kit::icon("check", size * .95f, kit::kTeal)) {
            check->setPosition({x + size * .45f, 0.f});
            row->addChild(check);
            x += size * 1.05f;
        }
    }
    if (dev) {
        auto* star = goldStar(size * .55f);
        star->setPosition({x + size * .5f, 0.f});
        row->addChild(star);
        x += size * 1.1f;
    }
    row->setContentSize({x, size});
    return row;
}
// A chip that works as a button; selected chips are filled.
CCMenuItemSpriteExtra* chipButton(const std::string& caption, ccColor3B color, bool selected, CCObject* target, SEL_MenuHandler sel, int tag,
                                  float fontSize = 7.f) {
    // Selected: filled with the colour (dark text on bright colours). Not selected: dark with coloured text.
    const bool bright = (color.r * 299 + color.g * 587 + color.b * 114) / 1000 > 150;
    const ccColor3B textColor = selected ? (bright ? ccColor3B{16, 18, 38} : kit::kText) : color;
    auto* label = kit::text(caption, fontSize, textColor, 1);
    const CCSize size{label->getContentSize().width + 12.f, fontSize + 8.f};
    // Always drawn (never a texture skin), so every chip looks the same whatever its colour.
    const ccColor3B light{static_cast<GLubyte>(std::min(255, color.r + 60)), static_cast<GLubyte>(std::min(255, color.g + 60)),
                          static_cast<GLubyte>(std::min(255, color.b + 60))};
    auto* node = kit::pill(size, selected ? kit::rgba(color, 1.f) : kit::rgba(20, 22, 46, 1.f), selected ? kit::rgba(light, 1.f) : kit::rgba(color, .55f),
                           selected ? 1.f : .8f);
    label->setPosition({size.width / 2.f, size.height / 2.f});
    node->addChild(label);
    auto* item = CCMenuItemSpriteExtra::create(node, target, sel);
    item->setTag(tag);
    return item;
}
// An invisible clickable area (the button menu draws above everything: what's under it stays visible).
CCMenuItemSpriteExtra* hitArea(CCSize size, CCObject* target, SEL_MenuHandler sel, int tag = 0) {
    auto* n = CCNode::create();
    n->setContentSize(size);
    n->setAnchorPoint({.5f, .5f});
    auto* item = CCMenuItemSpriteExtra::create(n, target, sel);
    item->setTag(tag);
    return item;
}
// A player's picture: their GD icon (if they chose it) or the first letter of their name.
CCNode* playerAvatar(const std::string& name, matjson::Value const& avatar, float radius, ccColor3B color = kit::kViolet) {
    const std::string type = avatar["type"].asString().unwrapOr("");
    if (type == "image") {
        // uploaded picture (approved by the staff, or your own while it waits): round, letter until it loads
        const auto id = avatar["image_id"].asInt().unwrapOr(0);
        auto real = [id, radius, color]() -> CCNode* {
            auto* tex = roundPicture(id);
            if (!tex) return nullptr;
            auto* node = CCNode::create();
            node->setContentSize({radius * 2.f, radius * 2.f});
            node->setAnchorPoint({.5f, .5f});
            auto* ring = CCDrawNode::create();  // thin coloured edge under the picture
            kit::fillCircle(ring, {radius, radius}, radius, kit::rgba(color, .9f));
            node->addChild(ring);
            auto* sprite = CCSprite::createWithTexture(tex);
            const CCSize ts = sprite->getContentSize();
            if (ts.width > 0.f) sprite->setScale((radius - .8f) * 2.f / ts.width);
            sprite->setPosition({radius, radius});
            node->addChild(sprite);
            return node;
        };
        if (auto* node = real()) return node;
        auto* letter = kit::avatar(name, color, radius);
        if (id <= 0) return letter;
        return LivePicture::create({radius * 2.f, radius * 2.f}, letter, real);
    }
    if (type != "icon") return kit::avatar(name, color, radius);

    auto* node = CCNode::create();
    node->setContentSize({radius * 2.f, radius * 2.f});
    node->setAnchorPoint({.5f, .5f});
    auto* bg = CCDrawNode::create();
    kit::fillCircle(bg, {radius, radius}, radius, kit::rgba(color, .55f));
    kit::fillCircle(bg, {radius, radius}, radius - 1.f, kit::rgba(28, 26, 60, 1.f));
    node->addChild(bg);
    auto* gm = GameManager::get();
    const int maxIcon = std::max(1, gm->countForType(IconType::Cube));
    const int icon = std::clamp(static_cast<int>(avatar["icon"].asInt().unwrapOr(1)), 1, maxIcon);
    auto col = [&](const char* key, int def) { return gm->colorForIdx(std::clamp(static_cast<int>(avatar[key].asInt().unwrapOr(def)), 0, 106)); };
    auto* player = SimplePlayer::create(icon);
    if (!player) return kit::avatar(name, color, radius);
    player->updatePlayerFrame(icon, IconType::Cube);
    player->setColor(col("c1", 0));
    player->setSecondColor(col("c2", 3));
    if (avatar["glow"].asInt().unwrapOr(-1) >= 0) player->setGlowOutline(col("glow", 3));
    player->setScale(radius * 1.25f / 30.f);  // a cube is about 30 units wide
    player->setPosition({radius, radius});
    node->addChild(player);
    return node;
}
// The logged-in player's current GD icon, as a profile picture.
matjson::Value myGdIcon() {
    auto* gm = GameManager::get();
    return matjson::makeObject({{"type", "icon"},
                                {"icon", static_cast<int>(gm->m_playerFrame.value())},
                                {"c1", static_cast<int>(gm->m_playerColor.value())},
                                {"c2", static_cast<int>(gm->m_playerColor2.value())},
                                {"glow", gm->m_playerGlow ? static_cast<int>(gm->m_playerGlowColor.value()) : -1}});
}

// Avatar with the profile frame around it.
CCNode* framedAvatar(const std::string& name, const std::string& frame, float radius, matjson::Value const& avatar = matjson::Value()) {
    auto* node = CCNode::create();
    auto* ring = CCDrawNode::create();
    ccColor3B ringColor{60, 64, 100};
    if (frame == "violet") ringColor = kit::kViolet;
    else if (frame == "neon") ringColor = kit::kTeal;
    kit::fillCircle(ring, {0.f, 0.f}, radius + 3.f, kit::rgba(ringColor, frame == "none" || frame.empty() ? .5f : 1.f));
    if (frame == "neon") kit::fillCircle(ring, {0.f, 0.f}, radius + 1.6f, kit::rgba(kPink, 1.f));
    kit::fillCircle(ring, {0.f, 0.f}, radius + .6f, kit::rgba(16, 18, 38, 1.f));
    node->addChild(ring);
    auto* av = playerAvatar(name, avatar, radius);
    av->setAnchorPoint({.5f, .5f});
    av->setPosition({0.f, 0.f});
    node->addChild(av);
    return node;
}

// ---------------------------------------------------------------- popups

// A small form: text fields, optional choice chips, Send / Cancel.
struct FormField {
    std::string label;
    std::string placeholder;
    int maxLen = 80;
    bool digits = false;
    std::string initial;
};
struct FormChoice {
    std::string key;
    std::string label;
    ccColor3B color;
};

class FormPopup : public geode::Popup {
public:
    using Submit = std::function<void(FormPopup*, std::vector<std::string> const&, std::set<std::string> const&)>;

    static FormPopup* create(std::string title, std::string subtitle, std::vector<FormField> fields, std::vector<FormChoice> choices,
                             bool multi, std::string choiceLabel, std::string sendText, Submit submit, bool withPicture = false) {
        auto* ret = new FormPopup();
        ret->m_withPicture = withPicture;
        ret->m_title = std::move(title);
        ret->m_subtitle = std::move(subtitle);
        ret->m_fields = std::move(fields);
        ret->m_choices = std::move(choices);
        ret->m_multi = multi;
        ret->m_choiceLabel = std::move(choiceLabel);
        ret->m_sendText = std::move(sendText);
        ret->m_submit = std::move(submit);
        if (ret->init()) {
            ret->autorelease();
            return ret;
        }
        delete ret;
        return nullptr;
    }
    void done() {
        if (this->getParent()) this->onClose(nullptr);
    }
    // The level's picture to post with the form (PNG), empty if none.
    std::vector<std::uint8_t> const& picture() const { return m_picture; }
    void failed(const std::string& error) {
        m_busy = false;
        toast("Couldn't send", error, ToastKind::Error);
    }

private:
    std::string m_title, m_subtitle, m_choiceLabel, m_sendText;
    std::vector<FormField> m_fields;
    std::vector<FormChoice> m_choices;
    bool m_multi = false;
    Submit m_submit;
    std::vector<TextInput*> m_inputs;
    std::set<std::string> m_chosen;
    std::vector<CCNode*> m_chips;
    float m_w = 320.f, m_h = 0.f, m_choicesY = 0.f, m_fieldW = 284.f;
    bool m_busy = false;
    // picture column (Recruit / Showcase): found from the editor by the level's name, or uploaded
    bool m_withPicture = false;
    bool m_uploaded = false;
    std::vector<std::uint8_t> m_picture;
    std::vector<CCNode*> m_picNodes;
    std::optional<arc::TaskHandle<void>> m_pick;

    bool init() override {
        m_h = 64.f + static_cast<float>(m_fields.size()) * 36.f + (m_choices.empty() ? 0.f : 36.f) + 40.f;
        if (m_withPicture) m_w = 430.f;
        m_fieldW = m_withPicture ? 290.f : m_w - 36.f;
        if (!Popup::init(m_w, m_h, "square02b_001.png", {0, 0, 80, 80})) return false;
        m_bgSprite->setVisible(false);
        if (m_closeBtn) m_closeBtn->setVisible(false);
        auto* panel = kit::card({m_w, m_h}, 14.f, kit::rgba(16, 18, 38, .98f), kit::rgba(kit::kViolet, .8f), 1.f);
        m_mainLayer->addChildAtPosition(panel, Anchor::Center);
        panel->setZOrder(-10);
        m_mainLayer->addChildAtPosition(kit::text(m_title, 12.f, kit::kText, 1), Anchor::Top, {0.f, -20.f});
        if (!m_subtitle.empty()) m_mainLayer->addChildAtPosition(kit::text(m_subtitle, 6.5f, kit::kMuted), Anchor::Top, {0.f, -34.f});
        float y = m_h - 58.f;
        for (auto const& f : m_fields) {
            auto* label = kit::text(f.label, 7.f, kit::kMuted, 1);
            label->setAnchorPoint({0.f, .5f});
            m_mainLayer->addChildAtPosition(label, Anchor::BottomLeft, {18.f, y});
            m_mainLayer->addChildAtPosition(kit::card({m_fieldW, 20.f}, 7.f, kit::rgba(12, 14, 30, 1.f), kit::rgba(kit::kTeal, .45f), .6f),
                                            Anchor::BottomLeft, {18.f + m_fieldW / 2.f, y - 16.f});
            auto* input = TextInput::create(m_fieldW - 10.f, f.placeholder, "chatFont.fnt");
            input->hideBG();
            compat::alignLeft(input);
            if (f.digits) input->setFilter("0123456789");
            else input->setCommonFilter(compat::kChatFilter);
            input->setMaxCharCount(f.maxLen);
            input->setString(f.initial);
            {  // Enter: next box, or Send on the last one
                Ref<FormPopup> self = this;
                const std::size_t index = m_inputs.size();
                input->setEnterCallback([self, index](std::string const&) {
                    queueInMainThread([self, index] {
                        if (index + 1 < self->m_inputs.size()) self->m_inputs[index + 1]->focus();
                        else self->onSend(nullptr);
                    });
                });
            }
            m_mainLayer->addChildAtPosition(input, Anchor::BottomLeft, {18.f + m_fieldW / 2.f, y - 16.f});
            if (m_withPicture && m_inputs.empty()) {  // the level's name: look for its picture as it is typed
                Ref<FormPopup> self = this;
                input->setCallback([self](std::string const& name) { self->nameChanged(name); });
            }
            m_inputs.push_back(input);
            y -= 36.f;
        }
        if (!m_choices.empty()) {
            auto* label = kit::text(m_choiceLabel, 7.f, kit::kMuted, 1);
            label->setAnchorPoint({0.f, .5f});
            m_mainLayer->addChildAtPosition(label, Anchor::BottomLeft, {18.f, y});
            m_choicesY = y - 15.f;
            if (!m_multi) m_chosen.insert(m_choices.front().key);
            buildChips();
        }
        m_buttonMenu->addChildAtPosition(kit::button("Cancel", {80.f, 22.f}, kit::Style::Secondary, this, menu_selector(FormPopup::onCancel), 8.f),
                                         Anchor::Bottom, {-48.f, 20.f});
        m_buttonMenu->addChildAtPosition(kit::button(m_sendText, {100.f, 22.f}, kit::Style::Primary, this, menu_selector(FormPopup::onSend), 8.f),
                                         Anchor::Bottom, {58.f, 20.f});
        if (m_withPicture) {
            auto* label = kit::text("Picture", 7.f, kit::kMuted, 1);
            label->setAnchorPoint({0.f, .5f});
            m_mainLayer->addChildAtPosition(label, Anchor::BottomLeft, {m_w - 112.f, m_h - 58.f});
            m_buttonMenu->addChildAtPosition(kit::button("Upload", {70.f, 18.f}, kit::Style::Secondary, this, menu_selector(FormPopup::onUploadPicture), 7.5f),
                                             Anchor::BottomLeft, {m_w - 62.f, m_h - 168.f});
            showPicture();
        }
        if (!m_inputs.empty()) m_inputs.front()->focus();
        return true;
    }
    void nameChanged(std::string const& name) {
        if (m_uploaded) return;
        m_picture = levelThumbPng(name);
        showPicture();
    }
    void showPicture() {
        for (auto* n : m_picNodes) n->removeFromParent();
        m_picNodes.clear();
        const CCPoint at{m_w - 62.f, m_h - 92.f};
        const CCSize size{96.f, 54.f};
        CCTexture2D* tex = nullptr;
        if (!m_picture.empty()) {
            auto* image = new CCImage();
            auto copy = m_picture;
            if (image->initWithImageData(copy.data(), static_cast<int>(copy.size()))) {
                tex = new CCTexture2D();
                if (!tex->initWithImage(image)) {
                    tex->release();
                    tex = nullptr;
                } else {
                    tex->autorelease();
                }
            }
            image->release();
        }
        CCNode* box = nullptr;
        if (tex) {
            box = kit::gradientPill(size, 6.f, {30, 34, 66}, {30, 34, 66}, 255);
            auto* stencil = CCDrawNode::create();
            auto pts = kit::roundedRectPoints(size.width, size.height, 6.f, 6);
            stencil->drawPolygon(pts.data(), static_cast<unsigned int>(pts.size()), kit::rgba(255, 255, 255, 1.f), 0.f, ccColor4F{0, 0, 0, 0});
            auto* clip = CCClippingNode::create(stencil);
            auto* sprite = CCSprite::createWithTexture(tex);
            const CCSize ts = sprite->getContentSize();
            if (ts.width > 0.f && ts.height > 0.f) sprite->setScale(std::max(size.width / ts.width, size.height / ts.height));
            sprite->setPosition({size.width / 2.f, size.height / 2.f});
            clip->addChild(sprite);
            box->addChild(clip);
        } else {
            box = kit::card(size, 6.f, kit::rgba(30, 34, 66, .9f), kit::rgba(kit::kViolet, .35f), .6f);
            auto* none = kit::text("No picture", 6.5f, kit::kMuted, 1);
            none->setPosition({size.width / 2.f, size.height / 2.f});
            box->addChild(none);
        }
        m_mainLayer->addChildAtPosition(box, Anchor::BottomLeft, at);
        m_picNodes.push_back(box);
        auto* status = kit::wrappedText(m_uploaded ? "Your picture" : tex ? "From your editor" : "Open the level in the editor and pause once - or upload a picture",
                                        5.8f, 104.f, tex ? kit::kGood : kit::kMuted);
        status->setAnchorPoint({.5f, 1.f});
        status->setHorizontalAlignment(kCCTextAlignmentCenter);
        m_mainLayer->addChildAtPosition(status, Anchor::BottomLeft, {at.x, at.y - 32.f});
        m_picNodes.push_back(status);
    }
    void onUploadPicture(CCObject*) {
        Ref<FormPopup> self = this;
        utils::file::FilePickOptions opts;
        opts.filters.push_back({"Images", {"*.png", "*.jpg", "*.jpeg"}});
        m_pick = geode::async::spawn(utils::file::pick(utils::file::PickMode::OpenFile, opts), [self](utils::file::PickResult res) {
            if (res.isErr()) return;
            auto path = std::move(res).unwrap();
            if (!path) return;
            auto bytes = utils::file::readBinary(*path);
            if (bytes.isErr()) {
                toast("Couldn't read the picture", "", ToastKind::Error);
                return;
            }
            auto png = fitPng(bytes.unwrap(), 480, 270);
            if (png.empty()) {
                toast("Couldn't use this picture", "Try a PNG or JPG", ToastKind::Error);
                return;
            }
            self->m_picture = std::move(png);
            self->m_uploaded = true;
            self->showPicture();
        });
    }
    void buildChips() {
        for (auto* n : m_chips) n->removeFromParent();
        m_chips.clear();
        float x = 18.f;
        for (std::size_t i = 0; i < m_choices.size(); ++i) {
            auto const& c = m_choices[i];
            auto* b = chipButton(c.label, c.color, m_chosen.contains(c.key), this, menu_selector(FormPopup::onChoice), static_cast<int>(i), 7.5f);
            const float w = b->getContentSize().width;
            m_buttonMenu->addChildAtPosition(b, Anchor::BottomLeft, {x + w / 2.f, m_choicesY});
            m_chips.push_back(b);
            x += w + 6.f;
        }
    }
    void onChoice(CCObject* sender) {
        const auto i = static_cast<std::size_t>(static_cast<CCNode*>(sender)->getTag());
        if (i >= m_choices.size()) return;
        const auto& key = m_choices[i].key;
        if (!m_multi) m_chosen.clear();
        if (m_multi && m_chosen.contains(key)) m_chosen.erase(key);
        else m_chosen.insert(key);
        // rebuilt on the next frame: the button being clicked must not be removed during its own callback
        Ref<FormPopup> self = this;
        queueInMainThread([self] { self->buildChips(); });
    }
    void onSend(CCObject*) {
        if (m_busy) return;
        std::vector<std::string> values;
        for (auto* in : m_inputs) values.emplace_back(in->getString());
        m_busy = true;
        if (m_submit) m_submit(this, values, m_chosen);
    }
    void onCancel(CCObject*) { this->onClose(nullptr); }
};

// Sends a form to the server; closes the form and refreshes `feed` when it worked.
void sendForm(FormPopup* popup, const std::string& method, const std::string& path, matjson::Value body, const std::string& okTitle,
              Feed* feed) {
    Ref<FormPopup> ref = popup;
    community::send(method, path, body, [ref, okTitle, feed](int status, matjson::Value const& res) {
        if (status == 200) {
            toast(okTitle, "", ToastKind::Success);
            if (feed) invalidate(*feed);
            community::refreshMe();
            ref->done();
        } else {
            ref->failed(status == 0 ? "Can't reach the community server" : res["error"].asString().unwrapOr("Error " + std::to_string(status)));
        }
    });
}

// Someone's NexLevel profile (tap their name or picture): picture, about, skills, stats, work.
class ProfileViewPopup : public geode::Popup {
public:
    static ProfileViewPopup* create(std::int64_t accountId) {
        auto* ret = new ProfileViewPopup();
        ret->m_account = accountId;
        if (ret->init()) {
            ret->autorelease();
            return ret;
        }
        delete ret;
        return nullptr;
    }

private:
    static constexpr float kW = 410.f, kH = 260.f;
    std::int64_t m_account = 0;
    std::vector<CCNode*> m_dyn;
    int m_status = 0;
    matjson::Value m_p;

    bool init() override {
        if (!Popup::init(kW, kH, "square02b_001.png", {0, 0, 80, 80})) return false;
        m_bgSprite->setVisible(false);
        if (m_closeBtn) m_closeBtn->setVisible(false);
        auto* panel = kit::card({kW, kH}, 14.f, kit::rgba(16, 18, 38, .98f), kit::rgba(kit::kViolet, .8f), 1.f);
        m_mainLayer->addChildAtPosition(panel, Anchor::Center);
        panel->setZOrder(-10);
        m_buttonMenu->addChildAtPosition(kit::button("", {20.f, 20.f}, kit::Style::Ghost, this, menu_selector(ProfileViewPopup::onDone), 9.f, "close"),
                                         Anchor::TopRight, {-18.f, -18.f});
        Ref<ProfileViewPopup> self = this;
        community::get("/v1/profile/" + std::to_string(m_account), [self](int status, matjson::Value const& body) {
            self->m_status = status;
            self->m_p = body;
            self->fill();
        });
        fill();
        return true;
    }
    void put(CCNode* n, CCPoint at, bool button = false) {
        if (button) m_buttonMenu->addChildAtPosition(n, Anchor::BottomLeft, at);
        else m_mainLayer->addChildAtPosition(n, Anchor::BottomLeft, at);
        m_dyn.push_back(n);
    }
    CCLabelTTF* label(const std::string& s, float size, CCPoint at, ccColor3B c = kit::kText, int weight = 0, CCPoint anchor = {0.f, .5f}) {
        auto* l = kit::text(s, size, c, weight);
        l->setAnchorPoint(anchor);
        put(l, at);
        return l;
    }
    void fill() {
        for (auto* n : m_dyn) n->removeFromParent();
        m_dyn.clear();
        if (m_status != 200) {
            label(m_status == 0 ? "Loading..." : "No NexLevel profile for this player", 9.f, {kW / 2.f, kH / 2.f}, kit::kMuted, 0, {.5f, .5f});
            return;
        }
        auto const& p = m_p;
        const std::string name = str(p, "username");
        // left: picture, name, looking for, skills
        put(kit::card({140.f, kH - 30.f}, 12.f, kit::rgba(30, 34, 66, .85f), kit::rgba(kit::kViolet, .3f), .6f), {16.f + 70.f, kH / 2.f});
        put(framedAvatar(name, str(p, "frame"), 24.f, p["avatar"]), {86.f, kH - 56.f});
        auto* row = nameRow(name, isDevAccount(p["badges"]), 9.f, kit::kText, 110.f);
        put(row, {86.f - row->getContentSize().width / 2.f, kH - 96.f});
        label("GD account verified", 6.f, {86.f, kH - 108.f}, kit::kMuted, 0, {.5f, .5f});
        label("LOOKING FOR", 5.8f, {28.f, kH - 126.f}, kit::kMuted, 1);
        static const std::map<std::string, std::string> looking{
            {"building", "Building"}, {"deco", "Deco"}, {"layout", "Layout"}, {"playtesting", "Playtesting"}, {"nothing", "Nothing now"}};
        const auto lf = str(p, "looking_for");
        auto it = looking.find(lf);
        auto* lchip = kit::chip(it != looking.end() ? it->second : "Nothing now", lf == "nothing" || lf.empty() ? kGreyChip : kit::kViolet, 6.5f);
        put(lchip, {28.f + lchip->getContentSize().width / 2.f, kH - 140.f});
        label("GOOD AT", 5.8f, {28.f, kH - 158.f}, kit::kMuted, 1);
        static const std::pair<const char*, const char*> skillNames[] = {
            {"layout", "Layout"}, {"deco", "Deco"}, {"effects", "Effects"}, {"gameplay", "Gameplay"}, {"playtesting", "Playtesting"}};
        std::vector<std::pair<int, std::string>> skills;
        for (auto [key, nice] : skillNames) {
            if (const int v = static_cast<int>(p["skills"][key].asInt().unwrapOr(0)); v > 0) skills.push_back({v, key});
        }
        std::stable_sort(skills.begin(), skills.end(), [](auto& a, auto& b) { return a.first > b.first; });
        if (skills.empty()) label("-", 7.f, {28.f, kH - 172.f}, kit::kMuted);
        for (std::size_t i = 0; i < skills.size() && i < 3; ++i) {
            const float y = kH - 172.f - static_cast<float>(i) * 13.f;
            std::string nice = skills[i].second;
            for (auto [key, n] : skillNames) {
                if (nice == key) nice = n;
            }
            label(nice, 6.8f, {28.f, y});
            for (int sq = 0; sq < 5; ++sq) {
                const auto c = roleColor(skills[i].second);
                put(kit::pill({10.f, 6.f}, sq < skills[i].first ? kit::rgba(c, 1.f) : kit::rgba(50, 54, 90, 1.f), kit::rgba(c, sq < skills[i].first ? 1.f : .3f), .5f),
                    {96.f + static_cast<float>(sq) * 11.f, y});
            }
        }
        // right: stats, about, work
        static const std::pair<const char*, const char*> stats[] = {
            {"rooms_hosted", "ROOMS HOSTED"}, {"objects_placed", "OBJECTS PLACED"}, {"collabs", "COLLABS"}};
        for (int i = 0; i < 3; ++i) {
            const float cx = 210.f + static_cast<float>(i) * 64.f;
            put(kit::card({60.f, 34.f}, 8.f, kit::rgba(30, 34, 66, .85f), kit::rgba(kit::kViolet, .3f), .6f), {cx, kH - 36.f});
            label(grouped(p["stats"][stats[i].first].asInt().unwrapOr(0)), 10.f, {cx, kH - 31.f}, kit::kText, 1, {.5f, .5f});
            label(stats[i].second, 4.6f, {cx, kH - 45.f}, kit::kMuted, 1, {.5f, .5f});
        }
        put(kit::card({kW - 196.f, 78.f}, 10.f, kit::rgba(30, 34, 66, .85f), kit::rgba(kit::kViolet, .3f), .6f), {178.f + (kW - 196.f) / 2.f, kH - 101.f});
        label("ABOUT", 5.8f, {190.f, kH - 70.f}, kit::kMuted, 1);
        const auto about = str(p, "about");
        auto* text = kit::wrappedText(about.empty() ? "Nothing written yet." : about, 7.f, kW - 222.f, about.empty() ? kit::kMuted : kit::kText);
        text->setAnchorPoint({0.f, 1.f});
        put(text, {190.f, kH - 78.f});
        label("WORK", 5.8f, {190.f, kH - 150.f}, kit::kMuted, 1);
        std::vector<matjson::Value> works;
        if (auto list = p["works"].asArray(); list.isOk()) works = list.unwrap();
        if (works.empty()) label("Nothing in Showcase yet", 7.f, {190.f, kH - 175.f}, kit::kMuted);
        for (std::size_t i = 0; i < works.size() && i < 3; ++i) {
            const float cx = 222.f + static_cast<float>(i) * 68.f;
            put(thumbnail(str(works[i], "level_name"), {62.f, 32.f}, num(works[i], "image_id")), {cx, kH - 178.f});
            auto* t = label(shorten(str(works[i], "level_name"), 20), 6.f, {cx, kH - 201.f}, kit::kText, 1, {.5f, .5f});
            if (t->getContentSize().width > 64.f) t->setScale(64.f / t->getContentSize().width);
        }
        // buttons
        put(kit::button("GD profile", {80.f, 18.f}, kit::Style::Secondary, this, menu_selector(ProfileViewPopup::onGdProfile), 7.5f), {230.f, 24.f}, true);
        if (community::accountId() != 0 && static_cast<std::int64_t>(community::accountId()) != m_account) {
            put(kit::button("Report", {60.f, 18.f}, kit::Style::Ghost, this, menu_selector(ProfileViewPopup::onReport), 7.f), {kW - 46.f, 24.f}, true);
        }
    }
    void onGdProfile(CCObject*) {
        if (auto* page = ProfilePage::create(static_cast<int>(m_account), static_cast<std::int64_t>(community::accountId()) == m_account)) page->show();
    }
    void onReport(CCObject*) {
        const auto id = m_account;
        geode::createQuickPopup("Report this profile?", "For a bad picture or text. Forg3 Studios will look at it.", "Cancel", "Report",
                                [id](FLAlertLayer*, bool yes) {
                                    if (!yes) return;
                                    community::send("POST", "/v1/report", matjson::makeObject({{"kind", "profile"}, {"target", id}, {"reason", ""}}),
                                                    [](int status, matjson::Value const&) {
                                                        if (status == 200) toast("Reported", "Thanks - we'll take a look", ToastKind::Success);
                                                    });
                                });
    }
    void onDone(CCObject*) { this->onClose(nullptr); }
};

void showProfile(std::int64_t accountId) {
    if (accountId <= 0) return;
    if (auto* p = ProfileViewPopup::create(accountId)) p->show();
}

// A forum post with its replies: likes, replies to a reply, and a box to answer.
class ThreadPopup : public geode::Popup {
public:
    static ThreadPopup* create(std::int64_t id) {
        auto* ret = new ThreadPopup();
        ret->m_id = id;
        if (ret->init()) {
            ret->autorelease();
            return ret;
        }
        delete ret;
        return nullptr;
    }

private:
    static constexpr float kW = 400.f, kH = 290.f;
    static constexpr std::size_t kPer = 3;
    std::int64_t m_id = 0;
    std::vector<CCNode*> m_dyn;
    TextInput* m_reply = nullptr;
    bool m_busy = false;
    int m_status = 0;  // 0 loading, 200 ok, other: error
    matjson::Value m_post;
    std::vector<matjson::Value> m_replies;
    std::set<std::int64_t> m_liked;
    int m_page = -1;  // -1: the last page (newest replies)
    std::int64_t m_replyTo = 0;
    std::string m_replyName;

    bool init() override {
        if (!Popup::init(kW, kH, "square02b_001.png", {0, 0, 80, 80})) return false;
        m_bgSprite->setVisible(false);
        if (m_closeBtn) m_closeBtn->setVisible(false);
        auto* panel = kit::card({kW, kH}, 14.f, kit::rgba(16, 18, 38, .98f), kit::rgba(kit::kViolet, .8f), 1.f);
        m_mainLayer->addChildAtPosition(panel, Anchor::Center);
        panel->setZOrder(-10);
        // answer box (stays while the rest is redrawn)
        m_mainLayer->addChildAtPosition(kit::card({kW - 112.f, 22.f}, 11.f, kit::rgba(12, 14, 30, 1.f), kit::rgba(kit::kTeal, .55f), .6f),
                                        Anchor::BottomLeft, {14.f + (kW - 112.f) / 2.f, 18.f});
        m_reply = TextInput::create(kW - 124.f, community::state() == community::State::LoggedIn ? "Write a reply..." : "Log in to GD to reply",
                                    "chatFont.fnt");
        m_reply->hideBG();
        compat::alignLeft(m_reply);
        m_reply->setCommonFilter(compat::kChatFilter);
        m_reply->setMaxCharCount(600);
        {
            Ref<ThreadPopup> self = this;
            m_reply->setEnterCallback([self](std::string const&) { queueInMainThread([self] { self->onSend(nullptr); }); });
        }
        m_mainLayer->addChildAtPosition(m_reply, Anchor::BottomLeft, {14.f + (kW - 112.f) / 2.f, 18.f});
        m_buttonMenu->addChildAtPosition(kit::button("Reply", {80.f, 22.f}, kit::Style::Primary, this, menu_selector(ThreadPopup::onSend), 8.5f),
                                         Anchor::BottomRight, {-54.f, 18.f});
        m_buttonMenu->addChildAtPosition(kit::button("", {20.f, 20.f}, kit::Style::Ghost, this, menu_selector(ThreadPopup::onDone), 9.f, "close"),
                                         Anchor::TopRight, {-18.f, -18.f});
        load();
        return true;
    }
    void put(CCNode* n, CCPoint at, bool button = false) {
        if (button) m_buttonMenu->addChildAtPosition(n, Anchor::BottomLeft, at);
        else m_mainLayer->addChildAtPosition(n, Anchor::BottomLeft, at);
        m_dyn.push_back(n);
    }
    CCLabelTTF* label(const std::string& s, float size, CCPoint at, ccColor3B c = kit::kText, int weight = 0, float maxW = 0.f, CCPoint anchor = {0.f, .5f}) {
        auto* l = kit::text(s, size, c, weight);
        l->setAnchorPoint(anchor);
        if (maxW > 0.f && l->getContentSize().width > maxW) l->setScale(maxW / l->getContentSize().width);
        put(l, at);
        return l;
    }
    // heart + number, a button of its own; tag: 0 = the post, i + 1 = reply i
    void likeButton(std::int64_t postId, std::int64_t likes, int tag, CCPoint at) {
        const bool on = m_liked.contains(postId);
        auto* face = CCNode::create();
        face->setContentSize({36.f, 16.f});
        face->setAnchorPoint({.5f, .5f});
        if (auto* heart = kit::icon("heart", 8.f, on ? kPink : kit::kMuted)) {
            heart->setPosition({8.f, 8.f});
            face->addChild(heart);
        }
        auto* n = kit::text(std::to_string(likes), 7.f, on ? kPink : kit::kMuted, 1);
        n->setAnchorPoint({0.f, .5f});
        n->setPosition({16.f, 8.f});
        face->addChild(n);
        auto* item = CCMenuItemSpriteExtra::create(face, this, menu_selector(ThreadPopup::onLike));
        item->setTag(tag);
        put(item, at, true);
    }
    void load() {
        Ref<ThreadPopup> self = this;
        community::get("/v1/forum/" + std::to_string(m_id), [self](int status, matjson::Value const& body) {
            self->m_status = status;
            if (status == 200) {
                self->m_post = body["post"];
                self->m_replies.clear();
                if (auto list = body["replies"].asArray(); list.isOk()) self->m_replies = list.unwrap();
                self->m_liked.clear();
                if (auto list = body["liked"].asArray(); list.isOk()) {
                    for (auto const& v : list.unwrap()) self->m_liked.insert(v.asInt().unwrapOr(0));
                }
            }
            self->fill();
        });
        fill();
    }
    std::string nameOf(std::int64_t replyId) const {
        for (auto const& r : m_replies) {
            if (num(r, "id") == replyId) return str(r, "author_name");
        }
        return "";
    }
    void fill() {
        for (auto* n : m_dyn) n->removeFromParent();
        m_dyn.clear();
        if (m_status == 0) {
            label("Loading...", 9.f, {kW / 2.f, kH / 2.f}, kit::kMuted, 0, 0.f, {.5f, .5f});
            return;
        }
        if (m_status != 200) {
            label(m_status == 0 ? "Can't reach the community server" : "This post isn't available", 9.f, {kW / 2.f, kH / 2.f}, kit::kMuted, 0, 0.f,
                  {.5f, .5f});
            return;
        }
        // the post
        const float top = kH - 14.f, cardH = 104.f;
        put(kit::card({kW - 28.f, cardH}, 12.f, kit::rgba(30, 34, 66, .9f), kit::rgba(kit::kViolet, .35f), .7f), {kW / 2.f, top - cardH / 2.f});
        put(playerAvatar(str(m_post, "author_name"), m_post["author_avatar"], 12.f, categoryColor(str(m_post, "category"))), {34.f, top - 20.f});
        auto* who = nameRow(str(m_post, "author_name"), isDevAccount(m_post["author_badges"]), 8.f, kit::kText, 140.f);
        put(who, {52.f, top - 15.f});
        auto* chip = kit::chip(categoryName(str(m_post, "category")), categoryColor(str(m_post, "category")), 5.5f);
        put(chip, {52.f + chip->getContentSize().width / 2.f, top - 28.f});
        label(ago(num(m_post, "created")), 6.f, {56.f + chip->getContentSize().width, top - 28.f}, kit::kMuted);
        label(shorten(str(m_post, "title"), 70), 11.f, {22.f, top - 46.f}, kit::kText, 1, kW - 48.f);
        auto* body = kit::wrappedText(shorten(str(m_post, "body"), 300), 7.f, kW - 48.f, {205, 208, 235});
        body->setAnchorPoint({0.f, 1.f});
        put(body, {22.f, top - 55.f});
        likeButton(m_id, num(m_post, "likes"), 0, {kW - 70.f, top - 18.f});
        put(hitArea({150.f, 28.f}, this, menu_selector(ThreadPopup::onAuthor), 0), {97.f, top - 21.f}, true);  // tap: their profile
        // replies, newest page first
        const float listTop = top - cardH - 12.f;
        label(std::to_string(m_replies.size()) + (m_replies.size() == 1 ? " reply" : " replies"), 7.5f, {22.f, listTop}, kit::kMuted, 1);
        const int pages = std::max<int>(1, static_cast<int>((m_replies.size() + kPer - 1) / kPer));
        if (m_page < 0 || m_page >= pages) m_page = pages - 1;
        if (pages > 1) {
            auto* prev = kit::button("<", {18.f, 15.f}, kit::Style::Secondary, this, menu_selector(ThreadPopup::onPage), 8.f);
            prev->setTag(-1);
            put(prev, {kW - 86.f, listTop}, true);
            label(std::to_string(m_page + 1) + " / " + std::to_string(pages), 6.5f, {kW - 62.f, listTop}, kit::kMuted, 1, 0.f, {.5f, .5f});
            auto* next = kit::button(">", {18.f, 15.f}, kit::Style::Secondary, this, menu_selector(ThreadPopup::onPage), 8.f);
            next->setTag(1);
            put(next, {kW - 38.f, listTop}, true);
        }
        if (m_replies.empty()) label("No replies yet - be the first", 8.f, {kW / 2.f, listTop - 50.f}, kit::kMuted, 0, 0.f, {.5f, .5f});
        const std::size_t first = static_cast<std::size_t>(m_page) * kPer;
        for (std::size_t i = first; i < m_replies.size() && i < first + kPer; ++i) {
            auto const& r = m_replies[i];
            const float y = listTop - 26.f - static_cast<float>(i - first) * 38.f;
            put(kit::card({kW - 28.f, 34.f}, 10.f, kit::rgba(30, 34, 66, .75f), kit::rgba(kit::kViolet, .25f), .5f), {kW / 2.f, y});
            put(playerAvatar(str(r, "author_name"), r["author_avatar"], 9.f), {32.f, y});
            auto* name = nameRow(str(r, "author_name"), isDevAccount(r["author_badges"]), 7.f, ui::kPurpleSoft, 110.f);
            put(name, {46.f, y + 8.f});
            std::string meta = ago(num(r, "created"));
            if (const auto to = num(r, "reply_to"); to > 0) {
                if (auto n = nameOf(to); !n.empty()) meta = "answering " + n + "  -  " + meta;
            }
            label(meta, 5.8f, {50.f + name->getContentSize().width, y + 8.f}, kit::kMuted, 0, 150.f);
            label(shorten(str(r, "body"), 160), 7.f, {46.f, y - 6.f}, kit::kText, 0, kW - 160.f);
            likeButton(num(r, "id"), num(r, "likes"), static_cast<int>(i) + 1, {kW - 88.f, y});
            put(hitArea({120.f, 22.f}, this, menu_selector(ThreadPopup::onAuthor), static_cast<int>(i) + 1), {82.f, y + 4.f}, true);
            auto* answer = kit::button("Reply", {40.f, 15.f}, kit::Style::Ghost, this, menu_selector(ThreadPopup::onAnswer), 6.5f);
            answer->setTag(static_cast<int>(i));
            put(answer, {kW - 42.f, y}, true);
        }
        if (m_replyTo > 0) {  // answering one reply: shown over the box, with a way back
            label("Replying to " + m_replyName, 6.5f, {20.f, 38.f}, kPink, 1);
            auto* cancel = kit::button("x", {14.f, 12.f}, kit::Style::Ghost, this, menu_selector(ThreadPopup::onCancelAnswer), 7.f);
            put(cancel, {30.f + kit::text("Replying to " + m_replyName, 6.5f, kPink, 1)->getContentSize().width, 38.f}, true);
        }
        put(kit::button("Report", {44.f, 14.f}, kit::Style::Ghost, this, menu_selector(ThreadPopup::onReport), 6.f), {kW - 64.f, kH - 18.f}, true);
    }
    void onAuthor(CCObject* s) {
        const int tag = static_cast<CCNode*>(s)->getTag();
        if (tag == 0) showProfile(num(m_post, "author"));
        else if (static_cast<std::size_t>(tag - 1) < m_replies.size()) showProfile(num(m_replies[tag - 1], "author"));
    }
    void onPage(CCObject* s) {
        m_page += static_cast<CCNode*>(s)->getTag();
        Ref<ThreadPopup> self = this;
        queueInMainThread([self] { self->fill(); });
    }
    void onAnswer(CCObject* s) {
        const auto i = static_cast<std::size_t>(static_cast<CCNode*>(s)->getTag());
        if (i >= m_replies.size()) return;
        m_replyTo = num(m_replies[i], "id");
        m_replyName = str(m_replies[i], "author_name");
        if (m_reply) m_reply->focus();
        Ref<ThreadPopup> self = this;
        queueInMainThread([self] { self->fill(); });
    }
    void onCancelAnswer(CCObject*) {
        m_replyTo = 0;
        m_replyName.clear();
        Ref<ThreadPopup> self = this;
        queueInMainThread([self] { self->fill(); });
    }
    void onLike(CCObject* s) {
        if (community::state() != community::State::LoggedIn) {
            toast("Log in to Geometry Dash", "Likes use your GD account", ToastKind::Warning);
            return;
        }
        const int tag = static_cast<CCNode*>(s)->getTag();
        matjson::Value* target = tag == 0 ? &m_post : (static_cast<std::size_t>(tag - 1) < m_replies.size() ? &m_replies[tag - 1] : nullptr);
        if (!target) return;
        const auto pid = num(*target, "id");
        const bool like = !m_liked.contains(pid);
        if (like) m_liked.insert(pid);
        else m_liked.erase(pid);
        (*target)["likes"] = std::max<std::int64_t>(0, num(*target, "likes") + (like ? 1 : -1));  // at once; the server's number follows
        Ref<ThreadPopup> self = this;
        community::send(like ? "POST" : "DELETE", "/v1/forum/" + std::to_string(pid) + "/like", matjson::Value::object(),
                        [self, tag](int status, matjson::Value const& res) {
                            if (status != 200) return;
                            matjson::Value* t = tag == 0 ? &self->m_post
                                                         : (static_cast<std::size_t>(tag - 1) < self->m_replies.size() ? &self->m_replies[tag - 1] : nullptr);
                            if (t) (*t)["likes"] = res["likes"].asInt().unwrapOr(0);
                            self->fill();
                        });
        queueInMainThread([self] { self->fill(); });
    }
    void onSend(CCObject*) {
        if (m_busy) return;
        if (community::state() != community::State::LoggedIn) {
            toast("Log in to Geometry Dash", "Replies use your GD account", ToastKind::Warning);
            return;
        }
        const std::string text = m_reply->getString();
        if (text.empty()) return;
        m_busy = true;
        auto body = matjson::makeObject({{"body", text}});
        if (m_replyTo > 0) body["reply_to"] = m_replyTo;
        Ref<ThreadPopup> self = this;
        community::send("POST", "/v1/forum/" + std::to_string(m_id) + "/reply", body, [self](int status, matjson::Value const& res) {
            self->m_busy = false;
            if (status != 200) {
                toast("Couldn't reply", res["error"].asString().unwrapOr("Try again later"), ToastKind::Error);
                return;
            }
            self->m_reply->setString("");
            self->m_replyTo = 0;
            self->m_replyName.clear();
            self->m_page = -1;  // show the newest
            invalidate(g_forum);
            self->load();
        });
    }
    void onReport(CCObject*) {
        if (community::state() != community::State::LoggedIn) return;
        const auto id = m_id;
        geode::createQuickPopup("Report this post?", "Forg3 Studios will look at it.", "Cancel", "Report", [id](FLAlertLayer*, bool yes) {
            if (!yes) return;
            community::send("POST", "/v1/report", matjson::makeObject({{"kind", "post"}, {"target", id}, {"reason", ""}}),
                            [](int status, matjson::Value const&) {
                                if (status == 200) toast("Reported", "Thanks - we'll take a look", ToastKind::Success);
                            });
        });
    }
    void onDone(CCObject*) { this->onClose(nullptr); }
};

// The people who applied to one of your requests, and a button to close it.
class ApplicantsPopup : public geode::Popup {
public:
    static ApplicantsPopup* create(std::int64_t id, std::string level) {
        auto* ret = new ApplicantsPopup();
        ret->m_id = id;
        ret->m_level = std::move(level);
        if (ret->init()) {
            ret->autorelease();
            return ret;
        }
        delete ret;
        return nullptr;
    }

private:
    static constexpr float kW = 330.f, kH = 240.f;
    std::int64_t m_id = 0;
    std::string m_level;
    std::vector<CCNode*> m_dyn;

    bool init() override {
        if (!Popup::init(kW, kH, "square02b_001.png", {0, 0, 80, 80})) return false;
        m_bgSprite->setVisible(false);
        if (m_closeBtn) m_closeBtn->setVisible(false);
        auto* panel = kit::card({kW, kH}, 14.f, kit::rgba(16, 18, 38, .98f), kit::rgba(kit::kViolet, .8f), 1.f);
        m_mainLayer->addChildAtPosition(panel, Anchor::Center);
        panel->setZOrder(-10);
        m_mainLayer->addChildAtPosition(kit::text(shorten(m_level, 30) + " - applicants", 11.f, kit::kText, 1), Anchor::Top, {0.f, -20.f});
        m_mainLayer->addChildAtPosition(kit::text("Write to them on the NexLevel Discord or in GD", 6.5f, kit::kMuted), Anchor::Top, {0.f, -34.f});
        m_buttonMenu->addChildAtPosition(
            kit::button("Close request", {100.f, 22.f}, kit::Style::Danger, this, menu_selector(ApplicantsPopup::onCloseRequest), 8.f),
            Anchor::Bottom, {-56.f, 20.f});
        m_buttonMenu->addChildAtPosition(kit::button("Done", {80.f, 22.f}, kit::Style::Primary, this, menu_selector(ApplicantsPopup::onDone), 8.f),
                                         Anchor::Bottom, {56.f, 20.f});
        Ref<ApplicantsPopup> self = this;
        community::get("/v1/recruit/" + std::to_string(m_id) + "/applications",
                       [self](int status, matjson::Value const& body) { self->fill(status, body); });
        return true;
    }
    void fill(int status, matjson::Value const& body) {
        std::vector<matjson::Value> list;
        if (status == 200) {
            if (auto a = body["applications"].asArray(); a.isOk()) list = a.unwrap();
        }
        if (list.empty()) {
            m_mainLayer->addChildAtPosition(kit::text(status == 200 ? "Nobody applied yet" : "Couldn't load", 9.f, kit::kMuted), Anchor::Center);
            return;
        }
        float y = kH - 60.f;
        for (std::size_t i = 0; i < list.size() && i < 8; ++i) {
            auto* who = nameRow(str(list[i], "username"), false, 8.f, kit::kText, 100.f);
            m_mainLayer->addChildAtPosition(who, Anchor::BottomLeft, {18.f, y});
            auto* msg = kit::text(shorten(str(list[i], "message"), 80), 6.5f, kit::kMuted);
            msg->setAnchorPoint({0.f, .5f});
            const float x = 26.f + who->getContentSize().width;
            if (msg->getContentSize().width > kW - 18.f - x) msg->setScale((kW - 18.f - x) / msg->getContentSize().width);
            m_mainLayer->addChildAtPosition(msg, Anchor::BottomLeft, {x, y});
            y -= 18.f;
        }
    }
    void onCloseRequest(CCObject*) {
        Ref<ApplicantsPopup> self = this;
        community::send("POST", "/v1/recruit/" + std::to_string(m_id) + "/close", matjson::Value::object(), [self](int status, matjson::Value const&) {
            if (status == 200) {
                toast("Request closed", "", ToastKind::Success);
                invalidate(g_recruit);
                if (self->getParent()) self->onClose(nullptr);
            }
        });
    }
    void onDone(CCObject*) { this->onClose(nullptr); }
};

// Edit profile: picture, about, looking for, skills, frame, notifications.
class EditProfilePopup : public geode::Popup {
public:
    static EditProfilePopup* create() {
        auto* ret = new EditProfilePopup();
        if (ret->init()) {
            ret->autorelease();
            return ret;
        }
        delete ret;
        return nullptr;
    }

private:
    static constexpr float kW = 420.f, kH = 300.f;
    static constexpr float kRight = 252.f;  // left edge of the right column
    TextInput* m_about = nullptr;
    std::string m_looking = "nothing";
    std::map<std::string, int> m_skills;
    std::string m_frame = "none";
    std::string m_avatarType = "letter";  // "letter", "icon" or "image" (uploaded, shown once the staff approves it)
    std::int64_t m_pictureId = 0;
    std::string m_pictureStatus;
    std::optional<arc::TaskHandle<void>> m_pick;  // the file picker (cancelled if the popup closes)
    std::map<std::string, bool> m_notify{{"requests", true}, {"replies", true}, {"applications", true}};
    std::vector<CCNode*> m_dyn;
    std::vector<CCMenuItemSpriteExtra*> m_squares;  // the skill squares (hover)
    bool m_busy = false;

    static constexpr const char* kSkills[] = {"layout", "deco", "effects", "gameplay", "playtesting"};
    static constexpr const char* kSkillNames[] = {"Layout", "Deco", "Effects / triggers", "Gameplay sync", "Playtesting"};
    static constexpr const char* kLooking[] = {"building", "deco", "layout", "playtesting", "nothing"};
    static constexpr const char* kLookingNames[] = {"Building", "Deco", "Layout", "Playtesting", "Nothing now"};
    static constexpr const char* kFrames[] = {"none", "violet", "neon", "gold", "inferno", "galaxy"};
    static constexpr const char* kFrameNames[] = {"None", "Violet", "Neon", "Gold", "Inferno", "Galaxy"};
    static constexpr const char* kNotify[] = {"requests", "replies", "applications"};
    static constexpr const char* kNotifyNames[] = {"New requests that match my skills", "Replies to my posts", "Someone applied to my request"};

    bool init() override {
        if (!Popup::init(kW, kH, "square02b_001.png", {0, 0, 80, 80})) return false;
        m_bgSprite->setVisible(false);
        if (m_closeBtn) m_closeBtn->setVisible(false);
        auto* panel = kit::card({kW, kH}, 14.f, kit::rgba(16, 18, 38, .98f), kit::rgba(kit::kViolet, .8f), 1.f);
        m_mainLayer->addChildAtPosition(panel, Anchor::Center);
        panel->setZOrder(-10);
        auto const& me = community::me();
        m_looking = str(me, "looking_for");
        if (m_looking.empty()) m_looking = "nothing";
        m_frame = str(me, "frame");
        if (m_frame.empty()) m_frame = "none";
        m_avatarType = str(me["avatar"], "type");
        m_pictureId = me["picture"]["image_id"].asInt().unwrapOr(0);
        m_pictureStatus = str(me["picture"], "status");
        if (m_pictureStatus == "pending") m_avatarType = "image";
        if (m_avatarType != "icon" && m_avatarType != "image") m_avatarType = "letter";
        for (auto* k : kSkills) m_skills[k] = static_cast<int>(me["skills"][k].asInt().unwrapOr(0));
        for (auto* k : kNotify) {
            if (me["notify"][k].isBool()) m_notify[k] = me["notify"][k].asBool().unwrapOr(true);
        }
        label("EDIT PROFILE", 7.f, kit::kMuted, {16.f, kH - 18.f}, false);
        label("About you", 8.f, kit::kText, {16.f, kH - 36.f}, false);
        m_mainLayer->addChildAtPosition(kit::card({kW - 32.f, 20.f}, 7.f, kit::rgba(12, 14, 30, 1.f), kit::rgba(kit::kTeal, .45f), .6f),
                                        Anchor::BottomLeft, {kW / 2.f, kH - 52.f});
        m_about = TextInput::create(kW - 42.f, "Layout builder from Italy. Wave parts, neon deco...", "chatFont.fnt");
        m_about->hideBG();
        compat::alignLeft(m_about);
        m_about->setCommonFilter(compat::kChatFilter);
        m_about->setMaxCharCount(300);
        m_about->setString(str(me, "about"));
        m_mainLayer->addChildAtPosition(m_about, Anchor::BottomLeft, {kW / 2.f, kH - 52.f});
        label("Looking for", 8.f, kit::kText, {16.f, kH - 74.f}, false);
        label("What I'm good at", 8.f, kit::kText, {16.f, kH - 112.f}, false);
        label("Picture", 8.f, kit::kText, {kRight, kH - 112.f}, false);
        label("Frame", 8.f, kit::kText, {kRight, kH - 160.f}, false);
        label("Gold, Inferno, Galaxy: coming soon", 5.5f, kGold, {kRight, kH - 252.f}, false);
        label("Notify me", 8.f, kit::kText, {16.f, kH - 208.f}, false);
        m_buttonMenu->addChildAtPosition(kit::button("Cancel", {74.f, 22.f}, kit::Style::Secondary, this, menu_selector(EditProfilePopup::onDone), 8.f),
                                         Anchor::BottomRight, {-152.f, 20.f});
        this->scheduleUpdate();
        m_buttonMenu->addChildAtPosition(kit::button("Save", {90.f, 22.f}, kit::Style::Primary, this, menu_selector(EditProfilePopup::onSave), 9.f),
                                         Anchor::BottomRight, {-58.f, 20.f});
        rebuild();
        return true;
    }
    CCNode* label(const std::string& s, float size, ccColor3B c, CCPoint at, bool dyn, int weight = 1) {
        auto* l = kit::text(s, size, c, weight);
        l->setAnchorPoint({0.f, .5f});
        m_mainLayer->addChildAtPosition(l, Anchor::BottomLeft, at);
        if (dyn) m_dyn.push_back(l);
        return l;
    }
    void button(CCMenuItemSpriteExtra* b, CCPoint at) {
        m_buttonMenu->addChildAtPosition(b, Anchor::BottomLeft, at);
        m_dyn.push_back(b);
    }
    void dyn(CCNode* n, CCPoint at) {
        m_mainLayer->addChildAtPosition(n, Anchor::BottomLeft, at);
        m_dyn.push_back(n);
    }
    void rebuild() {
        for (auto* n : m_dyn) n->removeFromParent();
        m_dyn.clear();
        // looking for
        float x = 16.f;
        for (int i = 0; i < 5; ++i) {
            auto* b = chipButton(kLookingNames[i], i == 4 ? kGreyChip : roleColor(kLooking[i] == std::string("building") ? "effects" : kLooking[i]),
                                 m_looking == kLooking[i], this, menu_selector(EditProfilePopup::onLooking), i, 7.f);
            const float w = b->getContentSize().width;
            button(b, {x + w / 2.f, kH - 90.f});
            x += w + 5.f;
        }
        // skills: tap a square to set the level (tap the same one again to go one down); they grow under the mouse
        m_squares.clear();
        for (int i = 0; i < 5; ++i) {
            const float y = kH - 128.f - static_cast<float>(i) * 15.f;
            label(kSkillNames[i], 7.f, kit::kText, {16.f, y}, true, 0);
            const int level = m_skills[kSkills[i]];
            const auto c = roleColor(kSkills[i]);
            for (int sq = 0; sq < 5; ++sq) {
                const bool on = sq < level;
                auto* face = kit::pill({18.f, 10.f}, on ? kit::rgba(c, 1.f) : kit::rgba(40, 44, 84, 1.f), on ? kit::rgba(c, 1.f) : kit::rgba(c, .35f), .7f);
                auto* item = CCMenuItemSpriteExtra::create(face, this, menu_selector(EditProfilePopup::onSkill));
                item->setTag(i * 5 + sq);
                button(item, {106.f + static_cast<float>(sq) * 20.f, y});
                m_squares.push_back(item);
            }
            addLevelText(i, level, y);
        }
        // picture: preview + GD icon / letter / upload
        auto const& me = community::me();
        const std::string name = community::username();
        dyn(framedAvatar(name, m_frame, 11.f, avatarValue()), {kRight + 12.f, kH - 136.f});
        if (m_avatarType == "image" && m_pictureStatus == "pending") label("Waiting for a staff check", 5.5f, kPink, {kRight + 32.f, kH - 150.f}, true, 1);
        const char* pics[] = {"GD icon", "Letter", "Upload"};
        float px = kRight + 32.f;
        for (int i = 0; i < 3; ++i) {
            const bool sel = (i == 0 && m_avatarType == "icon") || (i == 1 && m_avatarType == "letter") || (i == 2 && m_avatarType == "image");
            auto* b = chipButton(pics[i], kit::kViolet, sel, this, menu_selector(EditProfilePopup::onPicture), i, 6.5f);
            const float w = b->getContentSize().width;
            button(b, {px + w / 2.f, kH - 136.f});
            px += w + 4.f;
        }
        (void)me;
        // frames (the last three come later)
        for (int i = 0; i < 6; ++i) {
            const float cx = kRight + 20.f + static_cast<float>(i % 3) * 46.f;
            const float cy = kH - 184.f - static_cast<float>(i / 3) * 42.f;
            const bool locked = i >= 3;
            const bool sel = m_frame == kFrames[i];
            auto* box = kit::card({40.f, 38.f}, 7.f, kit::rgba(30, 34, 66, sel ? 1.f : .7f), kit::rgba(kit::kViolet, sel ? 1.f : .3f), sel ? 1.f : .5f);
            static const ccColor3B ring[] = {{60, 64, 100}, kit::kViolet, kit::kTeal, kGold, {255, 120, 50}, {120, 90, 255}};
            auto* draw = CCDrawNode::create();
            kit::fillCircle(draw, {20.f, 23.f}, 10.f, kit::rgba(ring[i], 1.f));
            kit::fillCircle(draw, {20.f, 23.f}, 7.5f, kit::rgba(40, 42, 80, 1.f));
            box->addChild(draw);
            if (locked) {
                if (auto* lock = kit::icon("lock", 8.f, kGold)) {
                    lock->setPosition({20.f, 23.f});
                    box->addChild(lock, 2);
                }
            }
            auto* fname = kit::text(kFrameNames[i], 5.5f, locked ? kit::kMuted : kit::kText);
            fname->setPosition({20.f, 7.f});
            box->addChild(fname, 2);
            auto* item = CCMenuItemSpriteExtra::create(box, this, menu_selector(EditProfilePopup::onFrame));
            item->setTag(i);
            button(item, {cx, cy});
        }
        // notifications
        for (int i = 0; i < 3; ++i) {
            const float y = kH - 226.f - static_cast<float>(i) * 17.f;
            label(kNotifyNames[i], 7.f, kit::kText, {16.f, y}, true, 0);
            auto* t = CCMenuItemSpriteExtra::create(kit::Toggle::create(m_notify[kNotify[i]]), this, menu_selector(EditProfilePopup::onNotify));
            t->setTag(i);
            button(t, {200.f, y});
        }
    }
    void later() {
        Ref<EditProfilePopup> self = this;
        queueInMainThread([self] { self->rebuild(); });
    }
    void onLooking(CCObject* s) {
        m_looking = kLooking[std::clamp(static_cast<CCNode*>(s)->getTag(), 0, 4)];
        later();
    }
    void onSkill(CCObject* s) {
        const int tag = std::clamp(static_cast<CCNode*>(s)->getTag(), 0, 24);
        auto& v = m_skills[kSkills[tag / 5]];
        const int wanted = tag % 5 + 1;
        v = v == wanted ? wanted - 1 : wanted;  // same square again: one less (tap the first twice for 0)
        later();
    }
    void addLevelText(int, int level, float y) {
        static const char* words[] = {"-", "Beginner", "OK", "Good", "Great", "Pro"};
        label(words[std::clamp(level, 0, 5)], 6.f, kit::kMuted, {202.f, y}, true, 0);
    }
    // Mouse over a skill square: it grows a little (eased), like a hover.
    void update(float dt) override {
        Popup::update(dt);
        const auto mouse = geode::cocos::getMousePos();
        for (auto* sq : m_squares) {
            if (!sq->getParent()) continue;
            const auto local = sq->getParent()->convertToNodeSpace(mouse);
            const bool over = sq->boundingBox().containsPoint(local);
            const float target = over ? 1.3f : 1.f;
            const float cur = sq->getScale();
            sq->setScale(cur + (target - cur) * std::min(1.f, dt * 14.f));
        }
    }
    matjson::Value avatarValue() const {
        if (m_avatarType == "icon") return myGdIcon();
        if (m_avatarType == "image" && m_pictureId > 0) return matjson::makeObject({{"type", "image"}, {"image_id", m_pictureId}});
        return matjson::Value();
    }
    void onPicture(CCObject* s) {
        const int i = static_cast<CCNode*>(s)->getTag();
        if (i == 2) {
            if (m_pictureId > 0 && m_pictureStatus != "rejected" && m_avatarType != "image") {  // an uploaded one already: just use it
                m_avatarType = "image";
                later();
                return;
            }
            upload();
            return;
        }
        m_avatarType = i == 0 ? "icon" : "letter";
        later();
    }
    // Pick a PNG/JPG, cut it to a 128 px square, send it. Others see it once the staff approves it.
    void upload() {
        Ref<EditProfilePopup> self = this;
        utils::file::FilePickOptions opts;
        opts.filters.push_back({"Images", {"*.png", "*.jpg", "*.jpeg"}});
        m_pick = geode::async::spawn(utils::file::pick(utils::file::PickMode::OpenFile, opts), [self](utils::file::PickResult res) {
            if (res.isErr()) {
                toast("Couldn't open the file picker", res.unwrapErr(), ToastKind::Error);
                return;
            }
            auto path = std::move(res).unwrap();
            if (!path) return;  // cancelled
            auto bytes = utils::file::readBinary(*path);
            if (bytes.isErr()) {
                toast("Couldn't read the picture", "", ToastKind::Error);
                return;
            }
            const auto png = squarePng(bytes.unwrap(), 256);  // sharp even when shown big
            if (png.empty()) {
                toast("Couldn't use this picture", "Try a PNG or JPG", ToastKind::Error);
                return;
            }
            const auto b64 = utils::base64::encode(std::span<const std::uint8_t>(png.data(), png.size()), utils::base64::Base64Variant::Normal);
            toast("Uploading...", "", ToastKind::Info);
            community::send("POST", "/v1/me/picture", matjson::makeObject({{"png", b64}}), [self](int status, matjson::Value const& r) {
                if (status != 200) {
                    toast("Couldn't upload", r["error"].asString().unwrapOr("Try again later"), ToastKind::Error);
                    return;
                }
                toast("Picture sent", "Others see it after a quick staff check", ToastKind::Success);
                self->m_avatarType = "image";
                self->m_pictureId = r["id"].asInt().unwrapOr(0);
                self->m_pictureStatus = "pending";
                community::refreshMe();
                self->later();
            });
        });
    }
    void onFrame(CCObject* s) {
        const int i = std::clamp(static_cast<CCNode*>(s)->getTag(), 0, 5);
        if (i >= 3) {
            toast("Coming soon", "Gold, Inferno and Galaxy frames aren't out yet", ToastKind::Info);
            return;
        }
        m_frame = kFrames[i];
        later();
    }
    void onNotify(CCObject* s) {
        const int i = std::clamp(static_cast<CCNode*>(s)->getTag(), 0, 2);
        m_notify[kNotify[i]] = !m_notify[kNotify[i]];
        later();
    }
    void onSave(CCObject*) {
        if (m_busy) return;
        m_busy = true;
        auto skills = matjson::Value::object();
        for (auto& [k, v] : m_skills) skills[k] = v;
        auto notify = matjson::Value::object();
        for (auto& [k, v] : m_notify) notify[k] = v;
        auto body = matjson::makeObject({{"about", std::string(m_about->getString())},
                                         {"looking_for", m_looking},
                                         {"skills", skills},
                                         {"frame", m_frame},
                                         {"avatar", m_avatarType == "icon"    ? myGdIcon()
                                                    : m_avatarType == "image" ? matjson::makeObject({{"type", "image"}})
                                                                              : matjson::makeObject({{"type", "letter"}})},
                                         {"notify", notify}});
        Ref<EditProfilePopup> self = this;
        community::send("PUT", "/v1/me", body, [self](int status, matjson::Value const& res) {
            self->m_busy = false;
            if (status != 200) {
                toast("Couldn't save", res["error"].asString().unwrapOr("Try again later"), ToastKind::Error);
                return;
            }
            toast("Profile saved", "", ToastKind::Success);
            community::refreshMe();
            if (self->getParent()) self->onClose(nullptr);
        });
    }
    void onDone(CCObject*) { this->onClose(nullptr); }
};

// "Buy us a coffee": what it pays for, no obligation.
class SupportPopup : public geode::Popup {
public:
    static SupportPopup* create() {
        auto* ret = new SupportPopup();
        if (ret->init()) {
            ret->autorelease();
            return ret;
        }
        delete ret;
        return nullptr;
    }

private:
    static constexpr float kW = 330.f, kH = 250.f;
    bool init() override {
        if (!Popup::init(kW, kH, "square02b_001.png", {0, 0, 80, 80})) return false;
        m_bgSprite->setVisible(false);
        if (m_closeBtn) m_closeBtn->setVisible(false);
        auto* panel = kit::card({kW, kH}, 14.f, kit::rgba(16, 18, 38, .98f), kit::rgba(kPink, .9f), 1.f);
        m_mainLayer->addChildAtPosition(panel, Anchor::Center);
        panel->setZOrder(-10);
        auto* circle = CCDrawNode::create();
        kit::fillCircle(circle, {0.f, 0.f}, 15.f, kit::rgba(kPink, .9f));
        kit::fillCircle(circle, {0.f, 0.f}, 14.f, kit::rgba(60, 20, 50, 1.f));
        m_mainLayer->addChildAtPosition(circle, Anchor::Top, {0.f, -28.f});
        if (auto* heart = kit::icon("heart", 14.f, kPink)) m_mainLayer->addChildAtPosition(heart, Anchor::Top, {0.f, -28.f});
        m_mainLayer->addChildAtPosition(kit::text("Support NexLevel", 13.f, kit::kText, 1), Anchor::Top, {0.f, -56.f});
        m_mainLayer->addChildAtPosition(kit::text("NexLevel is free: rooms, forum and everything you need to build stay free.", 6.5f, kit::kMuted),
                                        Anchor::Top, {0.f, -72.f});
        m_mainLayer->addChildAtPosition(kit::card({kW - 40.f, 70.f}, 9.f, kit::rgba(30, 34, 66, .9f), kit::rgba(kit::kViolet, .35f), .6f),
                                        Anchor::Top, {0.f, -118.f});
        const char* lines[] = {"The relay that lets you join rooms from anywhere runs on a paid server.",
                               "Forum, Recruit, Showcase and profiles need a database online 24/7.",
                               "It's made by Forg3 Studios, a small independent studio."};
        const char* icons[] = {"globe", "chat", "crown"};
        auto* why = kit::text("WHY IT HELPS", 6.f, kit::kMuted, 1);
        why->setAnchorPoint({0.f, .5f});
        m_mainLayer->addChildAtPosition(why, Anchor::TopLeft, {30.f, -93.f});
        for (int i = 0; i < 3; ++i) {
            const float y = -108.f - static_cast<float>(i) * 14.f;
            if (auto* ic = kit::icon(icons[i], 8.f, kit::kViolet)) m_mainLayer->addChildAtPosition(ic, Anchor::TopLeft, {34.f, y});
            auto* l = kit::text(lines[i], 6.5f, kit::kText);
            l->setAnchorPoint({0.f, .5f});
            if (l->getContentSize().width > kW - 80.f) l->setScale((kW - 80.f) / l->getContentSize().width);
            m_mainLayer->addChildAtPosition(l, Anchor::TopLeft, {46.f, y});
        }
        m_mainLayer->addChildAtPosition(kit::text("If you like it and want to help keep the servers on, you can buy us a coffee.", 6.f, kit::kMuted),
                                        Anchor::Bottom, {0.f, 62.f});
        m_mainLayer->addChildAtPosition(kit::text("Totally optional: you get exactly the same NexLevel either way.", 6.f, kit::kMuted), Anchor::Bottom,
                                        {0.f, 52.f});
        m_buttonMenu->addChildAtPosition(
            kit::button("Buy us a coffee", {120.f, 24.f}, kit::Style::Danger, this, menu_selector(SupportPopup::onCoffee), 8.5f, "heart"), Anchor::Bottom,
            {-50.f, 24.f});
        m_buttonMenu->addChildAtPosition(kit::button("Maybe later", {84.f, 24.f}, kit::Style::Secondary, this, menu_selector(SupportPopup::onDone), 8.5f),
                                         Anchor::Bottom, {66.f, 24.f});
        return true;
    }
    void onCoffee(CCObject*) {
        if (std::string(community::kSupportUrl).empty()) {
            toast("Coming soon", "The support page isn't open yet - thank you!", ToastKind::Info);
            return;
        }
        web::openLinkInBrowser(community::kSupportUrl);
    }
    void onDone(CCObject*) { this->onClose(nullptr); }
};

// What the community tabs are for: a short tour the first time, and the "?" of each tab.
struct IntroPage {
    const char* icon;
    ccColor3B color;
    const char* title;
    const char* subtitle;
    std::vector<const char*> points;
};
const std::vector<IntroPage>& introPages() {
    static const std::vector<IntroPage> pages = {
        {"nex", kit::kViolet, "Welcome to the NexLevel community", "Find people to build with, get help, show your levels.",
         {"Recruit: find decorators, layout builders and playtesters - or join someone's level.",
          "Forum: ask, help, give feedback, show off.",
          "Showcase: post your levels and like the others'.",
          "Profile: your GD account is your NexLevel account. Nothing to sign up for."}},
        {"players", kPink, "Recruit", "Build a level together with the right people.",
         {"Need a decorator, a layout builder or playtesters? Post a request with what you need.",
          "Apply to someone else's request: they get a notification and can contact you.",
          "Set what you're good at in your profile: you're told when a request matches you.",
          "Requests close by themselves after 14 days."}},
        {"chat", kit::kTeal, "Forum", "Questions, feedback and everything about building.",
         {"Pick a category: Help, Feedback, Showoff or Off-topic.",
          "Tap a post to read the replies and answer.",
          "Search finds posts by their title and text.",
          "Be nice: no ads, no level stealing, no personal info. Use Report if something's wrong."}},
        {"eye", kGold, "Showcase", "Show what you built.",
         {"Post your level with its ID, difficulty and credits.",
          "Like the levels you enjoy: Top this week shows the most liked.",
          "Made with NexLevel: levels built together in NexLevel rooms.",
          "Tap a level's picture to open it in Geometry Dash."}},
        {"crown", kit::kViolet, "Profile", "Your NexLevel card, linked to your GD account.",
         {"Checked with Argon: no password, it logs in by itself.",
          "Edit profile: frame, what you're looking for, what you're good at.",
          "Stats grow as you host rooms, join collabs and place objects.",
          "Only what you write is public."}},
    };
    return pages;
}

class IntroPopup : public geode::Popup {
public:
    // tour: all pages with Back / Next; otherwise just `page`.
    static IntroPopup* create(int page, bool tour) {
        auto* ret = new IntroPopup();
        ret->m_page = page;
        ret->m_tour = tour;
        if (ret->init()) {
            ret->autorelease();
            return ret;
        }
        delete ret;
        return nullptr;
    }

private:
    static constexpr float kW = 340.f, kH = 236.f;
    int m_page = 0;
    bool m_tour = false;
    std::vector<CCNode*> m_dyn;

    bool init() override {
        if (!Popup::init(kW, kH, "square02b_001.png", {0, 0, 80, 80})) return false;
        m_bgSprite->setVisible(false);
        if (m_closeBtn) m_closeBtn->setVisible(false);
        rebuild();
        return true;
    }
    void put(CCNode* n, Anchor a, CCPoint off, bool button = false) {
        if (button) m_buttonMenu->addChildAtPosition(n, a, off);
        else m_mainLayer->addChildAtPosition(n, a, off);
        m_dyn.push_back(n);
    }
    void rebuild() {
        for (auto* n : m_dyn) n->removeFromParent();
        m_dyn.clear();
        auto const& pages = introPages();
        m_page = std::clamp(m_page, 0, static_cast<int>(pages.size()) - 1);
        auto const& p = pages[static_cast<std::size_t>(m_page)];
        auto* panel = kit::card({kW, kH}, 14.f, kit::rgba(16, 18, 38, .98f), kit::rgba(p.color, .9f), 1.f);
        panel->setZOrder(-10);
        put(panel, Anchor::Center, {0.f, 0.f});
        auto* circle = CCDrawNode::create();
        kit::fillCircle(circle, {0.f, 0.f}, 16.f, kit::rgba(p.color, .9f));
        kit::fillCircle(circle, {0.f, 0.f}, 14.8f, kit::rgba(28, 26, 60, 1.f));
        put(circle, Anchor::Top, {0.f, -30.f});
        if (auto* ic = kit::icon(p.icon, 15.f, p.color)) put(ic, Anchor::Top, {0.f, -30.f});
        auto* title = kit::text(p.title, 12.5f, kit::kText, 1);
        if (title->getContentSize().width > kW - 30.f) title->setScale((kW - 30.f) / title->getContentSize().width);
        put(title, Anchor::Top, {0.f, -58.f});
        put(kit::text(p.subtitle, 7.f, kit::kMuted), Anchor::Top, {0.f, -73.f});
        put(kit::card({kW - 36.f, 92.f}, 9.f, kit::rgba(30, 34, 66, .9f), kit::rgba(p.color, .35f), .6f), Anchor::Top, {0.f, -132.f});
        for (std::size_t i = 0; i < p.points.size(); ++i) {
            const float y = -98.f - static_cast<float>(i) * 22.f;
            if (auto* check = kit::icon("check", 8.f, p.color)) put(check, Anchor::TopLeft, {32.f, y});
            auto* l = kit::wrappedText(p.points[i], 6.8f, kW - 82.f, kit::kText);
            l->setAnchorPoint({0.f, .5f});
            put(l, Anchor::TopLeft, {44.f, y});
        }
        if (m_tour) {
            // page dots
            auto* dots = CCDrawNode::create();
            const int n = static_cast<int>(pages.size());
            for (int i = 0; i < n; ++i) {
                kit::fillCircle(dots, {static_cast<float>(i - (n - 1) / 2.f) * 10.f, 0.f}, i == m_page ? 3.f : 2.f,
                                kit::rgba(i == m_page ? p.color : kit::kMuted, i == m_page ? 1.f : .6f));
            }
            put(dots, Anchor::Bottom, {0.f, 46.f});
            const bool last = m_page == n - 1;
            if (m_page > 0) {
                put(kit::button("Back", {74.f, 22.f}, kit::Style::Secondary, this, menu_selector(IntroPopup::onBack), 8.f), Anchor::Bottom,
                    {-54.f, 22.f}, true);
            } else {
                put(kit::button("Skip", {74.f, 22.f}, kit::Style::Ghost, this, menu_selector(IntroPopup::onDone), 8.f), Anchor::Bottom,
                    {-54.f, 22.f}, true);
            }
            put(kit::button(last ? "Let's go" : "Next", {90.f, 22.f}, kit::Style::Primary, this,
                            last ? menu_selector(IntroPopup::onDone) : menu_selector(IntroPopup::onNext), 8.5f),
                Anchor::Bottom, {54.f, 22.f}, true);
        } else {
            put(kit::button("Got it", {90.f, 22.f}, kit::Style::Primary, this, menu_selector(IntroPopup::onDone), 8.5f), Anchor::Bottom,
                {0.f, 22.f}, true);
        }
    }
    void later() {
        Ref<IntroPopup> self = this;
        queueInMainThread([self] { self->rebuild(); });
    }
    void onNext(CCObject*) {
        ++m_page;
        later();
    }
    void onBack(CCObject*) {
        --m_page;
        later();
    }
    void onDone(CCObject*) { this->onClose(nullptr); }
};

// Uploads the picture of the player's level `name` (taken in its editor), then calls next(id or 0).
void withLevelPicture(std::vector<std::uint8_t> const& png, std::function<void(std::int64_t)> next) {
    if (png.empty()) {
        next(0);
        return;
    }
    const auto b64 = utils::base64::encode(std::span<const std::uint8_t>(png.data(), png.size()), utils::base64::Base64Variant::Normal);
    community::send("POST", "/v1/image", matjson::makeObject({{"png", b64}}), [next](int status, matjson::Value const& res) {
        next(status == 200 ? res["id"].asInt().unwrapOr(0) : 0);
    });
}

// A small "?" that opens the intro page of a tab.
CCMenuItemSpriteExtra* helpButton(CCObject* target, SEL_MenuHandler sel, int page) {
    constexpr float r = 8.5f;
    auto* face = CCNode::create();
    face->setContentSize({r * 2.f, r * 2.f});
    face->setAnchorPoint({.5f, .5f});
    auto* d = CCDrawNode::create();
    kit::fillCircle(d, {r, r}, r, kit::rgba(kit::kViolet, .9f));
    kit::fillCircle(d, {r, r}, r - 1.f, kit::rgba(24, 22, 54, 1.f));
    face->addChild(d);
    auto* q = kit::text("?", 9.f, kit::kText, 1);
    q->setPosition({r, r + .5f});
    face->addChild(q);
    auto* b = CCMenuItemSpriteExtra::create(face, target, sel);
    b->setTag(page);
    return b;
}

// ---------------------------------------------------------------- staff panel (admins only)
// Users (search, ban, profile pictures), pending pictures, reports, system notice.
class StaffPopup : public geode::Popup {
public:
    static StaffPopup* create() {
        auto* ret = new StaffPopup();
        if (ret->init()) {
            ret->autorelease();
            return ret;
        }
        delete ret;
        return nullptr;
    }

private:
    static constexpr float kW = 450.f, kH = 290.f;
    int m_tab = 0;  // 0 users, 1 pictures, 2 reports, 3 notice
    int m_page = 0;
    std::vector<matjson::Value> m_items;
    matjson::Value m_stats;
    bool m_loading = false;
    std::string m_query;
    TextInput* m_input = nullptr;   // search (users) / notice text
    TextInput* m_input2 = nullptr;  // notice minutes
    std::vector<CCNode*> m_dyn;

    bool init() override {
        if (!Popup::init(kW, kH, "square02b_001.png", {0, 0, 80, 80})) return false;
        m_bgSprite->setVisible(false);
        if (m_closeBtn) m_closeBtn->setVisible(false);
        auto* panel = kit::card({kW, kH}, 14.f, kit::rgba(16, 18, 38, .98f), kit::rgba(kGold, .9f), 1.f);
        m_mainLayer->addChildAtPosition(panel, Anchor::Center);
        panel->setZOrder(-10);
        load();
        return true;
    }
    void put(CCNode* n, CCPoint at, bool button = false) {
        if (button) m_buttonMenu->addChildAtPosition(n, Anchor::BottomLeft, at);
        else m_mainLayer->addChildAtPosition(n, Anchor::BottomLeft, at);
        m_dyn.push_back(n);
    }
    CCLabelTTF* text(const std::string& s, float size, CCPoint at, ccColor3B c = kit::kText, int weight = 0, CCPoint anchor = {0.f, .5f}) {
        auto* l = kit::text(s, size, c, weight);
        l->setAnchorPoint(anchor);
        put(l, at);
        return l;
    }
    CCMenuItemSpriteExtra* btn(const std::string& s, float w, kit::Style st, SEL_MenuHandler sel, int tag, CCPoint at) {
        auto* b = kit::button(s, {w, 16.f}, st, this, sel, 6.5f);
        b->setTag(tag);
        put(b, at, true);
        return b;
    }
    void later() {
        Ref<StaffPopup> self = this;
        queueInMainThread([self] { self->rebuild(); });
    }
    void load() {
        m_loading = true;
        m_items.clear();
        Ref<StaffPopup> self = this;
        community::get("/v1/admin/stats", [self](int status, matjson::Value const& body) {
            if (status == 200) self->m_stats = body;
            self->rebuild();
        });
        std::string path;
        const char* key = "";
        if (m_tab == 0) {
            path = "/v1/admin/users";
            if (!m_query.empty()) {
                std::string enc;
                for (unsigned char c : m_query) {
                    if (std::isalnum(c)) enc += static_cast<char>(c);
                    else {
                        char b[4];
                        std::snprintf(b, sizeof b, "%%%02X", c);
                        enc += b;
                    }
                }
                path += "?q=" + enc;
            }
            key = "users";
        } else if (m_tab == 1) {
            path = "/v1/admin/pictures";
            key = "pictures";
        } else if (m_tab == 2) {
            path = "/v1/admin/reports";
            key = "reports";
        }
        if (path.empty()) {
            m_loading = false;
            rebuild();
            return;
        }
        const std::string k = key;
        community::get(path, [self, k](int status, matjson::Value const& body) {
            self->m_loading = false;
            self->m_items.clear();
            if (status == 200) {
                if (auto list = body[k].asArray(); list.isOk()) self->m_items = list.unwrap();
            } else {
                toast("Staff", body["error"].asString().unwrapOr("Couldn't load"), ToastKind::Error);
            }
            self->rebuild();
        });
        rebuild();
    }
    void rebuild() {
        std::string typed = m_input ? std::string(m_input->getString()) : m_query;
        for (auto* n : m_dyn) n->removeFromParent();
        m_dyn.clear();
        m_input = m_input2 = nullptr;
        // header
        auto* star = goldStar(5.f);
        put(star, {20.f, kH - 18.f});
        text("Staff", 12.f, {30.f, kH - 18.f}, kit::kText, 1);
        auto n = [&](const char* k) { return std::to_string(m_stats[k].asInt().unwrapOr(0)); };
        text(n("accounts") + " accounts  -  " + n("banned") + " banned  -  " + n("posts") + " posts  -  " + n("requests") + " requests  -  " +
                 n("works") + " works",
             6.5f, {76.f, kH - 18.f}, kit::kMuted);
        put(kit::button("", {20.f, 20.f}, kit::Style::Ghost, this, menu_selector(StaffPopup::onDone), 9.f, "close"), {kW - 18.f, kH - 18.f}, true);
        const std::string tabs[] = {"Users", "Pictures (" + n("pictures") + ")", "Reports (" + n("reports") + ")", "Notice"};
        float x = 16.f;
        for (int i = 0; i < 4; ++i) {
            auto* b = chipButton(tabs[i], i == 1 ? kPink : i == 2 ? kGold : kit::kViolet, m_tab == i, this, menu_selector(StaffPopup::onTab), i, 7.5f);
            const float w = b->getContentSize().width;
            put(b, {x + w / 2.f, kH - 42.f}, true);
            x += w + 6.f;
        }
        if (m_tab == 3) return buildNotice();
        if (m_tab == 0) {
            // search: its own row under the tabs (they overlapped)
            put(kit::card({220.f, 18.f}, 9.f, kit::rgba(12, 14, 30, 1.f), kit::rgba(kit::kViolet, .5f), .6f), {126.f, kH - 66.f});
            m_input = TextInput::create(206.f, "Name or account ID", "chatFont.fnt");
            m_input->hideBG();
            compat::alignLeft(m_input);
            m_input->setCommonFilter(compat::kChatFilter);
            m_input->setMaxCharCount(30);
            m_input->setString(typed);
            {
                Ref<StaffPopup> self = this;
                m_input->setEnterCallback([self](std::string const&) { queueInMainThread([self] { self->onSearch(nullptr); }); });
            }
            put(m_input, {126.f, kH - 66.f});
            btn("Search", 50.f, kit::Style::Secondary, menu_selector(StaffPopup::onSearch), 0, {268.f, kH - 66.f});
        }
        if (m_loading) {
            text("Loading...", 9.f, {kW / 2.f, kH / 2.f - 10.f}, kit::kMuted, 0, {.5f, .5f});
            return;
        }
        if (m_items.empty()) {
            text(m_tab == 1 ? "No pictures waiting" : m_tab == 2 ? "No open reports" : "Nobody found", 9.f, {kW / 2.f, kH / 2.f - 10.f}, kit::kMuted, 0,
                 {.5f, .5f});
            return;
        }
        if (m_tab == 0) buildUsers();
        else if (m_tab == 1) buildPictures();
        else buildReports();
    }
    void pager(std::size_t total, std::size_t per) {
        if (total <= per) return;
        const int pages = static_cast<int>((total + per - 1) / per);
        m_page = std::clamp(m_page, 0, pages - 1);
        btn("<", 18.f, kit::Style::Secondary, menu_selector(StaffPopup::onPage), -1, {kW - 80.f, 14.f});
        text(std::to_string(m_page + 1) + " / " + std::to_string(pages), 7.f, {kW - 56.f, 14.f}, kit::kMuted, 1, {.5f, .5f});
        btn(">", 18.f, kit::Style::Secondary, menu_selector(StaffPopup::onPage), 1, {kW - 32.f, 14.f});
    }
    void buildUsers() {
        constexpr std::size_t per = 7;
        pager(m_items.size(), per);
        const std::size_t first = static_cast<std::size_t>(m_page) * per;
        for (std::size_t i = first; i < m_items.size() && i < first + per; ++i) {
            auto const& u = m_items[i];
            const float y = kH - 94.f - static_cast<float>(i - first) * 26.f;
            put(kit::card({kW - 24.f, 23.f}, 7.f, kit::rgba(30, 34, 66, .85f), kit::rgba(kit::kViolet, .25f), .5f), {kW / 2.f, y});
            put(playerAvatar(str(u, "username"), u["avatar"], 8.f), {28.f, y});
            auto* name = text(str(u, "username"), 7.5f, {40.f, y + 4.f}, kit::kText, 1);
            if (name->getContentSize().width > 90.f) name->setScale(90.f / name->getContentSize().width);
            text("ID " + std::to_string(num(u, "account_id")) + "  -  " + std::to_string(num(u, "posts")) + " posts" +
                     (num(u, "reports") > 0 ? "  -  " + std::to_string(num(u, "reports")) + " reports" : ""),
                 5.5f, {40.f, y - 5.f}, kit::kMuted);
            if (auto* info = static_cast<CCLabelTTF*>(m_dyn.back()); info->getContentSize().width > 125.f) info->setScale(125.f / info->getContentSize().width);
            float cx = 172.f;
            auto chip = [&](const std::string& t, ccColor3B c) {
                auto* ch = kit::chip(t, c, 5.f);
                put(ch, {cx + ch->getContentSize().width / 2.f, y});
                cx += ch->getContentSize().width + 3.f;
            };
            if (u["admin"].asBool().unwrapOr(false)) chip("STAFF", kGold);
            if (u["banned"].asBool().unwrapOr(false)) chip("BANNED", kit::kDanger);
            const auto pic = str(u, "pic_status");
            if (pic == "pending") chip("PIC WAITING", kPink);
            else if (pic == "approved") chip("PIC", kit::kTeal);
            if (u["pic_blocked"].asBool().unwrapOr(false)) chip("NO UPLOADS", kit::kDanger);
            if (u["admin"].asBool().unwrapOr(false)) continue;
            const int tag = static_cast<int>(i);
            const bool banned = u["banned"].asBool().unwrapOr(false);
            btn(banned ? "Unban" : "Ban", 40.f, banned ? kit::Style::Secondary : kit::Style::Danger, menu_selector(StaffPopup::onBan), tag, {kW - 36.f, y});
            const bool blocked = u["pic_blocked"].asBool().unwrapOr(false);
            btn(blocked ? "Allow pics" : "Block pics", 50.f, kit::Style::Secondary, menu_selector(StaffPopup::onBlockPics), tag, {kW - 85.f, y});
            if (pic == "approved" || pic == "pending") {
                btn("Remove pic", 50.f, kit::Style::Secondary, menu_selector(StaffPopup::onRemovePic), tag, {kW - 140.f, y});
            }
        }
    }
    void buildPictures() {
        constexpr std::size_t per = 8;
        pager(m_items.size(), per);
        const std::size_t first = static_cast<std::size_t>(m_page) * per;
        for (std::size_t i = first; i < m_items.size() && i < first + per; ++i) {
            auto const& p = m_items[i];
            const std::size_t k = i - first;
            const float cx = 64.f + static_cast<float>(k % 4) * 107.f;
            const float cy = kH - 108.f - static_cast<float>(k / 4) * 104.f;
            put(kit::card({98.f, 96.f}, 9.f, kit::rgba(30, 34, 66, .85f), kit::rgba(kPink, .35f), .6f), {cx, cy});
            put(playerAvatar(str(p, "username"), matjson::makeObject({{"type", "image"}, {"image_id", num(p, "pic_id")}}), 24.f, kPink), {cx, cy + 16.f});
            auto* l = text(str(p, "username"), 6.5f, {cx, cy - 14.f}, kit::kText, 1, {.5f, .5f});
            if (l->getContentSize().width > 90.f) l->setScale(90.f / l->getContentSize().width);
            btn("Approve", 42.f, kit::Style::Primary, menu_selector(StaffPopup::onApprove), static_cast<int>(i), {cx - 23.f, cy - 33.f});
            btn("Reject", 42.f, kit::Style::Danger, menu_selector(StaffPopup::onReject), static_cast<int>(i), {cx + 23.f, cy - 33.f});
        }
    }
    void buildReports() {
        constexpr std::size_t per = 8;
        pager(m_items.size(), per);
        const std::size_t first = static_cast<std::size_t>(m_page) * per;
        for (std::size_t i = first; i < m_items.size() && i < first + per; ++i) {
            auto const& r = m_items[i];
            const float y = kH - 70.f - static_cast<float>(i - first) * 26.f;
            put(kit::card({kW - 24.f, 23.f}, 7.f, kit::rgba(30, 34, 66, .85f), kit::rgba(kGold, .25f), .5f), {kW / 2.f, y});
            const auto kind = str(r, "kind");
            auto* ch = kit::chip(kind, kGold, 5.5f);
            put(ch, {24.f + ch->getContentSize().width / 2.f, y});
            text("#" + std::to_string(num(r, "target")) + "  by account " + std::to_string(num(r, "reporter")) + "  -  " + ago(num(r, "created")), 6.f,
                 {30.f + ch->getContentSize().width, y + 4.f}, kit::kMuted);
            auto* why = text(str(r, "reason").empty() ? "(no reason)" : shorten(str(r, "reason"), 80), 6.5f, {30.f + ch->getContentSize().width, y - 5.f});
            if (why->getContentSize().width > 230.f) why->setScale(230.f / why->getContentSize().width);
            const int tag = static_cast<int>(i);
            btn("Dismiss", 44.f, kit::Style::Secondary, menu_selector(StaffPopup::onDismiss), tag, {kW - 38.f, y});
            btn(kind == "profile" ? "Remove pic" : "Hide", 50.f, kit::Style::Danger, menu_selector(StaffPopup::onHide), tag, {kW - 92.f, y});
        }
    }
    void buildNotice() {
        text("System notice - every player with NexLevel 2.1+ sees it as a notification (within ~2 minutes)", 6.5f, {20.f, kH - 70.f}, kit::kMuted);
        put(kit::card({kW - 40.f, 20.f}, 8.f, kit::rgba(12, 14, 30, 1.f), kit::rgba(kGold, .5f), .6f), {kW / 2.f, kH - 92.f});
        m_input = TextInput::create(kW - 52.f, "Server restart in 10 minutes - save and close your rooms", "chatFont.fnt");
        m_input->hideBG();
        compat::alignLeft(m_input);
        m_input->setCommonFilter(compat::kChatFilter);
        m_input->setMaxCharCount(140);
        put(m_input, {kW / 2.f, kH - 92.f});
        text("Show for (minutes)", 7.f, {20.f, kH - 120.f}, kit::kText, 1);
        put(kit::card({60.f, 20.f}, 8.f, kit::rgba(12, 14, 30, 1.f), kit::rgba(kGold, .5f), .6f), {150.f, kH - 120.f});
        m_input2 = TextInput::create(50.f, "30", "chatFont.fnt");
        m_input2->hideBG();
        m_input2->setFilter("0123456789");
        m_input2->setMaxCharCount(5);
        m_input2->setString("30");
        put(m_input2, {150.f, kH - 120.f});
        put(kit::button("Send to everyone", {120.f, 22.f}, kit::Style::Primary, this, menu_selector(StaffPopup::onSendNotice), 8.f),
            {kW / 2.f + 60.f, kH - 160.f}, true);
        put(kit::button("Clear notice", {90.f, 22.f}, kit::Style::Secondary, this, menu_selector(StaffPopup::onClearNotice), 8.f),
            {kW / 2.f - 60.f, kH - 160.f}, true);
    }
    matjson::Value const* item(CCObject* s) {
        const auto i = static_cast<std::size_t>(static_cast<CCNode*>(s)->getTag());
        return i < m_items.size() ? &m_items[i] : nullptr;
    }
    void act(const std::string& method, const std::string& path, matjson::Value body, const std::string& done) {
        Ref<StaffPopup> self = this;
        community::send(method, path, body, [self, done](int status, matjson::Value const& res) {
            if (status == 200) {
                toast("Staff", done, ToastKind::Success);
                invalidate(g_forum);
                invalidate(g_recruit);
                invalidate(g_showcase);
                self->load();
            } else {
                toast("Staff", res["error"].asString().unwrapOr("Error " + std::to_string(status)), ToastKind::Error);
            }
        });
    }
    void picture(CCObject* s, const char* action, const std::string& done) {
        if (auto* u = item(s)) act("POST", "/v1/admin/picture", matjson::makeObject({{"account_id", num(*u, "account_id")}, {"action", action}}), done);
    }
    void onTab(CCObject* s) {
        m_tab = std::clamp(static_cast<CCNode*>(s)->getTag(), 0, 3);
        m_page = 0;
        Ref<StaffPopup> self = this;
        queueInMainThread([self] { self->load(); });
    }
    void onPage(CCObject* s) {
        m_page += static_cast<CCNode*>(s)->getTag();
        later();
    }
    void onSearch(CCObject*) {
        m_query = m_input ? std::string(m_input->getString()) : "";
        m_page = 0;
        Ref<StaffPopup> self = this;
        queueInMainThread([self] { self->load(); });
    }
    void onBan(CCObject* s) {
        auto* u = item(s);
        if (!u) return;
        const bool ban = !(*u)["banned"].asBool().unwrapOr(false);
        const auto id = num(*u, "account_id");
        const std::string name = str(*u, "username");
        Ref<StaffPopup> self = this;
        geode::createQuickPopup(ban ? "Ban this player?" : "Unban this player?",
                                ban ? name + " can't post anymore and everything they posted is hidden." : name + " can post again.", "Cancel",
                                ban ? "Ban" : "Unban", [self, id, ban](FLAlertLayer*, bool yes) {
                                    if (yes) self->act("POST", "/v1/admin/ban", matjson::makeObject({{"account_id", id}, {"banned", ban}}),
                                                       ban ? "Banned" : "Unbanned");
                                });
    }
    void onBlockPics(CCObject* s) {
        auto* u = item(s);
        if (!u) return;
        const bool blocked = (*u)["pic_blocked"].asBool().unwrapOr(false);
        picture(s, blocked ? "unblock" : "block", blocked ? "Uploads allowed again" : "Picture removed, uploads blocked");
    }
    void onRemovePic(CCObject* s) { picture(s, "remove", "Picture removed"); }
    void onApprove(CCObject* s) { picture(s, "approve", "Picture approved"); }
    void onReject(CCObject* s) { picture(s, "reject", "Picture rejected"); }
    void onDismiss(CCObject* s) {
        if (auto* r = item(s)) act("POST", "/v1/admin/resolve", matjson::makeObject({{"report_id", num(*r, "id")}}), "Report dismissed");
    }
    void onHide(CCObject* s) {
        auto* r = item(s);
        if (!r) return;
        const auto kind = str(*r, "kind");
        if (kind == "profile") {
            act("POST", "/v1/admin/picture", matjson::makeObject({{"account_id", num(*r, "target")}, {"action", "remove"}}), "Picture removed");
            act("POST", "/v1/admin/resolve", matjson::makeObject({{"report_id", num(*r, "id")}}), "Report closed");
            return;
        }
        act("POST", "/v1/admin/hide", matjson::makeObject({{"kind", kind}, {"target", num(*r, "target")}}), "Hidden");
    }
    void onSendNotice(CCObject*) {
        if (!m_input || std::string(m_input->getString()).empty()) return;
        const auto minutes = m_input2 ? parseId(m_input2->getString()) : 30;
        act("POST", "/v1/admin/notice", matjson::makeObject({{"text", std::string(m_input->getString())}, {"minutes", minutes > 0 ? minutes : 30}}),
            "Notice sent");
    }
    void onClearNotice(CCObject*) { act("DELETE", "/v1/admin/notice", matjson::Value::object(), "Notice cleared"); }
    void onDone(CCObject*) { this->onClose(nullptr); }
};

// ---------------------------------------------------------------- friends, invites, private chats

Feed g_friendsFeed;   // GET /v1/friends (the whole body is kept in items[0])
Feed g_peopleFeed;    // GET /v1/users?q=
struct FriendEntry {
    int kind;  // 0 invite, 1 friend request, 2 your GD friend on NexLevel, 3 friend, 4 search result
    matjson::Value v;
};
std::vector<FriendEntry> g_friendEntries;  // behind the Friends tab's buttons

void loadFriends() {
    if (g_friendsFeed.loading) return;
    g_friendsFeed.loading = true;
    community::get("/v1/friends", [](int status, matjson::Value const& body) {
        g_friendsFeed.loading = false;
        g_friendsFeed.loaded = true;
        g_friendsFeed.items.clear();
        g_friendsFeed.error.clear();
        if (status == 200) g_friendsFeed.items.push_back(body);
        else g_friendsFeed.error = status == 0 ? "Can't reach the community server" : body["error"].asString().unwrapOr("Couldn't load");
        community::bump();
    });
}

std::string statusText(matjson::Value const& f, ccColor3B& color) {
    const auto status = str(f, "status");
    const auto level = str(f, "level");
    if (status == "room") {
        color = kit::kGood;
        return "In a room" + (level.empty() ? std::string() : " - " + level);
    }
    if (status == "editor") {
        color = kit::kTeal;
        return "In the editor" + (level.empty() ? std::string() : " - " + level);
    }
    if (status == "playing") {
        color = kit::kWarn;
        return "Playing";
    }
    if (status == "menu") {
        color = kit::kGood;
        return "Online";
    }
    color = kit::kMuted;
    return "Offline";
}

// The player's friend list on GD (from GD's servers) -> NexLevel: friends who have each other on
// GD become friends here at once, the others are suggested with an Add button.
class GdFriendsImport : public CCObject, public UserListDelegate {
public:
    static void start() {
        auto* glm = GameLevelManager::sharedState();
        if (!glm || GJAccountManager::sharedState()->m_accountID <= 0) {
            toast("Log in to Geometry Dash", "Your GD friends come from your GD account", ToastKind::Warning);
            return;
        }
        auto* self = new GdFriendsImport();  // released when GD answers
        self->m_previous = glm->m_userListDelegate;
        glm->m_userListDelegate = self;
        toast("Looking for your GD friends...", "", ToastKind::Info);
        glm->getUserList(UserListType::Friends);
    }
    void getUserListFinished(CCArray* scores, UserListType type) override {
        if (type != UserListType::Friends) return;
        std::vector<matjson::Value> ids;
        if (scores) {
            for (auto* score : CCArrayExt<GJUserScore*>(scores)) {
                if (score && score->m_accountID > 0) ids.emplace_back(score->m_accountID);
            }
        }
        finish();
        community::send("POST", "/v1/friends/import", matjson::makeObject({{"account_ids", ids}}), [count = ids.size()](int status, matjson::Value const& res) {
            if (status != 200) {
                toast("Couldn't import", res["error"].asString().unwrapOr("Try again later"), ToastKind::Error);
                return;
            }
            const auto linked = res["linked"].asInt().unwrapOr(0);
            std::size_t onNexLevel = 0;
            if (auto list = res["gd_friends"].asArray(); list.isOk()) onNexLevel = list.unwrap().size();
            toast("GD friends", std::to_string(count) + " on GD - " + std::to_string(linked) + " added now, " + std::to_string(onNexLevel) +
                                    " more on NexLevel to add", ToastKind::Success);
            g_friendsFeed.loaded = false;
            loadFriends();
        });
    }
    void getUserListFailed(UserListType type, GJErrorCode) override {
        if (type != UserListType::Friends) return;
        finish();
        toast("Couldn't load your GD friends", "Check your connection, or add friends with the search", ToastKind::Error);
    }
    void userListChanged(CCArray*, UserListType) override {}
    void forceReloadList(UserListType) override {}

private:
    UserListDelegate* m_previous = nullptr;
    void finish() {
        auto* glm = GameLevelManager::sharedState();
        if (glm->m_userListDelegate == this) glm->m_userListDelegate = m_previous;
        Ref<GdFriendsImport> keep = this;
        queueInMainThread([keep] { keep->release(); });  // the "new" above
    }
};

// A private chat with a friend (refreshes every 3 s while open; Enter sends).
class DmPopup : public geode::Popup {
public:
    static DmPopup* create(std::int64_t account, std::string name, matjson::Value avatar) {
        auto* ret = new DmPopup();
        ret->m_account = account;
        ret->m_name = std::move(name);
        ret->m_avatar = std::move(avatar);
        if (ret->init()) {
            ret->autorelease();
            return ret;
        }
        delete ret;
        return nullptr;
    }

private:
    static constexpr float kW = 380.f, kH = 280.f;
    std::int64_t m_account = 0;
    std::string m_name;
    matjson::Value m_avatar;
    std::vector<matjson::Value> m_messages;
    std::int64_t m_last = 0;
    bool m_loading = false, m_busy = false;
    std::string m_error;
    TextInput* m_input = nullptr;
    std::vector<CCNode*> m_dyn;

    bool init() override {
        if (!Popup::init(kW, kH, "square02b_001.png", {0, 0, 80, 80})) return false;
        m_bgSprite->setVisible(false);
        if (m_closeBtn) m_closeBtn->setVisible(false);
        auto* panel = kit::card({kW, kH}, 14.f, kit::rgba(16, 18, 38, .98f), kit::rgba(kit::kViolet, .8f), 1.f);
        m_mainLayer->addChildAtPosition(panel, Anchor::Center);
        panel->setZOrder(-10);
        m_mainLayer->addChildAtPosition(playerAvatar(m_name, m_avatar, 11.f), Anchor::TopLeft, {28.f, -24.f});
        auto* name = kit::text(m_name, 10.f, kit::kText, 1);
        name->setAnchorPoint({0.f, .5f});
        m_mainLayer->addChildAtPosition(name, Anchor::TopLeft, {44.f, -20.f});
        auto* note = kit::text("Private chat - only you two see it", 5.8f, kit::kMuted);
        note->setAnchorPoint({0.f, .5f});
        m_mainLayer->addChildAtPosition(note, Anchor::TopLeft, {44.f, -31.f});
        m_buttonMenu->addChildAtPosition(kit::button("", {20.f, 20.f}, kit::Style::Ghost, this, menu_selector(DmPopup::onDone), 9.f, "close"),
                                         Anchor::TopRight, {-18.f, -18.f});
        m_buttonMenu->addChildAtPosition(kit::button("Report", {46.f, 14.f}, kit::Style::Ghost, this, menu_selector(DmPopup::onReport), 6.f),
                                         Anchor::TopRight, {-66.f, -18.f});
        m_mainLayer->addChildAtPosition(kit::card({kW - 28.f, kH - 92.f}, 12.f, kit::rgba(30, 34, 66, .6f), kit::rgba(kit::kViolet, .25f), .6f),
                                        Anchor::BottomLeft, {kW / 2.f, 46.f + (kH - 92.f) / 2.f});
        m_mainLayer->addChildAtPosition(kit::card({kW - 112.f, 22.f}, 11.f, kit::rgba(12, 14, 30, 1.f), kit::rgba(kit::kTeal, .55f), .6f),
                                        Anchor::BottomLeft, {14.f + (kW - 112.f) / 2.f, 22.f});
        m_input = TextInput::create(kW - 124.f, "Message...", "chatFont.fnt");
        m_input->hideBG();
        compat::alignLeft(m_input);
        m_input->setCommonFilter(compat::kChatFilter);
        m_input->setMaxCharCount(500);
        {
            Ref<DmPopup> self = this;
            m_input->setEnterCallback([self](std::string const&) { queueInMainThread([self] { self->onSend(nullptr); }); });
        }
        m_mainLayer->addChildAtPosition(m_input, Anchor::BottomLeft, {14.f + (kW - 112.f) / 2.f, 22.f});
        m_buttonMenu->addChildAtPosition(kit::button("Send", {80.f, 22.f}, kit::Style::Primary, this, menu_selector(DmPopup::onSend), 8.5f),
                                         Anchor::BottomRight, {-54.f, 22.f});
        community::setOpenChat(m_account);
        poll(0.f);
        this->schedule(schedule_selector(DmPopup::poll), 3.f);
        m_input->focus();
        return true;
    }
    void onExit() override {
        community::setOpenChat(0);
        community::refreshInbox();
        Popup::onExit();
    }
    void poll(float) {
        if (m_loading) return;
        m_loading = true;
        Ref<DmPopup> self = this;
        community::get("/v1/messages/" + std::to_string(m_account) + (m_last > 0 ? "?after=" + std::to_string(m_last) : std::string()),
                       [self](int status, matjson::Value const& body) {
                           self->m_loading = false;
                           if (status != 200) {
                               self->m_error = status == 403 ? "You're not friends anymore" : "Can't reach the community server";
                               self->fill();
                               return;
                           }
                           self->m_error.clear();
                           bool added = false;
                           if (auto list = body["messages"].asArray(); list.isOk()) {
                               for (auto const& m : list.unwrap()) {
                                   const auto id = num(m, "id");
                                   if (id <= self->m_last) continue;
                                   self->m_messages.push_back(m);
                                   self->m_last = id;
                                   added = true;
                               }
                           }
                           if (added || self->m_dyn.empty()) self->fill();
                       });
    }
    void fill() {
        for (auto* n : m_dyn) n->removeFromParent();
        m_dyn.clear();
        auto put = [this](CCNode* n, CCPoint at) {
            m_mainLayer->addChildAtPosition(n, Anchor::BottomLeft, at);
            m_dyn.push_back(n);
        };
        if (!m_error.empty() || m_messages.empty()) {
            auto* l = kit::text(m_error.empty() ? "Say hi to " + m_name + "!" : m_error, 8.f, kit::kMuted);
            put(l, {kW / 2.f, 46.f + (kH - 92.f) / 2.f});
            return;
        }
        const auto me = static_cast<std::int64_t>(community::accountId());
        float y = 58.f;  // from the bottom up: newest at the bottom
        for (std::size_t i = m_messages.size(); i-- > 0;) {
            auto const& m = m_messages[i];
            const bool mine = num(m, "from") == me;
            auto* text = kit::wrappedText(str(m, "body"), 7.5f, 230.f, kit::kText);
            const CCSize ts = text->getContentSize();
            const float bw = std::min(ts.width, 230.f) + 16.f, bh = ts.height + 8.f;
            if (y + bh > kH - 50.f) break;
            const float cx = mine ? kW - 22.f - bw / 2.f : 22.f + bw / 2.f;
            put(kit::card({bw, bh}, 7.f, mine ? kit::rgba(kit::kViolet, 1.f) : kit::rgba(46, 50, 92, 1.f), mine ? kit::rgba(200, 160, 255, .9f) : kit::rgba(kit::kViolet, .4f),
                          .6f),
                {cx, y + bh / 2.f});
            text->setAnchorPoint({0.f, .5f});
            put(text, {cx - bw / 2.f + 8.f, y + bh / 2.f});
            y += bh + 5.f;
        }
    }
    void onSend(CCObject*) {
        if (m_busy || !m_input) return;
        const std::string text = m_input->getString();
        if (text.empty()) return;
        m_busy = true;
        Ref<DmPopup> self = this;
        community::send("POST", "/v1/messages/" + std::to_string(m_account), matjson::makeObject({{"body", text}}),
                        [self](int status, matjson::Value const& res) {
                            self->m_busy = false;
                            if (status != 200) {
                                toast("Couldn't send", res["error"].asString().unwrapOr("Try again later"), ToastKind::Error);
                                return;
                            }
                            self->m_input->setString("");
                            self->m_input->focus();
                            self->poll(0.f);
                        });
    }
    void onReport(CCObject*) {
        const auto me = static_cast<std::int64_t>(community::accountId());
        std::int64_t target = 0;
        for (auto it = m_messages.rbegin(); it != m_messages.rend(); ++it) {
            if (num(*it, "from") != me) {
                target = num(*it, "id");
                break;
            }
        }
        if (target == 0) {
            toast("Nothing to report", "Only messages you received can be reported", ToastKind::Info);
            return;
        }
        geode::createQuickPopup("Report this chat?", "Their last message goes to Forg3 Studios to check.", "Cancel", "Report", [target](FLAlertLayer*, bool yes) {
            if (!yes) return;
            community::send("POST", "/v1/report", matjson::makeObject({{"kind", "message"}, {"target", target}, {"reason", ""}}),
                            [](int status, matjson::Value const&) {
                                if (status == 200) toast("Reported", "Thanks - we'll take a look", ToastKind::Success);
                            });
        });
    }
    void onDone(CCObject*) { this->onClose(nullptr); }
};

void openChat(std::int64_t account, std::string const& name, matjson::Value const& avatar) {
    if (auto* p = DmPopup::create(account, name, avatar)) p->show();
}

// From a room (editor or menu): invite friends without sending the code.
class InviteFriendsPopup : public geode::Popup {
public:
    static InviteFriendsPopup* create() {
        auto* ret = new InviteFriendsPopup();
        if (ret->init()) {
            ret->autorelease();
            return ret;
        }
        delete ret;
        return nullptr;
    }

private:
    static constexpr float kW = 340.f, kH = 260.f;
    std::vector<matjson::Value> m_friends;
    std::set<std::int64_t> m_sent;
    int m_status = 0;
    int m_page = 0;
    std::vector<CCNode*> m_dyn;

    bool init() override {
        if (!Popup::init(kW, kH, "square02b_001.png", {0, 0, 80, 80})) return false;
        m_bgSprite->setVisible(false);
        if (m_closeBtn) m_closeBtn->setVisible(false);
        auto* panel = kit::card({kW, kH}, 14.f, kit::rgba(16, 18, 38, .98f), kit::rgba(kit::kViolet, .8f), 1.f);
        m_mainLayer->addChildAtPosition(panel, Anchor::Center);
        panel->setZOrder(-10);
        m_mainLayer->addChildAtPosition(kit::text("Invite friends", 12.f, kit::kText, 1), Anchor::Top, {0.f, -20.f});
        m_mainLayer->addChildAtPosition(kit::text("They get a notification with a Join button - no code needed", 6.5f, kit::kMuted), Anchor::Top,
                                        {0.f, -34.f});
        m_buttonMenu->addChildAtPosition(kit::button("", {20.f, 20.f}, kit::Style::Ghost, this, menu_selector(InviteFriendsPopup::onDone), 9.f, "close"),
                                         Anchor::TopRight, {-18.f, -18.f});
        Ref<InviteFriendsPopup> self = this;
        community::get("/v1/friends", [self](int status, matjson::Value const& body) {
            self->m_status = status;
            self->m_friends.clear();
            if (auto list = body["friends"].asArray(); list.isOk()) self->m_friends = list.unwrap();
            self->fill();
        });
        fill();
        return true;
    }
    void fill() {
        for (auto* n : m_dyn) n->removeFromParent();
        m_dyn.clear();
        auto put = [this](CCNode* n, CCPoint at, bool button = false) {
            if (button) m_buttonMenu->addChildAtPosition(n, Anchor::BottomLeft, at);
            else m_mainLayer->addChildAtPosition(n, Anchor::BottomLeft, at);
            m_dyn.push_back(n);
        };
        if (community::state() != community::State::LoggedIn) {
            put(kit::text("Log in to Geometry Dash to invite friends", 8.f, kit::kMuted), {kW / 2.f, kH / 2.f});
            return;
        }
        if (m_status != 200 || m_friends.empty()) {
            put(kit::text(m_status == 0 ? "Loading..." : m_status == 200 ? "No friends yet - add some in NexLevel > Friends" : "Couldn't load your friends", 8.f,
                          kit::kMuted),
                {kW / 2.f, kH / 2.f});
            return;
        }
        constexpr std::size_t per = 6;
        const int pages = static_cast<int>((m_friends.size() + per - 1) / per);
        m_page = std::clamp(m_page, 0, pages - 1);
        const std::size_t first = static_cast<std::size_t>(m_page) * per;
        for (std::size_t i = first; i < m_friends.size() && i < first + per; ++i) {
            auto const& f = m_friends[i];
            const float y = kH - 62.f - static_cast<float>(i - first) * 29.f;
            put(kit::card({kW - 28.f, 26.f}, 8.f, kit::rgba(30, 34, 66, .85f), kit::rgba(kit::kViolet, .25f), .5f), {kW / 2.f, y});
            put(playerAvatar(str(f, "username"), f["avatar"], 9.f), {30.f, y});
            auto* n = kit::text(str(f, "username"), 8.f, kit::kText, 1);
            n->setAnchorPoint({0.f, .5f});
            put(n, {44.f, y + 4.f});
            ccColor3B c = kit::kMuted;
            auto* st = kit::text(statusText(f, c), 6.f, c);
            st->setAnchorPoint({0.f, .5f});
            if (st->getContentSize().width > 160.f) st->setScale(160.f / st->getContentSize().width);
            put(st, {44.f, y - 6.f});
            const bool sent = m_sent.contains(num(f, "account_id"));
            auto* b = kit::button(sent ? "Sent" : "Invite", {58.f, 18.f}, sent ? kit::Style::Secondary : kit::Style::Primary, this,
                                  menu_selector(InviteFriendsPopup::onInvite), 7.5f);
            b->setTag(static_cast<int>(i));
            b->setEnabled(!sent);
            put(b, {kW - 48.f, y}, true);
        }
        if (pages > 1) {
            auto* prev = kit::button("<", {18.f, 16.f}, kit::Style::Secondary, this, menu_selector(InviteFriendsPopup::onPage), 8.f);
            prev->setTag(-1);
            put(prev, {kW / 2.f - 30.f, 18.f}, true);
            put(kit::text(std::to_string(m_page + 1) + " / " + std::to_string(pages), 7.f, kit::kMuted, 1), {kW / 2.f, 18.f});
            auto* next = kit::button(">", {18.f, 16.f}, kit::Style::Secondary, this, menu_selector(InviteFriendsPopup::onPage), 8.f);
            next->setTag(1);
            put(next, {kW / 2.f + 30.f, 18.f}, true);
        }
    }
    void onPage(CCObject* s) {
        m_page += static_cast<CCNode*>(s)->getTag();
        Ref<InviteFriendsPopup> self = this;
        queueInMainThread([self] { self->fill(); });
    }
    void onInvite(CCObject* s) {
        const auto i = static_cast<std::size_t>(static_cast<CCNode*>(s)->getTag());
        if (i >= m_friends.size()) return;
        auto* sm = SessionManager::get();
        const auto code = sm->roomCode();
        if (!code) {
            toast("The room isn't ready yet", "Try again in a second", ToastKind::Info);
            return;
        }
        std::string level = SessionManager::roomName();
        if (level.empty()) {
            if (auto* lel = LevelEditorLayer::get(); lel && lel->m_level) level = std::string(lel->m_level->m_levelName);
        }
        const auto to = num(m_friends[i], "account_id");
        const std::string name = str(m_friends[i], "username");
        Ref<InviteFriendsPopup> self = this;
        community::send("POST", "/v1/invites", matjson::makeObject({{"to", to}, {"code", *code}, {"level", level}}),
                        [self, to, name](int status, matjson::Value const& res) {
                            if (status != 200) {
                                toast("Couldn't invite", res["error"].asString().unwrapOr("Try again later"), ToastKind::Error);
                                return;
                            }
                            self->m_sent.insert(to);
                            toast("Invite sent", name + " gets a notification", ToastKind::Success);
                            self->fill();
                        });
    }
    void onDone(CCObject*) { this->onClose(nullptr); }
};

std::string recruitPath(int role) {
    static const char* roles[] = {"", "decorator", "layout", "playtester"};
    return role > 0 && role < 4 ? std::string("/v1/recruit?role=") + roles[role] : std::string("/v1/recruit");
}
std::string forumPath(int cat, const std::string& q) {
    static const char* cats[] = {"", "help", "feedback", "showoff", "offtopic"};
    std::string p = "/v1/forum";
    std::string sep = "?";
    if (cat > 0 && cat < 5) {
        p += sep + "category=" + cats[cat];
        sep = "&";
    }
    if (!q.empty()) {
        std::string enc;
        for (unsigned char c : q) {
            if (std::isalnum(c)) enc += static_cast<char>(c);
            else {
                char b[4];
                std::snprintf(b, sizeof b, "%%%02X", c);
                enc += b;
            }
        }
        p += sep + "q=" + enc;
    }
    return p;
}
std::string showcasePath(int sort) {
    if (sort == 1) return "/v1/showcase?sort=top";
    if (sort == 2) return "/v1/showcase?filter=nexlevel";
    return "/v1/showcase";
}

} // namespace

// ---------------------------------------------------------------- header

void NexMenu::buildCommunityHeader() {
    if (!m_fromEditor) {
        addButton(kit::button("Support", {60.f, 20.f}, kit::Style::Ghost, this, menu_selector(NexMenu::onSupport), 7.5f, "heart"), 226.f, H - 25.f);
    }
    const auto st = community::state();
    if (st == community::State::Off) return;
    constexpr float cx = W - 150.f, cy = H - 25.f, cw = 104.f;
    add(kit::card({cw, 26.f}, 13.f, kit::rgba(30, 34, 66, .9f), kit::rgba(kit::kViolet, .5f), .7f), cx, cy);
    addButton(hitArea({cw, 26.f}, this, menu_selector(NexMenu::onOpenProfileTab)), cx, cy);
    if (st == community::State::LoggedIn) {
        auto const& me = community::me();
        add(playerAvatar(community::username(), me["avatar"], 9.f), cx - cw / 2.f + 14.f, cy);
        add(nameRow(community::username(), community::isDev(), 7.f, kit::kText, 52.f), cx - cw / 2.f + 27.f, cy + 4.f);
        addText("GD verified", 5.5f, cx - cw / 2.f + 27.f, cy - 6.f, kit::kMuted);
    } else {
        addText(community::stateText(), 6.f, cx, cy, st == community::State::Failed ? kit::kWarn : kit::kMuted, 1, {.5f, .5f});
    }
}

bool NexMenu::communityGate(const char* what) {
    switch (community::state()) {
        case community::State::LoggedIn: return true;
        case community::State::NoGdAccount: toast("Log in to Geometry Dash", std::string("You need your GD account to ") + what, ToastKind::Warning); break;
        case community::State::Working: toast("Logging in...", "Checking your GD account, try again in a moment", ToastKind::Info); break;
        case community::State::Failed:
            toast("Couldn't log in", "Retrying - check your connection", ToastKind::Warning);
            community::autoLogin();
            break;
        case community::State::Off: toast("Community coming soon", "", ToastKind::Info); break;
    }
    return false;
}

void NexMenu::addPager(std::size_t total, std::size_t perPage) {
    if (total <= perPage) return;
    const int pages = static_cast<int>((total + perPage - 1) / perPage);
    m_communityPage = std::clamp(m_communityPage, 0, pages - 1);
    auto* prev = kit::button("<", {18.f, 16.f}, kit::Style::Secondary, this, menu_selector(NexMenu::onCommunityPage), 8.f);
    prev->setTag(-1);
    addButton(prev, W - 82.f, 12.f);
    addText(std::to_string(m_communityPage + 1) + " / " + std::to_string(pages), 7.f, W - 58.f, 12.f, kit::kMuted, 1, {.5f, .5f});
    auto* next = kit::button(">", {18.f, 16.f}, kit::Style::Secondary, this, menu_selector(NexMenu::onCommunityPage), 8.f);
    next->setTag(1);
    addButton(next, W - 34.f, 12.f);
}


// ---------------------------------------------------------------- Recruit

void NexMenu::buildRecruit() {
    const std::string path = recruitPath(m_recruitRole);
    load(g_recruit, path, "requests");

    addText("Looking for", 7.5f, 18.f, kTop - 10.f, kit::kMuted);
    static const char* names[] = {"All", "Decorators", "Layout builders", "Playtesters"};
    static const char* keys[] = {"", "decorator", "layout", "playtester"};
    float x = 70.f;
    for (int i = 0; i < 4; ++i) {
        auto* b = chipButton(names[i], i == 0 ? kit::kViolet : roleColor(keys[i]), m_recruitRole == i, this, menu_selector(NexMenu::onCommunityFilter), i);
        const float w = b->getContentSize().width;
        addButton(b, x + w / 2.f, kTop - 10.f);
        x += w + 5.f;
    }
    addButton(helpButton(this, menu_selector(NexMenu::onCommunityHelp), 1), 330.f, kTop - 10.f);
    addButton(kit::button("+ New request", {92.f, 20.f}, kit::Style::Primary, this, menu_selector(NexMenu::onNewRequest), 8.f), W - 64.f, kTop - 10.f);
    addText("Requests close by themselves after 14 days", 6.f, 18.f, 12.f, kit::kMuted);

    auto stateAt = [this](const std::string& s) {
        addText(s, 9.f, W / 2.f, 110.f, kit::kMuted, 0, {.5f, .5f});
        if (!g_recruit.error.empty()) {
            addButton(kit::button("Retry", {60.f, 18.f}, kit::Style::Secondary, this, menu_selector(NexMenu::onCommunityRetry), 7.5f), W / 2.f, 88.f);
        }
    };
    if (g_recruit.loading && !g_recruit.loaded) return stateAt("Loading...");
    if (!g_recruit.error.empty()) return stateAt(g_recruit.error);
    if (g_recruit.items.empty()) return stateAt("No open requests - post the first one!");

    constexpr std::size_t kPer = 3;
    addPager(g_recruit.items.size(), kPer);
    const std::size_t first = static_cast<std::size_t>(m_communityPage) * kPer;
    for (std::size_t i = first; i < g_recruit.items.size() && i < first + kPer; ++i) {
        auto const& r = g_recruit.items[i];
        const float y = 158.f - static_cast<float>(i - first) * 52.f;
        add(kit::card({W - 32.f, 48.f}, 9.f, kit::rgba(30, 34, 66, .85f), kit::rgba(kit::kViolet, .3f), .6f), W / 2.f, y);
        add(thumbnail(str(r, "level_name"), {66.f, 38.f}, num(r, "image_id")), 56.f, y);
        auto* title = addText(shorten(str(r, "level_name"), 40), 9.5f, 96.f, y + 14.f, kit::kText, 1);
        if (title->getContentSize().width > 230.f) title->setScale(230.f / title->getContentSize().width);
        auto* by = add(nameRow("by " + str(r, "author_name"), isDevAccount(r["author_badges"]), 6.5f, kit::kMuted, 110.f, false), 96.f, y + 3.f);
        addButton(hitArea({by->getContentSize().width + 6.f, 12.f}, this, menu_selector(NexMenu::onOpenAuthor), static_cast<int>(i)),
                  96.f + by->getContentSize().width / 2.f, y + 3.f);
        if (auto info = str(r, "info"); !info.empty()) {
            auto* l = addText("-  " + shorten(info, 60), 6.5f, 100.f + by->getContentSize().width, y + 3.f, kit::kMuted);
            if (l->getContentSize().width > 160.f) l->setScale(160.f / l->getContentSize().width);
        }
        float cx = 96.f;
        for (auto const& role : strings(r["roles"])) {
            auto* c = kit::chip(roleName(role), roleColor(role), 6.f);
            const float w = c->getContentSize().width;
            add(c, cx + w / 2.f, y - 7.f);
            cx += w + 4.f;
        }
        auto* desc = addText(shorten(str(r, "description"), 110), 6.5f, 96.f, y - 17.f, kit::kText);
        if (desc->getContentSize().width > 250.f) desc->setScale(250.f / desc->getContentSize().width);
        const auto applied = num(r, "applied");
        addText(std::to_string(applied) + " applied", 6.5f, W - 62.f, y + 12.f, kit::kMuted, 0, {.5f, .5f});
        const bool mine = community::accountId() != 0 && num(r, "author") == static_cast<std::int64_t>(community::accountId());
        auto* b = mine ? kit::button("Applicants", {72.f, 20.f}, kit::Style::Secondary, this, menu_selector(NexMenu::onRecruitManage), 8.f)
                       : kit::button("Apply", {72.f, 20.f}, kit::Style::Primary, this, menu_selector(NexMenu::onRecruitApply), 8.5f);
        b->setTag(static_cast<int>(i));
        addButton(b, W - 62.f, y - 6.f);
    }
}

// ---------------------------------------------------------------- Forum

void NexMenu::buildForum() {
    load(g_forum, forumPath(m_forumCategory, m_forumQuery), "posts");

    // categories
    add(kit::card({100.f, 196.f}, 10.f, kit::rgba(30, 34, 66, .85f), kit::rgba(kit::kViolet, .3f), .6f), 66.f, 108.f);
    addText("CATEGORIES", 6.f, 26.f, 196.f, kit::kMuted, 1);
    addButton(helpButton(this, menu_selector(NexMenu::onCommunityHelp), 2), 102.f, 195.f);
    static const char* names[] = {"All", "Help", "Feedback", "Showoff", "Off-topic"};
    static const char* keys[] = {"", "help", "feedback", "showoff", "offtopic"};
    for (int i = 0; i < 5; ++i) {
        const float y = 178.f - static_cast<float>(i) * 19.f;
        const bool sel = m_forumCategory == i;
        if (sel) add(kit::card({88.f, 16.f}, 5.f, kit::rgba(kit::kViolet, .28f), kit::rgba(kit::kViolet, .8f), .6f), 66.f, y);
        addButton(hitArea({88.f, 16.f}, this, menu_selector(NexMenu::onCommunityFilter), i), 66.f, y);
        auto* dot = CCDrawNode::create();
        kit::fillCircle(dot, {0.f, 0.f}, 2.5f, kit::rgba(i == 0 ? kit::kViolet : categoryColor(keys[i]), 1.f));
        add(dot, 30.f, y);
        addText(names[i], 7.5f, 38.f, y, sel ? kit::kText : kit::kMuted, sel ? 1 : 0);
    }
    auto* rules = kit::wrappedText("Be nice. No ads, no level stealing, no personal info.", 5.8f, 82.f, kit::kMuted);
    rules->setAnchorPoint({0.f, 1.f});
    add(rules, 26.f, 48.f);

    // search + new post
    add(kit::card({180.f, 20.f}, 10.f, kit::rgba(12, 14, 30, 1.f), kit::rgba(kit::kViolet, .4f), .6f), 218.f, kTop - 10.f);
    m_searchInput = TextInput::create(166.f, "Search the forum...", "chatFont.fnt");
    m_searchInput->hideBG();
    compat::alignLeft(m_searchInput);
    m_searchInput->setCommonFilter(compat::kChatFilter);
    m_searchInput->setMaxCharCount(60);
    m_searchInput->setString(m_forumQuery);
    {
        Ref<NexMenu> self = this;
        m_searchInput->setEnterCallback([self](std::string const&) {
            queueInMainThread([self] {
                if (self->getParent() && self->m_searchInput) self->onForumSearch(nullptr);
            });
        });
    }
    add(m_searchInput, 218.f, kTop - 10.f);
    addButton(kit::button("Go", {34.f, 20.f}, kit::Style::Secondary, this, menu_selector(NexMenu::onForumSearch), 7.5f), 330.f, kTop - 10.f);
    addButton(kit::button("+ New post", {86.f, 20.f}, kit::Style::Primary, this, menu_selector(NexMenu::onNewPost), 8.f), 398.f, kTop - 10.f);

    auto stateAt = [this](const std::string& s) {
        addText(s, 9.f, 285.f, 110.f, kit::kMuted, 0, {.5f, .5f});
        if (!g_forum.error.empty()) {
            addButton(kit::button("Retry", {60.f, 18.f}, kit::Style::Secondary, this, menu_selector(NexMenu::onCommunityRetry), 7.5f), 285.f, 88.f);
        }
    };
    if (g_forum.loading && !g_forum.loaded) return stateAt("Loading...");
    if (!g_forum.error.empty()) return stateAt(g_forum.error);
    if (g_forum.items.empty()) return stateAt(m_forumQuery.empty() ? "No posts yet - start the first one!" : "Nothing found");

    constexpr std::size_t kPer = 5;
    addPager(g_forum.items.size(), kPer);
    const std::size_t first = static_cast<std::size_t>(m_communityPage) * kPer;
    for (std::size_t i = first; i < g_forum.items.size() && i < first + kPer; ++i) {
        auto const& p = g_forum.items[i];
        const float y = 170.f - static_cast<float>(i - first) * 33.f;
        add(kit::card({314.f, 30.f}, 8.f, kit::rgba(30, 34, 66, .85f), kit::rgba(kit::kViolet, .3f), .6f), 285.f, y);
        addButton(hitArea({314.f, 30.f}, this, menu_selector(NexMenu::onForumOpen), static_cast<int>(i)), 285.f, y);
        add(playerAvatar(str(p, "author_name"), p["author_avatar"], 9.f, categoryColor(str(p, "category"))), 144.f, y);
        auto* title = add(nameRow(shorten(str(p, "title"), 60), isDevAccount(p["author_badges"]), 8.f, kit::kText, 210.f, false), 158.f, y + 6.f);
        if (p["pinned"].asBool().unwrapOr(false)) {
            if (auto* pin = kit::icon("pin", 7.f, kGold)) add(pin, 162.f + title->getContentSize().width, y + 6.f);
        }
        auto* chip = kit::chip(categoryName(str(p, "category")), categoryColor(str(p, "category")), 5.5f);
        const float cw = chip->getContentSize().width;
        add(chip, 158.f + cw / 2.f, y - 6.f);
        addText("by " + str(p, "author_name") + "  -  " + ago(num(p, "created")), 6.f, 162.f + cw, y - 6.f, kit::kMuted);
        const auto replies = num(p, "replies");
        auto* rep = addText(std::to_string(replies) + (replies == 1 ? " reply" : " replies"), 6.5f, 434.f, y, kit::kMuted, 0, {1.f, .5f});
        if (const auto likes = num(p, "likes"); likes > 0) {  // heart + likes, left of the replies
            const float lx = 434.f - rep->getContentSize().width - 10.f;
            auto* n = addText(std::to_string(likes), 6.5f, lx, y, kPink, 1, {1.f, .5f});
            if (auto* heart = kit::icon("heart", 6.5f, kPink)) add(heart, lx - n->getContentSize().width - 6.f, y);
        }
    }
}

// ---------------------------------------------------------------- Showcase

void NexMenu::buildShowcase() {
    load(g_showcase, showcasePath(m_showcaseSort), "works");

    static const char* names[] = {"New", "Top this week", "Made with NexLevel"};
    const ccColor3B colors[] = {kit::kViolet, kit::kViolet, kit::kTeal};
    float x = 18.f;
    for (int i = 0; i < 3; ++i) {
        auto* b = chipButton(names[i], colors[i], m_showcaseSort == i, this, menu_selector(NexMenu::onCommunityFilter), i);
        const float w = b->getContentSize().width;
        addButton(b, x + w / 2.f, kTop - 10.f);
        x += w + 5.f;
    }
    addButton(helpButton(this, menu_selector(NexMenu::onCommunityHelp), 3), x + 10.f, kTop - 10.f);
    addButton(kit::button("+ Show your work", {104.f, 20.f}, kit::Style::Primary, this, menu_selector(NexMenu::onShowWork), 8.f), W - 70.f, kTop - 10.f);

    auto stateAt = [this](const std::string& s) {
        addText(s, 9.f, W / 2.f, 110.f, kit::kMuted, 0, {.5f, .5f});
        if (!g_showcase.error.empty()) {
            addButton(kit::button("Retry", {60.f, 18.f}, kit::Style::Secondary, this, menu_selector(NexMenu::onCommunityRetry), 7.5f), W / 2.f, 88.f);
        }
    };
    if (g_showcase.loading && !g_showcase.loaded) return stateAt("Loading...");
    if (!g_showcase.error.empty()) return stateAt(g_showcase.error);
    if (g_showcase.items.empty()) return stateAt("Nothing here yet - show your level!");

    constexpr std::size_t kPer = 6;
    // the pager goes in the top row here (the grid fills the panel)
    if (g_showcase.items.size() > kPer) {
        const int pages = static_cast<int>((g_showcase.items.size() + kPer - 1) / kPer);
        m_communityPage = std::clamp(m_communityPage, 0, pages - 1);
        auto* prev = kit::button("<", {16.f, 16.f}, kit::Style::Secondary, this, menu_selector(NexMenu::onCommunityPage), 8.f);
        prev->setTag(-1);
        addButton(prev, W - 168.f, kTop - 10.f);
        addText(std::to_string(m_communityPage + 1) + "/" + std::to_string(pages), 6.5f, W - 150.f, kTop - 10.f, kit::kMuted, 1, {.5f, .5f});
        auto* next = kit::button(">", {16.f, 16.f}, kit::Style::Secondary, this, menu_selector(NexMenu::onCommunityPage), 8.f);
        next->setTag(1);
        addButton(next, W - 132.f, kTop - 10.f);
    }
    const std::size_t first = static_cast<std::size_t>(m_communityPage) * kPer;
    for (std::size_t i = first; i < g_showcase.items.size() && i < first + kPer; ++i) {
        auto const& s = g_showcase.items[i];
        const std::size_t k = i - first;
        const float cx = 86.f + static_cast<float>(k % 3) * 144.f;
        const float cy = 141.f - static_cast<float>(k / 3) * 89.f;
        add(kit::card({136.f, 84.f}, 9.f, kit::rgba(30, 34, 66, .85f), kit::rgba(kit::kViolet, .3f), .6f), cx, cy);
        add(thumbnail(str(s, "level_name"), {128.f, 36.f}, num(s, "image_id")), cx, cy + 19.f);
        addButton(hitArea({128.f, 36.f}, this, menu_selector(NexMenu::onShowcaseOpen), static_cast<int>(i)), cx, cy + 19.f);
        if (s["made_with_nexlevel"].asInt().unwrapOr(0) != 0) {
            auto* c = kit::chip("Made with NexLevel", kit::kTeal, 5.f);
            add(c, cx - 62.f + c->getContentSize().width / 2.f + 4.f, cy + 30.f);
        }
        auto* title = addText(shorten(str(s, "level_name"), 30), 8.f, cx - 63.f, cy - 6.f, kit::kText, 1);
        if (title->getContentSize().width > 88.f) title->setScale(88.f / title->getContentSize().width);
        // likes: heart + number, a button of its own
        const auto id = num(s, "id");
        const bool on = liked().contains(id);
        auto* likeNode = CCNode::create();
        likeNode->setContentSize({34.f, 14.f});
        if (auto* heart = kit::icon("heart", 7.f, on ? kPink : kit::kMuted)) {
            heart->setPosition({6.f, 7.f});
            likeNode->addChild(heart);
        }
        auto* count = kit::text(std::to_string(num(s, "likes")), 6.5f, on ? kPink : kit::kMuted, 1);
        count->setAnchorPoint({0.f, .5f});
        count->setPosition({13.f, 7.f});
        likeNode->addChild(count);
        auto* like = CCMenuItemSpriteExtra::create(likeNode, this, menu_selector(NexMenu::onShowcaseLike));
        like->setTag(static_cast<int>(i));
        addButton(like, cx + 48.f, cy - 6.f);
        std::string credits = str(s, "credits");
        if (credits.empty()) credits = str(s, "author_name");
        auto* who = addText(shorten(credits, 40), 6.f, cx - 63.f, cy - 18.f, kit::kMuted);
        addButton(hitArea({124.f, 11.f}, this, menu_selector(NexMenu::onOpenAuthor), 1000 + static_cast<int>(i)), cx, cy - 18.f);
        if (who->getContentSize().width > 124.f) who->setScale(124.f / who->getContentSize().width);
        std::string meta = str(s, "difficulty");
        if (const auto lid = num(s, "level_id"); lid > 0) meta += (meta.empty() ? "" : "  -  ") + std::string("ID ") + std::to_string(lid);
        addText(meta, 5.8f, cx - 63.f, cy - 30.f, kit::kMuted);
    }
}

// ---------------------------------------------------------------- Profile

void NexMenu::buildProfile() {
    const auto st = community::state();
    if (st != community::State::LoggedIn) {
        const char* title = st == community::State::Off ? "Community coming soon"
                            : st == community::State::NoGdAccount ? "Log in to Geometry Dash"
                            : st == community::State::Working   ? "Logging in..."
                                                                : "Couldn't log in";
        addText(title, 12.f, W / 2.f, 150.f, kit::kText, 1, {.5f, .5f});
        addText(st == community::State::NoGdAccount ? "Your NexLevel profile is your GD account - log in from GD's account settings."
                                                    : "NexLevel uses your GD account, checked with Argon. No password, nothing to type.",
                7.f, W / 2.f, 132.f, kit::kMuted, 0, {.5f, .5f});
        if (st == community::State::Failed) {
            addButton(kit::button("Try again", {80.f, 20.f}, kit::Style::Primary, this, menu_selector(NexMenu::onCommunityRetry), 8.f), W / 2.f, 104.f);
        }
        return;
    }
    auto const& me = community::me();
    const std::string name = community::username();

    // left card: picture, name, looking for, skills, edit
    add(kit::card({142.f, 196.f}, 10.f, kit::rgba(30, 34, 66, .85f), kit::rgba(kit::kViolet, .3f), .6f), 89.f, 108.f);
    add(framedAvatar(name, str(me, "frame"), 22.f, me["avatar"]), 89.f, 172.f);
    auto* row = nameRow(name, community::isDev(), 9.f, kit::kText, 100.f);
    add(row, 89.f - row->getContentSize().width / 2.f, 140.f);
    addText("GD account verified", 6.f, 89.f, 129.f, kit::kMuted, 0, {.5f, .5f});
    static const std::map<std::string, std::string> lookingNames{
        {"building", "Building"}, {"deco", "Deco"}, {"layout", "Layout"}, {"playtesting", "Playtesting"}, {"nothing", "Nothing now"}};
    addText("LOOKING FOR", 5.8f, 28.f, 114.f, kit::kMuted, 1);
    const auto looking = str(me, "looking_for");
    auto it = lookingNames.find(looking);
    auto* lchip = kit::chip(it != lookingNames.end() ? it->second : "Nothing now", looking == "nothing" || looking.empty() ? kGreyChip : kit::kViolet, 6.5f);
    add(lchip, 28.f + lchip->getContentSize().width / 2.f, 102.f);
    addText("GOOD AT", 5.8f, 28.f, 86.f, kit::kMuted, 1);
    // the three best skills
    static const std::pair<const char*, const char*> skillNames[] = {
        {"layout", "Layout"}, {"deco", "Deco"}, {"effects", "Effects"}, {"gameplay", "Gameplay"}, {"playtesting", "Playtesting"}};
    std::vector<std::pair<int, std::string>> skills;
    for (auto [key, label] : skillNames) {
        if (const int v = static_cast<int>(me["skills"][key].asInt().unwrapOr(0)); v > 0) skills.push_back({v, key});
    }
    std::stable_sort(skills.begin(), skills.end(), [](auto& a, auto& b) { return a.first > b.first; });
    if (skills.empty()) addText("Add your skills in Edit profile", 6.f, 28.f, 72.f, kit::kMuted);
    for (std::size_t i = 0; i < skills.size() && i < 3; ++i) {
        const float y = 72.f - static_cast<float>(i) * 13.f;
        std::string label = skills[i].second;
        for (auto [key, nice] : skillNames) {
            if (label == key) label = nice;
        }
        addText(label, 6.8f, 28.f, y, kit::kText);
        auto* draw = CCDrawNode::create();
        for (int s = 0; s < 5; ++s) {
            auto pts = kit::roundedRectPoints(9.f, 6.f, 2.f, 3);
            for (auto& p : pts) p = p + CCPoint{static_cast<float>(s) * 11.f, -3.f};
            draw->drawPolygon(pts.data(), static_cast<unsigned int>(pts.size()),
                              s < skills[i].first ? kit::rgba(roleColor(skills[i].second), 1.f) : kit::rgba(50, 54, 90, 1.f), 0.f,
                              ccColor4F{0, 0, 0, 0});
        }
        add(draw, 98.f, y);
    }
    addButton(helpButton(this, menu_selector(NexMenu::onCommunityHelp), 4), 142.f, 190.f);
    addButton(kit::button("Edit profile", {112.f, 20.f}, kit::Style::Secondary, this, menu_selector(NexMenu::onEditProfile), 8.f), 89.f, 24.f);

    // stats
    static const std::pair<const char*, const char*> stats[] = {
        {"rooms_hosted", "ROOMS HOSTED"}, {"objects_placed", "OBJECTS PLACED"}, {"collabs", "COLLABS"}};
    for (int i = 0; i < 3; ++i) {
        const float cx = 211.f + static_cast<float>(i) * 93.f;
        add(kit::card({88.f, 38.f}, 9.f, kit::rgba(30, 34, 66, .85f), kit::rgba(kit::kViolet, .3f), .6f), cx, 186.f);
        addText(grouped(me["stats"][stats[i].first].asInt().unwrapOr(0)), 12.f, cx, 192.f, kit::kText, 1, {.5f, .5f});
        addText(stats[i].second, 5.5f, cx, 176.f, kit::kMuted, 1, {.5f, .5f});
    }
    // work (from Showcase)
    addText("WORK", 6.f, 168.f, 156.f, kit::kMuted, 1);
    std::vector<matjson::Value> works;
    if (auto list = me["works"].asArray(); list.isOk()) works = list.unwrap();
    if (works.empty()) {
        add(kit::card({274.f, 52.f}, 9.f, kit::rgba(30, 34, 66, .5f), kit::rgba(kit::kViolet, .25f), .5f), 304.f, 122.f);
        addText("Nothing in Showcase yet - post a level from the Showcase tab", 6.5f, 304.f, 122.f, kit::kMuted, 0, {.5f, .5f});
    }
    for (std::size_t i = 0; i < works.size() && i < 3; ++i) {
        const float cx = 211.f + static_cast<float>(i) * 93.f;
        add(kit::card({88.f, 52.f}, 9.f, kit::rgba(30, 34, 66, .85f), kit::rgba(kit::kViolet, .3f), .6f), cx, 122.f);
        add(thumbnail(str(works[i], "level_name"), {80.f, 24.f}, num(works[i], "image_id")), cx, 133.f);
        auto* t = addText(shorten(str(works[i], "level_name"), 24), 7.f, cx - 40.f, 113.f, kit::kText, 1);
        if (t->getContentSize().width > 80.f) t->setScale(80.f / t->getContentSize().width);
        addText(shorten(str(works[i], "difficulty"), 24), 5.5f, cx - 40.f, 103.f, kit::kMuted);
    }
    // about
    add(kit::card({274.f, 70.f}, 9.f, kit::rgba(30, 34, 66, .85f), kit::rgba(kit::kViolet, .3f), .6f), 304.f, 55.f);
    addText("ABOUT", 5.8f, 176.f, 82.f, kit::kMuted, 1);
    std::string about = str(me, "about");
    auto* text = kit::wrappedText(about.empty() ? "Nothing here yet - tell people what you build in Edit profile." : about, 7.f, 256.f,
                                  about.empty() ? kit::kMuted : kit::kText);
    text->setAnchorPoint({0.f, 1.f});
    add(text, 176.f, 75.f);
    addText("Only what you write here is public. Your GD account is checked with Argon.", 5.2f, 176.f, 27.f, kit::kMuted);
    if (community::isDev()) {
        addButton(kit::button("Staff panel", {74.f, 16.f}, kit::Style::Secondary, this, menu_selector(NexMenu::onAdminNotice), 6.5f, "star"), 400.f,
                  12.f);
    }
}

// ---------------------------------------------------------------- actions

void NexMenu::onCommunityHelp(CCObject* sender) {
    if (auto* p = IntroPopup::create(static_cast<CCNode*>(sender)->getTag(), false)) p->show();
}

// The tour, once: the first time NexLevel's menu opens from the main menu after the community update.
void NexMenu::maybeShowCommunityIntro() {
    if (Mod::get()->getSavedValue<bool>("community-intro-seen", false)) return;
    Mod::get()->setSavedValue<bool>("community-intro-seen", true);
    queueInMainThread([] {
        if (auto* p = IntroPopup::create(0, true)) p->show();
    });
}

// ---------------------------------------------------------------- Friends tab

void NexMenu::buildFriends() {
    if (community::state() != community::State::LoggedIn) {
        addText("Friends", 12.f, W / 2.f, 140.f, kit::kText, 1, {.5f, .5f});
        addText("Log in to Geometry Dash to add friends, chat and invite them to rooms.", 7.f, W / 2.f, 122.f, kit::kMuted, 0, {.5f, .5f});
        return;
    }
    if (!g_friendsFeed.loaded && !g_friendsFeed.loading) loadFriends();
    // search people + GD friends
    add(kit::card({170.f, 20.f}, 10.f, kit::rgba(12, 14, 30, 1.f), kit::rgba(kit::kViolet, .45f), .6f), 103.f, kTop - 10.f);
    m_peopleInput = TextInput::create(158.f, "Find people by name...", "chatFont.fnt");
    m_peopleInput->hideBG();
    compat::alignLeft(m_peopleInput);
    m_peopleInput->setCommonFilter(compat::kChatFilter);
    m_peopleInput->setMaxCharCount(20);
    m_peopleInput->setString(m_peopleQuery);
    {
        Ref<NexMenu> self = this;
        m_peopleInput->setEnterCallback([self](std::string const&) {
            queueInMainThread([self] {
                if (self->getParent() && self->m_peopleInput) self->onPeopleSearch(nullptr);
            });
        });
    }
    add(m_peopleInput, 103.f, kTop - 10.f);
    addButton(kit::button(m_peopleQuery.empty() ? "Find" : "Clear", {40.f, 20.f}, kit::Style::Secondary, this, menu_selector(NexMenu::onPeopleSearch), 7.5f),
              214.f, kTop - 10.f);
    addButton(kit::button("GD friends", {80.f, 20.f}, kit::Style::Secondary, this, menu_selector(NexMenu::onImportGdFriends), 7.5f, "players"), 284.f,
              kTop - 10.f);
    const auto& box = community::inbox();
    if (const int unread = community::unreadMessages(); unread > 0) {
        auto* chip = kit::chip(std::to_string(unread) + " unread", kPink, 6.5f);
        add(chip, W - 22.f - chip->getContentSize().width / 2.f, kTop - 10.f);
    }

    // what the list shows
    g_friendEntries.clear();
    if (!m_peopleQuery.empty()) {
        for (auto const& u : g_peopleFeed.items) g_friendEntries.push_back({4, u});
    } else if (!g_friendsFeed.items.empty()) {
        auto const& data = g_friendsFeed.items.front();
        for (auto const& inv : box.invites) g_friendEntries.push_back({0, inv});
        if (auto list = data["incoming"].asArray(); list.isOk()) {
            for (auto const& v : list.unwrap()) g_friendEntries.push_back({1, v});
        }
        if (auto list = data["friends"].asArray(); list.isOk()) {
            for (auto const& v : list.unwrap()) g_friendEntries.push_back({3, v});
        }
        if (auto list = data["gd_friends"].asArray(); list.isOk()) {
            for (auto const& v : list.unwrap()) g_friendEntries.push_back({2, v});
        }
    }
    auto empty = [this](std::string const& s) { addText(s, 8.5f, W / 2.f, 110.f, kit::kMuted, 0, {.5f, .5f}); };
    if (!m_peopleQuery.empty()) {
        if (g_peopleFeed.loading && !g_peopleFeed.loaded) return empty("Searching...");
        if (g_friendEntries.empty()) return empty("Nobody with that name uses NexLevel yet");
    } else {
        if (g_friendsFeed.loading && !g_friendsFeed.loaded) return empty("Loading...");
        if (!g_friendsFeed.error.empty()) return empty(g_friendsFeed.error);
        if (g_friendEntries.empty()) return empty("No friends yet - find people above, or bring your GD friends");
    }

    constexpr std::size_t kPer = 5;
    addPager(g_friendEntries.size(), kPer);
    const std::size_t first = static_cast<std::size_t>(m_communityPage) * kPer;
    std::map<std::int64_t, std::int64_t> unreadBy;
    for (auto const& u : box.unread) unreadBy[num(u, "account_id")] = num(u, "n");
    for (std::size_t i = first; i < g_friendEntries.size() && i < first + kPer; ++i) {
        auto const& e = g_friendEntries[i];
        auto const& v = e.v;
        const float y = 170.f - static_cast<float>(i - first) * 32.f;
        add(kit::card({W - 32.f, 29.f}, 9.f, kit::rgba(30, 34, 66, e.kind == 0 ? 1.f : .85f), kit::rgba(e.kind == 0 ? kPink : kit::kViolet, e.kind == 0 ? .8f : .28f),
                      .6f),
            W / 2.f, y);
        add(playerAvatar(str(v, "username"), v["avatar"], 10.f), 34.f, y);
        auto* name = add(nameRow(str(v, "username"), isDevAccount(v["badges"]), 8.5f, kit::kText, 130.f), 50.f, y + 5.f);
        addButton(hitArea({name->getContentSize().width + 30.f, 26.f}, this, menu_selector(NexMenu::onFriendProfile), static_cast<int>(i)),
                  40.f + name->getContentSize().width / 2.f, y);
        std::string sub;
        ccColor3B subColor = kit::kMuted;
        switch (e.kind) {
            case 0: sub = "invites you to their room" + (str(v, "level").empty() ? std::string() : " - " + str(v, "level")); subColor = kPink; break;
            case 1: sub = "wants to be your friend"; subColor = kit::kTeal; break;
            case 2: sub = "your friend on GD"; break;
            case 3: sub = statusText(v, subColor); break;
            default:
                sub = v["self"].asBool().unwrapOr(false) ? "you" : v["friend"].asBool().unwrapOr(false) ? "friend" : "";
                break;
        }
        if (e.kind == 3) {
            auto* dot = CCDrawNode::create();
            kit::fillCircle(dot, {0.f, 0.f}, 2.4f, kit::rgba(subColor, 1.f));
            add(dot, 53.f, y - 6.f);
        }
        auto* subLabel = addText(sub, 6.f, e.kind == 3 ? 59.f : 50.f, y - 6.f, subColor);
        if (subLabel->getContentSize().width > 190.f) subLabel->setScale(190.f / subLabel->getContentSize().width);
        // buttons, from the right
        auto button = [&](const char* caption, kit::Style style, int action, float x, float w = 52.f) {
            auto* b = kit::button(caption, {w, 18.f}, style, this, menu_selector(NexMenu::onFriendButton), 7.f);
            b->setTag(static_cast<int>(i) * 10 + action);
            addButton(b, x, y);
            return b;
        };
        switch (e.kind) {
            case 0:
                button("Join", kit::Style::Primary, 0, W - 50.f);
                button("Later", kit::Style::Secondary, 1, W - 108.f);
                break;
            case 1:
                button("Accept", kit::Style::Primary, 0, W - 50.f);
                button("Decline", kit::Style::Secondary, 1, W - 108.f);
                break;
            case 2: button("Add", kit::Style::Primary, 0, W - 50.f); break;
            case 3: {
                const auto unread = unreadBy[num(v, "account_id")];
                auto* chat = button(unread > 0 ? ("Chat (" + std::to_string(unread) + ")").c_str() : "Chat", unread > 0 ? kit::Style::Primary : kit::Style::Secondary,
                                    0, W - 50.f);
                (void)chat;
                if (!str(v, "room_code").empty()) button("Join", kit::Style::Primary, 1, W - 108.f);
                break;
            }
            default:
                if (v["self"].asBool().unwrapOr(false) || v["friend"].asBool().unwrapOr(false)) break;
                if (v["requested"].asBool().unwrapOr(false)) button("Sent", kit::Style::Secondary, 9, W - 50.f)->setEnabled(false);
                else button("Add", kit::Style::Primary, 0, W - 50.f);
                break;
        }
    }
}

void NexMenu::onPeopleSearch(CCObject*) {
    const std::string typed = m_peopleInput ? std::string(m_peopleInput->getString()) : "";
    if (!m_peopleQuery.empty() && (typed.empty() || typed == m_peopleQuery)) {  // "Clear"
        m_peopleQuery.clear();
        m_communityPage = 0;
        buildTab();
        return;
    }
    if (typed.size() < 2) {
        toast("Type at least 2 letters", "", ToastKind::Info);
        return;
    }
    m_peopleQuery = typed;
    m_communityPage = 0;
    load(g_peopleFeed, "/v1/users?q=" + [&] {
        std::string enc;
        for (unsigned char c : typed) {
            if (std::isalnum(c)) enc += static_cast<char>(c);
            else {
                char b[4];
                std::snprintf(b, sizeof b, "%%%02X", c);
                enc += b;
            }
        }
        return enc;
    }(), "users");
    buildTab();
}

void NexMenu::onImportGdFriends(CCObject*) {
    if (!communityGate("bring your GD friends")) return;
    GdFriendsImport::start();
}

void NexMenu::onFriendProfile(CCObject* sender) {
    const auto i = static_cast<std::size_t>(static_cast<CCNode*>(sender)->getTag());
    if (i < g_friendEntries.size()) showProfile(num(g_friendEntries[i].v, "account_id"));
}

void NexMenu::onFriendButton(CCObject* sender) {
    const int tag = static_cast<CCNode*>(sender)->getTag();
    const auto i = static_cast<std::size_t>(tag / 10);
    const int action = tag % 10;
    if (i >= g_friendEntries.size()) return;
    const auto e = g_friendEntries[i];
    const auto account = num(e.v, "account_id");
    auto refresh = [] {
        g_friendsFeed.loaded = false;
        loadFriends();
        if (!g_peopleFeed.path.empty()) invalidate(g_peopleFeed);
    };
    auto friendCall = [refresh](const char* method, std::int64_t who, std::string done) {
        community::send(method, "/v1/friends/" + std::to_string(who), matjson::Value::object(), [refresh, done](int status, matjson::Value const& res) {
            if (status != 200) {
                toast("Friends", res["error"].asString().unwrapOr("Try again later"), ToastKind::Error);
                return;
            }
            if (!done.empty()) toast(done, "", ToastKind::Success);
            refresh();
        });
    };
    switch (e.kind) {
        case 0:  // invite
            if (action == 0) {
                if (community::joinFriendRoom(str(e.v, "code"))) {
                    community::dismissInvite(num(e.v, "id"));
                    this->onClose(nullptr);
                }
            } else {
                community::dismissInvite(num(e.v, "id"));
            }
            break;
        case 1: friendCall(action == 0 ? "POST" : "DELETE", account, action == 0 ? "Friend added" : ""); break;
        case 2: friendCall("POST", account, "Friend request sent"); break;
        case 3:
            if (action == 0) openChat(account, str(e.v, "username"), e.v["avatar"]);
            else if (community::joinFriendRoom(str(e.v, "room_code"))) this->onClose(nullptr);
            break;
        default:
            if (action == 0) friendCall("POST", account, "Friend request sent");
            break;
    }
}

void NexMenu::onInviteFriends(CCObject*) {
    if (!communityGate("invite friends")) return;
    if (auto* p = InviteFriendsPopup::create()) p->show();
}

// Tap on an author in Recruit (tag = index) or Showcase (1000 + index): their profile.
void NexMenu::onOpenAuthor(CCObject* sender) {
    const int tag = static_cast<CCNode*>(sender)->getTag();
    auto& feed = tag >= 1000 ? g_showcase : g_recruit;
    const auto i = static_cast<std::size_t>(tag % 1000);
    if (i < feed.items.size()) showProfile(num(feed.items[i], "author"));
}

void NexMenu::onOpenProfileTab(CCObject*) {
    if (m_fromEditor) return;  // the community tabs are in the main menu's NexLevel menu
    m_tab = Tab::Profile;
    m_communityPage = 0;
    community::refreshMe();
    buildTab();
}

void NexMenu::onCommunityFilter(CCObject* sender) {
    const int i = static_cast<CCNode*>(sender)->getTag();
    if (m_tab == Tab::Recruit) m_recruitRole = i;
    else if (m_tab == Tab::Forum) m_forumCategory = i;
    else if (m_tab == Tab::Showcase) m_showcaseSort = i;
    m_communityPage = 0;
    buildTab();
}

void NexMenu::onCommunityPage(CCObject* sender) {
    m_communityPage += static_cast<CCNode*>(sender)->getTag();
    buildTab();
}

void NexMenu::onCommunityRetry(CCObject*) {
    if (community::state() == community::State::Failed) community::autoLogin();
    invalidate(g_recruit);
    invalidate(g_forum);
    invalidate(g_showcase);
}

void NexMenu::onForumSearch(CCObject*) {
    if (!m_searchInput) return;
    m_forumQuery = shorten(std::string(m_searchInput->getString()), 60);
    m_communityPage = 0;
    buildTab();
}

void NexMenu::onForumOpen(CCObject* sender) {
    const auto i = static_cast<std::size_t>(static_cast<CCNode*>(sender)->getTag());
    if (i >= g_forum.items.size()) return;
    if (auto* p = ThreadPopup::create(num(g_forum.items[i], "id"))) p->show();
}

void NexMenu::onRecruitApply(CCObject* sender) {
    const auto i = static_cast<std::size_t>(static_cast<CCNode*>(sender)->getTag());
    if (i >= g_recruit.items.size() || !communityGate("apply")) return;
    const auto id = num(g_recruit.items[i], "id");
    auto* p = FormPopup::create("Apply to " + shorten(str(g_recruit.items[i], "level_name"), 30), "The creator gets a notification",
                                {{"Message (optional)", "Hi! I can do the deco from 40 to 70%...", 300}}, {}, false, "", "Apply",
                                [id](FormPopup* form, auto const& v, auto const&) {
                                    sendForm(form, "POST", "/v1/recruit/" + std::to_string(id) + "/apply", matjson::makeObject({{"message", v[0]}}),
                                             "Applied!", &g_recruit);
                                });
    if (p) p->show();
}

void NexMenu::onRecruitManage(CCObject* sender) {
    const auto i = static_cast<std::size_t>(static_cast<CCNode*>(sender)->getTag());
    if (i >= g_recruit.items.size()) return;
    if (auto* p = ApplicantsPopup::create(num(g_recruit.items[i], "id"), str(g_recruit.items[i], "level_name"))) p->show();
}

void NexMenu::onNewRequest(CCObject*) {
    if (!communityGate("post a request")) return;
    auto* p = FormPopup::create(
        "New request", "The level's picture comes from your editor (open it there once)",
        {{"Level name", "Neon Abyss", 40}, {"Level ID (optional)", "128403551", 10, true}, {"Info", "Extreme Demon - 42% done", 80},
         {"What you need", "Need someone for the drop at 60-85%. Glow + neon style.", 300}},
        {{"decorator", "Decorator", kPink}, {"layout", "Layout builder", kit::kTeal}, {"playtester", "Playtester", kGold}}, true, "Looking for",
        "Post", [](FormPopup* form, auto const& v, auto const& chosen) {
            std::vector<matjson::Value> roles;
            for (auto const& r : chosen) roles.emplace_back(r);
            auto body = matjson::makeObject({{"level_name", v[0]}, {"info", v[2]}, {"description", v[3]}, {"roles", roles}});
            if (auto id = parseId(v[1])) body["level_id"] = id;
            Ref<FormPopup> keep = form;
            withLevelPicture(keep->picture(), [keep, body](std::int64_t picture) mutable {
                if (picture > 0) body["image_id"] = picture;
                sendForm(keep.data(), "POST", "/v1/recruit", body, "Request posted", &g_recruit);
            });
        }, true);
    if (p) p->show();
}

void NexMenu::onNewPost(CCObject*) {
    if (!communityGate("post")) return;
    auto* p = FormPopup::create("New post", "", {{"Title", "How do I make the glow look like Neon Abyss?", 80}, {"Text", "Write your post...", 600}},
                                {{"help", "Help", kit::kTeal}, {"feedback", "Feedback", kGold}, {"showoff", "Showoff", kPink}, {"offtopic", "Off-topic", kGreyChip}},
                                false, "Category", "Post", [](FormPopup* form, auto const& v, auto const& chosen) {
                                    const std::string cat = chosen.empty() ? "help" : *chosen.begin();
                                    sendForm(form, "POST", "/v1/forum", matjson::makeObject({{"category", cat}, {"title", v[0]}, {"body", v[1]}}),
                                             "Posted", &g_forum);
                                });
    if (p) p->show();
}

void NexMenu::onShowWork(CCObject*) {
    if (!communityGate("post in Showcase")) return;
    auto* p = FormPopup::create("Show your work", "The level's picture comes from your editor (open it there once)",
                                {{"Level name", "BloodLimit", 40}, {"Level ID (optional)", "128403551", 10, true}, {"Difficulty", "Hard", 40},
                                 {"Credits", "MrPiatto + spotyguys", 120}},
                                {{"nexlevel", "Made with NexLevel", kit::kTeal}}, true, "Built together in NexLevel rooms?", "Post",
                                [](FormPopup* form, auto const& v, auto const& chosen) {
                                    auto body = matjson::makeObject({{"level_name", v[0]},
                                                                     {"difficulty", v[2]},
                                                                     {"credits", v[3]},
                                                                     {"made_with_nexlevel", chosen.contains("nexlevel")}});
                                    if (auto id = parseId(v[1])) body["level_id"] = id;
                                    Ref<FormPopup> keep = form;
                                    withLevelPicture(keep->picture(), [keep, body](std::int64_t picture) mutable {
                                        if (picture > 0) body["image_id"] = picture;
                                        sendForm(keep.data(), "POST", "/v1/showcase", body, "Posted in Showcase", &g_showcase);
                                    });
                                }, true);
    if (p) p->show();
}

void NexMenu::onShowcaseLike(CCObject* sender) {
    const auto i = static_cast<std::size_t>(static_cast<CCNode*>(sender)->getTag());
    if (i >= g_showcase.items.size() || !communityGate("like")) return;
    const auto id = num(g_showcase.items[i], "id");
    const bool like = !liked().contains(id);
    if (like) liked().insert(id);
    else liked().erase(id);
    saveLiked();
    community::send(like ? "POST" : "DELETE", "/v1/showcase/" + std::to_string(id) + "/like", matjson::Value::object(),
                    [id](int status, matjson::Value const& res) {
                        if (status != 200) return;
                        for (auto& w : g_showcase.items) {
                            if (num(w, "id") == id) w["likes"] = res["likes"].asInt().unwrapOr(0);
                        }
                        community::bump();
                    });
    community::bump();
}

void NexMenu::onShowcaseOpen(CCObject* sender) {
    const auto i = static_cast<std::size_t>(static_cast<CCNode*>(sender)->getTag());
    if (i >= g_showcase.items.size()) return;
    const auto id = num(g_showcase.items[i], "level_id");
    if (id <= 0) {
        toast("No level ID", "This level isn't uploaded yet", ToastKind::Info);
        return;
    }
    // GD's level search with that ID (the menu stays open underneath).
    auto* search = GJSearchObject::create(SearchType::Search, std::to_string(id));
    CCDirector::sharedDirector()->pushScene(CCTransitionFade::create(.5f, LevelBrowserLayer::scene(search)));
}

void NexMenu::onEditProfile(CCObject*) {
    if (!communityGate("edit your profile")) return;
    if (auto* p = EditProfilePopup::create()) p->show();
}

void NexMenu::onSupport(CCObject*) {
    if (auto* p = SupportPopup::create()) p->show();
}

void NexMenu::onAdminNotice(CCObject*) {  // the staff panel
    if (!community::isDev()) return;
    if (auto* p = StaffPopup::create()) p->show();
}

// ---------------------------------------------------------------- GD profile page
// The NexLevel picture (with its frame) in GD's own profile page, in place of the round profile
// icon there (found by its node ID), or next to the name if there is none.
namespace {
std::map<int, matjson::Value> g_gdProfiles;  // account -> NexLevel profile (or null: none)
std::set<int> g_gdProfilesAsked;

CCNode* findPictureNode(CCNode* root, int depth = 0) {
    if (!root || depth > 6) return nullptr;
    std::string id = root->getID();
    for (auto& c : id) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    for (const char* key : {"pfp", "profile-picture", "profile_picture", "profilepicture", "avatar", "profile-icon", "player-picture"}) {
        if (!id.empty() && id.find(key) != std::string::npos) return root;
    }
    if (auto* children = root->getChildren()) {
        for (auto* child : CCArrayExt<CCNode*>(children)) {
            if (auto* found = findPictureNode(child, depth + 1)) return found;
        }
    }
    return nullptr;
}

void logTree(CCNode* node, int depth) {
    if (!node || depth > 4) return;
    log::debug("NexLevel profile page: {}{} id='{}' pos=({:.0f},{:.0f}) size=({:.0f},{:.0f})", std::string(depth * 2, ' '),
               typeid(*node).name(), node->getID(), node->getPositionX(), node->getPositionY(), node->getContentSize().width,
               node->getContentSize().height);
    if (auto* children = node->getChildren()) {
        for (auto* child : CCArrayExt<CCNode*>(children)) logTree(child, depth + 1);
    }
}

void placeOnProfile(Ref<ProfilePage> page, int account) {
    if (!page->getParent()) return;
    auto it = g_gdProfiles.find(account);
    if (it == g_gdProfiles.end() || it->second.isNull()) return;
    auto const& p = it->second;
    const auto avatar = p["avatar"];
    auto* layer = page->m_mainLayer;
    if (!layer || layer->getChildByIDRecursive("nexlevel-profile-picture"_spr)) return;
    auto* target = findPictureNode(layer);
    logTree(layer, 0);  // in the log, to place it better if needed
    CCNode* pic = nullptr;
    if (target && target->getParent()) {
        const CCSize ts = target->getScaledContentSize();
        const float radius = std::max(8.f, std::min(ts.width, ts.height) / 2.f - 3.f);
        pic = framedAvatar(str(p, "username"), str(p, "frame"), radius, avatar);
        pic->setID("nexlevel-profile-picture"_spr);
        target->getParent()->addChild(pic, target->getZOrder() + 1);
        pic->setPosition(target->getPosition() + CCPoint{(.5f - target->getAnchorPoint().x) * ts.width, (.5f - target->getAnchorPoint().y) * ts.height});
        target->setVisible(false);
        return;
    }
    // no picture there: next to the player's name at the top
    pic = framedAvatar(str(p, "username"), str(p, "frame"), 13.f, avatar);
    pic->setID("nexlevel-profile-picture"_spr);
    const auto win = CCDirector::sharedDirector()->getWinSize();
    layer->addChild(pic, 10);
    pic->setPosition({win.width / 2.f - 150.f, win.height / 2.f + 122.f});
}
// Main menu: GD's round profile button (under your name) shows your NexLevel picture and frame.
void placeOnMenuButton(Ref<MenuLayer> menu, int account) {
    if (!menu->getParent()) return;
    auto it = g_gdProfiles.find(account);
    if (it == g_gdProfiles.end() || it->second.isNull()) return;
    auto const& p = it->second;
    const auto avatar = p["avatar"];
    auto* btn = typeinfo_cast<CCMenuItemSpriteExtra*>(menu->getChildByIDRecursive("profile-button"));
    if (!btn) return;
    auto* sprite = typeinfo_cast<CCSprite*>(btn->getNormalImage());
    if (!sprite) return;
    if (auto* old = sprite->getChildByID("nexlevel-menu-picture"_spr)) old->removeFromParent();
    const CCSize size = sprite->getContentSize();
    const float radius = std::max(10.f, std::min(size.width, size.height) / 2.f - 4.f);
    auto* pic = framedAvatar(str(p, "username"), str(p, "frame"), radius, avatar);
    pic->setID("nexlevel-menu-picture"_spr);
    pic->setPosition({size.width / 2.f, size.height / 2.f});
    sprite->setCascadeOpacityEnabled(false);
    sprite->setOpacity(0);  // GD's yellow person, hidden; the button still works the same
    sprite->addChild(pic);
}
} // namespace

void decorateMenuProfileButton(MenuLayer* menu) {
    const int account = GJAccountManager::sharedState()->m_accountID;
    if (account <= 0 || std::string(community::kServerUrl).empty()) return;
    Ref<MenuLayer> ref = menu;
    // asked again each time: a new picture or frame shows up when you come back to the menu
    community::get("/v1/profile/" + std::to_string(account), [ref, account](int status, matjson::Value const& body) {
        if (status == 200) g_gdProfiles[account] = body;
        else if (status == 404) g_gdProfiles[account] = matjson::Value();
        placeOnMenuButton(ref, account);
    });
}

void decorateGdProfile(ProfilePage* page, int account) {
    if (account <= 0 || std::string(community::kServerUrl).empty()) return;
    Ref<ProfilePage> ref = page;
    if (g_gdProfiles.contains(account)) {
        geode::queueInMainThread([ref, account] { placeOnProfile(ref, account); });
        return;
    }
    if (!g_gdProfilesAsked.insert(account).second) return;
    community::get("/v1/profile/" + std::to_string(account), [ref, account](int status, matjson::Value const& body) {
        g_gdProfiles[account] = status == 200 ? body : matjson::Value();
        g_gdProfilesAsked.erase(account);
        placeOnProfile(ref, account);
    });
}

} // namespace nexlevel::mod

class $modify(NLProfileMenuLayer, MenuLayer) {
    bool init() {
        if (!MenuLayer::init()) return false;
        nexlevel::mod::decorateMenuProfileButton(this);
        return true;
    }
};

class $modify(NLProfilePage, ProfilePage) {
    void loadPageFromUserInfo(GJUserScore* score) {
        ProfilePage::loadPageFromUserInfo(score);
        if (score) nexlevel::mod::decorateGdProfile(this, score->m_accountID);
    }
};

