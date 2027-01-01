// The community tabs of the NexLevel menu (main menu only): Recruit, Forum, Showcase, Profile, plus
// the header chip (GD-verified player), the Support popup and the small forms (new request, new post,
// show your work, apply, reply, edit profile, admin notice).
// Data comes from the community server (community_client); lists are cached here and the menu redraws
// when community::dataVersion() changes (see NexMenu::structure).
// Geode: Popup, TextInput, Ref, web::openLinkInBrowser. GD: GJSearchObject, LevelBrowserLayer.
#include "quick_popup.hpp"
#include "nexmenu.hpp"

#include "community_client.hpp"
#include "creators.hpp"
#include "geode_compat.hpp"
#include "intro_anim.hpp"
#include "new_year.hpp"
#include "level_thumbs.hpp"
#include "toast.hpp"
#include "ui_common.hpp"
#include "ui_list.hpp"

#include <nexlevel/core/sync/level_settings.hpp>

#include <Geode/ui/ScrollLayer.hpp>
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
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <functional>
#include <map>
#include <array>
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

const ccColor3B kPink{255, 79, 139};
const ccColor3B kGold{255, 200, 80};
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
    if (role == "verifier" || role == "verifying") return kit::kGood;
    if (role == "effects") return kit::kViolet;
    if (role == "gameplay") return {255, 150, 70};
    return kit::kViolet;
}
std::string roleName(const std::string& role) {
    if (role == "decorator") return "Decorator";
    if (role == "layout") return "Layout builder";
    if (role == "playtester") return "Playtester";
    if (role == "verifier") return "Verifier";
    return role;
}
// A role or category with its icon, on a dark shade of its colour.
CCNode* iconChip(const std::string& caption, const char* icon, ccColor3B c) {
    auto dark = [](int v, int back) { return static_cast<int>(back + (v - back) * .17f); };
    auto* label = kit::text(caption, 5.8f, c, 1);
    const CCSize size{label->getContentSize().width + 17.f, 10.5f};
    auto* node = kit::pill(size, kit::rgba(dark(c.r, 30), dark(c.g, 34), dark(c.b, 66), 1.f), kit::rgba(c, 1.f), .7f);
    if (auto* ic = kit::icon(icon, 6.f, c)) {
        ic->setPosition({7.5f, size.height / 2.f});
        node->addChild(ic, 3);
    }
    label->setAnchorPoint({0.f, .5f});
    label->setPosition({12.f, size.height / 2.f});
    node->addChild(label, 3);
    return node;
}
CCNode* roleChip(const std::string& role) {
    return iconChip(roleName(role), role == "decorator" ? "star" : role == "layout" ? "room" : role == "verifier" ? "check" : "play", roleColor(role));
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
CCNode* categoryChip(const std::string& category) {
    return iconChip(categoryName(category), category == "help" ? "info" : category == "feedback" ? "star" : category == "showoff" ? "eye" : "chat", categoryColor(category));
}
std::set<std::int64_t> g_privatePictures;  // chats, pictures waiting for the staff: never written to disk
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
CCTexture2D* makeTexture(std::vector<std::uint8_t> const& bytes, bool round, CCImage::EImageFormat format = CCImage::kFmtUnKnown) {
    if (bytes.empty()) return nullptr;
    auto* image = new CCImage();
    auto copy = bytes;
    if (!image->initWithImageData(copy.data(), static_cast<int>(copy.size()), format)) {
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
    if (const auto written = std::filesystem::last_write_time(file, ec); !g_privatePictures.contains(id) && !ec && std::filesystem::file_time_type::clock::now() - written < std::chrono::hours(24)) {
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
                    if (!g_privatePictures.contains(id)) {
                        std::error_code err;
                        std::filesystem::create_directories(file.parent_path(), err);
                        std::ofstream(file, std::ios::binary).write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
                    }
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

// Picture of a level: the real one when there is one (taken in its editor).
CCNode* thumbnail(const std::string& name, CCSize size, std::int64_t pictureId = 0, bool loading = false) {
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
        return LivePicture::create(size, thumbnail(name, size, 0, true), real);
    }
    // No picture (or not here yet): a dark box, with a crossed camera when there is none.
    auto* node = kit::card(size, 6.f, kit::rgba(12, 14, 30, 1.f), kit::rgba(kit::kTeal, .4f), .7f);
    const bool label = size.height >= 40.f;
    const CCPoint mid{size.width / 2.f, size.height / 2.f};
    const ccColor3B grey{125, 132, 184};
    if (loading) {
        auto* wait = kit::text("Loading...", 5.6f, grey);
        wait->setPosition(mid);
        node->addChild(wait, 3);
        return node;
    }
    if (auto* camera = kit::icon("nopic", std::min(18.f, size.height * .42f), grey)) {
        camera->setPosition({mid.x, mid.y + (label ? 4.f : 0.f)});
        node->addChild(camera, 3);
    }
    if (label) {
        auto* text = kit::text("No picture", 5.2f, grey);
        text->setPosition({mid.x, mid.y - 11.f});
        node->addChild(text, 3);
    }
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
    node->addChild(label, 3);
    if (selected) {  // a soft light around it
        for (float out : {1.6f, 3.2f}) {
            auto* glow = kit::pill({size.width + out * 2.f, size.height + out * 2.f}, kit::rgba(color, .16f), ccColor4F{0, 0, 0, 0}, 0.f);
            glow->setPosition({size.width / 2.f, size.height / 2.f});
            node->addChild(glow, -1);
        }
    }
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
// Same colour for the same name, for letter pictures.
ccColor3B nameColor(const std::string& name) {
    static const ccColor3B colors[] = {{165, 95, 255}, {40, 130, 255}, {255, 150, 50}, {40, 200, 160}, {255, 79, 139}, {60, 180, 235}, {230, 70, 120}, {120, 110, 255}};
    std::size_t h = 7;
    for (char c : name) h = h * 31 + static_cast<unsigned char>(c);
    return colors[h % 8];
}
// A player's picture: their GD icon (if they chose it) or the first letter of their name.
CCNode* playerAvatar(const std::string& name, matjson::Value const& avatar, float radius, std::optional<ccColor3B> wanted = std::nullopt) {
    const ccColor3B color = wanted ? *wanted : nameColor(name);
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
std::map<int, matjson::Value> g_gdProfiles;  // account -> NexLevel profile (or null: none)
// The logged-in player's current GD icon, as a profile picture.
matjson::Value myGdIcon() {
    auto* gm = GameManager::get();
    return matjson::makeObject({{"type", "icon"},
                                {"icon", static_cast<int>(gm->m_playerFrame.value())},
                                {"c1", static_cast<int>(gm->m_playerColor.value())},
                                {"c2", static_cast<int>(gm->m_playerColor2.value())},
                                {"glow", gm->m_playerGlow ? static_cast<int>(gm->m_playerGlowColor.value()) : -1}});
}

// Frames made of pictures ("2027", "creator"). The layers are 128 points wide, with the player's picture 37.5 points
// in radius in the middle. Lists and other small places only show the ring.
constexpr float kFrameArt = 37.5f;
bool artFrame(const std::string& frame) { return frame == "2027" || frame == "creator"; }
CCSprite* frameLayer(const char* file, CCNode* to, float scale, int z) {
    auto* s = CCSprite::create(file);
    if (!s) return nullptr;
    s->setScale(scale);
    to->addChild(s, z);
    return s;
}
void addFrameArt(CCNode* node, const std::string& frame, float radius) {
    const float k = radius / kFrameArt;
    const bool big = radius >= 11.f;
    if (frame == "2027") {
        if (big) {  // fireworks: each one grows, fades and starts again
            struct Burst {
                float angle, away, size, wait;
                ccColor3B color;
            };
            static const Burst bursts[] = {{2.45f, 51.f, .5f, 0.f, {255, 95, 208}},    {.66f, 51.5f, .58f, 1.1f, {79, 240, 220}},
                                           {3.02f, 52.5f, .34f, 2.f, {255, 210, 74}},   {.1f, 52.5f, .36f, 2.6f, {176, 123, 255}},
                                           {-2.52f, 50.5f, .42f, 1.6f, {79, 240, 220}}, {-.6f, 50.5f, .44f, .5f, {255, 95, 208}},
                                           {1.95f, 53.f, .3f, 2.9f, {176, 123, 255}},   {1.2f, 53.f, .3f, 1.4f, {255, 210, 74}}};
            for (auto const& b : bursts) {
                const float full = b.size * k;
                auto* s = frameLayer("frame_burst.png"_spr, node, full, -1);
                if (!s) break;
                s->setColor(b.color);
                s->setPosition({std::cos(b.angle) * b.away * k, std::sin(b.angle) * b.away * k});
                s->setOpacity(0);
                auto* cycle = CCSequence::create(CCSpawn::create(CCScaleTo::create(0.f, full * .25f), CCFadeTo::create(0.f, 255), nullptr),
                                                 CCEaseOut::create(CCScaleTo::create(1.5f, full), 3.f), CCFadeTo::create(1.1f, 0), CCDelayTime::create(.6f), nullptr);
                s->runAction(CCSequence::create(CCDelayTime::create(b.wait), CCRepeat::create(cycle, 100000), nullptr));
            }
        }
        frameLayer("frame_2027_ring.png"_spr, node, k, 2);
    } else {
        frameLayer("frame_creator_ring.png"_spr, node, k, 2);
        if (auto* holes = frameLayer("frame_creator_holes.png"_spr, node, k, 3)) holes->runAction(CCRepeatForever::create(CCRotateBy::create(24.f, 360.f)));
    }
    if (auto* glint = frameLayer("frame_glint.png"_spr, node, k, 4)) glint->runAction(CCRepeatForever::create(CCRotateBy::create(5.f, 360.f)));
    if (big) frameLayer(frame == "2027" ? "frame_2027_plate.png"_spr : "frame_creator_plate.png"_spr, node, k, 5);
}
// Avatar with the profile frame around it.
CCNode* framedAvatar(const std::string& name, const std::string& frame, float radius, matjson::Value const& avatar = matjson::Value()) {
    auto* node = CCNode::create();
    if (artFrame(frame)) {
        addFrameArt(node, frame, radius);
    } else {
        auto* ring = CCDrawNode::create();
        ccColor3B ringColor{60, 64, 100};
        if (frame == "violet") ringColor = kit::kViolet;
        else if (frame == "neon") ringColor = kit::kTeal;
        kit::fillCircle(ring, {0.f, 0.f}, radius + 3.f, kit::rgba(ringColor, frame == "none" || frame.empty() ? .5f : 1.f));
        if (frame == "neon") kit::fillCircle(ring, {0.f, 0.f}, radius + 1.6f, kit::rgba(kPink, 1.f));
        kit::fillCircle(ring, {0.f, 0.f}, radius + .6f, kit::rgba(16, 18, 38, 1.f));
        node->addChild(ring);
    }
    auto* av = playerAvatar(name, avatar, radius);
    av->setAnchorPoint({.5f, .5f});
    av->setPosition({0.f, 0.f});
    node->addChild(av);
    return node;
}

ccColor3B lighter(ccColor3B c, int by = 80) {
    return {static_cast<GLubyte>(std::min(255, c.r + by)), static_cast<GLubyte>(std::min(255, c.g + by)), static_cast<GLubyte>(std::min(255, c.b + by))};
}
// Like: a real button. Grey until you like it, then pink.
CCMenuItemSpriteExtra* likePill(std::int64_t likes, bool on, CCObject* target, SEL_MenuHandler sel, int tag, float height = 13.f) {
    const float font = height * .5f;
    const ccColor3B text = on ? ccColor3B{255, 255, 255} : ccColor3B{213, 216, 242};
    auto* n = kit::text(std::to_string(likes), font, text, 1);
    const float icon = height * .52f;
    const CCSize size{height * .45f + icon + 3.f + n->getContentSize().width + height * .5f, height};
    auto* node = kit::pill(size, on ? kit::rgba(kPink, 1.f) : kit::rgba(38, 43, 80, 1.f), on ? kit::rgba(255, 169, 200, 1.f) : kit::rgba(106, 111, 156, 1.f), .8f);
    if (auto* heart = kit::icon("heart", icon, text)) {
        heart->setPosition({height * .45f + icon / 2.f, height / 2.f});
        node->addChild(heart, 3);
    }
    n->setAnchorPoint({0.f, .5f});
    n->setPosition({height * .45f + icon + 3.f, height / 2.f});
    node->addChild(n, 3);
    auto* item = CCMenuItemSpriteExtra::create(node, target, sel);
    item->setTag(tag);
    return item;
}

// Opens a level's own page in GD (asks GD's servers for it first).
class LevelOpener : public CCObject, public LevelManagerDelegate {
public:
    static void open(std::int64_t id) {
        if (id <= 0) {
            toast("No level ID", "This level isn't uploaded yet", ToastKind::Info);
            return;
        }
        if (s_busy) return;
        s_busy = true;
        auto* self = new LevelOpener();  // released when GD answers
        self->m_id = id;
        toast("Opening the level...", "", ToastKind::Info);
        auto* glm = GameLevelManager::sharedState();
        glm->m_levelManagerDelegate = self;
        CCDirector::sharedDirector()->getScheduler()->scheduleSelector(schedule_selector(LevelOpener::timeout), self, 15.f, false);
        glm->getOnlineLevels(GJSearchObject::create(SearchType::Search, std::to_string(id)));
    }
    void loadLevelsFinished(CCArray* levels, char const*) override { found(levels); }
    void loadLevelsFinished(CCArray* levels, char const*, int) override { found(levels); }
    void loadLevelsFailed(char const*) override { found(nullptr); }
    void loadLevelsFailed(char const*, int) override { found(nullptr); }
    void setupPageInfo(std::string, char const*) override {}

private:
    inline static bool s_busy = false;
    std::int64_t m_id = 0;
    bool m_done = false;

    void timeout(float) { found(nullptr); }
    void found(CCArray* levels) {
        if (m_done) return;
        m_done = true;
        s_busy = false;
        CCDirector::sharedDirector()->getScheduler()->unscheduleSelector(schedule_selector(LevelOpener::timeout), this);
        auto* glm = GameLevelManager::sharedState();
        if (glm->m_levelManagerDelegate == this) glm->m_levelManagerDelegate = nullptr;
        Ref<GJGameLevel> level;
        if (levels) {
            for (auto* l : CCArrayExt<GJGameLevel*>(levels)) {
                if (l && l->m_levelID.value() == m_id) level = l;
            }
        }
        if (!level) {
            toast("Couldn't open the level", "It isn't on GD's servers, or there's no connection", ToastKind::Error);
        } else if (LevelEditorLayer::get() || PlayLayer::get()) {
            toast("Leave this level first", "", ToastKind::Info);
        } else {
            queueInMainThread([level] { CCDirector::sharedDirector()->pushScene(CCTransitionFade::create(.5f, LevelInfoLayer::scene(level, false))); });
        }
        queueInMainThread([this] { this->release(); });  // the "new" above
    }
};

std::string urlText(const std::string& s) {
    std::string enc;
    for (unsigned char c : s) {
        if (std::isalnum(c)) enc += static_cast<char>(c);
        else {
            char b[4];
            std::snprintf(b, sizeof b, "%%%02X", c);
            enc += b;
        }
    }
    return enc;
}
std::vector<matjson::Value> listOf(matjson::Value const& v, const char* key) {
    if (auto list = v[key].asArray(); list.isOk()) return list.unwrap();
    return {};
}
bool flag(matjson::Value const& v, const char* key) { return v[key].asBool().unwrapOr(false); }
TextInput* lineInput(float width, const std::string& placeholder, int maxLen, const std::string& value, std::function<void()> enter) {
    auto* input = TextInput::create(width, placeholder, "chatFont.fnt");
    input->hideBG();
    compat::alignLeft(input);
    input->setCommonFilter(compat::kChatFilter);
    input->setMaxCharCount(maxLen);
    input->setString(value);
    if (enter) input->setEnterCallback([enter](std::string const&) { queueInMainThread(enter); });
    return input;
}
CCNode* field(CCSize size) { return kit::card(size, 5.f, kit::rgba(12, 14, 30, 1.f), kit::rgba(kit::kViolet, .5f), .6f); }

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
                             bool multi, std::string choiceLabel, std::string sendText, Submit submit, bool withPicture = false, bool staffChecks = false) {
        auto* ret = new FormPopup();
        ret->m_staffChecks = staffChecks;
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
    void again() { m_busy = false; }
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
    bool m_staffChecks = false;  // forum: any picture, not a level's; the staff approves it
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
            if (m_withPicture && !m_staffChecks && m_inputs.empty()) {  // the level's name: look for its picture as it is typed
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
        auto* status = kit::wrappedText(m_staffChecks ? (m_uploaded ? "The staff sees it and approves it before the others" : "Optional - the staff checks it first")
                                        : m_uploaded ? "Your picture" : tex ? "From your editor" : "Open the level in the editor and pause once - or upload a picture",
                                        5.8f, 104.f, m_staffChecks && tex ? kGold : tex ? kit::kGood : kit::kMuted);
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
            auto png = self->m_staffChecks ? shrinkPng(bytes.unwrap(), 640, 640, 380 * 1024) : fitPng(bytes.unwrap(), 480, 270);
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

std::string statusText(matjson::Value const& f, ccColor3B& color);
void openChat(std::int64_t account, std::string const& name, matjson::Value const& avatar);
void loadFriends();
void openTeam(std::int64_t id);

const std::pair<const char*, const char*> kSkillNames[] = {
    {"layout", "Layout"}, {"deco", "Deco"}, {"effects", "Effects"}, {"gameplay", "Gameplay"}, {"playtesting", "Playtesting"}, {"verifying", "Verifying"}};
struct StatInfo {
    const char* key;
    const char* name;
    ccColor3B color;
};
const StatInfo kStats[] = {{"rooms_hosted", "ROOMS HOSTED", kit::kViolet}, {"objects_placed", "OBJECTS PLACED", kit::kTeal},
                           {"collabs", "COLLABS", kGold}, {"likes", "LIKES RECEIVED", kPink}};
// Five pills, `level` of them filled.
CCNode* skillPills(int level, ccColor3B color, float w = 9.f) {
    auto* node = CCNode::create();
    for (int i = 0; i < 5; ++i) {
        auto* p = kit::pill({w, 5.f}, i < level ? kit::rgba(color, 1.f) : kit::rgba(50, 54, 90, 1.f), ccColor4F{0, 0, 0, 0}, 0.f);
        p->setPosition({w / 2.f + static_cast<float>(i) * (w + 2.f), 0.f});
        node->addChild(p);
    }
    return node;
}
std::string monthOf(std::int64_t t) {
    static const char* months[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    const std::time_t tt = static_cast<std::time_t>(t);
    const std::tm* tm = std::localtime(&tt);
    return tm ? std::string(months[tm->tm_mon]) + " " + std::to_string(1900 + tm->tm_year) : std::string();
}

// ---------------------------------------------------------------- dates, pictures in chats and the forum, rules

std::tm localTime(std::int64_t t) {
    const std::time_t tt = static_cast<std::time_t>(t);
    std::tm out{};
    if (const std::tm* tm = std::localtime(&tt)) out = *tm;
    return out;
}
std::string timeOf(std::int64_t t) {
    const auto tm = localTime(t);
    char b[8];
    std::snprintf(b, sizeof b, "%02d:%02d", tm.tm_hour, tm.tm_min);
    return b;
}
// "Today", "Yesterday", "Tuesday, 22 December" (and the year when it isn't this one).
std::string dayOf(std::int64_t t) {
    static const char* days[] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};
    static const char* months[] = {"January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December"};
    const auto now = static_cast<std::int64_t>(std::time(nullptr));
    const auto a = localTime(t), today = localTime(now);
    auto same = [](std::tm const& x, std::tm const& y) { return x.tm_year == y.tm_year && x.tm_yday == y.tm_yday; };
    if (same(a, today)) return "Today";
    // yesterday's noon, so a change of the clocks can't skip a day
    if (same(a, localTime(now - (today.tm_hour + 12) * 3600))) return "Yesterday";
    std::string s = std::string(days[a.tm_wday]) + ", " + std::to_string(a.tm_mday) + " " + months[a.tm_mon];
    if (a.tm_year != today.tm_year) s += " " + std::to_string(1900 + a.tm_year);
    return s;
}
std::string dateTime(std::int64_t t) { return dayOf(t) + ", " + timeOf(t); }

// A sent picture as the server describes it: {id (only if I can open it), status, w, h}.
bool hasPicture(matjson::Value const& image) { return image.isObject(); }
CCSize pictureSize(matjson::Value const& image, float maxW, float maxH) {
    const float w = std::max<float>(1.f, static_cast<float>(num(image, "w"))), h = std::max<float>(1.f, static_cast<float>(num(image, "h")));
    const float k = std::min(maxW / w, maxH / h);
    return {std::max(24.f, w * k), std::max(18.f, h * k)};
}
// The picture (yours also while it waits), or a card that says it's waiting / removed.
CCNode* pictureNode(matjson::Value const& image, CCSize size) {
    const auto id = num(image, "id");
    const auto status = str(image, "status");
    auto* node = CCNode::create();
    node->setContentSize(size);
    node->setAnchorPoint({.5f, .5f});
    const CCPoint mid{size.width / 2.f, size.height / 2.f};
    auto say = [&](const char* icon, const char* text, ccColor3B color) {
        const bool tall = size.height > 24.f;
        auto* l = kit::text(text, 5.6f, color, 1);
        const float room = size.width - (tall ? 8.f : 18.f);
        if (l->getContentSize().width > room) l->setScale(room / l->getContentSize().width);
        l->setPosition({mid.x + (tall ? 0.f : 5.f), mid.y - (tall ? 6.f : 0.f)});
        node->addChild(l, 3);
        if (auto* ic = kit::icon(icon, 8.f, color)) {
            ic->setPosition(tall ? CCPoint{mid.x, mid.y + 6.f} : CCPoint{8.f, mid.y});
            node->addChild(ic, 3);
        }
    };
    auto cardOf = [&](ccColor3B edge) {
        auto* c = kit::card(size, 5.f, kit::rgba(30, 34, 66, 1.f), kit::rgba(edge, 1.f), .6f);
        c->setPosition(mid);
        node->addChild(c);
    };
    if (id > 0) {
        g_privatePictures.insert(id);
        auto* pic = thumbnail("", size, id);
        pic->setPosition(mid);
        node->addChild(pic);
        if (status == "pending") {
            auto* shade = CCDrawNode::create();
            auto pts = kit::roundedRectPoints(size.width, size.height, 5.f);
            shade->drawPolygon(pts.data(), static_cast<unsigned int>(pts.size()), kit::rgba(12, 14, 30, .72f), 0.f, ccColor4F{0, 0, 0, 0});
            node->addChild(shade, 2);
            say("history", "Waiting for the staff", kGold);
        }
    } else if (status == "pending") {
        cardOf(kGold);
        say("lock", "Picture waiting for the staff", kGold);
    } else {
        cardOf(kit::kViolet);
        say("close", "Picture removed", kit::kMuted);
    }
    return node;
}

// A picture as big as it fits (tap one in a chat or a post).
class PicturePopup : public geode::Popup {
public:
    static void open(matjson::Value const& image, bool canReport) {
        if (num(image, "id") <= 0) return;
        auto* ret = new PicturePopup();
        ret->m_image = image;
        ret->m_canReport = canReport;
        if (ret->init()) {
            ret->autorelease();
            ret->show();
        } else {
            delete ret;
        }
    }

private:
    matjson::Value m_image;
    bool m_canReport = false;

    bool init() override {
        const CCSize pic = pictureSize(m_image, 440.f, 240.f);
        const float w = std::max(200.f, pic.width + 20.f), h = pic.height + 44.f;
        if (!Popup::init(w, h, "square02b_001.png", {0, 0, 80, 80})) return false;
        m_bgSprite->setVisible(false);
        if (m_closeBtn) m_closeBtn->setVisible(false);
        auto* panel = kit::card({w, h}, 14.f, kit::rgba(16, 18, 38, .98f), kit::rgba(kit::kViolet, 1.f), 1.f);
        m_mainLayer->addChildAtPosition(panel, Anchor::Center);
        panel->setZOrder(-10);
        m_mainLayer->addChildAtPosition(pictureNode(m_image, pic), Anchor::Bottom, {0.f, 10.f + pic.height / 2.f});
        m_buttonMenu->addChildAtPosition(kit::button("", {20.f, 16.f}, kit::Style::Secondary, this, menu_selector(PicturePopup::onDone), 8.f, "close"), Anchor::TopRight,
                                         {-21.f, -17.f});
        if (m_canReport) {
            m_buttonMenu->addChildAtPosition(kit::button("Report", {44.f, 16.f}, kit::Style::Ghost, this, menu_selector(PicturePopup::onReport), 6.5f), Anchor::TopRight,
                                             {-58.f, -17.f});
        }
        return true;
    }
    void onReport(CCObject*) {
        const auto id = num(m_image, "id");
        ui::quickPopup("Report this picture?", "The NexLevel staff will look at it again.", "Cancel", "Report", [id](FLAlertLayer*, bool yes) {
            if (!yes) return;
            community::send("POST", "/v1/report", matjson::makeObject({{"kind", "image"}, {"target", id}, {"reason", ""}}), [](int status, matjson::Value const& res) {
                if (status == 200) toast("Reported", "Thanks - we'll take a look", ToastKind::Success);
                else toast("Couldn't report", res["error"].asString().unwrapOr("Try again later"), ToastKind::Error);
            });
        });
    }
    void onDone(CCObject*) { this->onClose(nullptr); }
};

// "Send this picture?": shows it and says clearly that the staff will see it.
class SendPicturePopup : public geode::Popup {
public:
    static void ask(std::vector<std::uint8_t> png, std::string who, std::function<void()> yes) {
        auto* ret = new SendPicturePopup();
        ret->m_png = std::move(png);
        ret->m_who = std::move(who);
        ret->m_yes = std::move(yes);
        if (ret->init()) {
            ret->autorelease();
            ret->show();
        } else {
            delete ret;
        }
    }

private:
    static constexpr float kW = 320.f, kH = 232.f;
    std::vector<std::uint8_t> m_png;
    std::string m_who;
    std::function<void()> m_yes;

    bool init() override {
        if (!Popup::init(kW, kH, "square02b_001.png", {0, 0, 80, 80})) return false;
        m_bgSprite->setVisible(false);
        if (m_closeBtn) m_closeBtn->setVisible(false);
        auto* panel = kit::card({kW, kH}, 14.f, kit::rgba(16, 18, 38, .98f), kit::rgba(kit::kViolet, 1.f), 1.f);
        m_mainLayer->addChildAtPosition(panel, Anchor::Center);
        panel->setZOrder(-10);
        m_mainLayer->addChildAtPosition(kit::text("Send this picture?", 12.f, kit::kText, 1), Anchor::Top, {0.f, -20.f});
        if (auto* tex = makeTexture(m_png, false)) {
            auto* pic = CCSprite::createWithTexture(tex);
            const CCSize s = pic->getContentSize();
            if (s.width > 0.f && s.height > 0.f) pic->setScale(std::min(200.f / s.width, 92.f / s.height));
            m_mainLayer->addChildAtPosition(pic, Anchor::Top, {0.f, -82.f});
        }
        m_mainLayer->addChildAtPosition(kit::card({kW - 28.f, 54.f}, 7.f, kit::rgba(60, 46, 10, 1.f), kit::rgba(kGold, 1.f), .7f), Anchor::Bottom, {0.f, 71.f});
        if (auto* warn = kit::icon("warning", 17.f, kGold)) m_mainLayer->addChildAtPosition(warn, Anchor::BottomLeft, {32.f, 71.f});
        auto* title = kit::text("The NexLevel staff will see this picture", 7.6f, kGold, 1);
        title->setAnchorPoint({0.f, .5f});
        m_mainLayer->addChildAtPosition(title, Anchor::BottomLeft, {48.f, 89.f});
        auto* why = kit::wrappedText("Someone from the staff opens it and approves it before " + m_who + " can see it. Don't send photos of people or private information.", 6.5f,
                                     kW - 76.f, {255, 226, 160});
        why->setAnchorPoint({0.f, 1.f});
        m_mainLayer->addChildAtPosition(why, Anchor::BottomLeft, {48.f, 82.f});
        m_buttonMenu->addChildAtPosition(kit::button("Cancel", {130.f, 21.f}, kit::Style::Secondary, this, menu_selector(SendPicturePopup::onDone), 8.f), Anchor::Bottom,
                                         {-69.f, 23.f});
        m_buttonMenu->addChildAtPosition(kit::button("Send to the staff", {130.f, 21.f}, kit::Style::Primary, this, menu_selector(SendPicturePopup::onYes), 8.f),
                                         Anchor::Bottom, {69.f, 23.f});
        return true;
    }
    void onYes(CCObject*) {
        auto yes = std::exchange(m_yes, nullptr);
        this->onClose(nullptr);
        if (yes) yes();
    }
    void onDone(CCObject*) { this->onClose(nullptr); }
};

// Uploads a picture for a chat ("dm", "team") or the forum; `then` gets its id to send with the text.
void uploadPicture(std::vector<std::uint8_t> const& png, const char* where, std::function<void(std::int64_t)> then, std::function<void()> failed = nullptr) {
    auto text = utils::base64::encode(std::span<const std::uint8_t>(png.data(), png.size()), utils::base64::Base64Variant::Normal);
    community::send("POST", "/v1/attachment", matjson::makeObject({{"png", text}, {"for", where}}), [then, failed](int status, matjson::Value const& res) {
        if (status == 200) {
            then(num(res, "id"));
            return;
        }
        toast("Couldn't send the picture", status == 0 ? "Can't reach the community server" : res["error"].asString().unwrapOr("Try again later"), ToastKind::Error);
        if (failed) failed();
    });
}
// Choose a file -> "the staff will see it" -> upload -> then(id).
void sendPicture(const char* where, std::string who, std::function<void(std::int64_t)> then) {
    static std::optional<arc::TaskHandle<void>> pick;
    utils::file::FilePickOptions opts;
    opts.filters.push_back({"Images", {"*.png", "*.jpg", "*.jpeg"}});
    const std::string place = where;
    pick = geode::async::spawn(utils::file::pick(utils::file::PickMode::OpenFile, opts), [place, who, then](utils::file::PickResult res) {
        if (res.isErr()) return;
        auto path = std::move(res).unwrap();
        if (!path) return;
        auto bytes = utils::file::readBinary(*path);
        auto png = bytes.isOk() ? shrinkPng(bytes.unwrap(), 640, 640, 380 * 1024) : std::vector<std::uint8_t>{};
        if (png.empty()) {
            toast("Couldn't use this picture", "Try a PNG or JPG", ToastKind::Error);
            return;
        }
        SendPicturePopup::ask(png, who, [png, place, then] {
            toast("Sending the picture...", "", ToastKind::Info);
            uploadPicture(png, place.c_str(), then);
        });
    });
}

// The community rules (text from the server): read once before the first post, then whenever you want.
class RulesPopup : public geode::Popup {
public:
    static void open() {
        static bool shown = false;
        if (shown) return;  // two requests refused at once: one popup
        auto* ret = new RulesPopup();
        if (ret->init()) {
            ret->autorelease();
            ret->m_shown = &shown;
            shown = true;
            ret->show();
        } else {
            delete ret;
        }
    }

private:
    static constexpr float kW = 460.f, kH = 290.f;
    bool* m_shown = nullptr;
    matjson::Value m_rules;
    int m_status = 0;
    std::vector<CCNode*> m_dyn;

    static bool accepted() { return !community::me()["rules_accepted"].isBool() || flag(community::me(), "rules_accepted"); }
    bool init() override {
        if (!Popup::init(kW, kH, "square02b_001.png", {0, 0, 80, 80})) return false;
        m_bgSprite->setVisible(false);
        if (m_closeBtn) m_closeBtn->setVisible(false);
        auto* panel = kit::card({kW, kH}, 14.f, kit::rgba(16, 18, 38, .98f), kit::rgba(kit::kViolet, 1.f), 1.f);
        m_mainLayer->addChildAtPosition(panel, Anchor::Center);
        panel->setZOrder(-10);
        if (auto* ic = kit::icon("crown", 15.f, kit::kViolet)) m_mainLayer->addChildAtPosition(ic, Anchor::TopLeft, {25.f, -23.f});
        auto left = [this](const char* s, float size, ccColor3B c, int weight, float y) {
            auto* l = kit::text(s, size, c, weight);
            l->setAnchorPoint({0.f, .5f});
            m_mainLayer->addChildAtPosition(l, Anchor::TopLeft, {40.f, y});
        };
        left("Community rules", 12.f, kit::kText, 1, -18.f);
        left("For the forum, Recruit, Showcase, teams, chats and rooms", 6.5f, kit::kMuted, 0, -31.f);
        Ref<RulesPopup> self = this;
        community::get("/v1/rules", [self](int status, matjson::Value const& body) {
            self->m_status = status == 0 ? -1 : status;
            self->m_rules = body;
            self->fill();
        });
        fill();
        return true;
    }
    void onExit() override {
        if (m_shown) *m_shown = false;
        Popup::onExit();
    }
    void put(CCNode* n, CCPoint at, bool button = false) {
        if (button) m_buttonMenu->addChildAtPosition(n, Anchor::BottomLeft, at);
        else m_mainLayer->addChildAtPosition(n, Anchor::BottomLeft, at);
        m_dyn.push_back(n);
    }
    void fill() {
        for (auto* n : m_dyn) n->removeFromParent();
        m_dyn.clear();
        const bool ask = m_status == 200 && community::state() == community::State::LoggedIn && !accepted();
        if (ask) {
            put(kit::button("Not now", {78.f, 20.f}, kit::Style::Secondary, this, menu_selector(RulesPopup::onDone), 8.f), {kW - 147.f, 22.f}, true);
            put(kit::button("I accept", {86.f, 20.f}, kit::Style::Primary, this, menu_selector(RulesPopup::onAccept), 8.f, "check"), {kW - 57.f, 22.f}, true);
        } else {
            put(kit::button("Close", {86.f, 20.f}, kit::Style::Primary, this, menu_selector(RulesPopup::onDone), 8.f), {kW - 57.f, 22.f}, true);
        }
        auto* note = kit::text(ask ? "Accept them to post and write. You can read them again any time." : "Breaking them means a warning, a mute or a ban.", 6.5f, kit::kMuted);
        note->setAnchorPoint({0.f, .5f});
        put(note, {16.f, 22.f});
        if (m_status != 200) {
            put(kit::text(m_status == 0 ? "Loading..." : "Can't reach the community server", 8.f, kit::kMuted), {kW / 2.f, kH / 2.f});
            return;
        }
        auto* list = ScrollList::create({kW - 28.f, 202.f});
        put(list, {15.f, 42.f});
        const float w = list->rowWidth();
        const ccColor3B colors[] = {kit::kViolet, kit::kTeal, kPink, kGold};
        int n = 0;
        for (auto const& rule : listOf(m_rules, "rules")) {
            auto* body = kit::wrappedText(str(rule, "text"), 6.6f, w - 44.f, {195, 200, 228});
            const float h = body->getContentSize().height + 20.f;
            auto r = list->row(h);
            r.put(kit::card({w, h}, 7.f, kit::rgba(30, 34, 66, 1.f), kit::rgba(kit::kViolet, .3f), .6f), w / 2.f, h / 2.f);
            r.text(std::to_string(n + 1), 10.f, 16.f, h / 2.f, colors[n % 4], 1, 0.f, {.5f, .5f});
            r.text(str(rule, "title"), 7.8f, 32.f, h - 9.f, kit::kText, 1, w - 44.f);
            body->setAnchorPoint({0.f, 1.f});
            r.put(body, 32.f, h - 15.f);
            ++n;
        }
        list->finish();
    }
    void onAccept(CCObject*) {
        Ref<RulesPopup> self = this;
        community::send("POST", "/v1/me/rules", matjson::makeObject({{"version", num(m_rules, "version")}}), [self](int status, matjson::Value const& res) {
            if (status != 200) {
                toast("Rules", res["error"].asString().unwrapOr("Try again later"), ToastKind::Error);
                return;
            }
            toast("Thanks!", "You can post and write now", ToastKind::Success);
            community::refreshMe();
            self->onClose(nullptr);
        });
    }
    void onDone(CCObject*) { this->onClose(nullptr); }
};

// Someone's NexLevel profile (tap their name or picture): a page of its own.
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
    static constexpr float kW = 460.f, kH = 290.f;
    std::int64_t m_account = 0;
    std::vector<CCNode*> m_dyn;
    int m_status = 0;
    matjson::Value m_p;
    std::vector<matjson::Value> m_works;

    bool init() override {
        if (!Popup::init(kW, kH, "square02b_001.png", {0, 0, 80, 80})) return false;
        m_bgSprite->setVisible(false);
        if (m_closeBtn) m_closeBtn->setVisible(false);
        auto* panel = kit::card({kW, kH}, 14.f, kit::rgba(16, 18, 38, .98f), kit::rgba(kit::kViolet, .8f), 1.f);
        m_mainLayer->addChildAtPosition(panel, Anchor::Center);
        panel->setZOrder(-10);
        if (auto* banner = kit::picture("banner.png", kW - 2.f)) {
            banner->setAnchorPoint({.5f, 1.f});
            m_mainLayer->addChildAtPosition(banner, Anchor::Top, {0.f, -1.f});
            banner->setZOrder(-5);
        }
        m_buttonMenu->addChildAtPosition(kit::button("", {20.f, 16.f}, kit::Style::Secondary, this, menu_selector(ProfileViewPopup::onDone), 8.f, "close"),
                                         Anchor::TopRight, {-20.f, -15.f});
        load();
        fill();
        return true;
    }
    void load() {
        Ref<ProfileViewPopup> self = this;
        community::get("/v1/profile/" + std::to_string(m_account), [self](int status, matjson::Value const& body) {
            self->m_status = status == 0 ? -1 : status;
            self->m_p = body;
            self->fill();
        });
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
    void box(CCSize size, CCPoint at) { put(kit::card(size, 7.5f, kit::rgba(30, 34, 66, 1.f), kit::rgba(kit::kViolet, .3f), .6f), at); }
    void fill() {
        for (auto* n : m_dyn) n->removeFromParent();
        m_dyn.clear();
        if (m_status != 200) {
            label(m_status == 0 ? "Loading..." : m_status < 0 ? "Can't reach the community server" : "This player isn't on NexLevel yet", 9.f,
                  {kW / 2.f, 110.f}, kit::kMuted, 0, {.5f, .5f});
            return;
        }
        auto const& p = m_p;
        const std::string name = str(p, "username");
        put(framedAvatar(name, str(p, "frame"), artFrame(str(p, "frame")) ? 21.f : 25.f, p["avatar"]), {46.f, 232.f});
        auto* row = nameRow(name, isDevAccount(p["badges"]), 12.f, kit::kText, 105.f);
        put(row, {84.f, 214.f});
        for (auto const& b : strings(p["badges"])) {
            if (b != "staff") continue;
            auto* c = kit::chip("STAFF", kit::kTeal, 5.f);
            put(c, {88.f + row->getContentSize().width + c->getContentSize().width / 2.f, 214.f});
        }
        if (p["status"].isString()) {  // friends only
            ccColor3B c = kit::kMuted;
            const auto s = statusText(p, c);
            auto* dot = CCDrawNode::create();
            kit::fillCircle(dot, {0.f, 0.f}, 2.f, kit::rgba(c, 1.f));
            put(dot, {87.f, 202.f});
            auto* l = label(s, 6.5f, {92.f, 202.f}, c);
            if (l->getContentSize().width > 130.f) l->setScale(130.f / l->getContentSize().width);
        } else {
            label("GD account verified", 6.5f, {84.f, 202.f}, kit::kMuted);
        }
        // buttons
        const bool self = community::accountId() != 0 && static_cast<std::int64_t>(community::accountId()) == m_account;
        float x = kW - 12.f;
        auto button = [&](const char* s, float w, kit::Style st, SEL_MenuHandler sel, const char* icon = nullptr) {
            auto* b = kit::button(s, {w, 15.f}, st, this, sel, 6.8f, icon);
            put(b, {x - w / 2.f, 211.f}, true);
            x -= w + 4.f;
            return b;
        };
        if (!self && community::accountId() != 0) button("Report", 38.f, kit::Style::Ghost, menu_selector(ProfileViewPopup::onReport));
        button("GD profile", 50.f, kit::Style::Secondary, menu_selector(ProfileViewPopup::onGdProfile));
        if (!self && community::accountId() != 0) {
            const bool friends = flag(p, "friend");
            if (friends) {
                button("Friends", 54.f, kit::Style::Secondary, menu_selector(ProfileViewPopup::onFriend), "check");
                button("Message", 60.f, kit::Style::Primary, menu_selector(ProfileViewPopup::onMessage), "chat");
            } else if (flag(p, "requested")) {
                button("Requested", 54.f, kit::Style::Ghost, menu_selector(ProfileViewPopup::onFriend))->setEnabled(false);
            } else {
                button("Add friend", 60.f, kit::Style::Primary, menu_selector(ProfileViewPopup::onFriend), "players");
            }
        }
        // stats
        for (int i = 0; i < 4; ++i) {
            const float cx = 65.f + static_cast<float>(i) * 110.f;
            box({104.f, 36.f}, {cx, 171.f});
            label(grouped(p["stats"][kStats[i].key].asInt().unwrapOr(0)), 13.f, {cx, 176.f}, kStats[i].color, 1, {.5f, .5f});
            label(kStats[i].name, 5.f, {cx, 161.f}, kit::kMuted, 1, {.5f, .5f});
        }
        // looking for, skills
        box({130.f, 134.f}, {78.f, 79.f});
        label("LOOKING FOR", 5.6f, {22.f, 136.f}, kit::kMuted, 1);
        static const std::map<std::string, std::string> looking{
            {"building", "Building"}, {"deco", "Deco"}, {"layout", "Layout"}, {"playtesting", "Playtesting"}, {"verifying", "Verifying"}, {"nothing", "Nothing now"}};
        const auto lf = str(p, "looking_for");
        auto it = looking.find(lf);
        auto* lchip = kit::chip(it != looking.end() ? it->second : "Nothing now", lf == "nothing" || lf.empty() ? kGreyChip : kit::kViolet, 6.f);
        put(lchip, {22.f + lchip->getContentSize().width / 2.f, 124.f});
        label("GOOD AT", 5.6f, {22.f, 106.f}, kit::kMuted, 1);
        float y = 94.f;
        for (auto [key, nice] : kSkillNames) {
            const int v = static_cast<int>(p["skills"][key].asInt().unwrapOr(0));
            if (v <= 0) continue;
            label(nice, 6.8f, {22.f, y});
            put(skillPills(v, roleColor(key)), {76.f, y});
            y -= 12.f;
        }
        if (y > 93.f) label("No skills added yet", 6.5f, {22.f, y}, kit::kMuted);
        if (const auto since = num(p, "since"); since > 0) label("On NexLevel since " + monthOf(since), 5.8f, {22.f, 22.f}, kit::kMuted);
        // about, work
        box({298.f, 52.f}, {298.f, 120.f});
        label("ABOUT", 5.6f, {157.f, 138.f}, kit::kMuted, 1);
        const auto about = str(p, "about");
        auto* text = kit::wrappedText(about.empty() ? "Nothing written yet." : about, 6.6f, 282.f, about.empty() ? kit::kMuted : kit::kText);
        text->setAnchorPoint({0.f, 1.f});
        if (text->getContentSize().height > 34.f) text->setScale(34.f / text->getContentSize().height);
        put(text, {157.f, 132.f});
        box({298.f, 76.f}, {298.f, 50.f});
        label("WORK", 5.6f, {157.f, 81.f}, kit::kMuted, 1);
        m_works = listOf(p, "works");
        if (m_works.empty()) label("Nothing in Showcase yet", 7.f, {298.f, 48.f}, kit::kMuted, 0, {.5f, .5f});
        for (std::size_t i = 0; i < m_works.size() && i < 3; ++i) {
            const float cx = 203.f + static_cast<float>(i) * 95.f;
            put(thumbnail(str(m_works[i], "level_name"), {90.f, 40.f}, num(m_works[i], "image_id")), {cx, 53.f});
            auto* t = label(shorten(str(m_works[i], "level_name"), 26), 6.6f, {cx - 44.f, 24.f}, kit::kText, 1);
            const bool up = num(m_works[i], "level_id") > 0;
            const float room = up ? 58.f : 88.f;
            if (t->getContentSize().width > room) t->setScale(room / t->getContentSize().width);
            if (up) {
                auto* play = kit::button("Play", {28.f, 11.f}, kit::Style::Good, this, menu_selector(ProfileViewPopup::onPlay), 5.6f, "play");
                play->setTag(static_cast<int>(i));
                put(play, {cx + 30.f, 24.f}, true);
            }
        }
    }
    void onPlay(CCObject* s) {
        const auto i = static_cast<std::size_t>(static_cast<CCNode*>(s)->getTag());
        if (i < m_works.size()) LevelOpener::open(num(m_works[i], "level_id"));
    }
    void onMessage(CCObject*) { openChat(m_account, str(m_p, "username"), m_p["avatar"]); }
    void friendCall(const char* method) {
        Ref<ProfileViewPopup> self = this;
        community::send(method, "/v1/friends/" + std::to_string(m_account), matjson::Value::object(), [self](int status, matjson::Value const& res) {
            if (status != 200) toast("Friends", res["error"].asString().unwrapOr("Try again later"), ToastKind::Error);
            else if (str(res, "status") == "requested") toast("Friend request sent", "", ToastKind::Success);
            loadFriends();
            self->load();
        });
    }
    void onFriend(CCObject*) {
        if (!flag(m_p, "friend")) {
            friendCall("POST");
            return;
        }
        Ref<ProfileViewPopup> self = this;
        ui::quickPopup("Remove friend?", str(m_p, "username") + " won't see your status, invite you or write to you anymore.", "Cancel", "Remove",
                                [self](FLAlertLayer*, bool yes) {
                                    if (yes) self->friendCall("DELETE");
                                });
    }
    void onGdProfile(CCObject*) {
        if (auto* page = ProfilePage::create(static_cast<int>(m_account), static_cast<std::int64_t>(community::accountId()) == m_account)) page->show();
    }
    void onReport(CCObject*) {
        const auto id = m_account;
        ui::quickPopup("Report this profile?", "For a bad picture or text. The NexLevel staff will look at it.", "Cancel", "Report",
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
    static constexpr float kW = 460.f, kH = 290.f;
    std::int64_t m_id = 0;
    std::vector<CCNode*> m_dyn;
    TextInput* m_reply = nullptr;
    bool m_busy = false;
    int m_status = 0;  // 0 loading, 200 ok, other: error
    matjson::Value m_post;
    std::vector<matjson::Value> m_replies;
    std::set<std::int64_t> m_liked;
    float m_scrollAt = 0.f;
    bool m_toEnd = false;  // after your own reply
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
        m_buttonMenu->addChildAtPosition(kit::button("Picture", {52.f, 20.f}, kit::Style::Secondary, this, menu_selector(ThreadPopup::onAttach), 6.8f, "eye"),
                                         Anchor::BottomRight, {-112.f, 20.f});
        m_mainLayer->addChildAtPosition(field({kW - 162.f, 20.f}), Anchor::BottomLeft, {16.f + (kW - 162.f) / 2.f, 20.f});
        m_reply = TextInput::create(kW - 174.f, community::state() == community::State::LoggedIn ? "Write a reply..." : "Log in to GD to reply",
                                    "chatFont.fnt");
        m_reply->hideBG();
        compat::alignLeft(m_reply);
        m_reply->setCommonFilter(compat::kChatFilter);
        m_reply->setMaxCharCount(600);
        {
            Ref<ThreadPopup> self = this;
            m_reply->setEnterCallback([self](std::string const&) { queueInMainThread([self] { self->onSend(nullptr); }); });
        }
        m_mainLayer->addChildAtPosition(m_reply, Anchor::BottomLeft, {16.f + (kW - 162.f) / 2.f, 20.f});
        m_buttonMenu->addChildAtPosition(kit::button("Send", {62.f, 20.f}, kit::Style::Primary, this, menu_selector(ThreadPopup::onSend), 8.2f),
                                         Anchor::BottomRight, {-47.f, 20.f});
        m_buttonMenu->addChildAtPosition(kit::button("", {20.f, 16.f}, kit::Style::Secondary, this, menu_selector(ThreadPopup::onDone), 8.f, "close"),
                                         Anchor::TopRight, {-26.f, -20.f});
        m_buttonMenu->addChildAtPosition(kit::button("Back", {42.f, 16.f}, kit::Style::Secondary, this, menu_selector(ThreadPopup::onDone), 7.f), Anchor::TopLeft, {37.f, -20.f});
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
    const matjson::Value* find(std::int64_t replyId) const {
        for (auto const& r : m_replies) {
            if (replyId > 0 && num(r, "id") == replyId) return &r;
        }
        return nullptr;
    }
    void fill() {
        for (auto* n : m_dyn) n->removeFromParent();
        m_dyn.clear();
        if (m_status != 200) {
            label(m_status == 0 ? "Loading..." : "This post isn't available", 9.f, {kW / 2.f, kH / 2.f}, kit::kMuted, 0, 0.f, {.5f, .5f});
            return;
        }
        auto* chip = categoryChip(str(m_post, "category"));
        put(chip, {68.f + chip->getContentSize().width / 2.f, kH - 20.f});
        put(kit::button("Report", {46.f, 16.f}, kit::Style::Secondary, this, menu_selector(ThreadPopup::onReport), 6.8f), {kW - 66.f, kH - 20.f}, true);

        const bool answering = m_replyTo > 0;
        const float bottom = answering ? 48.f : 38.f;
        auto* list = ScrollList::create({kW - 28.f, kH - 36.f - bottom}, &m_scrollAt);
        put(list, {15.f, bottom});
        const float w = list->rowWidth();
        float total = 0.f;
        const ccColor3B grey{213, 217, 242};

        // the post
        {
            auto const& image = m_post["image"];
            const bool pic = hasPicture(image), open = num(image, "id") > 0;
            const CCSize ps = !pic ? CCSize{0.f, 0.f} : open ? pictureSize(image, 134.f, 76.f) : CCSize{120.f, 34.f};
            const float tw = w - 20.f - (pic ? ps.width + 10.f : 0.f);
            auto* body = kit::wrappedText(str(m_post, "body"), 6.8f, tw, grey);
            const float bh = str(m_post, "body").empty() ? 0.f : body->getContentSize().height;
            const float h = std::max(50.f + bh + 24.f, pic ? ps.height + 16.f : 0.f);
            auto row = list->row(h, 6.f);
            total += h + 6.f;
            row.put(kit::card({w, h}, 10.f, kit::rgba(30, 34, 66, 1.f), kit::rgba(kit::kViolet, .3f), .6f), w / 2.f, h / 2.f);
            auto* face = playerAvatar(str(m_post, "author_name"), m_post["author_avatar"], 9.5f);
            face->setAnchorPoint({.5f, .5f});
            row.put(face, 19.f, h - 17.f);
            auto* who = nameRow(str(m_post, "author_name"), isDevAccount(m_post["author_badges"]), 7.4f, kit::kText, 140.f);
            row.put(who, 33.f, h - 12.5f);
            row.text(dateTime(num(m_post, "created")), 6.f, 33.f, h - 22.5f, kit::kMuted);
            row.button(hitArea({who->getContentSize().width + 28.f, 22.f}, this, menu_selector(ThreadPopup::onAuthor), 0), (who->getContentSize().width + 28.f) / 2.f + 8.f, h - 17.f);
            row.text(str(m_post, "title"), 10.6f, 10.f, h - 38.f, kit::kText, 1, tw);
            if (bh > 0.f) {
                body->setAnchorPoint({0.f, 1.f});
                row.put(body, 10.f, h - 47.f);
            }
            auto* like = likePill(num(m_post, "likes"), m_liked.contains(m_id), this, menu_selector(ThreadPopup::onLike), 0);
            row.button(like, 10.f + like->getContentSize().width / 2.f, 13.f);
            const float rx = 18.f + like->getContentSize().width;
            if (auto* ic = kit::icon("chat", 7.f, kit::kMuted)) row.put(ic, rx + 3.f, 13.f);
            row.text(std::to_string(m_replies.size()) + (m_replies.size() == 1 ? " reply" : " replies"), 6.5f, rx + 10.f, 13.f, kit::kMuted);
            if (pic) {
                const CCPoint at{w - 9.f - ps.width / 2.f, h - 8.f - ps.height / 2.f};
                row.put(pictureNode(image, ps), at.x, at.y);
                if (open) row.button(hitArea(ps, this, menu_selector(ThreadPopup::onPicture), 0), at.x, at.y);
            }
        }
        if (m_replies.empty()) {
            auto row = list->row(40.f);
            row.text("No replies yet - be the first", 8.f, w / 2.f, 20.f, kit::kMuted, 0, 0.f, {.5f, .5f});
        }

        // the replies, oldest first, each one as tall as it needs
        constexpr float left = 23.f, in = left + 8.f;
        for (std::size_t i = 0; i < m_replies.size(); ++i) {
            auto const& r = m_replies[i];
            const int tag = static_cast<int>(i) + 1;
            const auto text = str(r, "body");
            auto* body = kit::wrappedText(text, 6.6f, w - in - 9.f, {226, 229, 248});
            const float bh = text.empty() ? 0.f : body->getContentSize().height + 3.f;
            const bool pic = hasPicture(r["image"]), open = pic && num(r["image"], "id") > 0;
            const CCSize ps = !pic ? CCSize{0.f, 0.f} : open ? pictureSize(r["image"], 120.f, 68.f) : CCSize{120.f, 15.f};
            const auto* to = find(num(r, "reply_to"));
            const float h = 21.f + (to ? 14.f : 0.f) + bh + (pic ? ps.height + 4.f : 0.f) + 4.f;
            auto row = list->row(h, 4.f);
            total += h + 4.f;
            auto* face = playerAvatar(str(r, "author_name"), r["author_avatar"], 8.f);
            face->setAnchorPoint({.5f, .5f});
            row.put(face, 9.f, h - 10.f);
            row.put(kit::card({w - left, h}, 9.f, kit::rgba(30, 34, 66, 1.f), kit::rgba(kit::kViolet, .3f), .6f), left + (w - left) / 2.f, h / 2.f);
            auto* name = nameRow(str(r, "author_name"), isDevAccount(r["author_badges"]), 7.f, kit::kText, 120.f);
            row.put(name, in, h - 11.f);
            float x = in + name->getContentSize().width + 4.f;
            row.button(hitArea({x - 2.f, 15.f}, this, menu_selector(ThreadPopup::onAuthor), tag), (x - 2.f) / 2.f, h - 10.f);
            if (num(r, "author") == num(m_post, "author")) {
                auto* a = kit::chip("Author", kit::kViolet, 4.8f);
                row.put(a, x + a->getContentSize().width / 2.f, h - 11.f);
                x += a->getContentSize().width + 4.f;
            }
            row.text(dateTime(num(r, "created")), 5.8f, x, h - 11.f, kit::kMuted, 0, 110.f);
            auto* answer = kit::button("Reply", {36.f, 13.f}, kit::Style::Secondary, this, menu_selector(ThreadPopup::onAnswer), 6.2f);
            answer->setTag(static_cast<int>(i));
            row.button(answer, w - 25.f, h - 11.f);
            auto* like = likePill(num(r, "likes"), m_liked.contains(num(r, "id")), this, menu_selector(ThreadPopup::onLike), tag, 12.f);
            row.button(like, w - 47.f - like->getContentSize().width / 2.f, h - 11.f);
            float y = h - 20.f;
            if (to) {  // what it answers
                const float qw = w - in - 9.f;
                row.put(kit::pill({qw, 11.f}, kit::rgba(20, 23, 47, 1.f), kit::rgba(20, 23, 47, 1.f), 0.f), in + qw / 2.f, y - 5.5f);
                row.put(kit::pill({1.8f, 8.f}, kit::rgba(kPink), kit::rgba(kPink), 0.f), in + 5.f, y - 5.5f);
                auto* n = row.text(str(*to, "author_name") + ":", 5.8f, in + 9.f, y - 5.5f, {185, 190, 221}, 1, 90.f);
                std::string quote = str(*to, "body").empty() ? std::string("a picture") : str(*to, "body");
                std::replace(quote.begin(), quote.end(), '\n', ' ');
                row.text(shorten(quote, 90), 5.8f, in + 12.f + n->getContentSize().width * n->getScale(), y - 5.5f, {185, 190, 221}, 0,
                         qw - 18.f - n->getContentSize().width * n->getScale());
                y -= 14.f;
            }
            if (bh > 0.f) {
                body->setAnchorPoint({0.f, 1.f});
                row.put(body, in, y);
                y -= bh;
            }
            if (pic) {
                const CCPoint at{in + ps.width / 2.f, y - ps.height / 2.f - 1.f};
                row.put(pictureNode(r["image"], ps), at.x, at.y);
                if (open) row.button(hitArea(ps, this, menu_selector(ThreadPopup::onPicture), tag), at.x, at.y);
            }
        }
        if (std::exchange(m_toEnd, false)) m_scrollAt = std::max(0.f, total - list->getContentSize().height);  // your reply is the last one
        list->finish();
        if (answering) {  // shown over the box, with a way back
            auto* l = label("Replying to " + m_replyName, 6.5f, {20.f, 41.f}, kPink, 1);
            put(kit::button("x", {14.f, 12.f}, kit::Style::Ghost, this, menu_selector(ThreadPopup::onCancelAnswer), 7.f), {30.f + l->getContentSize().width, 41.f}, true);
        }
    }
    void onAuthor(CCObject* s) {
        const int tag = static_cast<CCNode*>(s)->getTag();
        if (tag == 0) showProfile(num(m_post, "author"));
        else if (static_cast<std::size_t>(tag - 1) < m_replies.size()) showProfile(num(m_replies[tag - 1], "author"));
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
    void onSend(CCObject*) { sendReply(0); }
    void onAttach(CCObject*) {
        if (community::state() != community::State::LoggedIn) {
            toast("Log in to Geometry Dash", "Replies use your GD account", ToastKind::Warning);
            return;
        }
        Ref<ThreadPopup> self = this;
        sendPicture("forum", "everyone", [self](std::int64_t id) { self->sendReply(id); });
    }
    void onPicture(CCObject* s) {
        const int tag = static_cast<CCNode*>(s)->getTag();
        if (tag > 0 && static_cast<std::size_t>(tag - 1) >= m_replies.size()) return;
        auto const& post = tag == 0 ? m_post : m_replies[tag - 1];
        PicturePopup::open(post["image"], num(post, "author") != static_cast<std::int64_t>(community::accountId()));
    }
    void sendReply(std::int64_t image) {
        if (m_busy) return;
        if (community::state() != community::State::LoggedIn) {
            toast("Log in to Geometry Dash", "Replies use your GD account", ToastKind::Warning);
            return;
        }
        const std::string text = m_reply->getString();
        if (text.empty() && image <= 0) return;
        m_busy = true;
        auto body = matjson::makeObject({{"body", text}});
        if (m_replyTo > 0) body["reply_to"] = m_replyTo;
        if (image > 0) body["image_id"] = image;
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
            self->m_toEnd = true;
            invalidate(g_forum);
            self->load();
        });
    }
    void onReport(CCObject*) {
        if (community::state() != community::State::LoggedIn) return;
        const auto id = m_id;
        ui::quickPopup("Report this post?", "Forg3 Studios will look at it.", "Cancel", "Report", [id](FLAlertLayer*, bool yes) {
            if (!yes) return;
            community::send("POST", "/v1/report", matjson::makeObject({{"kind", "post"}, {"target", id}, {"reason", ""}}),
                            [](int status, matjson::Value const&) {
                                if (status == 200) toast("Reported", "Thanks - we'll take a look", ToastKind::Success);
                            });
        });
    }
    void onDone(CCObject*) { this->onClose(nullptr); }
};

// The people who applied to one of your requests: chat with them, take them into the level's team (made the first
// time someone is accepted) or say no.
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
    static constexpr float kW = 460.f, kH = 290.f;
    std::int64_t m_id = 0;
    std::string m_level;
    int m_status = -1;  // -1: loading
    bool m_busy = false;
    float m_offset = 0.f;
    matjson::Value m_body;
    std::vector<matjson::Value> m_list;
    std::vector<CCNode*> m_dyn;

    bool init() override {
        if (!Popup::init(kW, kH, "square02b_001.png", {0, 0, 80, 80})) return false;
        m_bgSprite->setVisible(false);
        if (m_closeBtn) m_closeBtn->setVisible(false);
        auto* panel = kit::card({kW, kH}, 14.f, kit::rgba(16, 18, 38, .98f), kit::rgba(kit::kViolet, .8f), 1.f);
        m_mainLayer->addChildAtPosition(panel, Anchor::Center);
        panel->setZOrder(-10);
        m_buttonMenu->addChildAtPosition(kit::button("", {20.f, 16.f}, kit::Style::Secondary, this, menu_selector(ApplicantsPopup::onDone), 8.f, "close"),
                                         Anchor::TopRight, {-22.f, -22.f});
        m_buttonMenu->addChildAtPosition(
            kit::button("Close request", {92.f, 20.f}, kit::Style::Danger, this, menu_selector(ApplicantsPopup::onCloseRequest), 8.f),
            Anchor::BottomLeft, {58.f, 20.f});
        m_buttonMenu->addChildAtPosition(kit::button("Done", {70.f, 20.f}, kit::Style::Primary, this, menu_selector(ApplicantsPopup::onDone), 8.f),
                                         Anchor::BottomRight, {-47.f, 20.f});
        fill();
        Ref<ApplicantsPopup> self = this;
        community::get(path(), [self](int status, matjson::Value const& body) { self->set(status, body); });
        return true;
    }
    std::string path() const { return "/v1/recruit/" + std::to_string(m_id) + "/applications"; }
    void set(int status, matjson::Value const& body) {
        m_status = status;
        m_body = body;
        m_list = listOf(body, "applications");
        fill();
    }
    void put(CCNode* n, CCPoint at, bool button = false) {
        if (button) m_buttonMenu->addChildAtPosition(n, Anchor::BottomLeft, at);
        else m_mainLayer->addChildAtPosition(n, Anchor::BottomLeft, at);
        m_dyn.push_back(n);
    }
    CCLabelTTF* label(const std::string& s, float size, CCPoint at, ccColor3B c, int weight, float maxW, CCPoint anchor = {0.f, .5f}) {
        auto* l = kit::text(s, size, c, weight);
        l->setAnchorPoint(anchor);
        if (l->getContentSize().width > maxW) l->setScale(maxW / l->getContentSize().width);
        put(l, at);
        return l;
    }
    void fill() {
        for (auto* n : m_dyn) n->removeFromParent();
        m_dyn.clear();
        int in = 0;
        for (auto const& a : m_list) in += flag(a, "in_team") ? 1 : 0;
        put(thumbnail(m_level, {42.f, 26.f}, num(m_body, "image_id")), {35.f, 266.f});
        label(shorten(m_level, 40), 11.f, {64.f, 271.f}, kit::kText, 1, 340.f);
        label(m_status == 200 ? std::to_string(m_list.size()) + " applied, " + std::to_string(in) + " in the team" : " ", 6.6f, {64.f, 258.f}, kit::kMuted, 0, 340.f);
        if (m_list.empty()) {
            label(m_status < 0 ? "Loading..." : m_status == 200 ? "Nobody applied yet" : "Couldn't load", 9.f, {kW / 2.f, 145.f}, kit::kMuted, 0, 400.f, {.5f, .5f});
            return;
        }
        const bool mine = !m_body["mine"].isBool() || flag(m_body, "mine");
        const bool team = num(m_body, "team_id") > 0;
        label(team ? "Who you accept joins this level's team and its chat." : "Accept someone and this level gets its own team, with a chat.", 6.6f,
              {kW / 2.f + 4.f, 20.f}, kit::kMuted, 0, 210.f, {.5f, .5f});
        auto* list = ScrollList::create({kW - 24.f, 204.f}, &m_offset);
        put(list, {13.f, 38.f});
        const float w = list->rowWidth();
        constexpr float h = 44.f;
        for (std::size_t i = 0; i < m_list.size(); ++i) {
            auto const& a = m_list[i];
            const bool inTeam = flag(a, "in_team"), declined = num(a, "declined") != 0 && !inTeam;
            const std::string who = str(a, "username");
            const int tag = static_cast<int>(i);
            auto r = list->row(h, 5.f);
            r.put(kit::card({w, h}, 8.f, kit::rgba(30, 34, 66, 1.f), inTeam ? kit::rgba(kit::kTeal, 1.f) : kit::rgba(kit::kViolet, .3f), .7f), w / 2.f, h / 2.f);
            r.put(playerAvatar(who, a["avatar"], 12.f), 21.f, h / 2.f);
            r.button(hitArea({26.f, 26.f}, this, menu_selector(ApplicantsPopup::onProfile), tag), 21.f, h / 2.f);
            auto* name = r.text(who, 9.f, 40.f, 32.f, kit::kText, 1, 90.f);
            float x = 45.f + name->getContentSize().width * name->getScale();
            if (const auto role = str(a, "role"); !role.empty()) {
                auto* chip = roleChip(role);
                r.put(chip, x + chip->getContentSize().width / 2.f, 32.f);
                x += chip->getContentSize().width + 5.f;
            }
            r.text(ago(num(a, "created")), 6.f, x, 32.f, kit::kMuted);
            // buttons, from the right
            float right = w - 8.f;
            auto act = [&](const char* text, float bw, kit::Style st, SEL_MenuHandler sel, const char* icon = "") {
                auto* b = kit::button(text, {bw, 15.f}, st, this, sel, 6.8f, icon);
                b->setTag(tag);
                r.button(b, right - bw / 2.f, h / 2.f);
                right -= bw + 5.f;
            };
            if (!mine) {
                // the staff only looks
            } else if (inTeam) {
                act("Open team chat", 82.f, kit::Style::Primary, menu_selector(ApplicantsPopup::onTeam), "chat");
                auto* chip = kit::chip("In the team", kit::kTeal, 5.4f);
                r.put(chip, right - chip->getContentSize().width / 2.f, h / 2.f);
                right -= chip->getContentSize().width + 5.f;
            } else {
                if (!declined) act("Decline", 42.f, kit::Style::Secondary, menu_selector(ApplicantsPopup::onDecline));
                act("Accept", 50.f, kit::Style::Good, menu_selector(ApplicantsPopup::onAccept), "check");
                if (!declined) act("Chat", 44.f, kit::Style::Secondary, menu_selector(ApplicantsPopup::onChat), "chat");
            }
            const std::string msg = str(a, "message");
            const float room = right - 42.f;
            auto* text = kit::wrappedText(declined ? "Declined. You can still accept them." : msg.empty() ? "No message" : shorten(msg, 130), 6.4f, room,
                                          declined || msg.empty() ? kit::kMuted : ccColor3B{213, 217, 242});
            text->setAnchorPoint({0.f, 1.f});
            r.put(text, 40.f, 25.f);
            if (text->getContentSize().height > 23.f) text->setScale(23.f / text->getContentSize().height);
        }
        list->finish();
    }
    matjson::Value const* item(CCObject* s) const {
        const auto i = static_cast<std::size_t>(static_cast<CCNode*>(s)->getTag());
        return i < m_list.size() ? &m_list[i] : nullptr;
    }
    void answer(CCObject* s, const char* action) {
        auto* a = item(s);
        if (!a || m_busy) return;
        m_busy = true;
        const std::string who = str(*a, "username");
        const bool yes = std::strcmp(action, "accept") == 0, first = num(m_body, "team_id") <= 0;
        Ref<ApplicantsPopup> self = this;
        community::send("POST", path() + "/" + std::to_string(num(*a, "account_id")), matjson::makeObject({{"action", action}}),
                        [self, who, yes, first](int status, matjson::Value const& res) {
                            self->m_busy = false;
                            if (status != 200) {
                                toast("Recruit", status == 0 ? "Can't reach the community server" : res["error"].asString().unwrapOr("Try again later"), ToastKind::Error);
                                return;
                            }
                            if (yes) toast(who + " is in the team", first ? "The team \"" + shorten(self->m_level, 30) + "\" is ready, with its chat" : "", ToastKind::Success);
                            self->set(status, res);
                            invalidate(g_recruit);
                            loadFriends();
                        });
    }
    void onAccept(CCObject* s) { answer(s, "accept"); }
    void onDecline(CCObject* s) { answer(s, "decline"); }
    void onChat(CCObject* s) {
        if (auto* a = item(s)) openChat(num(*a, "account_id"), str(*a, "username"), (*a)["avatar"]);
    }
    void onProfile(CCObject* s) {
        if (auto* a = item(s)) showProfile(num(*a, "account_id"));
    }
    void onTeam(CCObject*) { openTeam(num(m_body, "team_id")); }
    void onCloseRequest(CCObject*) {
        Ref<ApplicantsPopup> self = this;
        ui::quickPopup("Close the request?", "It leaves Recruit and nobody else can apply. The team and its chat stay.", "Cancel", "Close it", [self](FLAlertLayer*, bool yes) {
            if (!yes) return;
            community::send("POST", "/v1/recruit/" + std::to_string(self->m_id) + "/close", matjson::Value::object(), [self](int status, matjson::Value const&) {
                if (status != 200) {
                    toast("Couldn't close it", "Try again later", ToastKind::Error);
                    return;
                }
                toast("Request closed", "", ToastKind::Success);
                invalidate(g_recruit);
                if (self->getParent()) self->onClose(nullptr);
            });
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

    static constexpr const char* kSkills[] = {"layout", "deco", "effects", "gameplay", "playtesting", "verifying"};
    static constexpr const char* kSkillNames[] = {"Layout", "Deco", "Effects / triggers", "Gameplay sync", "Playtesting", "Verifying"};
    static constexpr const char* kLooking[] = {"building", "deco", "layout", "playtesting", "verifying", "nothing"};
    static constexpr const char* kLookingNames[] = {"Building", "Deco", "Layout", "Playtesting", "Verifying", "Nothing now"};
    static constexpr const char* kFrames[] = {"none", "violet", "neon", "2027", "creator", "gold"};
    static constexpr const char* kFrameNames[] = {"None", "Violet", "Neon", "2027", "Creator", "Gold"};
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
        for (int i = 0; i < 6; ++i) {
            auto* b = chipButton(kLookingNames[i], i == 5 ? kGreyChip : roleColor(kLooking[i] == std::string("building") ? "effects" : kLooking[i]),
                                 m_looking == kLooking[i], this, menu_selector(EditProfilePopup::onLooking), i, 7.f);
            const float w = b->getContentSize().width;
            button(b, {x + w / 2.f, kH - 90.f});
            x += w + 5.f;
        }
        // skills: tap a square to set the level (tap the same one again to go one down); they grow under the mouse
        m_squares.clear();
        for (int i = 0; i < 6; ++i) {
            const float y = kH - 126.f - static_cast<float>(i) * 13.f;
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
        // frames: 2027 and Creator belong to who got them, Gold comes later
        for (int i = 0; i < 6; ++i) {
            const float cx = kRight + 20.f + static_cast<float>(i % 3) * 46.f;
            const float cy = kH - 184.f - static_cast<float>(i / 3) * 42.f;
            const bool locked = !hasFrame(i);
            const bool sel = m_frame == kFrames[i];
            auto* box = kit::card({40.f, 38.f}, 7.f, kit::rgba(30, 34, 66, sel ? 1.f : .7f), kit::rgba(kit::kViolet, sel ? 1.f : .3f), sel ? 1.f : .5f);
            static const ccColor3B ring[] = {{60, 64, 100}, kit::kViolet, kit::kTeal, kGold, kPink, kGold};
            auto* draw = CCDrawNode::create();
            if (!artFrame(kFrames[i])) kit::fillCircle(draw, {20.f, 23.f}, 10.f, kit::rgba(ring[i], 1.f));
            kit::fillCircle(draw, {20.f, 23.f}, 7.5f, kit::rgba(40, 42, 80, 1.f));
            box->addChild(draw);
            if (artFrame(kFrames[i])) {
                auto* art = CCNode::create();
                addFrameArt(art, kFrames[i], 8.6f);
                art->setPosition({20.f, 23.f});
                box->addChild(art, 1);
            }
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
        m_looking = kLooking[std::clamp(static_cast<CCNode*>(s)->getTag(), 0, 5)];
        later();
    }
    void onSkill(CCObject* s) {
        const int tag = std::clamp(static_cast<CCNode*>(s)->getTag(), 0, 29);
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
                if (auto& mine = g_gdProfiles[static_cast<int>(community::accountId())]; !mine.isNull()) {  // at once, on every page
                    mine["avatar"] = matjson::makeObject({{"type", "image"}, {"image_id", self->m_pictureId}});
                }
                community::refreshMe();
                self->later();
            });
        });
    }
    bool hasFrame(int i) const {
        if (i < 3) return true;
        const auto mine = strings(community::me()["frames"]);
        return std::find(mine.begin(), mine.end(), kFrames[i]) != mine.end();
    }
    void onFrame(CCObject* s) {
        const int i = std::clamp(static_cast<CCNode*>(s)->getTag(), 0, 5);
        if (!hasFrame(i)) {
            const std::string f = kFrames[i];
            if (f == "2027") toast("The 2027 frame", "Only for who opened NexLevel by 7 January 2027", ToastKind::Info);
            else if (f == "creator") toast("The Creator frame", "For who makes videos about NexLevel", ToastKind::Info);
            else toast("Coming soon", "Gold, Inferno and Galaxy frames aren't out yet", ToastKind::Info);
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
         {"Recruit: find decorators, layout builders, playtesters and verifiers - or join someone's level.",
          "Forum: ask, help, give feedback, show off.",
          "Showcase: post your levels and like the others'.",
          "Profile: your GD account is your NexLevel account. Nothing to sign up for."}},
        {"players", kPink, "Recruit", "Build a level together with the right people.",
         {"Need a decorator, a layout builder, playtesters or a verifier? Post a request with what you need.",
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

// ---------------------------------------------------------------- staff panel
// For the owner and the players they made staff; each one sees what their permissions allow (the
// server checks every action again). Users, pictures, reports, content, staff team, log, notice.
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
    static constexpr float kW = 460.f, kH = 290.f;
    enum TabId { Users, Pictures, Reports, Content, Team, Log, Notice, CreatorsTab, WebsiteTab };
    enum Act { Warn, Mute1, Mute24, Mute168, Unmute, Ban24, Ban168, BanForever, Unban, RemovePic, BlockPics, ClearBio, HidePosts, Logout, SaveNote, CreatorFrame };
    int m_tab = Users;
    int m_kind = 0;  // content: posts, requests, works; pictures: sent ones, profile pictures
    std::vector<matjson::Value> m_items;
    matjson::Value m_stats, m_user, m_roles;
    std::string m_role;             // mine
    std::set<std::string> m_perms;  // mine
    std::int64_t m_selected = 0;    // user or staff member on the right
    std::string m_editRole;
    std::set<std::string> m_editPerms;
    bool m_loading = false;
    std::string m_query;
    matjson::Value m_creators;      // the Creators column as saved: list, line, box, Discord link
    std::optional<arc::TaskHandle<void>> m_pick;
    float m_offsets[9] = {};
    matjson::Value m_site;          // the website as saved
    std::string m_siteUrl;
    std::array<TextInput*, 4> m_siteInputs{};
    std::optional<std::array<std::string, 4>> m_siteTyped;
    TextInput* m_input = nullptr;   // search / new staff / notice text
    TextInput* m_input2 = nullptr;  // staff note / notice minutes
    std::vector<CCNode*> m_dyn;

    bool init() override {
        if (!Popup::init(kW, kH, "square02b_001.png", {0, 0, 80, 80})) return false;
        m_bgSprite->setVisible(false);
        if (m_closeBtn) m_closeBtn->setVisible(false);
        auto* panel = kit::card({kW, kH}, 14.f, kit::rgba(16, 18, 38, .98f), kit::rgba(kGold, 1.f), 1.f);
        m_mainLayer->addChildAtPosition(panel, Anchor::Center);
        panel->setZOrder(-10);
        load();
        return true;
    }
    // ---- helpers
    void put(CCNode* n, CCPoint at, bool button = false) {
        if (button) m_buttonMenu->addChildAtPosition(n, Anchor::BottomLeft, at);
        else m_mainLayer->addChildAtPosition(n, Anchor::BottomLeft, at);
        m_dyn.push_back(n);
    }
    CCLabelTTF* text(const std::string& s, float size, CCPoint at, ccColor3B c = kit::kText, int weight = 0, CCPoint anchor = {0.f, .5f}, float maxW = 0.f) {
        auto* l = kit::text(s, size, c, weight);
        l->setAnchorPoint(anchor);
        if (maxW > 0.f && l->getContentSize().width > maxW) l->setScale(maxW / l->getContentSize().width);
        put(l, at);
        return l;
    }
    static CCMenuItemSpriteExtra* smallButton(const std::string& s, float w, kit::Style st, CCObject* target, SEL_MenuHandler sel, int tag) {
        auto* b = kit::button(s, {w, 13.f}, st, target, sel, 6.f);
        b->setTag(tag);
        return b;
    }
    void box(CCSize size, CCPoint at) { put(kit::card(size, 8.f, kit::rgba(30, 34, 66, 1.f), kit::rgba(kit::kViolet, .3f), .6f), at); }
    bool can(const char* perm) const { return m_perms.contains(perm); }
    bool isOwner() const { return m_role == "owner"; }
    static ccColor3B staffColor(const std::string& role) {
        return role == "owner" ? kGold : role == "admin" ? kit::kViolet : role == "moderator" ? kit::kTeal : kPink;
    }
    static std::string upper(std::string s) {
        for (auto& c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        return s;
    }
    void later() {
        Ref<StaffPopup> self = this;
        queueInMainThread([self] { self->rebuild(); });
    }
    void reload() {
        Ref<StaffPopup> self = this;
        queueInMainThread([self] { self->load(); });
    }
    matjson::Value const* item(CCObject* s) const {
        const auto i = static_cast<std::size_t>(static_cast<CCNode*>(s)->getTag());
        return i < m_items.size() ? &m_items[i] : nullptr;
    }
    // ---- data
    void load() {
        Ref<StaffPopup> self = this;
        community::get("/v1/admin/stats", [self](int status, matjson::Value const& body) {
            if (status != 200) return;
            self->m_stats = body;
            self->m_role = str(body["me"], "role");
            const auto perms = strings(body["me"]["perms"]);
            self->m_perms = std::set<std::string>(perms.begin(), perms.end());
            self->rebuild();
        });
        static const char* kinds[] = {"post", "recruit", "showcase"};
        std::string path;
        const char* key = "";
        switch (m_tab) {
            case Users: path = "/v1/admin/users" + (m_query.empty() ? std::string() : "?q=" + urlText(m_query)); key = "users"; break;
            case Pictures:
                path = m_kind == 0 ? "/v1/admin/images" : "/v1/admin/pictures";
                key = m_kind == 0 ? "images" : "pictures";
                break;
            case Reports: path = "/v1/admin/reports"; key = "reports"; break;
            case Content: path = std::string("/v1/admin/content?kind=") + kinds[m_kind]; key = "content"; break;
            case Team: path = "/v1/admin/staff"; key = "staff"; break;
            case Log: path = "/v1/admin/log"; key = "log"; break;
            case CreatorsTab: path = "/v1/creators"; key = "creators"; break;
            case WebsiteTab: path = "/v1/admin/site"; key = "none"; break;
            default: break;
        }
        m_loading = !path.empty();
        if (m_loading) {
            const std::string k = key;
            const int tab = m_tab, kind = m_kind;
            community::get(path, [self, k, tab, kind](int status, matjson::Value const& body) {
                if (self->m_tab != tab || self->m_kind != kind) return;  // another tab meanwhile
                self->m_loading = false;
                self->m_items = listOf(body, k.c_str());
                if (tab == Team && status == 200) self->m_roles = body["roles"];
                if (tab == CreatorsTab && status == 200) self->m_creators = body;
                if (tab == WebsiteTab && status == 200) {
                    self->m_site = body["site"];
                    self->m_siteUrl = str(body, "url");
                }
                if (status != 200) toast("Staff", status == 0 ? "Can't reach the community server" : body["error"].asString().unwrapOr("Couldn't load"), ToastKind::Error);
                self->rebuild();
            });
        }
        rebuild();
    }
    void loadUser(std::int64_t id) {
        m_selected = id;
        Ref<StaffPopup> self = this;
        community::get("/v1/admin/user/" + std::to_string(id), [self, id](int status, matjson::Value const& body) {
            if (self->m_selected != id || self->m_tab != Users || status != 200) return;
            self->m_user = body;
            self->rebuild();
        });
    }
    // ---- drawing
    void rebuild() {
        if (m_tab == CreatorsTab && m_input && m_input2) keepTyped();
        if (m_tab == WebsiteTab) keepSite();
        m_siteInputs = {};
        const std::string typed = m_input ? std::string(m_input->getString()) : m_tab == Users ? m_query : std::string();
        for (auto* n : m_dyn) n->removeFromParent();
        m_dyn.clear();
        m_input = m_input2 = nullptr;
        put(goldStar(5.5f), {21.f, 271.f});
        text("Staff", 11.f, {32.f, 271.f}, kit::kText, 1);
        auto n = [&](const char* k) { return std::to_string(num(m_stats, k)); };
        text(n("accounts") + " accounts  -  " + n("banned") + " banned  -  " + n("posts") + " posts  -  " + n("works") + " works  -  " + n("online") + " online", 6.2f,
             {68.f, 270.f}, kit::kMuted);
        put(kit::button("", {20.f, 16.f}, kit::Style::Secondary, this, menu_selector(StaffPopup::onDone), 8.f, "close"), {kW - 22.f, 270.f}, true);
        struct T {
            int id;
            std::string name;
            ccColor3B color;
            const char* perm;
        };
        const T tabs[] = {{Users, "Users", kit::kViolet, nullptr}, {Pictures, "Pictures " + n("pictures"), kPink, "pictures"},
                          {Reports, "Reports " + n("reports"), kGold, "reports"}, {Content, "Content", kit::kViolet, "hide"},
                          {Team, "Staff team", kGold, nullptr}, {Log, "Log", kit::kTeal, "log"}, {Notice, "Notice", kit::kViolet, "notice"},
                          {CreatorsTab, "Creators", kPink, nullptr}, {WebsiteTab, "Website", kit::kTeal, nullptr}};
        std::vector<CCMenuItemSpriteExtra*> chips;
        for (float size = 6.8f; size > 4.9f; size -= .4f) {  // smaller until they fit in one line
            chips.clear();
            float total = -4.f;
            for (auto const& t : tabs) {
                if ((t.perm && !can(t.perm)) || ((t.id == CreatorsTab || t.id == WebsiteTab) && !isOwner())) continue;
                chips.push_back(chipButton(t.name, t.color, m_tab == t.id, this, menu_selector(StaffPopup::onTab), t.id, size));
                total += chips.back()->getContentSize().width + 4.f;
            }
            if (total <= kW - 28.f) break;
        }
        float x = 14.f;
        for (auto* b : chips) {
            const float w = b->getContentSize().width;
            put(b, {x + w / 2.f, 249.f}, true);
            x += w + 4.f;
        }
        switch (m_tab) {
            case Users: buildUsers(typed); break;
            case Pictures: buildPictures(); break;
            case Reports: buildReports(); break;
            case Content: buildContent(); break;
            case Team: buildTeam(typed); break;
            case Log: buildLog(); break;
            case CreatorsTab: buildCreators(); break;
            case WebsiteTab: buildWebsite(); break;
            default: buildNotice(typed); break;
        }
    }
    // true: nothing to list (says why)
    bool nothing(const char* empty, CCPoint at) {
        if (!m_items.empty()) return false;
        text(m_loading ? "Loading..." : empty, 8.f, at, kit::kMuted, 0, {.5f, .5f});
        return true;
    }
    ScrollList* makeList(float w, float h, float x, float y) {
        auto* l = ScrollList::create({w, h}, &m_offsets[m_tab]);
        put(l, {x, y});
        return l;
    }
    void rowCard(ScrollList::Row const& r, float w, float h, bool selected = false) {
        r.put(kit::card({w, h}, 6.5f, kit::rgba(30, 34, 66, 1.f), selected ? kit::rgba(kGold, 1.f) : kit::rgba(kit::kViolet, .25f), .5f), w / 2.f, h / 2.f);
    }
    // -- users: the list on the left, everything you can do on the right
    void buildUsers(const std::string& typed) {
        Ref<StaffPopup> self = this;
        put(field({122.f, 16.f}), {73.f, 226.f});
        m_input = lineInput(112.f, "Name or account ID", 30, typed, [self] { self->onSearch(nullptr); });
        put(m_input, {73.f, 226.f});
        put(kit::button("Find", {34.f, 16.f}, kit::Style::Secondary, this, menu_selector(StaffPopup::onSearch), 6.5f), {153.f, 226.f}, true);
        box({272.f, 224.f}, {311.f, 124.f});
        if (!nothing("Nobody found", {91.f, 120.f})) {
            auto* list = makeList(162.f, 200.f, 12.f, 12.f);
            const float w = list->rowWidth();
            for (std::size_t i = 0; i < m_items.size(); ++i) {
                auto const& u = m_items[i];
                auto r = list->row(23.f, 3.f);
                rowCard(r, w, 23.f, num(u, "account_id") == m_selected);
                r.put(playerAvatar(str(u, "username"), u["avatar"], 7.5f), 13.f, 11.5f);
                std::string tag;
                ccColor3B c = kit::kDanger;
                const auto role = str(u, "role");
                if (flag(u, "banned")) tag = "BANNED";
                else if (num(u, "muted_until") > 0) tag = "MUTED";
                else if (num(u, "reports") > 0) tag = std::to_string(num(u, "reports")) + (num(u, "reports") == 1 ? " REPORT" : " REPORTS");
                else if (!role.empty()) {
                    tag = upper(role);
                    c = staffColor(role);
                }
                float room = w - 30.f;
                if (!tag.empty()) {
                    auto* ch = kit::chip(tag, c, 4.4f);
                    r.put(ch, w - 5.f - ch->getContentSize().width / 2.f, 11.5f);
                    room -= ch->getContentSize().width + 4.f;
                }
                r.text(str(u, "username"), 6.8f, 24.f, 15.5f, kit::kText, 1, room);
                r.text("ID " + std::to_string(num(u, "account_id")), 5.2f, 24.f, 6.8f, flag(u, "online") ? kit::kGood : kit::kMuted, 0, room);
                r.button(hitArea({w, 23.f}, this, menu_selector(StaffPopup::onUser), static_cast<int>(i)), w / 2.f, 11.5f);
            }
            list->finish();
        }
        if (m_selected == 0 || num(m_user, "account_id") != m_selected) {
            text(m_selected == 0 ? "Pick a player on the left" : "Loading...", 8.f, {311.f, 124.f}, kit::kMuted, 0, {.5f, .5f});
            return;
        }
        auto const& u = m_user;
        const auto name = str(u, "username");
        put(playerAvatar(name, u["avatar"], 14.f), {199.f, 215.f});
        auto* title = text(name, 9.5f, {219.f, 221.f}, kit::kText, 1, {0.f, .5f}, 110.f);
        float cx = 223.f + std::min(110.f, title->getContentSize().width);
        auto tag = [&](const std::string& s, ccColor3B c) {
            auto* ch = kit::chip(s, c, 4.6f);
            put(ch, {cx + ch->getContentSize().width / 2.f, 221.f});
            cx += ch->getContentSize().width + 3.f;
        };
        const auto role = str(u, "role");
        const bool banned = flag(u, "banned"), muted = num(u, "muted_until") > 0;
        if (banned) tag("BANNED", kit::kDanger);
        else if (muted) tag("MUTED", kPink);
        else if (!role.empty()) tag(upper(role), staffColor(role));
        text("Joined " + ago(num(u, "created")) + " - " + std::to_string(num(u, "posts")) + " posts - " + std::to_string(num(u, "reports")) + " reports - " +
                 std::to_string(num(u, "warnings_count")) + " warnings",
             5.6f, {219.f, 209.f}, kit::kMuted, 0, {0.f, .5f}, 160.f);
        put(smallButton("View profile", 54.f, kit::Style::Secondary, this, menu_selector(StaffPopup::onViewProfile), 0), {413.f, 209.f}, true);
        float y = 190.f;
        if (isOwner()) {
            const bool has = flag(u, "creator");
            put(smallButton(has ? "Take Creator frame back" : "Give Creator frame", has ? 86.f : 72.f, has ? kit::Style::Secondary : kit::Style::Primary, this,
                            menu_selector(StaffPopup::onAct), CreatorFrame),
                {440.f - (has ? 43.f : 36.f), y}, true);
        }
        if (!flag(u, "can_act")) {
            text(m_selected == static_cast<std::int64_t>(community::accountId()) ? "This is you." : "Their role is the same as yours or higher: you can't act on them.", 7.f,
                 {188.f, y}, kit::kMuted);
            return;
        }
        float bx = 188.f;
        auto section = [&](const char* s) {
            text(s, 5.6f, {188.f, y}, kit::kMuted, 1);
            y -= 13.f;
            bx = 188.f;
        };
        auto act = [&](const char* s, float w, int a, kit::Style st = kit::Style::Secondary) {
            if (bx + w > 440.f) {
                bx = 188.f;
                y -= 16.f;
            }
            put(smallButton(s, w, st, this, menu_selector(StaffPopup::onAct), a), {bx + w / 2.f, y}, true);
            bx += w + 4.f;
        };
        if (can("mute")) {
            section("WARN AND LIMIT");
            act("Warn", 34.f, Warn);
            act("Mute 1 hour", 50.f, Mute1);
            act("Mute 1 day", 48.f, Mute24);
            act("Mute 7 days", 50.f, Mute168);
            if (muted) act("Unmute", 40.f, Unmute, kit::Style::Primary);
            y -= 17.f;
        }
        if (can("ban")) {
            section("BAN");
            if (banned) {
                act("Unban", 44.f, Unban, kit::Style::Primary);
            } else {
                act("Ban 1 day", 46.f, Ban24, kit::Style::Danger);
                act("Ban 7 days", 48.f, Ban168, kit::Style::Danger);
                act("Ban forever", 50.f, BanForever, kit::Style::Danger);
            }
            y -= 17.f;
        }
        if (can("pictures") || can("hide") || can("ban")) {
            section("CLEAN UP");
            if (can("pictures")) {
                if (str(u, "pic_status") == "approved" || str(u, "pic_status") == "pending") act("Remove picture", 58.f, RemovePic);
                act(flag(u, "pic_blocked") ? "Allow pictures" : "Block pictures", 58.f, BlockPics);
            }
            if (can("hide")) {
                act("Clear bio", 42.f, ClearBio);
                act("Hide all posts", 56.f, HidePosts);
            }
            if (can("ban")) act("Log out everywhere", 72.f, Logout);
            y -= 17.f;
        }
        if (can("mute")) {
            text("STAFF NOTES (only the staff sees them)", 5.6f, {188.f, y}, kit::kMuted, 1);
            y -= 14.f;
            put(field({206.f, 16.f}), {291.f, y});
            m_input2 = lineInput(196.f, "Write a note...", 300, str(u, "note"), [self] { self->act(SaveNote); });
            put(m_input2, {291.f, y});
            put(smallButton("Save", 38.f, kit::Style::Primary, this, menu_selector(StaffPopup::onAct), SaveNote), {418.f, y}, true);
            y -= 17.f;
        }
        for (auto const& w : listOf(u, "warnings")) {
            if (y < 18.f) break;
            text("Warned " + ago(num(w, "created")) + " by " + str(w, "by") + ": " + str(w, "reason"), 5.6f, {188.f, y}, kGold, 0, {0.f, .5f}, 246.f);
            y -= 9.f;
        }
    }
    // -- pictures waiting for a yes
    void buildPictures() {
        const auto sent = num(m_stats, "sent_pictures");
        const std::string names[] = {"Sent pictures " + std::to_string(sent), "Profile pictures " + std::to_string(std::max<std::int64_t>(0, num(m_stats, "pictures") - sent))};
        float x = 14.f;
        for (int i = 0; i < 2; ++i) {
            auto* b = chipButton(names[i], i == 0 ? kit::kTeal : kPink, m_kind == i, this, menu_selector(StaffPopup::onKind), i, 6.2f);
            const float w = b->getContentSize().width;
            put(b, {x + w / 2.f, 229.f}, true);
            x += w + 4.f;
        }
        if (m_kind == 0) text("You see the picture and who sent it, never the chat.", 5.8f, {kW - 16.f, 229.f}, kit::kMuted, 0, {1.f, .5f});
        if (nothing("No pictures waiting", {kW / 2.f, 120.f})) return;
        auto* list = makeList(kW - 26.f, 204.f, 14.f, 12.f);
        if (m_kind == 0) return buildSent(list);
        const float gap = 5.f, cw = (list->rowWidth() - gap * 3.f) / 4.f;
        ScrollList::Row r;
        for (std::size_t i = 0; i < m_items.size(); ++i) {
            auto const& p = m_items[i];
            if (i % 4 == 0) r = list->row(98.f, 5.f);
            const float left = static_cast<float>(i % 4) * (cw + gap), cx = left + cw / 2.f;
            const int tag = static_cast<int>(i);
            r.put(kit::card({cw, 98.f}, 8.f, kit::rgba(30, 34, 66, 1.f), kit::rgba(kit::kViolet, .3f), .6f), cx, 49.f);
            r.put(playerAvatar(str(p, "username"), matjson::makeObject({{"type", "image"}, {"image_id", num(p, "pic_id")}}), 25.f, kPink), cx, 66.f);
            r.text(str(p, "username"), 6.6f, cx, 32.f, kit::kText, 1, cw - 8.f, {.5f, .5f});
            r.button(smallButton("Approve", 44.f, kit::Style::Good, this, menu_selector(StaffPopup::onApprove), tag), cx - 24.f, 14.f);
            r.button(smallButton("Reject", 44.f, kit::Style::Danger, this, menu_selector(StaffPopup::onReject), tag), cx + 24.f, 14.f);
        }
        list->finish();
    }
    // Pictures sent in chats and the forum: nobody else sees them before a yes.
    void buildSent(ScrollList* list) {
        const float gap = 6.f, cw = (list->rowWidth() - gap * 2.f) / 3.f, ch = 118.f;
        ScrollList::Row r;
        for (std::size_t i = 0; i < m_items.size(); ++i) {
            auto const& p = m_items[i];
            if (i % 3 == 0) r = list->row(ch, 6.f);
            const float left = static_cast<float>(i % 3) * (cw + gap), cx = left + cw / 2.f;
            const int tag = static_cast<int>(i);
            const auto id = num(p, "id");
            g_privatePictures.insert(id);
            r.put(kit::card({cw, ch}, 8.f, kit::rgba(30, 34, 66, 1.f), kit::rgba(kit::kViolet, .3f), .6f), cx, ch / 2.f);
            r.put(thumbnail("", {cw - 8.f, 70.f}, id), cx, ch - 39.f);
            r.button(hitArea({cw - 8.f, 70.f}, this, menu_selector(StaffPopup::onSeeSent), tag), cx, ch - 39.f);
            r.put(playerAvatar(str(p, "username"), p["avatar"], 7.f), left + 13.f, 32.f);
            r.text(str(p, "username"), 6.4f, left + 23.f, 36.f, kit::kText, 1, cw - 30.f);
            const auto kind = str(p, "kind");
            r.text((kind == "dm" ? "Private chat" : kind == "team" ? "Team chat" : "Forum: " + str(p, "title")) + std::string(" - ") + ago(num(p, "created")), 5.4f, left + 23.f, 28.f,
                   kit::kMuted, 0, cw - 30.f);
            if (flag(p, "mine") && !isOwner()) {
                r.text("Someone else checks yours", 5.6f, cx, 13.f, kit::kMuted, 0, cw - 10.f, {.5f, .5f});
                continue;
            }
            const float bw = (cw - 14.f) / 2.f;
            r.button(smallButton("Approve", bw, kit::Style::Good, this, menu_selector(StaffPopup::onApproveSent), tag), cx - bw / 2.f - 2.f, 12.f);
            r.button(smallButton("Reject", bw, kit::Style::Danger, this, menu_selector(StaffPopup::onRejectSent), tag), cx + bw / 2.f + 2.f, 12.f);
        }
        list->finish();
    }
    void sentCall(CCObject* s, const char* action, const std::string& done) {
        if (auto* p = item(s)) call("POST", "/v1/admin/image", matjson::makeObject({{"id", num(*p, "id")}, {"action", action}}), done);
    }
    void onApproveSent(CCObject* s) { sentCall(s, "approve", "Picture approved"); }
    void onRejectSent(CCObject* s) { sentCall(s, "reject", "Picture rejected, they get a notification"); }
    void onSeeSent(CCObject* s) {
        if (auto* p = item(s)) seePicture(num(*p, "id"), static_cast<int>(num(*p, "w")), static_cast<int>(num(*p, "h")));
    }
    void seePicture(std::int64_t id, int w, int h) {
        PicturePopup::open(matjson::makeObject({{"id", id}, {"status", "approved"}, {"w", w > 0 ? w : 640}, {"h", h > 0 ? h : 360}}), false);
    }
    void onSeeReported(CCObject* s) {
        if (auto* r = item(s)) seePicture(num(*r, "target"), static_cast<int>(num(*r, "w")), static_cast<int>(num(*r, "h")));
    }
    // -- reports
    void buildReports() {
        if (nothing("No open reports - all clear", {kW / 2.f, 120.f})) return;
        auto* list = makeList(kW - 26.f, 222.f, 14.f, 12.f);
        const float w = list->rowWidth();
        for (std::size_t i = 0; i < m_items.size(); ++i) {
            auto const& r0 = m_items[i];
            const int tag = static_cast<int>(i);
            auto r = list->row(30.f, 3.f);
            rowCard(r, w, 30.f);
            const auto kind = str(r0, "kind");
            auto* ch = kit::chip(kind == "team_message" ? "team chat" : kind == "message" ? "chat" : kind, kGold, 5.f);
            const float left = num(r0, "about") > 0 ? 26.f : 7.f;
            if (left > 7.f) r.put(playerAvatar(str(r0, "about_name"), r0["about_avatar"], 8.f), 14.5f, 15.f);
            r.put(ch, left + ch->getContentSize().width / 2.f, 21.f);
            const float bx = w - (kind == "image" ? 192.f : 162.f);
            r.text((str(r0, "about_name").empty() ? "#" + std::to_string(num(r0, "target")) : str(r0, "about_name")) + "  -  reported by " + str(r0, "reporter_name") + ", " +
                       ago(num(r0, "created")),
                   6.2f, left + 5.f + ch->getContentSize().width, 21.f, kit::kText, 1, bx - left - 7.f - ch->getContentSize().width);
            r.text(str(r0, "reason").empty() ? "(no reason given)" : str(r0, "reason"), 6.f, left + 1.f, 8.5f, kit::kMuted, 0, bx - left - 3.f);
            float x = w - 6.f;
            auto button = [&](const char* s, float bw, kit::Style st, SEL_MenuHandler sel) {
                r.button(smallButton(s, bw, st, this, sel, tag), x - bw / 2.f, 15.f);
                x -= bw + 4.f;
            };
            button("Dismiss", 42.f, kit::Style::Secondary, menu_selector(StaffPopup::onDismiss));
            if (kind == "profile") {
                if (can("pictures")) button("Remove pic", 50.f, kit::Style::Danger, menu_selector(StaffPopup::onHideReported));
            } else if (can("hide")) {
                button("Hide it", 42.f, kit::Style::Danger, menu_selector(StaffPopup::onHideReported));
            }
            if (kind == "image") button("See", 32.f, kit::Style::Good, menu_selector(StaffPopup::onSeeReported));
            if (num(r0, "about") > 0) button("User", 34.f, kit::Style::Primary, menu_selector(StaffPopup::onReportedUser));
        }
        list->finish();
    }
    // -- everything posted, newest first
    void buildContent() {
        static const char* names[] = {"Posts and replies", "Recruit requests", "Showcase"};
        float x = 14.f;
        for (int i = 0; i < 3; ++i) {
            auto* b = chipButton(names[i], kit::kTeal, m_kind == i, this, menu_selector(StaffPopup::onKind), i, 6.2f);
            const float w = b->getContentSize().width;
            put(b, {x + w / 2.f, 229.f}, true);
            x += w + 4.f;
        }
        if (nothing("Nothing here", {kW / 2.f, 120.f})) return;
        auto* list = makeList(kW - 26.f, 204.f, 14.f, 12.f);
        const float w = list->rowWidth();
        for (std::size_t i = 0; i < m_items.size(); ++i) {
            auto const& c = m_items[i];
            const int tag = static_cast<int>(i);
            const bool hidden = flag(c, "hidden");
            auto r = list->row(23.f, 3.f);
            rowCard(r, w, 23.f);
            r.put(playerAvatar(str(c, "author_name"), c["author_avatar"], 7.5f), 13.f, 11.5f);
            r.text(str(c, "text"), 6.8f, 25.f, 15.5f, hidden ? kit::kMuted : kit::kText, 1, w - 177.f);
            r.text((hidden ? "hidden - " : "") + std::string(flag(c, "reply") ? "reply by " : "by ") + str(c, "author_name") + ", " + ago(num(c, "created")), 5.6f, 25.f, 6.5f,
                   hidden ? kPink : kit::kMuted, 0, w - 177.f);
            float bx = w - 6.f;
            auto button = [&](const char* s, float bw, kit::Style st, SEL_MenuHandler sel) {
                r.button(smallButton(s, bw, st, this, sel, tag), bx - bw / 2.f, 11.5f);
                bx -= bw + 4.f;
            };
            button(hidden ? "Show" : "Hide", 36.f, hidden ? kit::Style::Primary : kit::Style::Danger, menu_selector(StaffPopup::onToggleHidden));
            if (m_kind == 0 && !flag(c, "reply") && can("pin")) {
                button(flag(c, "pinned") ? "Unpin" : "Pin", 36.f, kit::Style::Secondary, menu_selector(StaffPopup::onPin));
            }
            button("User", 34.f, kit::Style::Secondary, menu_selector(StaffPopup::onContentUser));
        }
        list->finish();
    }
    // -- who is staff, with which role and permissions (only the owner changes it)
    void buildTeam(const std::string& typed) {
        const bool owner = isOwner();
        if (owner) {
            Ref<StaffPopup> self = this;
            put(field({140.f, 16.f}), {84.f, 226.f});
            m_input = lineInput(130.f, "Player name or account ID", 30, typed, [self] { self->onAddStaff(nullptr); });
            put(m_input, {84.f, 226.f});
            put(kit::button("+ Add", {42.f, 16.f}, kit::Style::Primary, this, menu_selector(StaffPopup::onAddStaff), 6.8f), {179.f, 226.f}, true);
        }
        box({240.f, 224.f}, {327.f, 124.f});
        if (nothing("No staff yet", {105.f, 120.f})) return;
        text("Only the owner adds or removes staff.", 5.6f, {14.f, 25.f}, kit::kMuted);
        text("Nobody can act on the same role or a higher one.", 5.6f, {14.f, 16.f}, kit::kMuted);
        auto* list = makeList(190.f, owner ? 180.f : 200.f, 12.f, 33.f);
        const float w = list->rowWidth();
        matjson::Value const* sel = nullptr;
        for (std::size_t i = 0; i < m_items.size(); ++i) {
            auto const& s = m_items[i];
            const bool on = num(s, "account_id") == m_selected;
            if (on) sel = &s;
            auto r = list->row(25.f, 3.f);
            rowCard(r, w, 25.f, on);
            r.put(playerAvatar(str(s, "username"), s["avatar"], 8.5f), 15.f, 12.5f);
            auto* ch = kit::chip(upper(str(s, "role")), staffColor(str(s, "role")), 4.8f);
            r.put(ch, w - 6.f - ch->getContentSize().width / 2.f, 12.5f);
            r.text(str(s, "username"), 7.4f, 28.f, 12.5f, kit::kText, 1, w - 40.f - ch->getContentSize().width);
            r.button(hitArea({w, 25.f}, this, menu_selector(StaffPopup::onStaffMember), static_cast<int>(i)), w / 2.f, 12.5f);
        }
        list->finish();
        if (!sel) {
            text("Pick someone to see their permissions", 7.f, {327.f, 124.f}, kit::kMuted, 0, {.5f, .5f});
            return;
        }
        const bool edit = owner && str(*sel, "role") != "owner";
        put(playerAvatar(str(*sel, "username"), (*sel)["avatar"], 11.f), {231.f, 218.f});
        text(str(*sel, "username"), 8.8f, {247.f, 222.f}, kit::kText, 1, {0.f, .5f}, edit ? 110.f : 180.f);
        text(num(*sel, "since") > 0 ? "Staff since " + monthOf(num(*sel, "since")) : "Owner of NexLevel", 5.6f, {247.f, 211.f}, kit::kMuted);
        if (edit) put(smallButton("Remove from staff", 70.f, kit::Style::Danger, this, menu_selector(StaffPopup::onRemoveStaff), 0), {403.f, 218.f}, true);
        static const char* roles[] = {"helper", "moderator", "admin"};
        static const char* roleNames[] = {"Helper", "Moderator", "Admin"};
        float x = 218.f;
        for (int i = 0; i < 3 && edit; ++i) {
            auto* b = chipButton(roleNames[i], staffColor(roles[i]), m_editRole == roles[i], this, menu_selector(StaffPopup::onRole), i, 6.4f);
            const float bw = b->getContentSize().width;
            put(b, {x + bw / 2.f, 195.f}, true);
            x += bw + 4.f;
        }
        for (int i = 0; i < 8; ++i) {
            const float y = 176.f - static_cast<float>(i) * 17.f;
            text(kPermNames[i].second, 7.f, {218.f, y});
            auto* toggle = kit::Toggle::create(m_editPerms.contains(kPermNames[i].first));
            toggle->setScale(.72f);
            if (!edit) {
                put(toggle, {425.f, y});
                continue;
            }
            auto* holder = CCNode::create();
            holder->setContentSize({24.f, 14.f});
            toggle->setPosition({12.f, 7.f});
            holder->addChild(toggle);
            auto* b = CCMenuItemSpriteExtra::create(holder, this, menu_selector(StaffPopup::onPerm));
            b->setTag(i);
            put(b, {425.f, y}, true);
        }
        if (edit) put(kit::button("Save", {70.f, 17.f}, kit::Style::Primary, this, menu_selector(StaffPopup::onSaveStaff), 7.5f), {327.f, 30.f}, true);
    }
    static constexpr std::pair<const char*, const char*> kPermNames[] = {
        {"reports", "Handle reports"}, {"hide", "Hide content"}, {"pictures", "Approve pictures"}, {"mute", "Warn and mute"},
        {"ban", "Ban"},                {"pin", "Pin posts"},     {"notice", "Send notices"},       {"log", "Read the log"}};
    // -- what the staff did
    void buildLog() {
        if (nothing("Nothing done yet", {kW / 2.f, 120.f})) return;
        auto* list = makeList(kW - 26.f, 222.f, 14.f, 12.f);
        const float w = list->rowWidth();
        for (auto const& e : m_items) {
            auto r = list->row(16.f, 2.f);
            rowCard(r, w, 16.f);
            auto* when = r.text(ago(num(e, "created")), 5.6f, w - 7.f, 8.f, kit::kMuted, 0, 60.f, {1.f, .5f});
            auto* who = r.text(str(e, "staff"), 6.4f, 8.f, 8.f, kGold, 1, 80.f);
            std::string what = str(e, "action");
            if (!str(e, "target_name").empty()) what += "  " + str(e, "target_name");
            if (!str(e, "detail").empty()) what += "  -  " + str(e, "detail");
            const float x = 14.f + std::min(80.f, who->getContentSize().width);
            r.text(what, 6.2f, x, 8.f, kit::kText, 0, w - x - 14.f - std::min(60.f, when->getContentSize().width));
        }
        list->finish();
    }
    void buildNotice(const std::string& typed) {
        box({kW - 28.f, 130.f}, {kW / 2.f, 165.f});
        text("Message for everyone", 9.f, {28.f, 214.f}, kit::kText, 1);
        text("Every player with NexLevel 2.0+ sees it as a notification within about 2 minutes.", 6.5f, {28.f, 200.f}, kit::kMuted);
        put(field({kW - 56.f, 20.f}), {kW / 2.f, 178.f});
        m_input = lineInput(kW - 68.f, "Server restart in 10 minutes - save and close your rooms", 140, typed, nullptr);
        put(m_input, {kW / 2.f, 178.f});
        text("Show for (minutes)", 7.f, {28.f, 150.f}, kit::kText, 1);
        put(field({60.f, 18.f}), {134.f, 150.f});
        m_input2 = TextInput::create(50.f, "30", "chatFont.fnt");
        m_input2->hideBG();
        m_input2->setFilter("0123456789");
        m_input2->setMaxCharCount(5);
        m_input2->setString("30");
        put(m_input2, {134.f, 150.f});
        put(kit::button("Clear notice", {90.f, 20.f}, kit::Style::Secondary, this, menu_selector(StaffPopup::onClearNotice), 7.5f), {kW / 2.f - 60.f, 118.f}, true);
        put(kit::button("Send to everyone", {116.f, 20.f}, kit::Style::Primary, this, menu_selector(StaffPopup::onSendNotice), 7.5f), {kW / 2.f + 52.f, 118.f}, true);
    }
    // -- the Creators column next to the menu (owner only)
    void buildCreators() {
        if (!m_creators.isObject()) {
            text(m_loading ? "Loading..." : "Couldn't load", 8.f, {kW / 2.f, 120.f}, kit::kMuted, 0, {.5f, .5f});
            return;
        }
        text("The first one is the big card", 6.f, {15.f, 226.f}, kit::kMuted);
        put(kit::button("+ Add creator", {66.f, 16.f}, kit::Style::Primary, this, menu_selector(StaffPopup::onAddCreator), 6.8f), {272.f, 226.f}, true);
        if (m_items.empty()) text("Nobody in the list", 8.f, {158.f, 120.f}, kit::kMuted, 0, {.5f, .5f});
        auto* list = makeList(300.f, 200.f, 12.f, 12.f);
        const float w = list->rowWidth();
        constexpr float h = 28.f;
        for (std::size_t i = 0; i < m_items.size(); ++i) {
            auto const& c = m_items[i];
            const int tag = static_cast<int>(i);
            auto r = list->row(h, 3.f);
            rowCard(r, w, h);
            r.put(creatorFace(str(c, "name"), str(c, "handle"), num(c, "image_id"), 9.f), 16.f, h / 2.f);
            float x = w - 6.f;
            auto button = [&](const char* caption, float bw, kit::Style st, SEL_MenuHandler sel) {
                r.button(smallButton(caption, bw, st, this, sel, tag), x - bw / 2.f, h / 2.f);
                x -= bw + 3.f;
            };
            button("Remove", 36.f, kit::Style::Danger, menu_selector(StaffPopup::onRemoveCreator));
            button("Picture", 34.f, kit::Style::Secondary, menu_selector(StaffPopup::onCreatorPicture));
            button("Edit", 24.f, kit::Style::Secondary, menu_selector(StaffPopup::onEditCreator));
            if (i > 0) button("Up", 20.f, kit::Style::Secondary, menu_selector(StaffPopup::onCreatorUp));
            const char* from = num(c, "pic") > 0 ? "your picture" : num(c, "image_id") > 0 ? "NexLevel picture" : "TikTok picture";
            r.text(str(c, "name"), 7.4f, 31.f, 18.5f, kit::kText, 1, x - 33.f);
            r.text("@" + str(c, "handle") + "  -  " + from, 5.6f, 31.f, 8.5f, kit::kMuted, 0, x - 33.f);
        }
        list->finish();
        // the column itself
        const float left = 330.f, right = 434.f;
        box({128.f, 224.f}, {383.f, 124.f});
        text("Panel", 8.6f, {left, 223.f}, kit::kText, 1);
        text("Line under the title", 6.4f, {left, 205.f}, kit::kText, 1);
        put(field({108.f, 17.f}), {383.f, 191.f});
        m_input = lineInput(98.f, "They make videos about NexLevel", 40, m_lineTyped.value_or(str(m_creators, "line")), nullptr);
        put(m_input, {383.f, 191.f});
        text("\"Want to be here?\" box", 6.4f, {left, 167.f}, kit::kText, 1);
        auto* toggle = kit::Toggle::create(flag(m_creators, "invite"));
        toggle->setScale(.72f);
        auto* holder = CCNode::create();
        holder->setContentSize({24.f, 14.f});
        toggle->setPosition({12.f, 7.f});
        holder->addChild(toggle);
        put(CCMenuItemSpriteExtra::create(holder, this, menu_selector(StaffPopup::onCreatorsBox)), {right - 9.f, 167.f}, true);
        text("Discord link", 6.4f, {left, 146.f}, kit::kText, 1);
        put(field({108.f, 17.f}), {383.f, 132.f});
        m_input2 = lineInput(98.f, "https://discord.gg/...", 60, m_linkTyped.value_or(str(m_creators, "discord")), nullptr);
        put(m_input2, {383.f, 132.f});
        text("Without a link the button is hidden", 5.6f, {left, 117.f}, kit::kMuted, 0, {0.f, .5f}, 108.f);
        put(kit::button("Save", {60.f, 17.f}, kit::Style::Primary, this, menu_selector(StaffPopup::onSaveCreators), 7.5f), {383.f, 96.f}, true);
        text("Everyone sees it when they", 5.6f, {left, 74.f}, kit::kMuted, 0, {0.f, .5f}, 108.f);
        text("open the menu (2.2.0 or later)", 5.6f, {left, 66.f}, kit::kMuted, 0, {0.f, .5f}, 108.f);
    }
    std::optional<std::string> m_lineTyped, m_linkTyped;  // kept while the page is drawn again
    void keepTyped() {
        if (m_input) m_lineTyped = std::string(m_input->getString());
        if (m_input2) m_linkTyped = std::string(m_input2->getString());
    }
    // Sends the whole column; the server checks it and answers with what everyone gets.
    void saveCreators(std::vector<matjson::Value> const& list, const std::string& done, FormPopup* form = nullptr) {
        auto body = m_creators;
        body["creators"] = list;
        Ref<StaffPopup> self = this;
        Ref<FormPopup> popup = form;
        community::send("PUT", "/v1/admin/creators", body, [self, popup, done](int status, matjson::Value const& res) {
            if (status != 200) {
                const auto why = res["error"].asString().unwrapOr(status == 0 ? "Can't reach the community server" : "Try again later");
                if (popup) popup->failed(why);
                else toast("Creators", why, ToastKind::Error);
                self->reload();
                return;
            }
            toast("Creators", done, ToastKind::Success);
            if (popup) popup->done();
            setCreators(res);
            if (self->m_tab != CreatorsTab) return;
            self->m_creators = res;
            self->m_items = listOf(res, "creators");
            self->later();
        });
    }
    void creatorForm(std::size_t index) {
        keepTyped();
        const bool isNew = index >= m_items.size();
        const auto old = isNew ? matjson::Value::object() : m_items[index];
        Ref<StaffPopup> self = this;
        auto* p = FormPopup::create(isNew ? "Add a creator" : "Edit creator", "Picture: the one you upload, or their NexLevel one, or the one on TikTok",
                                    {{"Name", "KingZac", 32, false, str(old, "name")},
                                     {"TikTok", "https://www.tiktok.com/@name", 80, false, str(old, "handle").empty() ? "" : "@" + str(old, "handle")},
                                     {"Name in Geometry Dash (optional)", "Only if they use NexLevel", 20, false, str(old, "gd")}},
                                    {}, false, "", "Save", [self, index, isNew, old](FormPopup* form, std::vector<std::string> const& v, std::set<std::string> const&) {
                                        auto list = self->m_items;
                                        auto c = old;
                                        c["name"] = v[0];
                                        c["handle"] = v[1];
                                        c["gd"] = v[2];
                                        if (isNew) list.push_back(c);
                                        else if (index < list.size()) list[index] = c;
                                        self->saveCreators(list, isNew ? "Added" : "Saved", form);
                                    });
        if (p) p->show();
    }
    void onAddCreator(CCObject*) { creatorForm(m_items.size()); }
    void onEditCreator(CCObject* s) { creatorForm(static_cast<std::size_t>(static_cast<CCNode*>(s)->getTag())); }
    void onCreatorUp(CCObject* s) {
        const auto i = static_cast<std::size_t>(static_cast<CCNode*>(s)->getTag());
        if (i == 0 || i >= m_items.size()) return;
        keepTyped();
        auto list = m_items;
        std::swap(list[i], list[i - 1]);
        saveCreators(list, "Order saved");
    }
    void onRemoveCreator(CCObject* s) {
        const auto i = static_cast<std::size_t>(static_cast<CCNode*>(s)->getTag());
        if (i >= m_items.size()) return;
        keepTyped();
        const auto handle = str(m_items[i], "handle");
        Ref<StaffPopup> self = this;
        ui::quickPopup("Remove this creator?", str(m_items[i], "name") + " won't be in the Creators column anymore.", "Cancel", "Remove", [self, handle](FLAlertLayer*, bool yes) {
            if (!yes) return;
            auto list = self->m_items;
            std::erase_if(list, [&](matjson::Value const& c) { return str(c, "handle") == handle; });
            self->saveCreators(list, "Removed");
        });
    }
    void onCreatorPicture(CCObject* s) {
        const auto i = static_cast<std::size_t>(static_cast<CCNode*>(s)->getTag());
        if (i >= m_items.size()) return;
        keepTyped();
        const auto handle = str(m_items[i], "handle");
        Ref<StaffPopup> self = this;
        utils::file::FilePickOptions opts;
        opts.filters.push_back({"Images", {"*.png", "*.jpg", "*.jpeg"}});
        m_pick = geode::async::spawn(utils::file::pick(utils::file::PickMode::OpenFile, opts), [self, handle](utils::file::PickResult res) {
            if (res.isErr()) {
                toast("Couldn't open the file picker", res.unwrapErr(), ToastKind::Error);
                return;
            }
            auto path = std::move(res).unwrap();
            if (!path) return;  // cancelled
            auto bytes = utils::file::readBinary(*path);
            const auto png = bytes.isErr() ? std::vector<std::uint8_t>() : squarePng(bytes.unwrap(), 256);
            if (png.empty()) {
                toast("Couldn't use this picture", "Try a PNG or JPG", ToastKind::Error);
                return;
            }
            const auto b64 = utils::base64::encode(std::span<const std::uint8_t>(png.data(), png.size()), utils::base64::Base64Variant::Normal);
            toast("Uploading...", "", ToastKind::Info);
            community::send("POST", "/v1/admin/creators/picture", matjson::makeObject({{"png", b64}}), [self, handle](int status, matjson::Value const& r) {
                if (status != 200) {
                    toast("Couldn't upload", r["error"].asString().unwrapOr("Try again later"), ToastKind::Error);
                    return;
                }
                auto list = self->m_items;
                for (auto& c : list) {
                    if (str(c, "handle") == handle) c["pic"] = num(r, "id");
                }
                self->saveCreators(list, "Picture changed");
            });
        });
    }
    void onCreatorsBox(CCObject*) {
        keepTyped();
        m_creators["invite"] = !flag(m_creators, "invite");
        later();
    }
    void onSaveCreators(CCObject*) {
        keepTyped();
        m_creators["line"] = m_lineTyped.value_or("");
        m_creators["discord"] = m_linkTyped.value_or("");
        saveCreators(m_items, "Saved");
    }
    // -- the website (owner only): what it shows, and whether it's open
    void buildWebsite() {
        if (!m_site.isObject()) {
            text(m_loading ? "Loading..." : "Couldn't load", 8.f, {kW / 2.f, 120.f}, kit::kMuted, 0, {.5f, .5f});
            return;
        }
        struct F {
            const char* key;
            const char* label;
            const char* hint;
            int maxLen;
        };
        static constexpr F fields[] = {{"title", "Big title", "Empty: the usual one", 60},
                                       {"line", "Text under the title", "Empty: the usual one", 160},
                                       {"banner", "Line at the very top", "Build Battle this weekend! (empty: hidden)", 100},
                                       {"video", "Video", "YouTube link (empty: hidden)", 120}};
        box({290.f, 224.f}, {157.f, 124.f});
        text("Texts", 8.6f, {24.f, 223.f}, kit::kText, 1);
        for (std::size_t i = 0; i < 4; ++i) {
            auto const& f = fields[i];
            const float y = 203.f - static_cast<float>(i) * 47.f;
            text(f.label, 6.6f, {24.f, y}, kit::kText, 1);
            put(field({266.f, 19.f}), {157.f, y - 16.f});
            m_siteInputs[i] = lineInput(254.f, f.hint, f.maxLen, m_siteTyped ? (*m_siteTyped)[i] : str(m_site, f.key), nullptr);
            put(m_siteInputs[i], {157.f, y - 16.f});
        }
        box({138.f, 224.f}, {377.f, 124.f});
        const float left = 318.f, right = 436.f;
        const char* names[] = {"Website open", "Players online", "Showcase levels"};
        const char* notes[] = {"Closed: only a link to GitHub", "Shown from 5 people up", "The 6 most liked, with a picture"};
        for (int i = 0; i < 3; ++i) {
            const float y = 221.f - static_cast<float>(i) * 31.f;
            text(names[i], 7.2f, {left, y}, kit::kText, 1);
            text(notes[i], 5.4f, {left, y - 10.f}, kit::kMuted, 0, {0.f, .5f}, 118.f);
            auto* toggle = kit::Toggle::create(flag(m_site, kSiteFlags[i]));
            toggle->setScale(.72f);
            auto* holder = CCNode::create();
            holder->setContentSize({24.f, 14.f});
            toggle->setPosition({12.f, 7.f});
            holder->addChild(toggle);
            auto* b = CCMenuItemSpriteExtra::create(holder, this, menu_selector(StaffPopup::onSiteFlag));
            b->setTag(i);
            put(b, {right - 9.f, y}, true);
        }
        put(kit::button("Save", {118.f, 19.f}, kit::Style::Primary, this, menu_selector(StaffPopup::onSaveSite), 8.f), {377.f, 116.f}, true);
        put(kit::button("Open the website", {118.f, 17.f}, kit::Style::Secondary, this, menu_selector(StaffPopup::onOpenSite), 7.f), {377.f, 94.f}, true);
        text("Creators and Discord: from the", 5.6f, {left, 70.f}, kit::kMuted, 0, {0.f, .5f}, 118.f);
        text("Creators page. A level you hide in", 5.6f, {left, 62.f}, kit::kMuted, 0, {0.f, .5f}, 118.f);
        text("Content leaves the website too.", 5.6f, {left, 54.f}, kit::kMuted, 0, {0.f, .5f}, 118.f);
        text("While it's open, rooms get a", 5.6f, {left, 40.f}, kit::kMuted, 0, {0.f, .5f}, 118.f);
        text("\"Copy link\" button.", 5.6f, {left, 32.f}, kit::kMuted, 0, {0.f, .5f}, 118.f);
    }
    static constexpr const char* kSiteFlags[] = {"open", "online", "levels"};
    void keepSite() {  // what is being written, while the page is drawn again
        if (!m_siteInputs[0]) return;
        std::array<std::string, 4> typed;
        for (std::size_t i = 0; i < 4; ++i) typed[i] = std::string(m_siteInputs[i]->getString());
        m_siteTyped = typed;
    }
    void onSiteFlag(CCObject* s) {
        const char* key = kSiteFlags[static_cast<CCNode*>(s)->getTag()];
        m_site[key] = !flag(m_site, key);
        later();
    }
    void onSaveSite(CCObject*) {
        keepSite();
        if (!m_siteTyped) return;
        auto body = m_site;
        body["title"] = (*m_siteTyped)[0];
        body["line"] = (*m_siteTyped)[1];
        body["banner"] = (*m_siteTyped)[2];
        body["video"] = (*m_siteTyped)[3];
        Ref<StaffPopup> self = this;
        community::send("PUT", "/v1/admin/site", body, [self](int status, matjson::Value const& res) {
            if (status != 200) {  // what they wrote stays there
                toast("Website", res["error"].asString().unwrapOr(status == 0 ? "Can't reach the community server" : "Try again later"), ToastKind::Error);
                return;
            }
            toast("Website", flag(res["site"], "open") ? "Saved - it's open" : "Saved - it's closed", ToastKind::Success);
            if (self->m_tab != WebsiteTab) return;
            self->m_site = res["site"];
            self->m_siteInputs = {};
            self->m_siteTyped.reset();
            self->later();
        });
    }
    void onOpenSite(CCObject*) {
        if (m_siteUrl.rfind("https://", 0) == 0) geode::utils::web::openLinkInBrowser(m_siteUrl);
    }
    // ---- actions
    void call(const std::string& method, const std::string& path, matjson::Value body, const std::string& done, std::function<void(matjson::Value const&)> after = nullptr) {
        Ref<StaffPopup> self = this;
        community::send(method, path, body, [self, done, after](int status, matjson::Value const& res) {
            if (status != 200) {
                toast("Staff", res["error"].asString().unwrapOr("Error " + std::to_string(status)), ToastKind::Error);
                return;
            }
            if (!done.empty()) toast("Staff", done, ToastKind::Success);
            invalidate(g_forum);
            invalidate(g_recruit);
            invalidate(g_showcase);
            if (after) after(res);
            if (self->m_tab == Users && self->m_selected > 0) self->loadUser(self->m_selected);
            self->load();
        });
    }
    void onTab(CCObject* s) {
        m_kind = 0;
        m_tab = static_cast<CCNode*>(s)->getTag();
        m_items.clear();
        m_selected = 0;
        m_query.clear();
        m_input = nullptr;
        m_lineTyped.reset();
        m_linkTyped.reset();
        m_siteTyped.reset();
        m_siteInputs = {};
        reload();
    }
    void onKind(CCObject* s) {
        m_kind = static_cast<CCNode*>(s)->getTag();
        m_items.clear();
        m_offsets[m_tab] = 0.f;
        reload();
    }
    void onSearch(CCObject*) {
        m_query = m_input ? std::string(m_input->getString()) : "";
        m_offsets[Users] = 0.f;
        reload();
    }
    void showUser(std::int64_t id) {  // from a report or a post: their page in Users
        if (id <= 0) return;
        m_tab = Users;
        m_items.clear();
        m_query = std::to_string(id);
        m_input = nullptr;
        m_offsets[Users] = 0.f;
        loadUser(id);
        reload();
    }
    void onUser(CCObject* s) {
        if (auto* u = item(s)) loadUser(num(*u, "account_id"));
        later();
    }
    void onViewProfile(CCObject*) { showProfile(m_selected); }
    void onReportedUser(CCObject* s) {
        if (auto* r = item(s)) showUser(num(*r, "about"));
    }
    void onContentUser(CCObject* s) {
        if (auto* c = item(s)) showUser(num(*c, "author"));
    }
    void onAct(CCObject* s) { act(static_cast<CCNode*>(s)->getTag()); }
    void act(int a) {
        const auto id = m_selected;
        if (id <= 0) return;
        const std::string name = str(m_user, "username"), userPath = "/v1/admin/user/" + std::to_string(id);
        Ref<StaffPopup> self = this;
        auto user = [self, userPath](matjson::Value body, const std::string& done) { self->call("POST", userPath, body, done); };
        auto mute = [user](int hours) { user(matjson::makeObject({{"action", "mute"}, {"hours", hours}}), "Muted"); };
        auto picture = [self, id](const char* action, const std::string& done) {
            self->call("POST", "/v1/admin/picture", matjson::makeObject({{"account_id", id}, {"action", action}}), done);
        };
        auto ask = [](const char* title, const std::string& what, const char* yes, std::function<void()> go) {
            ui::quickPopup(title, what, "Cancel", yes, [go](FLAlertLayer*, bool ok) {
                if (ok) go();
            });
        };
        auto ban = [self, id, ask, name](int hours, const std::string& what) {
            ask("Ban this player?", name + " " + what, "Ban", [self, id, hours] {
                self->call("POST", "/v1/admin/ban", matjson::makeObject({{"account_id", id}, {"hours", hours}}), "Banned");
            });
        };
        switch (a) {
            case Warn: {
                auto* p = FormPopup::create("Warn " + name, "They get it as a notification, and it stays in their staff page", {{"Reason", "No links in the forum, please", 200}}, {},
                                            false, "", "Warn", [user](FormPopup* form, auto const& v, auto const&) {
                                                if (v[0].empty()) {
                                                    form->failed("Write a reason");
                                                    return;
                                                }
                                                user(matjson::makeObject({{"action", "warn"}, {"reason", v[0]}}), "Warned");
                                                form->done();
                                            });
                if (p) p->show();
                break;
            }
            case Mute1: mute(1); break;
            case Mute24: mute(24); break;
            case Mute168: mute(168); break;
            case Unmute: user(matjson::makeObject({{"action", "unmute"}}), "Unmuted"); break;
            case Ban24: ban(24, "can't use the community for 1 day."); break;
            case Ban168: ban(168, "can't use the community for 7 days."); break;
            case BanForever: ban(0, "is banned for good and everything they posted is hidden. Unban brings it back."); break;
            case Unban: call("POST", "/v1/admin/ban", matjson::makeObject({{"account_id", id}, {"banned", false}}), "Unbanned"); break;
            case RemovePic: picture("remove", "Picture removed"); break;
            case BlockPics: {
                const bool blocked = flag(m_user, "pic_blocked");
                picture(blocked ? "unblock" : "block", blocked ? "Uploads allowed again" : "Picture removed, uploads blocked");
                break;
            }
            case ClearBio: ask("Clear the bio?", "What " + name + " wrote about themselves is deleted.", "Clear", [user] { user(matjson::makeObject({{"action", "clear_bio"}}), "Bio cleared"); }); break;
            case HidePosts:
                ask("Hide all posts?", "Every post, request and work of " + name + " is hidden. You can show them again one by one in Content.", "Hide",
                    [user] { user(matjson::makeObject({{"action", "hide_posts"}}), "Posts hidden"); });
                break;
            case CreatorFrame: {
                const bool has = flag(m_user, "creator");
                user(matjson::makeObject({{"action", has ? "creator_off" : "creator_on"}}), has ? "Frame taken back" : "Creator frame given");
                break;
            }
            case Logout: user(matjson::makeObject({{"action", "logout"}}), "Logged out"); break;
            case SaveNote:
                if (m_input2) user(matjson::makeObject({{"action", "note"}, {"text", std::string(m_input2->getString())}}), "Note saved");
                break;
            default: break;
        }
    }
    void pictureCall(CCObject* s, const char* action, const std::string& done) {
        if (auto* p = item(s)) call("POST", "/v1/admin/picture", matjson::makeObject({{"account_id", num(*p, "account_id")}, {"action", action}}), done);
    }
    void onApprove(CCObject* s) { pictureCall(s, "approve", "Picture approved"); }
    void onReject(CCObject* s) { pictureCall(s, "reject", "Picture rejected"); }
    void onDismiss(CCObject* s) {
        if (auto* r = item(s)) call("POST", "/v1/admin/resolve", matjson::makeObject({{"report_id", num(*r, "id")}}), "Report dismissed");
    }
    void onHideReported(CCObject* s) {
        auto* r = item(s);
        if (!r) return;
        if (str(*r, "kind") != "profile") {
            call("POST", "/v1/admin/hide", matjson::makeObject({{"kind", str(*r, "kind")}, {"target", num(*r, "target")}}), "Hidden");
            return;
        }
        const auto report = num(*r, "id");
        Ref<StaffPopup> self = this;
        call("POST", "/v1/admin/picture", matjson::makeObject({{"account_id", num(*r, "target")}, {"action", "remove"}}), "Picture removed",
             [self, report](matjson::Value const&) { self->call("POST", "/v1/admin/resolve", matjson::makeObject({{"report_id", report}}), ""); });
    }
    void onToggleHidden(CCObject* s) {
        auto* c = item(s);
        if (!c) return;
        const bool hide = !flag(*c, "hidden");
        call("POST", "/v1/admin/hide", matjson::makeObject({{"kind", str(*c, "kind")}, {"target", num(*c, "id")}, {"hidden", hide}}), hide ? "Hidden" : "Visible again");
    }
    void onPin(CCObject* s) {
        auto* c = item(s);
        if (!c) return;
        const bool pin = !flag(*c, "pinned");
        call("POST", "/v1/admin/pin", matjson::makeObject({{"target", num(*c, "id")}, {"pinned", pin}}), pin ? "Pinned" : "Unpinned");
    }
    void pickStaff(matjson::Value const& s) {
        m_selected = num(s, "account_id");
        m_editRole = str(s, "role");
        const auto perms = strings(s["perms"]);
        m_editPerms = std::set<std::string>(perms.begin(), perms.end());
    }
    void onStaffMember(CCObject* s) {
        if (auto* m = item(s)) pickStaff(*m);
        later();
    }
    void onRole(CCObject* s) {
        static const char* roles[] = {"helper", "moderator", "admin"};
        m_editRole = roles[std::clamp(static_cast<CCNode*>(s)->getTag(), 0, 2)];
        const auto perms = strings(m_roles[m_editRole]);  // the role's usual permissions, then change what you want
        m_editPerms = std::set<std::string>(perms.begin(), perms.end());
        later();
    }
    void onPerm(CCObject* s) {
        const std::string key = kPermNames[std::clamp(static_cast<CCNode*>(s)->getTag(), 0, 7)].first;
        if (!m_editPerms.erase(key)) m_editPerms.insert(key);
        later();
    }
    void onAddStaff(CCObject*) {
        const std::string who = m_input ? std::string(m_input->getString()) : "";
        if (who.empty()) return;
        const bool digits = std::all_of(who.begin(), who.end(), [](unsigned char c) { return std::isdigit(c); });
        auto body = matjson::makeObject({{"role", "helper"}});
        if (digits) body["account_id"] = parseId(who);
        else body["username"] = who;
        Ref<StaffPopup> self = this;
        ui::quickPopup("Add to the staff?", who + " becomes a Helper: they can handle reports and approve pictures. You can change it right after.", "Cancel", "Add",
                                [self, body, who, digits](FLAlertLayer*, bool yes) {
                                    if (!yes) return;
                                    self->call("POST", "/v1/admin/staff", body, "Added to the staff", [self, who, digits](matjson::Value const& res) {
                                        if (self->m_input) self->m_input->setString("");
                                        auto low = [](const std::string& s) { return upper(s); };
                                        for (auto const& s : listOf(res, "staff")) {
                                            if (digits ? std::to_string(num(s, "account_id")) == who : low(str(s, "username")) == low(who)) self->pickStaff(s);
                                        }
                                    });
                                });
    }
    void onSaveStaff(CCObject*) {
        std::vector<matjson::Value> perms;
        for (auto const& p : m_editPerms) perms.emplace_back(p);
        call("POST", "/v1/admin/staff", matjson::makeObject({{"account_id", m_selected}, {"role", m_editRole}, {"perms", perms}}), "Saved");
    }
    void onRemoveStaff(CCObject*) {
        const auto id = m_selected;
        Ref<StaffPopup> self = this;
        ui::quickPopup("Remove from the staff?", "They lose the staff panel right away. Their account stays.", "Cancel", "Remove", [self, id](FLAlertLayer*, bool yes) {
            if (!yes) return;
            self->m_selected = 0;
            self->call("DELETE", "/v1/admin/staff/" + std::to_string(id), matjson::Value::object(), "Removed from the staff");
        });
    }
    void onSendNotice(CCObject*) {
        if (!m_input || std::string(m_input->getString()).empty()) return;
        const auto minutes = m_input2 ? parseId(m_input2->getString()) : 30;
        call("POST", "/v1/admin/notice", matjson::makeObject({{"text", std::string(m_input->getString())}, {"minutes", minutes > 0 ? minutes : 30}}), "Notice sent");
    }
    void onClearNotice(CCObject*) { call("DELETE", "/v1/admin/notice", matjson::Value::object(), "Notice cleared"); }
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

matjson::Value g_teams;  // GET /v1/teams: my teams and the invites to others
matjson::Value g_chats;  // GET /v1/messages: my private chats (null: not loaded yet)
struct ChatRow {
    bool team;
    std::int64_t at;
    matjson::Value v;
};
std::vector<ChatRow> g_chatRows;  // as shown
void loadFriends() {
    community::get("/v1/messages", [](int status, matjson::Value const& body) {
        if (status != 200 || body.dump(matjson::NO_INDENTATION) == g_chats.dump(matjson::NO_INDENTATION)) return;
        g_chats = body;
        community::bump();
    });
    community::get("/v1/teams", [](int status, matjson::Value const& body) {
        if (status != 200 || body.dump(matjson::NO_INDENTATION) == g_teams.dump(matjson::NO_INDENTATION)) return;
        g_teams = body;
        community::bump();
    });
    if (g_friendsFeed.loading) return;
    g_friendsFeed.loading = true;
    community::get("/v1/friends", [](int status, matjson::Value const& body) {
        g_friendsFeed.loading = false;
        const bool same = status == 200 && g_friendsFeed.loaded && !g_friendsFeed.items.empty() &&
                          g_friendsFeed.items.front().dump(matjson::NO_INDENTATION) == body.dump(matjson::NO_INDENTATION);
        g_friendsFeed.loaded = true;
        if (same) return;  // nothing new: no redraw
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

// An open chat: its messages, how far the others have read, and whether older ones are left.
struct Chat {
    std::vector<matjson::Value> messages;
    std::int64_t last = 0;  // newest id ever received (also deleted ones: ids are never used twice)
    std::int64_t seen = 0;  // my messages up to this one were seen
    bool more = false;      // older messages on the server
    bool loadingOlder = false;
    std::string start;      // shown above the first message
};

// Shows a button only while the mouse is on its row (without a mouse: always).
class HoverShow : public CCNode {
public:
    static HoverShow* create(CCSize size, CCNode* target, CCNode* list) {
        auto* ret = new HoverShow();
        ret->init();
        ret->autorelease();
        ret->setContentSize(size);
        ret->m_target = target;
        ret->m_list = list;
#ifdef GEODE_IS_DESKTOP
        target->setVisible(false);
        ret->schedule(schedule_selector(HoverShow::check), 0.f);
#endif
        return ret;
    }

private:
    Ref<CCNode> m_target;
    CCNode* m_list = nullptr;
    void check(float) {
        const auto mouse = geode::cocos::getMousePos();
        m_target->setVisible(mouseInside(this, mouse) && mouseInside(m_list, mouse) && inTopWindow(this));
    }
};

// Draws the chat. picture and remove get the message's index as tag. toBottom: show the newest;
// otherwise stay where the player is reading (also when older messages come in above).
void fillBubbles(ScrollList* list, Chat const& chat, bool names, CCObject* target, SEL_MenuHandler picture, SEL_MenuHandler remove, bool toBottom) {
    const float fromBottom = list->contentHeight() - list->fromTop();
    toBottom = toBottom || fromBottom - list->getContentSize().height < 24.f;
    list->clear();
    auto const& messages = chat.messages;
    const auto me = static_cast<std::int64_t>(community::accountId());
    const float w = list->rowWidth(), maxText = w * .6f, left = names ? 24.f : 4.f;
    if (!messages.empty()) {
        list->row(12.f).text(chat.more ? "Scroll up for older messages" : chat.start, 5.6f, w / 2.f, 6.f, kit::kMuted, 0, w, {.5f, .5f});
    }
    std::int64_t before = 0;
    std::string day;
    for (std::size_t i = 0; i < messages.size(); ++i) {
        auto const& m = messages[i];
        const auto from = num(m, "from"), at = num(m, "created");
        if (const auto d = dayOf(at); d != day) {
            day = d;
            before = 0;
            auto r = list->row(13.f);
            auto* l = r.text(d, 5.8f, w / 2.f, 6.5f, kit::kMuted, 1, 0.f, {.5f, .5f});
            const float line = (w - l->getContentSize().width) / 2.f - 10.f;
            if (line > 4.f) {
                r.put(kit::pill({line, .8f}, kit::rgba(74, 58, 148, 1.f), ccColor4F{0, 0, 0, 0}, 0.f), 3.f + line / 2.f, 6.5f);
                r.put(kit::pill({line, .8f}, kit::rgba(74, 58, 148, 1.f), ccColor4F{0, 0, 0, 0}, 0.f), w - 3.f - line / 2.f, 6.5f);
            }
        }
        const bool mine = from == me, head = names && !mine && from != before;
        before = from;
        const std::string body = str(m, "body");
        const auto& image = m["image"];
        float top = head ? 10.f : 0.f;
        bool removable = mine && num(m, "id") > chat.seen;  // nobody has opened the chat since
        // the time next to the bubble; mine also say if they were seen
        auto stamp = [&](ScrollList::Row const& r, float bw, float h) {
            if (!mine) {
                r.text(timeOf(at), 5.2f, left + bw + 4.f, 4.f, kit::kMuted);
                return;
            }
            const bool seen = num(m, "id") <= chat.seen;
            float x = w - 3.f - bw - 4.f;
            x -= r.text(seen ? "Seen" : "Sent", 5.2f, x, 4.f, seen ? kit::kTeal : kit::kMuted, 1, 0.f, {1.f, .5f})->getContentSize().width;
            x -= r.text(timeOf(at) + "  ", 5.2f, x, 4.f, kit::kMuted, 0, 0.f, {1.f, .5f})->getContentSize().width;
            if (!std::exchange(removable, false)) return;  // one button for each message
            auto* b = kit::button("Delete", {34.f, 11.5f}, kit::Style::Danger, target, remove, 5.8f);
            b->setTag(static_cast<int>(i));
            r.button(b, x - 21.f, std::min(6.5f, h / 2.f));
            r.put(HoverShow::create({w, h}, b, list), 0.f, 0.f);
        };
        auto who = [&](ScrollList::Row const& r, float h) {
            r.put(playerAvatar(str(m, "name"), m["avatar"], 7.5f), 11.f, h - 8.f);
            r.text(str(m, "name"), 5.8f, left + 2.f, h - 5.f, kit::kMuted, 1);
        };
        if (!body.empty()) {
            auto* text = kit::text(body, 7.2f, kit::kText);
            if (text->getContentSize().width > maxText || body.find('\n') != std::string::npos) text = kit::wrappedText(body, 7.2f, maxText);
            const CCSize ts = text->getContentSize();
            const float bw = std::max(ts.width, 8.f) + 13.f, bh = ts.height + 7.f;
            auto r = list->row(bh + top, 3.5f);
            const float cx = mine ? w - 3.f - bw / 2.f : left + bw / 2.f;
            r.put(kit::bubble({bw, bh}, mine), cx, bh / 2.f);
            text->setAnchorPoint({0.f, .5f});
            r.put(text, cx - bw / 2.f + 6.5f, bh / 2.f);
            stamp(r, bw, bh);
            if (head) who(r, bh + top);
            top = 0.f;
        }
        if (hasPicture(image)) {
            const bool gone = str(image, "status") == "removed", closed = num(image, "id") <= 0;
            const CCSize size = gone ? CCSize{88.f, 16.f} : closed ? CCSize{108.f, 30.f} : pictureSize(image, 130.f, 80.f);
            auto r = list->row(size.height + top, 3.5f);
            const float cx = mine ? w - 3.f - size.width / 2.f : left + size.width / 2.f;
            r.put(pictureNode(image, size), cx, size.height / 2.f);
            stamp(r, size.width, size.height);
            if (top > 0.f) who(r, size.height + top);
            if (!closed) r.button(hitArea(size, target, picture, static_cast<int>(i)), cx, size.height / 2.f);
        }
    }
    list->finish(true, toBottom ? std::nullopt : std::optional<float>(fromBottom));
}
// Takes the server's answer into the chat; true if something changed on screen.
bool updateChat(Chat& chat, matjson::Value const& body) {
    bool changed = false;
    if (chat.last == 0) chat.more = flag(body, "more");
    for (auto const& m : listOf(body, "messages")) {
        const auto id = num(m, "id");
        if (id <= chat.last) continue;
        chat.messages.push_back(m);
        chat.last = id;
        changed = true;
    }
    for (auto const& p : listOf(body, "images")) {
        for (auto& m : chat.messages) {
            if (num(m, "id") != num(p, "message") || str(m["image"], "status") == str(p["image"], "status")) continue;
            m["image"] = p["image"];
            changed = true;
        }
    }
    if (const auto seen = num(body, "seen"); seen > chat.seen) {
        chat.seen = seen;
        changed = true;
    }
    // the newest ones that still exist: what is missing was deleted
    if (body["ids"].isArray()) {
        std::set<std::int64_t> ids;
        for (auto const& v : listOf(body, "ids")) ids.insert(v.asInt().unwrapOr(0));
        const auto from = num(body, "ids_from");
        changed |= std::erase_if(chat.messages, [&](matjson::Value const& m) { return num(m, "id") >= from && !ids.contains(num(m, "id")); }) > 0;
    }
    return changed;
}
void addOlder(Chat& chat, matjson::Value const& body) {
    auto older = listOf(body, "messages");
    const auto first = chat.messages.empty() ? std::int64_t{0} : num(chat.messages.front(), "id");
    std::erase_if(older, [first](matjson::Value const& m) { return first > 0 && num(m, "id") >= first; });
    chat.more = flag(body, "more") && !older.empty();
    chat.messages.insert(chat.messages.begin(), older.begin(), older.end());
}
void reportMessage(const char* kind, std::vector<matjson::Value> const& messages) {
    const auto me = static_cast<std::int64_t>(community::accountId());
    std::int64_t target = 0;
    std::string who;
    for (auto it = messages.rbegin(); it != messages.rend() && target == 0; ++it) {
        if (num(*it, "from") == me) continue;
        target = num(*it, "id");
        who = str(*it, "name");
    }
    if (target == 0) {
        toast("Nothing to report", "Only messages you received can be reported", ToastKind::Info);
        return;
    }
    const std::string k = kind;
    ui::quickPopup("Report this chat?", "The last message" + (who.empty() ? std::string(" they sent you") : " (from " + who + ")") + " goes to the NexLevel staff.",
                            "Cancel", "Report", [target, k](FLAlertLayer*, bool yes) {
                                if (!yes) return;
                                community::send("POST", "/v1/report", matjson::makeObject({{"kind", k}, {"target", target}, {"reason", ""}}),
                                                [](int status, matjson::Value const&) {
                                                    if (status == 200) toast("Reported", "Thanks - we'll take a look", ToastKind::Success);
                                                });
                            });
}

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
    static constexpr float kW = 460.f, kH = 290.f;
    std::int64_t m_account = 0;
    std::string m_name;
    matjson::Value m_avatar;
    Chat m_chat;
    CCLabelTTF* m_sub = nullptr;
    bool m_loading = false, m_busy = false;
    TextInput* m_input = nullptr;
    ScrollList* m_list = nullptr;
    CCLabelTTF* m_note = nullptr;

    bool init() override {
        if (!Popup::init(kW, kH, "square02b_001.png", {0, 0, 80, 80})) return false;
        m_bgSprite->setVisible(false);
        if (m_closeBtn) m_closeBtn->setVisible(false);
        auto* panel = kit::card({kW, kH}, 14.f, kit::rgba(16, 18, 38, .98f), kit::rgba(kit::kViolet, .8f), 1.f);
        m_mainLayer->addChildAtPosition(panel, Anchor::Center);
        panel->setZOrder(-10);
        m_mainLayer->addChildAtPosition(playerAvatar(m_name, m_avatar, 11.f), Anchor::TopLeft, {27.f, -22.f});
        auto* name = kit::text(m_name, 10.f, kit::kText, 1);
        name->setAnchorPoint({0.f, .5f});
        m_mainLayer->addChildAtPosition(name, Anchor::TopLeft, {43.f, -18.f});
        m_chat.start = "The start of your private chat - the staff only checks pictures";
        auto* sub = m_sub = kit::text(" ", 6.f, kit::kMuted);
        sub->setAnchorPoint({0.f, .5f});
        m_mainLayer->addChildAtPosition(sub, Anchor::TopLeft, {43.f, -29.f});
        m_buttonMenu->addChildAtPosition(kit::button("", {20.f, 16.f}, kit::Style::Secondary, this, menu_selector(DmPopup::onDone), 8.f, "close"),
                                         Anchor::TopRight, {-22.f, -20.f});
        m_buttonMenu->addChildAtPosition(kit::button("Report", {42.f, 15.f}, kit::Style::Ghost, this, menu_selector(DmPopup::onReport), 6.5f), Anchor::TopRight,
                                         {-60.f, -20.f});
        m_buttonMenu->addChildAtPosition(kit::button("Profile", {48.f, 15.f}, kit::Style::Secondary, this, menu_selector(DmPopup::onProfile), 6.5f), Anchor::TopRight,
                                         {-110.f, -20.f});
        const float boxH = kH - 80.f;
        m_mainLayer->addChildAtPosition(kit::card({kW - 24.f, boxH}, 8.f, kit::rgba(30, 34, 66, 1.f), kit::rgba(kit::kViolet, .25f), .6f), Anchor::BottomLeft,
                                        {kW / 2.f, 40.f + boxH / 2.f});
        m_list = ScrollList::create({kW - 38.f, boxH - 12.f});
        m_mainLayer->addChildAtPosition(m_list, Anchor::BottomLeft, {19.f, 46.f});
        m_note = kit::text("Loading...", 8.f, kit::kMuted);
        m_mainLayer->addChildAtPosition(m_note, Anchor::BottomLeft, {kW / 2.f, 40.f + boxH / 2.f});
        m_mainLayer->addChildAtPosition(field({kW - 158.f, 20.f}), Anchor::BottomLeft, {68.f + (kW - 158.f) / 2.f, 21.f});
        Ref<DmPopup> self = this;
        m_input = lineInput(kW - 170.f, "Message...", 500, "", [self] { self->onSend(nullptr); });
        m_mainLayer->addChildAtPosition(m_input, Anchor::BottomLeft, {68.f + (kW - 158.f) / 2.f, 21.f});
        m_buttonMenu->addChildAtPosition(kit::button("Picture", {52.f, 20.f}, kit::Style::Secondary, this, menu_selector(DmPopup::onAttach), 6.8f, "eye"),
                                         Anchor::BottomLeft, {38.f, 21.f});
        m_buttonMenu->addChildAtPosition(kit::button("Send", {70.f, 20.f}, kit::Style::Primary, this, menu_selector(DmPopup::onSend), 8.f), Anchor::BottomRight,
                                         {-47.f, 21.f});
        community::setOpenChat(m_account);
        poll(0.f);
        this->schedule(schedule_selector(DmPopup::poll), 3.f);
        this->schedule(schedule_selector(DmPopup::older), .2f);
        m_input->focus();
        return true;
    }
    void onExit() override {
        community::setOpenChat(0);
        community::refreshInbox();
        loadFriends();  // the list of chats behind
        Popup::onExit();
    }
    void poll(float) {
        if (m_loading) return;
        m_loading = true;
        Ref<DmPopup> self = this;
        community::get("/v1/messages/" + std::to_string(m_account) + (m_chat.last > 0 ? "?after=" + std::to_string(m_chat.last) : std::string()),
                       [self](int status, matjson::Value const& body) {
                           self->m_loading = false;
                           const bool first = self->m_chat.last == 0;
                           if (status == 200 && updateChat(self->m_chat, body)) self->draw(first);
                           if (status == 200 && body["other"].isObject()) {
                               ccColor3B c = kit::kMuted;
                               kit::setTextIfChanged(self->m_sub, statusText(body["other"], c));
                               self->m_sub->setColor(c);
                           } else if (status == 200 && body["friends"].isBool() && !flag(body, "friends")) {
                               kit::setTextIfChanged(self->m_sub, "From a Recruit request - you're not friends yet");
                           }
                           self->m_note->setString(status == 403 ? "You can't write to each other anymore"
                                                   : status != 200 && self->m_chat.messages.empty() ? "Can't reach the community server"
                                                   : self->m_chat.messages.empty() ? ("Say hi to " + self->m_name + "!").c_str() : "");
                       });
    }
    void draw(bool toBottom) {
        fillBubbles(m_list, m_chat, false, this, menu_selector(DmPopup::onPicture), menu_selector(DmPopup::onDelete), toBottom);
    }
    // Near the top: the messages before the first one.
    void older(float) {
        if (!m_chat.more || m_chat.loadingOlder || m_chat.messages.empty() || m_list->fromTop() > 16.f) return;
        m_chat.loadingOlder = true;
        Ref<DmPopup> self = this;
        community::get("/v1/messages/" + std::to_string(m_account) + "?before=" + std::to_string(num(m_chat.messages.front(), "id")),
                       [self](int status, matjson::Value const& body) {
                           if (status == 200) {
                               addOlder(self->m_chat, body);
                               self->draw(false);
                           }
                           self->m_chat.loadingOlder = false;
                       });
    }
    void onDelete(CCObject* s) {
        const auto i = static_cast<std::size_t>(static_cast<CCNode*>(s)->getTag());
        if (i >= m_chat.messages.size()) return;
        const auto id = num(m_chat.messages[i], "id");
        Ref<DmPopup> self = this;
        community::send("DELETE", "/v1/messages/" + std::to_string(m_account) + "/" + std::to_string(id), matjson::Value::object(), [self, id](int status, matjson::Value const& res) {
            if (status != 200) {
                toast("Couldn't delete it", status == 0 ? "Can't reach the community server" : res["error"].asString().unwrapOr("Try again later"), ToastKind::Error);
                self->poll(0.f);
                return;
            }
            std::erase_if(self->m_chat.messages, [id](matjson::Value const& m) { return num(m, "id") == id; });
            self->draw(false);
        });
    }
    void onSend(CCObject*) { sendMessage(0); }
    void onAttach(CCObject*) {
        Ref<DmPopup> self = this;
        sendPicture("dm", m_name, [self](std::int64_t id) { self->sendMessage(id); });
    }
    void onPicture(CCObject* s) {
        const auto i = static_cast<std::size_t>(static_cast<CCNode*>(s)->getTag());
        if (i < m_chat.messages.size()) PicturePopup::open(m_chat.messages[i]["image"], num(m_chat.messages[i], "from") != static_cast<std::int64_t>(community::accountId()));
    }
    void sendMessage(std::int64_t image) {
        if (m_busy || !m_input) return;
        const std::string text = m_input->getString();
        if (text.empty() && image <= 0) return;
        m_busy = true;
        auto body = matjson::makeObject({{"body", text}});
        if (image > 0) body["image_id"] = image;
        Ref<DmPopup> self = this;
        community::send("POST", "/v1/messages/" + std::to_string(m_account), body, [self](int status, matjson::Value const& res) {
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
    void onProfile(CCObject*) { showProfile(m_account); }
    void onReport(CCObject*) { reportMessage("message", m_chat.messages); }
    void onDone(CCObject*) { this->onClose(nullptr); }
};

void openChat(std::int64_t account, std::string const& name, matjson::Value const& avatar) {
    if (auto* p = DmPopup::create(account, name, avatar)) p->show();
}

// The room I'm in, for invites: false (and a message) if there is none to share.
bool roomToShare(std::string& code, std::string& level) {
    auto* sm = SessionManager::get();
    const auto c = sm->roomCode();
    if (!c) {
        toast("No room to invite to", sm->inSession() ? "Try again in a second" : "Host a room from your level's editor first", ToastKind::Info);
        return false;
    }
    code = *c;
    level = SessionManager::roomName();
    if (level.empty()) {
        if (auto* lel = LevelEditorLayer::get(); lel && lel->m_level) level = std::string(lel->m_level->m_levelName);
    }
    return true;
}

// Picks friends: for the room I'm in (friends and whole teams, no code needed), or for a team.
class InviteFriendsPopup : public geode::Popup {
public:
    static InviteFriendsPopup* create(std::int64_t team = 0, std::function<void()> changed = nullptr) {
        auto* ret = new InviteFriendsPopup();
        ret->m_team = team;
        ret->m_changed = std::move(changed);
        if (ret->init()) {
            ret->autorelease();
            return ret;
        }
        delete ret;
        return nullptr;
    }

private:
    static constexpr float kW = 340.f, kH = 264.f;
    std::int64_t m_team = 0;
    std::function<void()> m_changed;
    std::vector<matjson::Value> m_friends, m_teams;
    std::set<std::int64_t> m_sent;  // friends: account, teams: -id
    int m_status = 0;
    float m_offset = 0.f;
    std::vector<CCNode*> m_dyn;

    bool init() override {
        if (!Popup::init(kW, kH, "square02b_001.png", {0, 0, 80, 80})) return false;
        m_bgSprite->setVisible(false);
        if (m_closeBtn) m_closeBtn->setVisible(false);
        auto* panel = kit::card({kW, kH}, 14.f, kit::rgba(16, 18, 38, .98f), kit::rgba(kit::kViolet, .8f), 1.f);
        m_mainLayer->addChildAtPosition(panel, Anchor::Center);
        panel->setZOrder(-10);
        m_mainLayer->addChildAtPosition(kit::text(m_team > 0 ? "Add friends to the team" : "Invite to your room", 12.f, kit::kText, 1), Anchor::Top, {0.f, -20.f});
        m_mainLayer->addChildAtPosition(kit::text(m_team > 0 ? "They join the team when they accept" : "They get a Join button - no code needed", 6.5f, kit::kMuted),
                                        Anchor::Top, {0.f, -34.f});
        m_buttonMenu->addChildAtPosition(kit::button("", {20.f, 16.f}, kit::Style::Secondary, this, menu_selector(InviteFriendsPopup::onDone), 8.f, "close"),
                                         Anchor::TopRight, {-22.f, -20.f});
        Ref<InviteFriendsPopup> self = this;
        community::get("/v1/friends", [self](int status, matjson::Value const& body) {
            self->m_status = status == 0 ? -1 : status;
            self->m_friends = listOf(body, "friends");
            self->fill();
        });
        if (m_team == 0) {
            community::get("/v1/teams", [self](int, matjson::Value const& body) {
                self->m_teams = listOf(body, "teams");
                self->fill();
            });
        }
        fill();
        return true;
    }
    void fill() {
        for (auto* n : m_dyn) n->removeFromParent();
        m_dyn.clear();
        if (community::state() != community::State::LoggedIn || (m_friends.empty() && m_teams.empty())) {
            auto* l = kit::text(community::state() != community::State::LoggedIn ? "Log in to Geometry Dash first"
                                : m_status == 0 ? "Loading..." : m_status == 200 ? "No friends yet - add some in NexLevel > Friends" : "Couldn't load your friends",
                                8.f, kit::kMuted);
            m_mainLayer->addChildAtPosition(l, Anchor::Center);
            m_dyn.push_back(l);
            return;
        }
        auto* list = ScrollList::create({kW - 26.f, kH - 58.f}, &m_offset);
        m_mainLayer->addChildAtPosition(list, Anchor::BottomLeft, {13.f, 12.f});
        m_dyn.push_back(list);
        const float w = list->rowWidth();
        auto line = [&](matjson::Value const& v, bool team, std::size_t i) {
            auto r = list->row(26.f);
            r.put(kit::card({w, 26.f}, 7.f, kit::rgba(30, 34, 66, 1.f), kit::rgba(kit::kViolet, .25f), .5f), w / 2.f, 13.f);
            const std::string name = str(v, team ? "name" : "username");
            r.put(team ? kit::avatar(name, nameColor(name), 9.f) : playerAvatar(name, v["avatar"], 9.f), 17.f, 13.f);
            r.text(name, 8.f, 31.f, 17.f, kit::kText, 1, 150.f);
            ccColor3B c = kit::kTeal;
            const std::string sub = team ? "Team - " + std::to_string(num(v, "members")) + " members" : statusText(v, c);
            r.text(sub, 6.f, 31.f, 7.5f, c, 0, 170.f);
            const bool sent = m_sent.contains(team ? -num(v, "id") : num(v, "account_id"));
            auto* b = kit::button(sent ? "Sent" : m_team > 0 ? "Add" : team ? "Invite all" : "Invite", {58.f, 16.f}, sent ? kit::Style::Ghost : team ? kit::Style::Good : kit::Style::Primary,
                                  this, team ? menu_selector(InviteFriendsPopup::onTeam) : menu_selector(InviteFriendsPopup::onInvite), 7.f);
            b->setTag(static_cast<int>(i));
            b->setEnabled(!sent);
            r.button(b, w - 36.f, 13.f);
        };
        for (std::size_t i = 0; i < m_teams.size(); ++i) line(m_teams[i], true, i);
        for (std::size_t i = 0; i < m_friends.size(); ++i) line(m_friends[i], false, i);
        list->finish();
    }
    void post(const std::string& path, matjson::Value body, std::int64_t key, const std::string& done) {
        Ref<InviteFriendsPopup> self = this;
        community::send("POST", path, body, [self, key, done](int status, matjson::Value const& res) {
            if (status != 200) {
                toast("Couldn't invite", res["error"].asString().unwrapOr("Try again later"), ToastKind::Error);
                return;
            }
            self->m_sent.insert(key);
            toast("Invite sent", done, ToastKind::Success);
            if (self->m_changed) self->m_changed();
            self->fill();
        });
    }
    void onInvite(CCObject* s) {
        const auto i = static_cast<std::size_t>(static_cast<CCNode*>(s)->getTag());
        if (i >= m_friends.size()) return;
        const auto to = num(m_friends[i], "account_id");
        const std::string name = str(m_friends[i], "username");
        if (m_team > 0) {
            post("/v1/teams/" + std::to_string(m_team) + "/invite", matjson::makeObject({{"account_id", to}}), to, name + " can accept in Friends");
            return;
        }
        std::string code, level;
        if (roomToShare(code, level)) post("/v1/invites", matjson::makeObject({{"to", to}, {"code", code}, {"level", level}}), to, name + " gets a notification");
    }
    void onTeam(CCObject* s) {
        const auto i = static_cast<std::size_t>(static_cast<CCNode*>(s)->getTag());
        std::string code, level;
        if (i >= m_teams.size() || !roomToShare(code, level)) return;
        const auto id = num(m_teams[i], "id");
        post("/v1/teams/" + std::to_string(id) + "/room", matjson::makeObject({{"code", code}, {"level", level}}), -id, "Everyone in " + str(m_teams[i], "name"));
    }
    void onDone(CCObject*) { this->onClose(nullptr); }
};

// A team: its chat, its members, and one button to bring everyone to your room.
class TeamPopup : public geode::Popup {
public:
    static TeamPopup* create(std::int64_t id) {
        auto* ret = new TeamPopup();
        ret->m_id = id;
        if (ret->init()) {
            ret->autorelease();
            return ret;
        }
        delete ret;
        return nullptr;
    }

private:
    static constexpr float kW = 460.f, kH = 290.f;
    std::int64_t m_id = 0;
    int m_status = 0;
    matjson::Value m_team;
    std::vector<matjson::Value> m_members;
    Chat m_chat;
    bool m_loading = false, m_busy = false, m_manage = false;
    int m_ticks = 0;
    float m_offset = 0.f;
    TextInput* m_input = nullptr;
    ScrollList* m_list = nullptr;
    CCLabelTTF* m_note = nullptr;
    std::vector<CCNode*> m_dyn;

    bool init() override {
        if (!Popup::init(kW, kH, "square02b_001.png", {0, 0, 80, 80})) return false;
        m_bgSprite->setVisible(false);
        if (m_closeBtn) m_closeBtn->setVisible(false);
        auto* panel = kit::card({kW, kH}, 14.f, kit::rgba(16, 18, 38, .98f), kit::rgba(kit::kViolet, .8f), 1.f);
        m_mainLayer->addChildAtPosition(panel, Anchor::Center);
        panel->setZOrder(-10);
        m_buttonMenu->addChildAtPosition(kit::button("", {20.f, 16.f}, kit::Style::Secondary, this, menu_selector(TeamPopup::onDone), 8.f, "close"), Anchor::TopRight,
                                         {-22.f, -21.f});
        m_mainLayer->addChildAtPosition(kit::card({314.f, 210.f}, 8.f, kit::rgba(30, 34, 66, 1.f), kit::rgba(kit::kViolet, .25f), .6f), Anchor::BottomLeft, {169.f, 145.f});
        m_mainLayer->addChildAtPosition(kit::card({116.f, 240.f}, 8.f, kit::rgba(30, 34, 66, 1.f), kit::rgba(kit::kViolet, .25f), .6f), Anchor::BottomLeft, {390.f, 130.f});
        m_list = ScrollList::create({302.f, 198.f});
        m_mainLayer->addChildAtPosition(m_list, Anchor::BottomLeft, {18.f, 46.f});
        m_note = kit::text("Loading...", 8.f, kit::kMuted);
        m_mainLayer->addChildAtPosition(m_note, Anchor::BottomLeft, {169.f, 145.f});
        m_mainLayer->addChildAtPosition(field({190.f, 20.f}), Anchor::BottomLeft, {163.f, 21.f});
        Ref<TeamPopup> self = this;
        m_input = lineInput(178.f, "Message the team...", 500, "", [self] { self->onSend(nullptr); });
        m_mainLayer->addChildAtPosition(m_input, Anchor::BottomLeft, {163.f, 21.f});
        m_buttonMenu->addChildAtPosition(kit::button("Picture", {52.f, 20.f}, kit::Style::Secondary, this, menu_selector(TeamPopup::onAttach), 6.8f, "eye"),
                                         Anchor::BottomLeft, {38.f, 21.f});
        m_buttonMenu->addChildAtPosition(kit::button("Send", {62.f, 20.f}, kit::Style::Primary, this, menu_selector(TeamPopup::onSend), 8.f), Anchor::BottomLeft,
                                         {294.f, 21.f});
        community::setOpenChat(-m_id);
        loadTeam();
        poll(0.f);
        this->schedule(schedule_selector(TeamPopup::poll), 3.f);
        this->schedule(schedule_selector(TeamPopup::older), .2f);
        m_chat.start = "The start of the team's chat";
        return true;
    }
    void onExit() override {
        community::setOpenChat(0);
        community::refreshInbox();
        loadFriends();  // the list of chats behind
        Popup::onExit();
    }
    std::string path(const std::string& rest = "") const { return "/v1/teams/" + std::to_string(m_id) + rest; }
    bool owner() const { return num(m_team, "owner") == static_cast<std::int64_t>(community::accountId()); }
    void setTeam(int status, matjson::Value const& body) {
        m_status = status;
        if (status == 200) {
            m_team = body;
            m_members = listOf(body, "members");
        }
        fill();
    }
    void loadTeam() {
        Ref<TeamPopup> self = this;
        community::get(path(), [self](int status, matjson::Value const& body) { self->setTeam(status, body); });
    }
    void put(CCNode* n, CCPoint at, bool button = false) {
        if (button) m_buttonMenu->addChildAtPosition(n, Anchor::BottomLeft, at);
        else m_mainLayer->addChildAtPosition(n, Anchor::BottomLeft, at);
        m_dyn.push_back(n);
    }
    CCLabelTTF* label(const std::string& s, float size, CCPoint at, ccColor3B c, int weight, float maxW) {
        auto* l = kit::text(s, size, c, weight);
        l->setAnchorPoint({0.f, .5f});
        if (l->getContentSize().width > maxW) l->setScale(maxW / l->getContentSize().width);
        put(l, at);
        return l;
    }
    void fill() {
        for (auto* n : m_dyn) n->removeFromParent();
        m_dyn.clear();
        if (m_status != 200) return;
        const std::string name = str(m_team, "name");
        int joined = 0;
        for (auto const& m : m_members) joined += flag(m, "pending") ? 0 : 1;
        put(kit::avatar(name, nameColor(name), 10.f), {23.f, 269.f});
        label(name, 10.f, {38.f, 273.f}, kit::kText, 1, 190.f);
        label("Team - " + std::to_string(joined) + (joined == 1 ? " member" : " members") + " - only the team sees this chat", 5.6f, {38.f, 262.f}, kit::kMuted, 0, 190.f);
        put(kit::button("Leave", {40.f, 15.f}, kit::Style::Ghost, this, menu_selector(TeamPopup::onLeave), 6.5f), {402.f, 269.f}, true);
        put(kit::button("Report", {42.f, 15.f}, kit::Style::Ghost, this, menu_selector(TeamPopup::onReport), 6.5f), {357.f, 269.f}, true);
        if (SessionManager::get()->roomCode()) {
            put(kit::button("Invite all to room", {92.f, 15.f}, kit::Style::Good, this, menu_selector(TeamPopup::onRoom), 6.5f, "room"), {286.f, 269.f}, true);
        }
        label("MEMBERS", 5.6f, {342.f, 240.f}, kit::kMuted, 1, 80.f);
        const bool mine = owner();
        auto* list = ScrollList::create({106.f, mine ? 178.f : 216.f}, &m_offset);
        put(list, {338.f, mine ? 54.f : 15.f});
        const float w = list->rowWidth();
        for (std::size_t i = 0; i < m_members.size(); ++i) {
            auto const& m = m_members[i];
            auto r = list->row(20.f, 2.f);
            const std::string who = str(m, "username");
            r.put(playerAvatar(who, m["avatar"], 7.5f), 10.f, 10.f);
            ccColor3B c = kit::kMuted;
            statusText(m, c);
            if (!flag(m, "pending")) {
                auto* dot = CCDrawNode::create();
                kit::fillCircle(dot, {0.f, 0.f}, 2.9f, kit::rgba(30, 34, 66, 1.f));
                kit::fillCircle(dot, {0.f, 0.f}, 2.1f, kit::rgba(c, 1.f));
                r.put(dot, 16.f, 4.5f);
            }
            const bool edit = m_manage && mine && !flag(m, "owner");
            r.text(who, 6.8f, 22.f, 14.f, flag(m, "pending") ? kit::kMuted : kit::kText, 1, edit ? w - 40.f : w - 24.f);
            const std::string role = str(m, "role");
            r.text(flag(m, "pending") ? "Invited" : flag(m, "owner") ? "Owner" + (role.empty() ? std::string() : " - " + role) : edit && role.empty() ? "Tap to set a role" : role.empty() ? "Member" : role,
                   5.4f, 22.f, 5.5f, kit::kMuted, 0, edit ? w - 40.f : w - 24.f);
            auto* open = hitArea({edit ? w - 18.f : w, 20.f}, this, edit ? menu_selector(TeamPopup::onRole) : menu_selector(TeamPopup::onMember), static_cast<int>(i));
            r.button(open, (edit ? w - 18.f : w) / 2.f, 10.f);
            if (edit) {
                auto* x = kit::button("", {15.f, 13.f}, kit::Style::Danger, this, menu_selector(TeamPopup::onRemove), 5.5f, "close");
                x->setTag(static_cast<int>(i));
                r.button(x, w - 8.f, 10.f);
            }
        }
        list->finish();
        if (mine) {
            put(kit::button(m_manage ? "Rename team" : "+ Add friends", {100.f, 16.f}, kit::Style::Primary, this,
                            m_manage ? menu_selector(TeamPopup::onRename) : menu_selector(TeamPopup::onAdd), 7.f),
                {390.f, 41.f}, true);
            put(kit::button(m_manage ? "Done" : "Manage team", {100.f, 16.f}, kit::Style::Secondary, this, menu_selector(TeamPopup::onManage), 7.f), {390.f, 22.f}, true);
        }
    }
    void poll(float) {
        if (++m_ticks % 7 == 0 && !m_manage) loadTeam();  // who is online
        if (m_loading) return;
        m_loading = true;
        Ref<TeamPopup> self = this;
        community::get(path("/messages") + (m_chat.last > 0 ? "?after=" + std::to_string(m_chat.last) : std::string()), [self](int status, matjson::Value const& body) {
            self->m_loading = false;
            const bool first = self->m_chat.last == 0;
            if (status == 200 && updateChat(self->m_chat, body)) self->draw(first);
            self->m_note->setString(status == 404 ? "You're not in this team anymore"
                                    : status != 200 && self->m_chat.messages.empty() ? "Can't reach the community server"
                                    : self->m_chat.messages.empty() ? "No messages yet - say hi to the team!" : "");
        });
    }
    void draw(bool toBottom) {
        fillBubbles(m_list, m_chat, true, this, menu_selector(TeamPopup::onPicture), menu_selector(TeamPopup::onDelete), toBottom);
    }
    void older(float) {
        if (!m_chat.more || m_chat.loadingOlder || m_chat.messages.empty() || m_list->fromTop() > 16.f) return;
        m_chat.loadingOlder = true;
        Ref<TeamPopup> self = this;
        community::get(path("/messages?before=" + std::to_string(num(m_chat.messages.front(), "id"))), [self](int status, matjson::Value const& body) {
            if (status == 200) {
                addOlder(self->m_chat, body);
                self->draw(false);
            }
            self->m_chat.loadingOlder = false;
        });
    }
    void onDelete(CCObject* s) {
        const auto i = static_cast<std::size_t>(static_cast<CCNode*>(s)->getTag());
        if (i >= m_chat.messages.size()) return;
        const auto id = num(m_chat.messages[i], "id");
        Ref<TeamPopup> self = this;
        community::send("DELETE", path("/messages/" + std::to_string(id)), matjson::Value::object(), [self, id](int status, matjson::Value const& res) {
            if (status != 200) {
                toast("Couldn't delete it", status == 0 ? "Can't reach the community server" : res["error"].asString().unwrapOr("Try again later"), ToastKind::Error);
                self->poll(0.f);
                return;
            }
            std::erase_if(self->m_chat.messages, [id](matjson::Value const& m) { return num(m, "id") == id; });
            self->draw(false);
        });
    }
    void later() {
        Ref<TeamPopup> self = this;
        queueInMainThread([self] { self->fill(); });
    }
    matjson::Value const* member(CCObject* s) const {
        const auto i = static_cast<std::size_t>(static_cast<CCNode*>(s)->getTag());
        return i < m_members.size() ? &m_members[i] : nullptr;
    }
    void onSend(CCObject*) { sendMessage(0); }
    void onAttach(CCObject*) {
        Ref<TeamPopup> self = this;
        sendPicture("team", "the team", [self](std::int64_t id) { self->sendMessage(id); });
    }
    void onPicture(CCObject* s) {
        const auto i = static_cast<std::size_t>(static_cast<CCNode*>(s)->getTag());
        if (i < m_chat.messages.size()) PicturePopup::open(m_chat.messages[i]["image"], num(m_chat.messages[i], "from") != static_cast<std::int64_t>(community::accountId()));
    }
    void sendMessage(std::int64_t image) {
        if (m_busy || !m_input) return;
        const std::string text = m_input->getString();
        if (text.empty() && image <= 0) return;
        m_busy = true;
        auto body = matjson::makeObject({{"body", text}});
        if (image > 0) body["image_id"] = image;
        Ref<TeamPopup> self = this;
        community::send("POST", path("/messages"), body, [self](int status, matjson::Value const& res) {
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
    void onMember(CCObject* s) {
        if (auto* m = member(s)) showProfile(num(*m, "account_id"));
    }
    void onAdd(CCObject*) {
        Ref<TeamPopup> self = this;
        if (auto* p = InviteFriendsPopup::create(m_id, [self] { self->loadTeam(); })) p->show();
    }
    void onManage(CCObject*) {
        m_manage = !m_manage;
        later();
    }
    void edit(FormPopup* form, matjson::Value body) {
        Ref<FormPopup> f = form;
        Ref<TeamPopup> self = this;
        community::send("PUT", path(), body, [self, f](int status, matjson::Value const& res) {
            if (status != 200) {
                f->failed(res["error"].asString().unwrapOr("Try again later"));
                return;
            }
            f->done();
            self->setTeam(status, res);
            loadFriends();
        });
    }
    void onRename(CCObject*) {
        Ref<TeamPopup> self = this;
        auto* p = FormPopup::create("Rename the team", "", {{"Team name", "Wave Chambers", 30, false, str(m_team, "name")}}, {}, false, "", "Save",
                                    [self](FormPopup* form, auto const& v, auto const&) { self->edit(form, matjson::makeObject({{"name", v[0]}})); });
        if (p) p->show();
    }
    void onRole(CCObject* s) {
        auto* m = member(s);
        if (!m) return;
        const auto id = num(*m, "account_id");
        Ref<TeamPopup> self = this;
        auto* p = FormPopup::create("Role of " + str(*m, "username"), "What they do in the team", {{"Role", "Decorator", 20, false, str(*m, "role")}}, {}, false, "", "Save",
                                    [self, id](FormPopup* form, auto const& v, auto const&) {
                                        self->edit(form, matjson::makeObject({{"account_id", id}, {"role", v[0]}}));
                                    });
        if (p) p->show();
    }
    void removeMember(std::int64_t id, bool me) {
        Ref<TeamPopup> self = this;
        community::send("DELETE", path("/members/" + std::to_string(id)), matjson::Value::object(), [self, me](int status, matjson::Value const& res) {
            if (status != 200) {
                toast("Team", res["error"].asString().unwrapOr("Try again later"), ToastKind::Error);
                return;
            }
            loadFriends();
            if (me) self->onClose(nullptr);
            else self->loadTeam();
        });
    }
    void onRemove(CCObject* s) {
        auto* m = member(s);
        if (!m) return;
        const auto id = num(*m, "account_id");
        Ref<TeamPopup> self = this;
        ui::quickPopup("Remove from the team?", str(*m, "username") + " won't see the team's chat anymore.", "Cancel", "Remove", [self, id](FLAlertLayer*, bool yes) {
            if (yes) self->removeMember(id, false);
        });
    }
    void onLeave(CCObject*) {
        Ref<TeamPopup> self = this;
        const bool last = m_members.size() <= 1;
        ui::quickPopup(last ? "Delete the team?" : "Leave the team?",
                                last ? "You're the only one in it: the team and its chat are deleted."
                                : owner() ? "The member who has been in it the longest becomes the owner." : "You won't see its chat anymore.",
                                "Cancel", last ? "Delete" : "Leave", [self](FLAlertLayer*, bool yes) {
                                    if (yes) self->removeMember(static_cast<std::int64_t>(community::accountId()), true);
                                });
    }
    void onReport(CCObject*) { reportMessage("team_message", m_chat.messages); }
    void onRoom(CCObject*) {
        std::string code, level;
        if (!roomToShare(code, level)) return;
        community::send("POST", path("/room"), matjson::makeObject({{"code", code}, {"level", level}}), [](int status, matjson::Value const& res) {
            if (status == 200) toast("Team invited", std::to_string(num(res, "invited")) + " member(s) get a Join button", ToastKind::Success);
            else toast("Couldn't invite", res["error"].asString().unwrapOr("Try again later"), ToastKind::Error);
        });
    }
    void onDone(CCObject*) { this->onClose(nullptr); }
};

void openTeam(std::int64_t id) {
    if (auto* p = id > 0 ? TeamPopup::create(id) : nullptr) p->show();
}

std::string recruitPath(int role) {
    static const char* roles[] = {"", "decorator", "layout", "playtester", "verifier"};
    return role > 0 && role < 5 ? std::string("/v1/recruit?role=") + roles[role] : std::string("/v1/recruit");
}
std::string forumPath(int cat, const std::string& q, int sort) {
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
        sep = "&";
    }
    if (sort == 1) p += sep + "sort=top";
    return p;
}
std::string showcasePath(int sort) {
    if (sort == 1) return "/v1/showcase?sort=top";
    if (sort == 2) return "/v1/showcase?filter=nexlevel";
    return "/v1/showcase";
}

// ---------------------------------------------------------------- notifications
// What a notification of the community server is about: its colour, icon and filter.
struct NoticeLook {
    const char* icon;
    ccColor3B color;
    int filter;  // 1 friends, 2 forum, 3 recruit, 4 staff
    const char* about;
};
NoticeLook noticeLook(matjson::Value const& n) {
    const auto kind = str(n, "kind");
    if (kind == "friend") return {"players", kit::kTeal, 1, "Friends"};
    if (kind == "team") return {"players", kit::kTeal, 1, "Team invite"};
    if (kind == "like") return {"heart", kPink, 2, "Forum"};
    if (kind == "reply") return {"chat", kPink, 2, "Forum"};
    if (kind == "request") return {"star", kGold, 3, "Recruit"};
    if (kind == "application") return {"players", kGold, 3, "Recruit"};
    if (kind == "frame") return {"star", kPink, 4, "Your profile"};
    if (kind == "warning") return {"warning", kGold, 4, "Staff"};
    if (kind == "picture") {
        const bool good = str(n, "text").find("was approved") != std::string::npos;
        return {good ? "check" : "error", good ? kit::kGood : kit::kDanger, 4, "Staff"};
    }
    return {"crown", kit::kViolet, 4, "Staff"};
}
// "Bob replied to "My level"" -> title "Bob replied to you"-style first line, what it's about below.
std::pair<std::string, std::string> noticeLines(matjson::Value const& n) {
    const auto text = str(n, "text");
    for (const char* mark : {" \"", " - ", ": "}) {
        const auto at = text.find(mark);
        if (at == std::string::npos || at < 6) continue;
        std::string rest = text.substr(at + std::strlen(mark));
        if (mark[1] == '"' && !rest.empty() && rest.back() == '"') rest.pop_back();
        std::string first = text.substr(0, at);
        if (mark[1] == '"') {
            if (first.ends_with(" in")) first.resize(first.size() - 3);
            if (first.ends_with(" to")) first += " your post";
            if (first.ends_with(" liked")) first += " your post";
        }
        if (!rest.empty()) return {first, rest};
    }
    return {text, noticeLook(n).about};
}
CCNode* noticeFace(matjson::Value const& n, float radius) {
    if (n["who"].isObject()) return playerAvatar(str(n["who"], "username"), n["who"]["avatar"], radius);
    const auto look = noticeLook(n);
    auto* node = CCNode::create();
    node->setContentSize({radius * 2.f, radius * 2.f});
    auto* box = kit::card({radius * 2.f, radius * 2.f}, radius * .6f, kit::rgba(look.color, .16f), kit::rgba(look.color, 0.f), 0.f);
    box->setPosition({radius, radius});
    node->addChild(box);
    if (auto* ic = kit::icon(look.icon, radius * 1.15f, look.color)) {
        ic->setPosition({radius, radius});
        node->addChild(ic);
    }
    return node;
}

// The main menu's NexLevel menu on that tab: the open one, or a new one.
void showMenuTab(NexMenu::Tab tab) {
    auto* scene = CCDirector::sharedDirector()->getRunningScene();
    if (!scene || LevelEditorLayer::get() || PlayLayer::get()) return;
    for (auto* child : CCArrayExt<CCNode*>(scene->getChildren())) {
        if (auto* menu = typeinfo_cast<NexMenu*>(child)) {
            menu->openTab(tab);
            return;
        }
    }
    if (auto* menu = NexMenu::create(false)) {
        menu->show();
        menu->openTab(tab);
    }
}
// Recruit and Friends are tabs of the main menu's NexLevel: from the editor there is nowhere to go.
bool canOpenNotice(matjson::Value const& n) {
    const auto kind = str(n, "kind");
    if (kind == "like" || kind == "reply") return num(n, "ref") > 0;
    if (kind == "friend") return num(n, "ref") > 0;
    if (kind == "team" || kind == "request" || kind == "application") return !LevelEditorLayer::get() && !PlayLayer::get();
    return false;
}
void openNotice(matjson::Value const& n) {
    const auto kind = str(n, "kind");
    const auto ref = num(n, "ref");
    if (!canOpenNotice(n)) return;
    if (kind == "like" || kind == "reply") {
        if (auto* p = ThreadPopup::create(ref)) p->show();
    } else if (kind == "friend") {
        if (auto* p = ProfileViewPopup::create(ref)) p->show();
    } else if (kind == "team") {
        showMenuTab(NexMenu::Tab::Friends);
    } else {
        showMenuTab(NexMenu::Tab::Recruit);
    }
}

// What shows up as a notification: two settings of this PC, three of the community account.
class NoticeSettingsPopup : public geode::Popup {
public:
    static void open() {
        auto* ret = new NoticeSettingsPopup();
        if (ret->init()) {
            ret->autorelease();
            ret->show();
        } else {
            delete ret;
        }
    }

private:
    static constexpr float kW = 320.f, kH = 236.f;
    struct Option {
        const char* key;
        const char* title;
        const char* text;
        bool account;
    };
    static constexpr Option kOptions[] = {{"quiet-playing", "Don't disturb while playing", "They wait until you leave the level", false},
                                          {"toast-sound", "Sound", "A soft sound with each one", false},
                                          {"replies", "Replies and likes", "On what you wrote in the forum", true},
                                          {"applications", "Applications", "Someone applies to your Recruit request", true},
                                          {"requests", "Requests for my skills", "New Recruit requests that fit your profile", true}};
    bool init() override {
        if (!Popup::init(kW, kH, "square02b_001.png", {0, 0, 80, 80})) return false;
        m_bgSprite->setVisible(false);
        if (m_closeBtn) m_closeBtn->setVisible(false);
        auto* panel = kit::card({kW, kH}, 14.f, kit::rgba(16, 18, 38, .98f), kit::rgba(kit::kViolet, 1.f), 1.f);
        m_mainLayer->addChildAtPosition(panel, Anchor::Center);
        panel->setZOrder(-10);
        m_mainLayer->addChildAtPosition(kit::text("What to show", 12.f, kit::kText, 1), Anchor::Top, {0.f, -21.f});
        m_buttonMenu->addChildAtPosition(kit::button("", {20.f, 16.f}, kit::Style::Ghost, this, menu_selector(NoticeSettingsPopup::onDone), 8.f, "close"),
                                         Anchor::TopRight, {-21.f, -20.f});
        float y = kH - 56.f;
        const bool logged = community::state() == community::State::LoggedIn;
        for (int i = 0; i < 5; ++i, y -= 37.f) {
            auto const& o = kOptions[i];
            m_mainLayer->addChildAtPosition(kit::card({kW - 28.f, 33.f}, 9.f, kit::rgba(30, 34, 66, .9f), kit::rgba(kit::kViolet, .3f), .6f), Anchor::BottomLeft, {kW / 2.f, y});
            auto* title = kit::text(o.title, 8.5f, kit::kText, 1);
            title->setAnchorPoint({0.f, .5f});
            m_mainLayer->addChildAtPosition(title, Anchor::BottomLeft, {26.f, y + 6.f});
            auto* text = kit::text(o.account && !logged ? "Log in to Geometry Dash first" : o.text, 6.5f, kit::kMuted);
            text->setAnchorPoint({0.f, .5f});
            m_mainLayer->addChildAtPosition(text, Anchor::BottomLeft, {26.f, y - 6.f});
            if (o.account && !logged) continue;
            auto* t = kit::Toggle::create(isOn(o));
            auto* item = CCMenuItemSpriteExtra::create(t, this, menu_selector(NoticeSettingsPopup::onToggle));
            item->setTag(i);
            item->setUserObject("toggle"_spr, t);
            m_buttonMenu->addChildAtPosition(item, Anchor::BottomLeft, {kW - 38.f, y});
        }
        return true;
    }
    static bool isOn(Option const& o) {
        return o.account ? community::me()["notify"][o.key].asBool().unwrapOr(true) : Mod::get()->getSettingValue<bool>(o.key);
    }
    void onToggle(CCObject* sender) {
        auto* item = static_cast<CCNode*>(sender);
        auto const& o = kOptions[item->getTag()];
        Ref<kit::Toggle> toggle = static_cast<kit::Toggle*>(item->getUserObject("toggle"_spr));
        if (!toggle) return;
        const bool on = !toggle->isOn();
        toggle->setOn(on);
        if (!o.account) {
            Mod::get()->setSettingValue<bool>(o.key, on);
            return;
        }
        // The three of the account go together: the others stay as they are shown.
        auto notify = matjson::Value::object();
        for (auto* child : CCArrayExt<CCNode*>(m_buttonMenu->getChildren())) {
            auto* t = static_cast<kit::Toggle*>(child->getUserObject("toggle"_spr));
            if (t && kOptions[child->getTag()].account) notify[kOptions[child->getTag()].key] = t->isOn();
        }
        community::send("PUT", "/v1/me", matjson::makeObject({{"notify", notify}}), [toggle, on](int status, matjson::Value const& res) {
            if (status == 200) {
                community::refreshMe();
                return;
            }
            toggle->setOn(!on);
            toast("Couldn't save", status == 0 ? "Can't reach the community server" : res["error"].asString().unwrapOr("Try again later"), ToastKind::Error);
        });
    }
    void onDone(CCObject*) { this->onClose(nullptr); }
};

// The bell: every notification of the last weeks, by day.
class NotificationsPopup : public geode::Popup {
public:
    static void open() {
        auto* ret = new NotificationsPopup();
        if (ret->init()) {
            ret->autorelease();
            ret->show();
        } else {
            delete ret;
        }
    }

private:
    static constexpr float kW = 460.f, kH = 290.f;
    std::vector<matjson::Value> m_items;
    int m_status = 0, m_filter = 0;
    bool m_busy = false;
    float m_scrollAt = 0.f;
    std::vector<CCNode*> m_dyn;

    bool init() override {
        if (!Popup::init(kW, kH, "square02b_001.png", {0, 0, 80, 80})) return false;
        m_bgSprite->setVisible(false);
        if (m_closeBtn) m_closeBtn->setVisible(false);
        auto* panel = kit::card({kW, kH}, 14.f, kit::rgba(16, 18, 38, .98f), kit::rgba(kit::kViolet, 1.f), 1.f);
        m_mainLayer->addChildAtPosition(panel, Anchor::Center);
        panel->setZOrder(-10);
        if (auto* ic = kit::icon("bell", 14.f, kit::kViolet)) m_mainLayer->addChildAtPosition(ic, Anchor::TopLeft, {24.f, -22.f});
        auto* title = kit::text("Notifications", 12.f, kit::kText, 1);
        title->setAnchorPoint({0.f, .5f});
        m_mainLayer->addChildAtPosition(title, Anchor::TopLeft, {36.f, -22.f});
        m_buttonMenu->addChildAtPosition(kit::button("", {20.f, 16.f}, kit::Style::Secondary, this, menu_selector(NotificationsPopup::onDone), 8.f, "close"), Anchor::TopRight,
                                         {-22.f, -22.f});
        m_buttonMenu->addChildAtPosition(kit::button("What to show", {78.f, 16.f}, kit::Style::Secondary, this, menu_selector(NotificationsPopup::onSettings), 7.f, "settings"),
                                         Anchor::TopRight, {-75.f, -22.f});
        m_buttonMenu->addChildAtPosition(kit::button("Mark all as read", {88.f, 16.f}, kit::Style::Secondary, this, menu_selector(NotificationsPopup::onRead), 7.f, "check"),
                                         Anchor::TopRight, {-162.f, -22.f});
        load();
        fill();
        return true;
    }
    // Seen: next time they are not new any more.
    void onExit() override {
        if (unread() > 0) markRead();
        Popup::onExit();
    }
    void load() {
        if (community::state() != community::State::LoggedIn) return;
        Ref<NotificationsPopup> self = this;
        community::get("/v1/notifications", [self](int status, matjson::Value const& body) {
            self->m_status = status == 0 ? -1 : status;
            self->m_items = listOf(body, "notifications");
            if (self->getParent()) self->fill();
        });
    }
    static bool isNew(matjson::Value const& n) { return num(n, "read") == 0; }
    int unread() const { return static_cast<int>(std::count_if(m_items.begin(), m_items.end(), isNew)); }
    static void markRead() {
        community::clearUnreadNotifications();
        community::send("POST", "/v1/notifications/read", matjson::Value::object(), nullptr);
    }
    void put(CCNode* n, CCPoint at, bool button = false) {
        if (button) m_buttonMenu->addChildAtPosition(n, Anchor::BottomLeft, at);
        else m_mainLayer->addChildAtPosition(n, Anchor::BottomLeft, at);
        m_dyn.push_back(n);
    }
    void later() {
        Ref<NotificationsPopup> self = this;
        queueInMainThread([self] {
            if (self->getParent()) self->fill();
        });
    }
    void fill() {
        for (auto* n : m_dyn) n->removeFromParent();
        m_dyn.clear();
        if (const int n = unread(); n > 0) {
            auto* chip = kit::chip(std::to_string(n) + " new", kPink, 6.5f);
            put(chip, {120.f + chip->getContentSize().width / 2.f, kH - 22.f});
        }
        static const char* names[] = {"All", "Friends", "Forum", "Recruit", "Staff"};
        const ccColor3B colors[] = {kit::kViolet, kit::kTeal, kPink, kGold, kit::kViolet};
        float x = 16.f;
        for (int i = 0; i < 5; ++i) {
            auto* b = chipButton(names[i], colors[i], m_filter == i, this, menu_selector(NotificationsPopup::onFilter), i);
            const float w = b->getContentSize().width;
            put(b, {x + w / 2.f, kH - 45.f}, true);
            x += w + 4.f;
        }
        std::vector<std::size_t> shown;
        for (std::size_t i = 0; i < m_items.size(); ++i) {
            if (m_filter == 0 || noticeLook(m_items[i]).filter == m_filter) shown.push_back(i);
        }
        if (shown.empty()) {
            const char* text = community::state() != community::State::LoggedIn ? "Log in to Geometry Dash to get notifications"
                               : m_status == 0                                 ? "Loading..."
                               : m_status != 200                               ? "Can't reach the community server"
                                                                               : "Nothing here yet";
            put(kit::text(text, 8.5f, kit::kMuted), {kW / 2.f, kH / 2.f - 14.f});
            return;
        }
        auto* list = ScrollList::create({kW - 28.f, kH - 76.f}, &m_scrollAt);
        put(list, {15.f, 14.f});
        const float w = list->rowWidth();
        std::string day;
        for (const auto i : shown) {
            auto const& n = m_items[i];
            if (const auto d = dayOf(num(n, "created")); d != day) {
                day = d;
                list->row(12.f, 2.f).text(d, 6.5f, 3.f, 5.f, kit::kMuted, 1);
            }
            constexpr float h = 28.f;
            const auto look = noticeLook(n);
            const bool fresh = isNew(n);
            auto r = list->row(h);
            r.put(kit::card({w, h}, 7.f, kit::rgba(30, 34, 66, 1.f), fresh ? kit::rgba(look.color, .9f) : kit::rgba(kit::kViolet, .3f), .6f), w / 2.f, h / 2.f);
            auto* face = noticeFace(n, 8.5f);
            face->setAnchorPoint({.5f, .5f});
            r.put(face, 16.f, h / 2.f);
            if (fresh) {
                auto* dot = CCDrawNode::create();
                kit::fillCircle(dot, {0.f, 0.f}, 2.2f, kit::rgba(kPink));
                r.put(dot, w - 8.f, h / 2.f);
            }
            r.text(timeOf(num(n, "created")), 6.f, w - 15.f, h / 2.f, kit::kMuted, 0, 0.f, {1.f, .5f});
            float right = w - 40.f;
            const int tag = static_cast<int>(i) * 10;
            auto button = [&](const char* s, float bw, kit::Style st, int action) {
                auto* b = kit::button(s, {bw, 14.f}, st, this, menu_selector(NotificationsPopup::onRow), 6.5f);
                b->setTag(tag + action);
                r.button(b, right - bw / 2.f, h / 2.f);
                right -= bw + 4.f;
            };
            const auto kind = str(n, "kind");
            if (flag(n, "pending") && (kind == "friend" || kind == "team")) {
                button("Decline", 40.f, kit::Style::Secondary, 2);
                button("Accept", 40.f, kit::Style::Primary, 1);
            } else if (canOpenNotice(n)) {
                button(kind == "friend" ? "Profile" : "Open", 38.f, kit::Style::Secondary, 0);
            }
            const auto [title, about] = noticeLines(n);
            const float room = right - 32.f;
            r.text(shorten(title, 70), 7.5f, 29.f, h / 2.f + 5.f, kit::kText, 1, room);
            r.text(shorten(about, 90), 6.f, 29.f, h / 2.f - 5.5f, kit::kMuted, 0, room);
        }
        list->finish();
    }
    void onFilter(CCObject* sender) {
        m_filter = static_cast<CCNode*>(sender)->getTag();
        m_scrollAt = 0.f;
        later();
    }
    void onRow(CCObject* sender) {
        const int tag = static_cast<CCNode*>(sender)->getTag();
        const auto i = static_cast<std::size_t>(tag / 10);
        if (i >= m_items.size() || m_busy) return;
        const auto n = m_items[i];
        if (tag % 10 == 0) {
            const auto kind = str(n, "kind");
            const bool tab = kind == "team" || kind == "request" || kind == "application";
            if (tab) this->onClose(nullptr);  // the tab is behind this window
            queueInMainThread([n] { openNotice(n); });
            return;
        }
        const bool accept = tag % 10 == 1, team = str(n, "kind") == "team";
        const auto ref = std::to_string(num(n, "ref"));
        const std::string path = !team ? "/v1/friends/" + ref : "/v1/teams/" + ref + (accept ? "/join" : "/members/" + std::to_string(community::accountId()));
        m_busy = true;
        Ref<NotificationsPopup> self = this;
        community::send(accept ? "POST" : "DELETE", path, matjson::Value::object(), [self, accept, team](int status, matjson::Value const& res) {
            self->m_busy = false;
            if (status != 200) {
                toast("Notifications", status == 0 ? "Can't reach the community server" : res["error"].asString().unwrapOr("Try again later"), ToastKind::Error);
                return;
            }
            if (accept) toast(team ? "You're in the team" : "You're friends now", "", ToastKind::Success);
            community::refreshInbox();
            self->load();
        });
    }
    void onRead(CCObject*) {
        if (unread() == 0) return;
        markRead();
        for (auto& n : m_items) n["read"] = 1;
        later();
    }
    void onSettings(CCObject*) { NoticeSettingsPopup::open(); }
    void onDone(CCObject*) { this->onClose(nullptr); }
};

} // namespace

// ---------------------------------------------------------------- notifications that come as cards
namespace community {

void showNotice(matjson::Value const& n) {
    const auto look = noticeLook(n);
    const auto [title, about] = noticeLines(n);
    Toast t;
    t.title = title;
    t.text = about;
    t.kind = str(n, "kind") == "warning" ? ToastKind::Warning
             : look.filter == 2          ? ToastKind::Chat
             : str(n, "kind") == "picture" ? (std::string(look.icon) == "check" ? ToastKind::Success : ToastKind::Error)
                                         : ToastKind::Info;
    t.face = [n] { return noticeFace(n, 8.5f); };
    if (canOpenNotice(n)) {
        t.actions.push_back({"Open", [n] { openNotice(n); }});
        t.actions.push_back({"Later", nullptr});
    }
    toast(std::move(t));
}

void showMessageNotice(matjson::Value const& from, std::int64_t n) {
    const auto name = str(from, "username");
    const auto account = num(from, "account_id");
    const matjson::Value avatar = from["avatar"];
    Toast t;
    t.title = name.empty() ? "A friend" : name;
    t.text = n > 1 ? std::to_string(n) + " new messages" : "New message";  // never the text: it can still be deleted
    t.kind = ToastKind::Chat;
    t.face = [name, avatar] { return playerAvatar(name, avatar, 8.5f); };
    t.actions.push_back({"Reply", [account, name, avatar] {
                             if (auto* p = DmPopup::create(account, name, avatar)) p->show();
                         }});
    t.actions.push_back({"Later", nullptr});
    toast(std::move(t));
}

void showTeamNotice(matjson::Value const& team) {
    const auto id = num(team, "id");
    Toast t;
    t.title = str(team, "name");
    t.text = "New message in the team";
    t.kind = ToastKind::Chat;
    t.actions.push_back({"Reply", [id] {
                             if (auto* p = TeamPopup::create(id)) p->show();
                         }});
    t.actions.push_back({"Later", nullptr});
    toast(std::move(t));
}

void showInviteNotice(matjson::Value const& inv, std::function<void()> join) {
    const auto name = str(inv, "username"), level = str(inv, "level");
    const matjson::Value avatar = inv["avatar"];
    Toast t;
    t.title = (name.empty() ? std::string("A friend") : name) + " invites you";
    t.text = level.empty() ? "Build together in their room" : "Build together on " + level;
    t.face = [name, avatar] { return playerAvatar(name, avatar, 8.5f); };
    if (LevelEditorLayer::get()) t.text += " - join from the main menu, in Friends";  // not from inside another level
    else t.actions = {{"Join", std::move(join)}, {"Later", nullptr}};
    toast(std::move(t));
}

} // namespace community

void NexMenu::onNotifications(CCObject*) { NotificationsPopup::open(); }
void NexMenu::onNoticeSettings(CCObject*) { NoticeSettingsPopup::open(); }

// ---------------------------------------------------------------- header

void NexMenu::buildCommunityHeader() {
    if (!m_fromEditor) {
        addButton(kit::button("Support", {60.f, 20.f}, kit::Style::Ghost, this, menu_selector(NexMenu::onSupport), 7.5f, "heart"), 226.f, H - 25.f);
    }
    const auto st = community::state();
    if (st == community::State::Off) return;
    // the bell, with how many are new
    auto* bell = addButton(kit::button("", {24.f, 20.f}, kit::Style::Ghost, this, menu_selector(NexMenu::onNotifications), 8.f, "bell"), 174.f, H - 25.f);
    if (const int n = community::inbox().notifications; n > 0) {
        // on the button itself: the menu of buttons is drawn above everything else in the window
        const std::string count = n > 99 ? "99+" : std::to_string(n);
        auto* label = kit::text(count, 6.f, kit::kText, 1);
        const CCSize size{std::max(10.f, label->getContentSize().width + 5.f), 10.f};
        auto* badge = kit::pill(size, kit::rgba(kPink), kit::rgba(kPink), 0.f);
        label->setPosition({size.width / 2.f, size.height / 2.f});
        badge->addChild(label, 3);
        badge->setPosition({bell->getContentSize().width - 1.5f, bell->getContentSize().height - 1.f});
        bell->addChild(badge, 10);
    }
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
        case community::State::LoggedIn:
            if (community::me()["rules_accepted"].isBool() && !flag(community::me(), "rules_accepted")) {
                RulesPopup::open();  // read once before the first post
                return false;
            }
            return true;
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

// ---------------------------------------------------------------- Recruit

void NexMenu::buildRecruit() {
    load(g_recruit, recruitPath(m_recruitRole), "requests");

    static const char* names[] = {"All", "Decorators", "Layout builders", "Playtesters", "Verifiers"};
    static const char* keys[] = {"", "decorator", "layout", "playtester", "verifier"};
    float x = 16.f;
    for (int i = 0; i < 5; ++i) {
        auto* b = chipButton(names[i], i == 0 ? kit::kViolet : roleColor(keys[i]), m_recruitRole == i, this, menu_selector(NexMenu::onCommunityFilter), i);
        const float w = b->getContentSize().width;
        addButton(b, x + w / 2.f, kTop - 10.f);
        x += w + 4.f;
    }
    addButton(helpButton(this, menu_selector(NexMenu::onCommunityHelp), 1), x + 9.f, kTop - 10.f);
    addButton(kit::button("+ New request", {84.f, 18.f}, kit::Style::Primary, this, menu_selector(NexMenu::onNewRequest), 7.8f), W - 58.f, kTop - 10.f);

    auto stateAt = [this](const std::string& s) {
        addText(s, 9.f, W / 2.f, 110.f, kit::kMuted, 0, {.5f, .5f});
        if (!g_recruit.error.empty()) {
            addButton(kit::button("Retry", {60.f, 18.f}, kit::Style::Secondary, this, menu_selector(NexMenu::onCommunityRetry), 7.5f), W / 2.f, 88.f);
        }
    };
    if (g_recruit.loading && !g_recruit.loaded) return stateAt("Loading...");
    if (!g_recruit.error.empty()) return stateAt(g_recruit.error);
    if (g_recruit.items.empty()) return stateAt("No open requests - post the first one!");

    static float offsets[5] = {};
    auto* list = add(ScrollList::create({W - 26.f, 176.f}, &offsets[std::clamp(m_recruitRole, 0, 4)]), 14.f, 8.f);
    const float w = list->rowWidth();
    constexpr float h = 60.f, tx = 100.f, side = 84.f;  // text's left edge, width of the column on the right
    const float room = w - tx - side - 8.f;
    for (std::size_t i = 0; i < g_recruit.items.size(); ++i) {
        auto const& r = g_recruit.items[i];
        const int tag = static_cast<int>(i);
        auto row = list->row(h, 4.f);
        row.put(kit::card({w, h}, 9.f, kit::rgba(30, 34, 66, 1.f), kit::rgba(kit::kViolet, .3f), .6f), w / 2.f, h / 2.f);
        row.put(thumbnail(str(r, "level_name"), {84.f, 48.f}, num(r, "image_id")), 49.f, h / 2.f);

        // name, and what it is on a dark label
        const auto info = str(r, "info");
        auto* title = row.text(shorten(str(r, "level_name"), 40), 9.3f, tx, 49.5f, kit::kText, 1, info.empty() ? room : room * .55f);
        if (!info.empty()) {
            const float left = tx + title->getContentSize().width * title->getScale() + 5.f;
            auto* t = kit::text(shorten(info, 60), 5.8f, {185, 190, 221});
            const float space = tx + room - left - 9.f;
            if (t->getContentSize().width > space) t->setScale(space / t->getContentSize().width);
            const CCSize size{t->getContentSize().width * t->getScale() + 9.f, 9.5f};
            auto* back = kit::pill(size, kit::rgba(15, 18, 48, 1.f), kit::rgba(15, 18, 48, 1.f), 0.f);
            t->setPosition({size.width / 2.f, size.height / 2.f});
            back->addChild(t, 3);
            row.put(back, left + size.width / 2.f, 49.5f);
        }
        // who
        auto* face = playerAvatar(str(r, "author_name"), r["author_avatar"], 5.2f);
        face->setAnchorPoint({.5f, .5f});
        row.put(face, tx + 5.2f, 37.f);
        auto* who = nameRow(str(r, "author_name"), isDevAccount(r["author_badges"]), 6.6f, kit::kText, 110.f, false);
        row.put(who, tx + 13.f, 37.f);
        row.text(ago(num(r, "created")), 6.2f, tx + 17.f + who->getContentSize().width, 37.f, kit::kMuted);
        row.button(hitArea({who->getContentSize().width + 16.f, 12.f}, this, menu_selector(NexMenu::onOpenAuthor), tag), tx + who->getContentSize().width / 2.f + 7.f, 37.f);

        row.text(shorten(str(r, "description"), 110), 6.4f, tx, 25.5f, {213, 217, 242}, 0, room);
        float cx = tx;
        for (auto const& role : strings(r["roles"])) {
            auto* c = roleChip(role);
            const float cw = c->getContentSize().width;
            row.put(c, cx + cw / 2.f, 12.5f);
            cx += cw + 3.f;
        }

        // how many applied, and the button
        const float bx = w - side / 2.f - 4.f;
        auto* count = kit::text(std::to_string(num(r, "applied")) + " applied", 6.2f, kit::kMuted);
        const float cw = count->getContentSize().width;
        row.put(count, bx + 5.f, 41.f);
        if (auto* ic = kit::icon("players", 7.f, kit::kMuted)) row.put(ic, bx - cw / 2.f - 1.5f, 41.f);
        const bool mine = community::accountId() != 0 && num(r, "author") == static_cast<std::int64_t>(community::accountId());
        if (!mine && flag(r, "me_applied")) {
            auto* done = kit::text("Applied", 7.6f, kit::kGood, 1);
            row.put(done, bx + 5.f, 23.f);
            if (auto* ic = kit::icon("check", 8.f, kit::kGood)) row.put(ic, bx - done->getContentSize().width / 2.f - 2.f, 23.f);
            continue;
        }
        auto* b = mine ? kit::button("Applicants", {74.f, 18.f}, kit::Style::Secondary, this, menu_selector(NexMenu::onRecruitManage), 7.4f, "players")
                       : kit::button("Apply", {64.f, 18.f}, kit::Style::Primary, this, menu_selector(NexMenu::onRecruitApply), 8.2f);
        b->setTag(tag);
        row.button(b, bx, 23.f);
    }
    list->finish();
}

// ---------------------------------------------------------------- Players tab (in a room)
void NexMenu::buildPlayers() {
    auto* sm = SessionManager::get();
    auto peers = sm->peers();
    if (peers.empty()) {
        buildEmptyRoomState("players", "Players", "Everyone in your room, their ping, Follow and the host tools.");
        return;
    }
    const auto self = sm->selfId();
    const bool host = sm->role() == Role::Host;
    std::map<sync::PeerId, std::size_t> placed;  // objects in the level per player (credits)
    if (const auto* room = sm->view()) {
        for (const auto& [id, _] : room->objects()) {
            if (!sync::isLevelSettings(id)) ++placed[id.peer()];
        }
    }
    static float offset = 0.f;
    auto* list = add(ScrollList::create({W - 26.f, 178.f}, &offset), 14.f, 28.f);
    const float w = list->rowWidth();
    constexpr float h = 33.f;
    for (const auto& p : peers) {
        auto row = list->row(h, 3.f);
        row.put(kit::card({w, h}, 10.f, kit::rgba(30, 34, 66, .85f), kit::rgba(kit::kViolet, .28f), .6f), w / 2.f, h / 2.f);
        const auto color = ui::peerColor(p.id);
        auto* face = community::accountAvatar(p.accountId, p.name, color, 11.5f);
        face->setAnchorPoint({.5f, .5f});
        row.put(face, 21.f, h / 2.f);
        if (p.accountId != 0) {  // the picture opens the profile
            auto* tap = hitArea({26.f, 26.f}, this, menu_selector(NexMenu::onProfile), static_cast<int>(p.accountId));
            row.button(tap, 21.f, h / 2.f);
        }
        const bool isSelf = self && p.id == *self;
        const bool isHost = p.id == session::SessionHost::kHostPeer;
        const bool spectator = p.role == session::PeerRole::Spectator, coHost = p.role == session::PeerRole::CoHost;
        auto* name = row.text(p.name, 8.6f, 39.f, h / 2.f + 5.5f, kit::kText, 1, 96.f);
        auto* chip = kit::chip(isHost ? "Host" : coHost ? "Co-host" : spectator ? "Spectator" : p.viewOnly ? "View only" : "Player",
                               isHost ? kit::kViolet : coHost ? kit::kTeal : spectator || p.viewOnly ? kit::kWarn : kit::kMuted, 5.2f);
        row.put(chip, 44.f + name->getContentSize().width * name->getScale() + chip->getContentSize().width / 2.f, h / 2.f + 5.5f);
        std::string doing = isSelf ? "you" : spectator ? "Watching" : sm->isTesting(p.id) ? "Testing the level" : "Editing";
        if (auto it = placed.find(p.id); it != placed.end()) doing += " - " + std::to_string(it->second) + (it->second == 1 ? " object" : " objects");
        row.text(doing, 6.2f, 39.f, h / 2.f - 7.f, kit::kMuted, 0, 130.f);
        if (isSelf) continue;

        // from the right: Manage, Profile, Follow, ping
        float right = w - 8.f;
        auto button = [&](const char* caption, float bw, kit::Style style, SEL_MenuHandler sel, int tag, const char* icon = nullptr) {
            auto* b = kit::button(caption, {bw, 17.f}, style, this, sel, 7.f, icon);
            b->setTag(tag);
            row.button(b, right - bw / 2.f, h / 2.f);
            right -= bw + 5.f;
        };
        // Host: everyone; co-host: players who are not the host or another co-host.
        if (host ? !isHost : sm->selfCoHost() && !isHost && !coHost) button("Manage", 48.f, kit::Style::Secondary, menu_selector(NexMenu::onManage), p.id);
        if (p.accountId != 0) button("Profile", 46.f, kit::Style::Secondary, menu_selector(NexMenu::onProfile), static_cast<int>(p.accountId));
        if (m_fromEditor) {
            bool here = false;
            for (auto& pr : sm->presences()) here = here || pr.peer == p.id;
            const bool following = sm->following() == p.id;
            if (here) button(following ? "Stop" : "Follow", 56.f, following ? kit::Style::Primary : kit::Style::Secondary, menu_selector(NexMenu::onFollow), p.id, "eye");
        }
        auto* ping = row.text(isHost ? "host" : "...", 7.4f, right - 17.f, h / 2.f, kit::kMuted, 1, 0.f, {.5f, .5f});
        if (!isHost) m_pingRows.push_back({p.id, ping, nullptr});
    }
    list->finish();
    addButton(kit::button("Copy credits", {74.f, 16.f}, kit::Style::Secondary, this, menu_selector(NexMenu::onCopyCredits), 6.8f), 53.f, 15.f);
    addText("Tap a picture to open the profile", 6.3f, W / 2.f - 20.f, 15.f, kit::kMuted, 0, {.5f, .5f});
    float right = W - 16.f;
    if (host) {
        addButton(kit::button("Bans (" + std::to_string(sm->savedBans().size()) + ")", {54.f, 16.f}, kit::Style::Secondary, this, menu_selector(NexMenu::onBans), 6.8f),
                  right - 27.f, 15.f);
        right -= 59.f;
    }
    addButton(kit::button("Invite friends", {82.f, 16.f}, kit::Style::Primary, this, menu_selector(NexMenu::onInviteFriends), 6.8f, "players"), right - 41.f, 15.f);
}

// ---------------------------------------------------------------- Forum

void NexMenu::buildForum() {
    load(g_forum, forumPath(m_forumCategory, m_forumQuery, m_forumSort), "posts");

    // search, order, new post
    add(field({128.f, 18.f}), 80.f, kTop - 10.f);
    m_searchInput = TextInput::create(118.f, "Search the forum...", "chatFont.fnt");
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
    add(m_searchInput, 80.f, kTop - 10.f);
    addButton(kit::button("Go", {26.f, 17.f}, kit::Style::Secondary, this, menu_selector(NexMenu::onForumSearch), 7.f), 161.f, kTop - 10.f);
    const char* orders[] = {"Newest", "Most liked"};
    for (int i = 0; i < 2; ++i) {
        auto* b = kit::button(orders[i], {i == 0 ? 46.f : 56.f, 17.f}, m_forumSort == i ? kit::Style::Primary : kit::Style::Secondary, this, menu_selector(NexMenu::onForumSort), 7.f);
        b->setTag(i);
        addButton(b, i == 0 ? 202.f : 257.f, kTop - 10.f);
    }
    addButton(helpButton(this, menu_selector(NexMenu::onCommunityHelp), 2), 300.f, kTop - 10.f);
    addButton(kit::button("Rules", {48.f, 17.f}, kit::Style::Secondary, this, menu_selector(NexMenu::onRules), 7.f, "crown"), 337.f, kTop - 10.f);
    addButton(kit::button("+ New post", {76.f, 18.f}, kit::Style::Primary, this, menu_selector(NexMenu::onNewPost), 7.8f), W - 54.f, kTop - 10.f);

    static const char* names[] = {"All", "Help", "Feedback", "Showoff", "Off-topic"};
    static const char* keys[] = {"", "help", "feedback", "showoff", "offtopic"};
    float x = 16.f;
    for (int i = 0; i < 5; ++i) {
        auto* b = chipButton(names[i], i == 0 ? kit::kViolet : categoryColor(keys[i]), m_forumCategory == i, this, menu_selector(NexMenu::onCommunityFilter), i);
        const float w = b->getContentSize().width;
        addButton(b, x + w / 2.f, kTop - 30.f);
        x += w + 4.f;
    }

    auto stateAt = [this](const std::string& s) {
        addText(s, 9.f, W / 2.f, 100.f, kit::kMuted, 0, {.5f, .5f});
        if (!g_forum.error.empty()) {
            addButton(kit::button("Retry", {60.f, 18.f}, kit::Style::Secondary, this, menu_selector(NexMenu::onCommunityRetry), 7.5f), W / 2.f, 78.f);
        }
    };
    if (g_forum.loading && !g_forum.loaded) return stateAt("Loading...");
    if (!g_forum.error.empty()) return stateAt(g_forum.error);
    if (g_forum.items.empty()) return stateAt(m_forumQuery.empty() ? "No posts yet - start the first one!" : "Nothing found");

    static float offsets[5] = {};
    auto* list = add(ScrollList::create({W - 26.f, 157.f}, &offsets[std::clamp(m_forumCategory, 0, 4)]), 14.f, 8.f);
    const float w = list->rowWidth();
    constexpr float h = 45.f, tx = 36.f, side = 54.f;  // the text's left edge, the column with likes and replies
    for (std::size_t i = 0; i < g_forum.items.size(); ++i) {
        auto const& p = g_forum.items[i];
        const int tag = static_cast<int>(i);
        const auto category = str(p, "category");
        const bool pinned = flag(p, "pinned");
        auto row = list->row(h, 4.f);
        row.put(kit::card({w, h}, 9.f, kit::rgba(30, 34, 66, 1.f), pinned ? kit::rgba(kGold, 1.f) : kit::rgba(kit::kViolet, .3f), .6f), w / 2.f, h / 2.f);
        row.put(HoverCard::create({w, h}, 9.f, list), w / 2.f, h / 2.f);
        row.put(kit::pill({2.4f, h - 14.f}, kit::rgba(categoryColor(category)), kit::rgba(categoryColor(category)), 0.f), 5.f, h / 2.f);
        auto* face = playerAvatar(str(p, "author_name"), p["author_avatar"], 9.5f);
        face->setAnchorPoint({.5f, .5f});
        row.put(face, 21.f, h / 2.f);

        float room = w - tx - side - 6.f;
        if (num(p["image"], "id") > 0) {
            const CCSize size = pictureSize(p["image"], 60.f, 34.f);
            row.put(pictureNode(p["image"], size), w - side - 2.f - size.width / 2.f, h / 2.f);
            room -= size.width + 6.f;
        }
        auto* title = row.text(shorten(str(p, "title"), 80), 8.6f, tx, 34.f, kit::kText, 1, room - (pinned ? 11.f : 0.f));
        if (pinned) {
            if (auto* pin = kit::icon("pin", 7.f, kGold)) row.put(pin, tx + title->getContentSize().width * title->getScale() + 6.f, 34.f);
        }
        std::string body = str(p, "body");
        std::replace(body.begin(), body.end(), '\n', ' ');
        for (std::size_t max = 150; max > 8; max -= 6) {  // one line, cut where the room ends
            auto* probe = kit::text(shorten(body, max), 6.3f, {195, 200, 230});
            if (probe->getContentSize().width > room && max > 14) continue;
            probe->setAnchorPoint({0.f, .5f});
            row.put(probe, tx, 22.8f);
            break;
        }
        auto* chip = categoryChip(category);
        const float cw = chip->getContentSize().width;
        row.put(chip, tx + cw / 2.f, 10.5f);
        auto* by = nameRow(str(p, "author_name"), isDevAccount(p["author_badges"]), 6.3f, kit::kText, 100.f, false);
        row.put(by, tx + cw + 5.f, 10.5f);
        row.text(ago(num(p, "created")), 6.f, tx + cw + 9.f + by->getContentSize().width, 10.5f, kit::kMuted);

        auto* like = likePill(num(p, "likes"), flag(p, "liked"), this, menu_selector(NexMenu::onForumLike), tag);
        row.button(like, w - 8.f - like->getContentSize().width / 2.f, 31.f);
        const auto replies = num(p, "replies");
        auto* rep = row.text(std::to_string(replies) + (replies == 1 ? " reply" : " replies"), 6.2f, w - 9.f, 13.f, kit::kMuted, 0, 0.f, {1.f, .5f});
        if (auto* ic = kit::icon("chat", 6.8f, kit::kMuted)) row.put(ic, w - 15.f - rep->getContentSize().width, 13.f);
        // everything but the heart opens the post
        row.button(hitArea({w - side, h}, this, menu_selector(NexMenu::onForumOpen), tag), (w - side) / 2.f, h / 2.f);
        row.button(hitArea({side, 21.f}, this, menu_selector(NexMenu::onForumOpen), tag), w - side / 2.f, 10.5f);
    }
    list->finish();
}

// ---------------------------------------------------------------- Showcase

void NexMenu::buildShowcase() {
    load(g_showcase, showcasePath(m_showcaseSort), "works");

    static const char* names[] = {"New", "Top this week", "Made with NexLevel"};
    const ccColor3B colors[] = {kit::kViolet, kit::kViolet, kit::kTeal};
    float x = 16.f;
    for (int i = 0; i < 3; ++i) {
        auto* b = chipButton(names[i], colors[i], m_showcaseSort == i, this, menu_selector(NexMenu::onCommunityFilter), i);
        const float w = b->getContentSize().width;
        addButton(b, x + w / 2.f, kTop - 10.f);
        x += w + 4.f;
    }
    addButton(helpButton(this, menu_selector(NexMenu::onCommunityHelp), 3), x + 9.f, kTop - 10.f);
    addButton(kit::button("+ Show your work", {90.f, 17.f}, kit::Style::Primary, this, menu_selector(NexMenu::onShowWork), 7.5f), W - 61.f, kTop - 10.f);

    auto stateAt = [this](const std::string& s) {
        addText(s, 9.f, W / 2.f, 110.f, kit::kMuted, 0, {.5f, .5f});
        if (!g_showcase.error.empty()) {
            addButton(kit::button("Retry", {60.f, 18.f}, kit::Style::Secondary, this, menu_selector(NexMenu::onCommunityRetry), 7.5f), W / 2.f, 88.f);
        }
    };
    if (g_showcase.loading && !g_showcase.loaded) return stateAt("Loading...");
    if (!g_showcase.error.empty()) return stateAt(g_showcase.error);
    if (g_showcase.items.empty()) return stateAt("Nothing here yet - show your level!");

    // three cards per row, all of them in one scrolling list
    static float offsets[3] = {};
    auto* list = add(ScrollList::create({W - 26.f, 176.f}, &offsets[std::clamp(m_showcaseSort, 0, 2)]), 14.f, 8.f);
    const float gap = 5.f, cw = (list->rowWidth() - gap * 2.f) / 3.f, ch = 88.f, iw = cw - 8.f;
    ScrollList::Row r;
    for (std::size_t i = 0; i < g_showcase.items.size(); ++i) {
        auto const& s = g_showcase.items[i];
        if (i % 3 == 0) r = list->row(ch, 4.f);
        const int tag = static_cast<int>(i);
        const float left = static_cast<float>(i % 3) * (cw + gap), cx = left + cw / 2.f, tx = left + 6.f;
        r.put(kit::card({cw, ch}, 7.5f, kit::rgba(30, 34, 66, 1.f), kit::rgba(kit::kViolet, .3f), .6f), cx, ch / 2.f);
        if (num(s, "level_id") > 0) r.put(HoverCard::create({cw, ch}, 7.5f, list), cx, ch / 2.f);
        r.put(thumbnail(str(s, "level_name"), {iw, 40.f}, num(s, "image_id")), cx, ch - 24.f);
        if (num(s, "made_with_nexlevel") != 0) {
            auto* c = kit::chip("Made with NexLevel", kit::kTeal, 4.6f);
            r.put(c, left + 8.f + c->getContentSize().width / 2.f, ch - 13.f);
        }
        r.text(str(s, "level_name"), 7.8f, tx, 37.f, kit::kText, 1, iw - 4.f);
        std::string by = "by " + (str(s, "credits").empty() ? str(s, "author_name") : str(s, "credits"));
        if (const auto d = str(s, "difficulty"); !d.empty()) by += "  -  " + d;
        r.text(by, 5.8f, tx, 27.5f, kit::kMuted, 0, iw - 4.f);
        r.button(hitArea({iw, 11.f}, this, menu_selector(NexMenu::onOpenAuthor), 1000 + tag), cx, 27.5f);
        if (num(s, "level_id") > 0) {
            auto* play = kit::button("Play", {42.f, 13.5f}, kit::Style::Good, this, menu_selector(NexMenu::onShowcaseOpen), 6.6f, "play");
            play->setTag(tag);
            r.button(play, left + 27.f, 12.f);
            r.button(hitArea({iw, 52.f}, this, menu_selector(NexMenu::onShowcaseOpen), tag), cx, ch - 30.f);  // picture and name
        } else {
            r.text("Not uploaded yet", 5.8f, tx, 12.f, kit::kMuted);
        }
        auto* like = likePill(num(s, "likes"), liked().contains(num(s, "id")), this, menu_selector(NexMenu::onShowcaseLike), tag);
        r.button(like, left + cw - 6.f - like->getContentSize().width / 2.f, 12.f);
    }
    list->finish();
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
    const bool art = artFrame(str(me, "frame"));  // it has something above and below the picture
    add(framedAvatar(name, str(me, "frame"), art ? 19.f : 22.f, me["avatar"]), 89.f, art ? 174.f : 172.f);
    auto* row = nameRow(name, community::isDev(), 9.f, kit::kText, 100.f);
    add(row, 89.f - row->getContentSize().width / 2.f, 140.f);
    addText("GD account verified", 6.f, 89.f, 129.f, kit::kMuted, 0, {.5f, .5f});
    static const std::map<std::string, std::string> lookingNames{
        {"building", "Building"}, {"deco", "Deco"}, {"layout", "Layout"}, {"playtesting", "Playtesting"}, {"verifying", "Verifying"}, {"nothing", "Nothing now"}};
    addText("LOOKING FOR", 5.8f, 28.f, 114.f, kit::kMuted, 1);
    const auto looking = str(me, "looking_for");
    auto it = lookingNames.find(looking);
    auto* lchip = kit::chip(it != lookingNames.end() ? it->second : "Nothing now", looking == "nothing" || looking.empty() ? kGreyChip : kit::kViolet, 6.5f);
    add(lchip, 28.f + lchip->getContentSize().width / 2.f, 102.f);
    addText("GOOD AT", 5.8f, 28.f, 86.f, kit::kMuted, 1);
    // the three best skills
    static const std::pair<const char*, const char*> skillNames[] = {
        {"layout", "Layout"}, {"deco", "Deco"}, {"effects", "Effects"}, {"gameplay", "Gameplay"}, {"playtesting", "Playtesting"}, {"verifying", "Verifying"}};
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
        add(skillPills(skills[i].first, roleColor(skills[i].second)), 98.f, y);
    }
    addButton(helpButton(this, menu_selector(NexMenu::onCommunityHelp), 4), 142.f, 190.f);
    addButton(kit::button("Edit profile", {112.f, 20.f}, kit::Style::Secondary, this, menu_selector(NexMenu::onEditProfile), 8.f), 89.f, 24.f);

    // stats
    for (int i = 0; i < 4; ++i) {
        const float cx = 200.f + static_cast<float>(i) * 69.7f;
        add(kit::card({65.f, 38.f}, 7.5f, kit::rgba(30, 34, 66, 1.f), kit::rgba(kit::kViolet, .3f), .6f), cx, 186.f);
        auto* value = addText(grouped(me["stats"][kStats[i].key].asInt().unwrapOr(0)), 11.f, cx, 191.f, kStats[i].color, 1, {.5f, .5f});
        if (value->getContentSize().width > 59.f) value->setScale(59.f / value->getContentSize().width);
        addText(kStats[i].name, 4.8f, cx, 176.f, kit::kMuted, 1, {.5f, .5f});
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
    addButton(kit::button("Rules", {52.f, 16.f}, kit::Style::Ghost, this, menu_selector(NexMenu::onRules), 6.5f, "crown"), 194.f, 12.f);
    if (community::isStaff()) {
        addButton(kit::button("Staff panel", {74.f, 16.f}, kit::Style::Secondary, this, menu_selector(NexMenu::onAdminNotice), 6.5f, "star"), 400.f,
                  12.f);
    }
}

// ---------------------------------------------------------------- actions

void NexMenu::onRules(CCObject*) { RulesPopup::open(); }
void showCommunityRules() { RulesPopup::open(); }

// "We have a Discord!", once, never on the same opening as the tour. Nobody has to join.
class DiscordPopup : public geode::Popup {
public:
    static DiscordPopup* create() {
        auto* ret = new DiscordPopup();
        if (ret->init()) {
            ret->autorelease();
            return ret;
        }
        delete ret;
        return nullptr;
    }

private:
    static constexpr float kW = 300.f, kH = 212.f;
    bool init() override {
        if (!Popup::init(kW, kH, "square02b_001.png", {0, 0, 80, 80})) return false;
        m_bgSprite->setVisible(false);
        if (m_closeBtn) m_closeBtn->setVisible(false);
        auto* panel = kit::card({kW, kH}, 14.f, kit::rgba(16, 18, 38, .98f), kit::rgba(kit::kViolet, .8f), 1.f);
        m_mainLayer->addChildAtPosition(panel, Anchor::Center);
        panel->setZOrder(-10);
        auto* tile = kit::card({50.f, 50.f}, 14.f, kit::rgba(kit::kViolet, 1.f), kit::rgba(215, 180, 255, 1.f), .8f);
        if (auto* icon = kit::icon("chat", 28.f, {255, 255, 255})) {
            icon->setPosition({25.f, 25.f});
            tile->addChild(icon, 3);
        }
        m_mainLayer->addChildAtPosition(tile, Anchor::Top, {0.f, -42.f});
        m_mainLayer->addChildAtPosition(kit::text("We have a Discord!", 15.f, kit::kText, 1), Anchor::Top, {0.f, -86.f});
        m_mainLayer->addChildAtPosition(kit::text("Find people to build with, show your level,", 8.2f, {213, 217, 242}), Anchor::Top, {0.f, -108.f});
        m_mainLayer->addChildAtPosition(kit::text("and hear about updates first.", 8.2f, {213, 217, 242}), Anchor::Top, {0.f, -121.f});
        m_buttonMenu->addChildAtPosition(kit::button("Maybe later", {96.f, 24.f}, kit::Style::Secondary, this, menu_selector(DiscordPopup::onLater), 9.f),
                                         Anchor::Bottom, {-62.f, 50.f});
        m_buttonMenu->addChildAtPosition(kit::button("Join the Discord", {118.f, 24.f}, kit::Style::Primary, this, menu_selector(DiscordPopup::onJoin), 9.f),
                                         Anchor::Bottom, {53.f, 50.f});
        m_mainLayer->addChildAtPosition(kit::text("You only see this once. The link stays in Creators.", 6.4f, kit::kMuted), Anchor::Bottom, {0.f, 20.f});
        return true;
    }
    void onLater(CCObject*) { this->onClose(nullptr); }
    void onJoin(CCObject*) {
        geode::utils::web::openLinkInBrowser(discordLink());
        this->onClose(nullptr);
    }
};
// The link comes with the Creators list a moment after the menu opens: without it, next time.
void NexMenu::showDiscordOnce() {
    auto* scene = CCDirector::sharedDirector()->getRunningScene();
    if (!scene || discordLink().empty() || Mod::get()->getSavedValue<bool>("discord-window-seen", false) || !inTopWindow(this)) return;
    Mod::get()->setSavedValue<bool>("discord-window-seen", true);
    if (auto* p = DiscordPopup::create()) p->show();
}

void NexMenu::onCommunityHelp(CCObject* sender) {
    if (auto* p = IntroPopup::create(static_cast<CCNode*>(sender)->getTag(), false)) p->show();
}

// The tour, once: the first time NexLevel's menu opens from the main menu after the community update.
void NexMenu::maybeShowCommunityIntro() {
    // The tour is about the main menu's tabs: from the editor only the animation plays.
    auto tour = [fromEditor = m_fromEditor] {
        if (fromEditor || Mod::get()->getSavedValue<bool>("community-tour-seen", false)) return;
        Mod::get()->setSavedValue<bool>("community-tour-seen", true);
        if (auto* p = IntroPopup::create(0, true)) p->show();
    };
    if (Mod::get()->getSavedValue<bool>("menu-intro-seen", false)) {
        // Happy New Year first, on its own; what else there is to show comes after it.
        if (!m_fromEditor && playNewYear(this, m_mainLayer, tour)) return;
        if (!m_fromEditor && Mod::get()->getSavedValue<bool>("community-tour-seen", false)) {
            this->runAction(CCSequence::create(CCDelayTime::create(1.2f), CCCallFunc::create(this, callfunc_selector(NexMenu::showDiscordOnce)), nullptr));
        }
        queueInMainThread(tour);
        return;
    }
    Mod::get()->setSavedValue<bool>("menu-intro-seen", true);
    if (!Mod::get()->getSavedValue<bool>("community-tour-seen", false)) {  // new here: never saw the old menu
        queueInMainThread(tour);
        return;
    }
    playMenuIntro(this, m_mainLayer, m_fitScale, tour);
}

// ---------------------------------------------------------------- Friends tab

// Who is online changes: asked again every 15 s while the tab is open.
void NexMenu::pollFriends() {
    static std::time_t loadedAt = 0;
    if (community::state() != community::State::LoggedIn || g_friendsFeed.loading) return;
    if (g_friendsFeed.loaded && std::time(nullptr) - loadedAt < 15) return;
    loadedAt = std::time(nullptr);
    loadFriends();
}

// ---------------------------------------------------------------- Friends > Chats: every chat, the newest first
void NexMenu::buildChats() {
    g_chatRows.clear();
    for (auto const& c : listOf(g_chats, "conversations")) g_chatRows.push_back({false, num(c, "created"), c});
    for (auto const& t : listOf(g_teams, "teams")) {
        if (num(t, "last_id") > 0) g_chatRows.push_back({true, num(t, "last_at"), t});
    }
    std::stable_sort(g_chatRows.begin(), g_chatRows.end(), [](auto const& a, auto const& b) { return a.at > b.at; });
    if (!m_chatQuery.empty()) {
        auto low = [](std::string s) {
            for (auto& ch : s) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            return s;
        };
        std::erase_if(g_chatRows, [&](ChatRow const& r) { return low(str(r.v, r.team ? "name" : "username")).find(low(m_chatQuery)) == std::string::npos; });
    }
    if (g_chatRows.empty()) {
        addText(!m_chatQuery.empty() ? "No chat with that name" : g_chats.isNull() ? "Loading..." : "No chats yet - open Friends and tap Chat next to someone", 8.5f, W / 2.f, 110.f,
                kit::kMuted, 0, {.5f, .5f});
        return;
    }
    std::map<std::int64_t, std::int64_t> unreadBy;  // fresher than the list
    for (auto const& u : community::inbox().unread) unreadBy[num(u, "account_id")] = num(u, "n");
    for (auto const& t : community::inbox().teams) unreadBy[-num(t, "id")] = num(t, "unread");
    static float offset = 0.f;
    auto* list = add(ScrollList::create({W - 26.f, 174.f}, &offset), 14.f, 9.f);
    const float w = list->rowWidth();
    constexpr float h = 32.f;
    for (std::size_t i = 0; i < g_chatRows.size(); ++i) {
        auto const& c = g_chatRows[i];
        auto const& v = c.v;
        const std::string name = str(v, c.team ? "name" : "username");
        const auto unread = std::max(num(v, "unread"), unreadBy[c.team ? -num(v, "id") : num(v, "account_id")]);
        auto r = list->row(h);
        r.put(kit::card({w, h}, 8.f, kit::rgba(30, 34, 66, 1.f), kit::rgba(kit::kViolet, .3f), .6f), w / 2.f, h / 2.f);
        r.put(HoverCard::create({w, h}, 8.f, list), w / 2.f, h / 2.f);
        auto* face = c.team ? kit::avatar(name, nameColor(name), 10.5f) : playerAvatar(name, v["avatar"], 10.5f);
        face->setAnchorPoint({.5f, .5f});
        r.put(face, 20.f, h / 2.f);
        if (!c.team && flag(v, "online")) {
            auto* dot = CCDrawNode::create();
            kit::fillCircle(dot, {0.f, 0.f}, 3.4f, kit::rgba(30, 34, 66, 1.f));
            kit::fillCircle(dot, {0.f, 0.f}, 2.4f, kit::rgba(kit::kGood, 1.f));
            r.put(dot, 28.f, 8.f);
        }
        const float room = w - 38.f - 62.f;
        if (c.team) {
            auto* title = r.text(name, 8.4f, 37.f, 21.f, kit::kText, 1, room - 30.f);
            auto* chip = kit::chip("Team", kit::kTeal, 4.8f);
            r.put(chip, 41.f + title->getContentSize().width * title->getScale() + chip->getContentSize().width / 2.f, 21.f);
        } else {
            r.put(nameRow(name, isDevAccount(v["badges"]), 8.4f, kit::kText, 150.f), 37.f, 21.f);
        }
        // unread ones aren't shown here: opening the chat is what makes them seen
        const bool mine = flag(v, "last_from_me");
        const std::string last = unread > 0 ? (unread == 1 ? std::string("New message") : std::to_string(unread) + " new messages") : (mine ? "You: " : "") + str(v, "last");
        r.text(shorten(last, 90), 6.6f, 37.f, 9.5f, unread > 0 ? kit::kText : ccColor3B{165, 171, 211}, unread > 0 ? 1 : 0, room);
        const auto day = dayOf(c.at);
        std::string when = day == "Today" ? timeOf(c.at) : day;
        if (const auto comma = when.find(", "); comma != std::string::npos) when = when.substr(comma + 2);  // "22 December"
        r.text(when, 6.f, w - 9.f, 21.5f, unread > 0 ? kPink : kit::kMuted, 0, 58.f, {1.f, .5f});
        if (unread > 0) {
            auto* n = kit::text(unread > 99 ? "99+" : std::to_string(unread), 6.f, kit::kText, 1);
            const CCSize size{std::max(11.f, n->getContentSize().width + 6.f), 11.f};
            auto* badge = kit::pill(size, kit::rgba(kPink), kit::rgba(kPink), 0.f);
            n->setPosition({size.width / 2.f, size.height / 2.f});
            badge->addChild(n, 3);
            r.put(badge, w - 9.f - size.width / 2.f, 9.5f);
        } else if (mine) {
            const bool seen = flag(v, "seen");
            r.text(seen ? "Seen" : "Sent", 5.8f, w - 9.f, 9.5f, seen ? kit::kTeal : kit::kMuted, 1, 0.f, {1.f, .5f});
        }
        r.button(hitArea({w, h}, this, menu_selector(NexMenu::onOpenChat), static_cast<int>(i)), w / 2.f, h / 2.f);
    }
    list->finish();
}

void NexMenu::onOpenChat(CCObject* sender) {
    const auto i = static_cast<std::size_t>(static_cast<CCNode*>(sender)->getTag());
    if (i >= g_chatRows.size()) return;
    const auto c = g_chatRows[i];
    if (!c.team) openChat(num(c.v, "account_id"), str(c.v, "username"), c.v["avatar"]);
    else if (auto* p = TeamPopup::create(num(c.v, "id"))) p->show();
}
void NexMenu::onFindChat(CCObject*) {
    const std::string typed = m_peopleInput ? std::string(m_peopleInput->getString()) : "";
    const bool clear = !m_chatQuery.empty() && (typed.empty() || typed == m_chatQuery);
    m_chatQuery = clear ? std::string() : typed;
    if (clear && m_peopleInput) m_peopleInput->setString("");
    buildTab();
}

void NexMenu::buildFriends() {
    if (community::state() != community::State::LoggedIn) {
        addText("Friends", 12.f, W / 2.f, 140.f, kit::kText, 1, {.5f, .5f});
        addText("Log in to Geometry Dash to add friends, chat and invite them to rooms.", 7.f, W / 2.f, 122.f, kit::kMuted, 0, {.5f, .5f});
        return;
    }
    pollFriends();
    const auto& box = community::inbox();
    static const matjson::Value none = matjson::Value::object();
    auto const& data = g_friendsFeed.items.empty() ? none : g_friendsFeed.items.front();
    const auto friends = listOf(data, "friends"), incoming = listOf(data, "incoming"), suggested = listOf(data, "gd_friends");
    const auto teams = listOf(g_teams, "teams"), teamInvites = listOf(g_teams, "invites");

    // what to show
    const bool searching = !m_peopleQuery.empty();
    // First time: the chats if there are any, otherwise the friends.
    if (m_friendsView < 0 && !g_chats.isNull()) m_friendsView = listOf(g_chats, "conversations").empty() ? 1 : 0;
    const int view = m_friendsView < 0 ? 1 : m_friendsView;
    const std::string counts[] = {"Chats", "Friends " + std::to_string(friends.size()), "Requests " + std::to_string(incoming.size() + teamInvites.size()),
                                  "Teams " + std::to_string(teams.size())};
    const ccColor3B colors[] = {kit::kViolet, kit::kTeal, kPink, kGold};
    float x = 16.f;
    for (int i = 0; i < 4; ++i) {
        auto* b = chipButton(counts[i], colors[i], !searching && view == i, this, menu_selector(NexMenu::onFriendsView), i);
        const float w = b->getContentSize().width;
        addButton(b, x + w / 2.f, kTop - 10.f);
        x += w + 4.f;
    }
    if (view == 0 && !searching) {
        add(field({116.f, 17.f}), 344.f, kTop - 10.f);
        Ref<NexMenu> self = this;
        m_peopleInput = lineInput(106.f, "Find a chat...", 30, m_chatQuery, [self] {
            if (self->getParent() && self->m_peopleInput) self->onFindChat(nullptr);
        });
        add(m_peopleInput, 344.f, kTop - 10.f);
        addButton(kit::button(m_chatQuery.empty() ? "Find" : "Clear", {38.f, 17.f}, kit::Style::Secondary, this, menu_selector(NexMenu::onFindChat), 7.f), W - 35.f, kTop - 10.f);
        buildChats();
        return;
    }
    if (view == 3 && !searching) {
        addButton(kit::button("+ New team", {76.f, 17.f}, kit::Style::Primary, this, menu_selector(NexMenu::onNewTeam), 7.5f), W - 54.f, kTop - 10.f);
    } else {
        add(field({116.f, 17.f}), 268.f, kTop - 10.f);
        Ref<NexMenu> self = this;
        m_peopleInput = lineInput(106.f, "Find people by name...", 20, m_peopleQuery, [self] {
            if (self->getParent() && self->m_peopleInput) self->onPeopleSearch(nullptr);
        });
        add(m_peopleInput, 268.f, kTop - 10.f);
        addButton(kit::button(searching ? "Clear" : "Find", {38.f, 17.f}, kit::Style::Secondary, this, menu_selector(NexMenu::onPeopleSearch), 7.f), 347.f, kTop - 10.f);
        addButton(kit::button("GD friends", {74.f, 17.f}, kit::Style::Secondary, this, menu_selector(NexMenu::onImportGdFriends), 7.f, "players"), W - 53.f, kTop - 10.f);
    }

    // the list
    g_friendEntries.clear();
    auto all = [](int kind, std::vector<matjson::Value> const& from) {
        for (auto const& v : from) g_friendEntries.push_back({kind, v});
    };
    if (searching) {
        all(4, g_peopleFeed.items);
    } else if (view == 1) {
        all(0, box.invites);
        all(3, friends);
        all(2, suggested);
    } else if (view == 2) {
        all(1, incoming);
        all(5, teamInvites);
        all(2, suggested);
    } else {
        all(6, teams);
    }
    if (g_friendEntries.empty()) {
        const std::string text = searching                ? (!g_peopleFeed.loaded ? "Searching..." : "Nobody with that name uses NexLevel yet")
                                 : !g_friendsFeed.error.empty() ? g_friendsFeed.error
                                 : !g_friendsFeed.loaded  ? "Loading..."
                                 : view == 1             ? "No friends yet - find people above, or bring your GD friends"
                                 : view == 2             ? "No requests right now"
                                                          : "No teams yet - make one for the people you build with";
        addText(text, 8.5f, W / 2.f, 110.f, kit::kMuted, 0, {.5f, .5f});
        return;
    }
    std::map<std::int64_t, std::int64_t> unreadBy;
    for (auto const& u : box.unread) unreadBy[num(u, "account_id")] = num(u, "n");
    for (auto const& t : box.teams) unreadBy[-num(t, "id")] = num(t, "unread");

    static float offsets[4] = {};
    auto* list = add(ScrollList::create({W - 26.f, 174.f}, &offsets[searching ? 0 : view]), 14.f, 9.f);
    const float w = list->rowWidth(), mid = 13.5f;
    for (std::size_t i = 0; i < g_friendEntries.size(); ++i) {
        auto const& e = g_friendEntries[i];
        auto const& v = e.v;
        const bool team = e.kind == 5 || e.kind == 6;
        const std::string name = str(v, team ? "name" : "username");
        auto r = list->row(27.f);
        r.put(kit::card({w, 27.f}, 7.5f, kit::rgba(30, 34, 66, 1.f), e.kind == 0 ? kit::rgba(kGold, 1.f) : kit::rgba(kit::kViolet, .28f), .6f), w / 2.f, mid);
        r.put(team ? kit::avatar(name, nameColor(name), 9.5f) : playerAvatar(name, v["avatar"], 9.5f), 18.f, mid);
        if (team) r.text(name, 8.2f, 33.f, 18.f, kit::kText, 1, 170.f);
        else r.put(nameRow(name, isDevAccount(v["badges"]), 8.2f, kit::kText, 130.f), 33.f, 18.f);
        std::string sub;
        ccColor3B c = kit::kMuted;
        switch (e.kind) {
            case 0: sub = "invites you to their room" + (str(v, "level").empty() ? std::string() : " - " + str(v, "level")); c = kGold; break;
            case 1: sub = "wants to be your friend"; c = kPink; break;
            case 2: sub = "your friend on GD"; break;
            case 3: sub = statusText(v, c); break;
            case 4: sub = flag(v, "self") ? "you" : flag(v, "friend") ? "friend" : "on NexLevel"; break;
            case 5: sub = str(v, "by") + " invites you to this team"; c = kit::kTeal; break;
            default: sub = num(v, "unread") > 0 ? "New messages" : str(v, "last").empty() ? std::to_string(num(v, "members")) + " member(s)" : str(v, "last"); break;
        }
        if (e.kind == 3) {  // status on the picture
            auto* dot = CCDrawNode::create();
            kit::fillCircle(dot, {0.f, 0.f}, 3.4f, kit::rgba(30, 34, 66, 1.f));
            kit::fillCircle(dot, {0.f, 0.f}, 2.4f, kit::rgba(c, 1.f));
            r.put(dot, 25.f, 6.5f);
        }
        // buttons, from the right
        float right = w - 7.f;
        auto button = [&](const std::string& caption, kit::Style style, int action, float width, const char* icon = nullptr) {
            auto* b = kit::button(caption, {width, 14.f}, style, this, menu_selector(NexMenu::onFriendButton), 6.6f, icon);
            b->setTag(static_cast<int>(i) * 10 + action);
            r.button(b, right - width / 2.f, mid);
            right -= width + 4.f;
            return b;
        };
        const auto unread = unreadBy[e.kind == 6 ? -num(v, "id") : num(v, "account_id")];
        const std::string chat = unread > 0 ? "Chat (" + std::to_string(unread) + ")" : "Chat";
        const auto chatStyle = unread > 0 ? kit::Style::Primary : kit::Style::Secondary;
        if (e.kind == 3) button("View profile", kit::Style::Secondary, 8, 62.f, "eye");
        switch (e.kind) {
            case 0:
                button("Later", kit::Style::Secondary, 1, 42.f);
                button("Join", kit::Style::Good, 0, 42.f);
                break;
            case 1:
                button("Decline", kit::Style::Secondary, 1, 46.f);
                button("Accept", kit::Style::Primary, 0, 46.f);
                break;
            case 2: button("Add", kit::Style::Primary, 0, 42.f); break;
            case 3:
                button(chat, chatStyle, 0, unread > 0 ? 54.f : 44.f, "chat");
                if (!str(v, "room_code").empty()) button("Join", kit::Style::Good, 1, 36.f);
                break;
            case 4:
                if (flag(v, "self") || flag(v, "friend")) break;
                if (flag(v, "requested")) button("Sent", kit::Style::Ghost, 9, 42.f)->setEnabled(false);
                else button("Add", kit::Style::Primary, 0, 42.f);
                break;
            case 5:
                button("Decline", kit::Style::Secondary, 1, 46.f);
                button("Accept", kit::Style::Primary, 0, 46.f);
                break;
            default: button(unread > 0 ? "Open (" + std::to_string(unread) + ")" : "Open", unread > 0 ? kit::Style::Primary : kit::Style::Secondary, 0, 54.f, "chat"); break;
        }
        r.text(sub, 6.2f, 33.f, 8.f, c, 0, std::max(40.f, right - 40.f));
        r.button(hitArea({std::max(40.f, right - 8.f), 25.f}, this, team ? menu_selector(NexMenu::onFriendButton) : menu_selector(NexMenu::onFriendProfile),
                         team ? static_cast<int>(i) * 10 + (e.kind == 6 ? 0 : 9) : static_cast<int>(i)),
                 4.f + std::max(40.f, right - 8.f) / 2.f, mid);
    }
    list->finish();
}

void NexMenu::onFriendsView(CCObject* sender) {
    m_friendsView = static_cast<CCNode*>(sender)->getTag();
    m_peopleQuery.clear();
    m_chatQuery.clear();
    if (m_peopleInput) m_peopleInput->setString("");
    buildTab();
}

void NexMenu::onNewTeam(CCObject*) {
    if (!communityGate("make a team")) return;
    auto* p = FormPopup::create("New team", "A group chat for the people you build with", {{"Team name", "Wave Chambers", 30}}, {}, false, "", "Create",
                                [](FormPopup* form, auto const& v, auto const&) {
                                    Ref<FormPopup> f = form;
                                    community::send("POST", "/v1/teams", matjson::makeObject({{"name", v[0]}}), [f](int status, matjson::Value const& res) {
                                        if (status != 200) {
                                            f->failed(res["error"].asString().unwrapOr("Try again later"));
                                            return;
                                        }
                                        f->done();
                                        loadFriends();
                                        if (auto* t = TeamPopup::create(num(res, "id"))) t->show();
                                    });
                                });
    if (p) p->show();
}

void NexMenu::onPeopleSearch(CCObject*) {
    const std::string typed = m_peopleInput ? std::string(m_peopleInput->getString()) : "";
    if (!m_peopleQuery.empty() && (typed.empty() || typed == m_peopleQuery)) {  // "Clear"
        m_peopleQuery.clear();
        if (m_peopleInput) m_peopleInput->setString("");
        buildTab();
        return;
    }
    if (typed.size() < 2) {
        toast("Type at least 2 letters", "", ToastKind::Info);
        return;
    }
    m_peopleQuery = typed;
    load(g_peopleFeed, "/v1/users?q=" + urlText(typed), "users");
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
    if (i >= g_friendEntries.size() || action == 9) return;
    const auto e = g_friendEntries[i];
    const auto account = num(e.v, "account_id");
    if (action == 8) {
        showProfile(account);
        return;
    }
    auto call = [](const char* method, const std::string& path, std::string done) {
        community::send(method, path, matjson::Value::object(), [done](int status, matjson::Value const& res) {
            if (status != 200) {
                toast("Friends", res["error"].asString().unwrapOr("Try again later"), ToastKind::Error);
                return;
            }
            if (!done.empty()) toast(done, "", ToastKind::Success);
            loadFriends();
            if (!g_peopleFeed.path.empty()) {  // Add -> Sent in the search results
                const auto path = g_peopleFeed.path;
                g_peopleFeed.path.clear();
                load(g_peopleFeed, path, "users");
            }
        });
    };
    const std::string friendPath = "/v1/friends/" + std::to_string(account);
    const auto id = num(e.v, "id");
    switch (e.kind) {
        case 0:  // invite to a room
            if (action != 0) {
                community::dismissInvite(id);
            } else if (community::joinFriendRoom(str(e.v, "code"))) {
                community::dismissInvite(id);
                this->onClose(nullptr);
            }
            break;
        case 1: call(action == 0 ? "POST" : "DELETE", friendPath, action == 0 ? "Friend added" : ""); break;
        case 3:
            if (action == 0) openChat(account, str(e.v, "username"), e.v["avatar"]);
            else if (community::joinFriendRoom(str(e.v, "room_code"))) this->onClose(nullptr);
            break;
        case 5:
            if (action == 0) call("POST", "/v1/teams/" + std::to_string(id) + "/join", "You're in the team");
            else call("DELETE", "/v1/teams/" + std::to_string(id) + "/members/" + std::to_string(community::accountId()), "");
            break;
        case 6:
            if (auto* t = TeamPopup::create(id)) t->show();
            break;
        default: call("POST", friendPath, "Friend request sent"); break;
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
    community::refreshMe();
    buildTab();
}

void NexMenu::onCommunityFilter(CCObject* sender) {
    const int i = static_cast<CCNode*>(sender)->getTag();
    if (m_tab == Tab::Recruit) m_recruitRole = i;
    else if (m_tab == Tab::Forum) m_forumCategory = i;
    else if (m_tab == Tab::Showcase) m_showcaseSort = i;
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
    buildTab();
}

void NexMenu::onForumSort(CCObject* sender) {
    m_forumSort = static_cast<CCNode*>(sender)->getTag();
    buildTab();
}
void NexMenu::onForumLike(CCObject* sender) {
    const auto i = static_cast<std::size_t>(static_cast<CCNode*>(sender)->getTag());
    if (i >= g_forum.items.size() || !communityGate("like")) return;
    auto& post = g_forum.items[i];
    const auto id = num(post, "id");
    const bool like = !flag(post, "liked");
    post["liked"] = like;
    post["likes"] = std::max<std::int64_t>(0, num(post, "likes") + (like ? 1 : -1));  // at once; the server's number follows
    community::send(like ? "POST" : "DELETE", "/v1/forum/" + std::to_string(id) + "/like", matjson::Value::object(),
                    [id, like](int status, matjson::Value const& res) {
                        for (auto& p : g_forum.items) {
                            if (num(p, "id") != id) continue;
                            if (status == 200) p["likes"] = num(res, "likes");
                            else {
                                p["liked"] = !like;
                                p["likes"] = std::max<std::int64_t>(0, num(p, "likes") + (like ? -1 : 1));
                            }
                        }
                        community::bump();
                    });
    community::bump();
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
    std::vector<FormChoice> roles;  // one role: nothing to choose
    for (auto const& role : strings(g_recruit.items[i]["roles"])) roles.push_back({role, roleName(role), roleColor(role)});
    if (roles.size() < 2) roles.clear();
    const bool choose = !roles.empty();
    auto* p = FormPopup::create("Apply to " + shorten(str(g_recruit.items[i], "level_name"), 30), "The creator gets a notification",
                                {{"Message (optional)", "Hi! I can do the deco from 40 to 70%...", 300}}, roles, false, choose ? "As" : "", "Apply",
                                [id, choose](FormPopup* form, auto const& v, auto const& chosen) {
                                    if (choose && chosen.empty()) {
                                        form->failed("Choose what you want to do");
                                        return;
                                    }
                                    auto body = matjson::makeObject({{"message", v[0]}});
                                    if (choose) body["role"] = *chosen.begin();
                                    sendForm(form, "POST", "/v1/recruit/" + std::to_string(id) + "/apply", body, "Applied!", &g_recruit);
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
        {{"decorator", "Decorator", kPink}, {"layout", "Layout builder", kit::kTeal}, {"playtester", "Playtester", kGold}, {"verifier", "Verifier", kit::kGood}}, true, "Looking for",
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
                                    auto body = matjson::makeObject({{"category", cat}, {"title", v[0]}, {"body", v[1]}});
                                    Ref<FormPopup> keep = form;
                                    if (keep->picture().empty()) {
                                        sendForm(form, "POST", "/v1/forum", body, "Posted", &g_forum);
                                        return;
                                    }
                                    keep->again();  // Cancel in the next question: the form can be sent again
                                    SendPicturePopup::ask(keep->picture(), "everyone", [keep, body] {
                                        uploadPicture(keep->picture(), "forum", [keep, body](std::int64_t id) mutable {
                                            body["image_id"] = id;
                                            sendForm(keep.data(), "POST", "/v1/forum", body, "Posted - the picture shows once the staff approves it", &g_forum);
                                        });
                                    });
                                }, true, true);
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

// The level's own page in GD (the menu stays open underneath).
void NexMenu::onShowcaseOpen(CCObject* sender) {
    const auto i = static_cast<std::size_t>(static_cast<CCNode*>(sender)->getTag());
    if (i < g_showcase.items.size()) LevelOpener::open(num(g_showcase.items[i], "level_id"));
}

void NexMenu::onEditProfile(CCObject*) {
    if (!communityGate("edit your profile")) return;
    if (auto* p = EditProfilePopup::create()) p->show();
}

void NexMenu::onSupport(CCObject*) {
    if (auto* p = SupportPopup::create()) p->show();
}

void NexMenu::onAdminNotice(CCObject*) {  // the staff panel
    if (!community::isStaff()) return;
    if (auto* p = StaffPopup::create()) p->show();
}

// ---------------------------------------------------------------- GD profile page
// The NexLevel picture (with its frame) in GD's own profile page, in place of the round profile
// icon there (found by its node ID), or next to the name if there is none.
namespace {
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
// Someone's profile, asked again every two minutes while their picture is on screen (sooner if the
// server didn't answer): a picture that changed, or was just approved, shows up by itself.
void keepProfileFresh(int account) {
    static std::map<int, std::int64_t> next;
    const auto now = static_cast<std::int64_t>(std::time(nullptr));
    auto& at = next[account];
    if (now < at) return;
    at = now + 120;
    community::get("/v1/profile/" + std::to_string(account), [account](int status, matjson::Value const& body) {
        if (status == 200) g_gdProfiles[account] = body;
        else if (status == 404) g_gdProfiles[account] = matjson::Value();
        else next[account] = static_cast<std::int64_t>(std::time(nullptr)) + 15;
    });
}
// The GD account with this name if it is on NexLevel, 0 while unknown.
int accountNamed(std::string const& name) {
    static std::map<std::string, std::pair<int, std::int64_t>> known;  // account, when to ask again
    const auto now = static_cast<std::int64_t>(std::time(nullptr));
    auto& k = known[name];
    if (k.first > 0 || now < k.second) return k.first;
    k.second = now + 300;
    std::string hex;
    for (const unsigned char c : name) hex += fmt::format("%{:02X}", c);
    community::get("/v1/account?name=" + hex, [name](int status, matjson::Value const& body) {
        if (status == 200) known[name].first = static_cast<int>(num(body, "account_id"));
        else if (status != 404) known[name].second = static_cast<std::int64_t>(std::time(nullptr)) + 15;
    });
    return 0;
}
// A player's picture that follows their profile while it is on screen; the letter until it's known.
class AccountFace : public CCNode {
public:
    static AccountFace* create(std::function<int()> account, std::string const& name, ccColor3B color, float radius) {
        auto* ret = new AccountFace();
        ret->init();
        ret->autorelease();
        ret->setContentSize({radius * 2.f, radius * 2.f});
        ret->setAnchorPoint({.5f, .5f});
        ret->m_account = std::move(account);
        ret->m_name = name;
        ret->m_color = color;
        ret->m_radius = radius;
        ret->show(matjson::Value());
        ret->check(0.f);
        ret->schedule(schedule_selector(AccountFace::check), .3f);
        return ret;
    }

private:
    std::function<int()> m_account;
    std::string m_name, m_shown;
    ccColor3B m_color{255, 255, 255};
    float m_radius = 0.f;
    void show(matjson::Value const& avatar) {
        removeAllChildren();
        auto* n = playerAvatar(m_name, avatar, m_radius, m_color);
        n->setAnchorPoint({.5f, .5f});
        n->setPosition({m_radius, m_radius});
        addChild(n);
    }
    void check(float) {
        const int id = m_account();
        if (id <= 0) return;
        keepProfileFresh(id);
        const auto it = g_gdProfiles.find(id);
        if (it == g_gdProfiles.end()) return;
        const matjson::Value avatar = it->second.isNull() ? matjson::Value() : it->second["avatar"];
        std::string now = avatar.dump(matjson::NO_INDENTATION);
        if (now == m_shown) return;
        m_shown = std::move(now);
        show(avatar);
    }
};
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

namespace community {

CCNode* accountAvatar(std::int64_t account, std::string const& name, ccColor3B color, float radius) {
    const int id = static_cast<int>(account);
    if (id <= 0 || std::string(kServerUrl).empty()) return kit::avatar(name, color, radius);
    return AccountFace::create([id] { return id; }, name, color, radius);
}
CCNode* nameAvatar(std::string const& name, ccColor3B color, float radius) {
    if (name.empty() || std::string(kServerUrl).empty()) return kit::avatar(name, color, radius);
    return AccountFace::create([name] { return accountNamed(name); }, name, color, radius);
}

CCTexture2D* roundPictureById(std::int64_t id) { return roundPicture(id); }
CCTexture2D* roundTexture(std::vector<std::uint8_t> const& bytes, CCImage::EImageFormat format) { return makeTexture(bytes, true, format); }

void openPlayer(std::int64_t account) {
    if (account <= 0) return;
    const int id = static_cast<int>(account);
    get("/v1/profile/" + std::to_string(id), [id](int status, matjson::Value const& body) {
        auto* scene = CCDirector::sharedDirector()->getRunningScene();
        if (!scene || typeinfo_cast<CCTransitionScene*>(scene)) return;
        if (status == 200) {
            g_gdProfiles[id] = body;
            showProfile(id);
        } else if (auto* page = ProfilePage::create(id, id == GJAccountManager::sharedState()->m_accountID)) {
            page->show();
        }
    });
}

} // namespace community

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
    if (g_gdProfiles.contains(account)) geode::queueInMainThread([ref, account] { placeOnProfile(ref, account); });
    // asked again each time: the picture may have changed, or the server didn't answer before
    if (!g_gdProfilesAsked.insert(account).second) return;
    community::get("/v1/profile/" + std::to_string(account), [ref, account](int status, matjson::Value const& body) {
        g_gdProfilesAsked.erase(account);
        if (status != 200 && status != 404) return;
        const auto old = g_gdProfiles.find(account);
        const bool changed = old != g_gdProfiles.end() && !old->second.isNull() &&
                             (status != 200 || old->second["avatar"].dump() != body["avatar"].dump() || str(old->second, "frame") != str(body, "frame"));
        g_gdProfiles[account] = status == 200 ? body : matjson::Value();
        if (changed && ref->m_mainLayer) {
            if (auto* before = ref->m_mainLayer->getChildByIDRecursive("nexlevel-profile-picture"_spr)) before->removeFromParent();
        }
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

