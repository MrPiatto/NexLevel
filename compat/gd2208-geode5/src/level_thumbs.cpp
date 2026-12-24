// cocos2d: CCRenderTexture (begin/end/newCCImage), CCImage::saveToFile. GD: LevelEditorLayer
// (m_editorUI, m_level), GJGameLevel::m_levelName. Geode: Mod::getSaveDir.
#include "level_thumbs.hpp"
#include "geode_compat.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>

using namespace geode::prelude;

namespace nexlevel::mod {

namespace {

constexpr float kPixelsW = 480.f, kPixelsH = 270.f;  // size of the picture

std::string fileKey(const std::string& levelName) {
    std::string safe;
    for (char c : levelName) safe += std::isalnum(static_cast<unsigned char>(c)) ? static_cast<char>(std::tolower(static_cast<unsigned char>(c))) : '_';
    if (safe.empty()) safe = "level";
    return safe.substr(0, 60);
}
std::filesystem::path thumbDir() { return compat::stdPath(Mod::get()->getSaveDir()) / "level-pictures"; }

} // namespace

void captureLevelThumb(LevelEditorLayer* editor) {
    if (!editor || !editor->m_level) return;
    const std::string name = editor->m_level->m_levelName;
    if (name.empty()) return;
    static std::map<std::string, std::chrono::steady_clock::time_point> last;
    const auto now = std::chrono::steady_clock::now();
    if (auto it = last.find(name); it != last.end() && now - it->second < std::chrono::minutes(1)) return;
    last[name] = now;

    auto* director = CCDirector::sharedDirector();
    const CCSize win = director->getWinSize();
    const float csf = director->getContentScaleFactor();
    const int w = static_cast<int>(kPixelsW / csf), h = static_cast<int>(kPixelsH / csf);
    if (w <= 0 || h <= 0 || win.width <= 0.f) return;
    auto* rt = CCRenderTexture::create(w, h, kCCTexture2DPixelFormat_RGBA8888);
    if (!rt) return;

    // Draw the level scaled down to the picture (the screen is "cover"-fitted), without the editor UI.
    const float s = std::max(static_cast<float>(w) / win.width, static_cast<float>(h) / win.height);
    const CCPoint pos0 = editor->getPosition();
    const float scale0 = editor->getScale();
    const CCPoint a = editor->getAnchorPointInPoints();
    const bool ui = editor->m_editorUI && editor->m_editorUI->isVisible();
    if (editor->m_editorUI) editor->m_editorUI->setVisible(false);
    editor->setScale(s);
    // screen point q must land on s * q (minus the centring offset of the crop)
    const CCPoint crop{(win.width * s - static_cast<float>(w)) / 2.f, (win.height * s - static_cast<float>(h)) / 2.f};
    if (editor->isIgnoreAnchorPointForPosition()) editor->setPosition(pos0 * s - a + a * s - crop);
    else editor->setPosition(pos0 * s - crop);
    rt->beginWithClear(0.f, 0.f, 0.f, 1.f);
    editor->visit();
    rt->end();
    editor->setScale(scale0);
    editor->setPosition(pos0);
    if (editor->m_editorUI) editor->m_editorUI->setVisible(ui);

    auto* image = rt->newCCImage(true);
    if (!image) return;
    std::error_code ec;
    std::filesystem::create_directories(thumbDir(), ec);
    const auto file = thumbDir() / (fileKey(name) + ".png");
    if (!image->saveToFile(file.string().c_str(), true)) log::warn("NexLevel: couldn't save the picture of {}", name);
    image->release();
}

std::vector<std::uint8_t> levelThumbPng(const std::string& levelName) {
    std::ifstream in(thumbDir() / (fileKey(levelName) + ".png"), std::ios::binary);
    if (!in) return {};
    std::vector<std::uint8_t> data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (data.size() > 400 * 1024) return {};
    return data;
}

std::vector<std::uint8_t> squarePng(std::vector<std::uint8_t> const& imageData, int size) { return fitPng(imageData, size, size); }

std::vector<std::uint8_t> fitPng(std::vector<std::uint8_t> const& imageData, int w, int h) {
    if (imageData.empty() || w <= 0 || h <= 0) return {};
    auto* image = new CCImage();
    std::vector<std::uint8_t> copy = imageData;
    if (!image->initWithImageData(copy.data(), static_cast<int>(copy.size()))) {
        image->release();
        return {};
    }
    auto* tex = new CCTexture2D();
    const bool ok = tex->initWithImage(image);
    image->release();
    if (!ok) {
        tex->release();
        return {};
    }
    auto* sprite = CCSprite::createWithTexture(tex);
    tex->release();  // the sprite keeps it
    const float csf = CCDirector::sharedDirector()->getContentScaleFactor();
    const float tw = static_cast<float>(w) / csf, th = static_cast<float>(h) / csf;
    auto* rt = CCRenderTexture::create(static_cast<int>(tw), static_cast<int>(th), kCCTexture2DPixelFormat_RGBA8888);
    if (!sprite || !rt) return {};
    const CCSize s = sprite->getContentSize();
    if (s.width <= 0.f || s.height <= 0.f) return {};
    sprite->setScale(std::max(tw / s.width, th / s.height));  // cover: cut the sides, keep the middle
    sprite->setPosition({tw / 2.f, th / 2.f});
    rt->beginWithClear(0.f, 0.f, 0.f, 0.f);
    sprite->visit();
    rt->end();
    auto* out = rt->newCCImage(true);
    if (!out) return {};
    std::error_code ec;
    std::filesystem::create_directories(thumbDir(), ec);
    const auto file = thumbDir() / "picked-picture.png";
    const bool saved = out->saveToFile(file.string().c_str(), false);
    out->release();
    if (!saved) return {};
    std::ifstream in(file, std::ios::binary);
    return std::vector<std::uint8_t>((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

std::vector<std::uint8_t> shrinkPng(std::vector<std::uint8_t> const& imageData, int maxW, int maxH, std::size_t maxBytes) {
    if (imageData.empty()) return {};
    auto* image = new CCImage();
    std::vector<std::uint8_t> copy = imageData;
    const bool ok = image->initWithImageData(copy.data(), static_cast<int>(copy.size()));
    const float w = ok ? static_cast<float>(image->getWidth()) : 0.f, h = ok ? static_cast<float>(image->getHeight()) : 0.f;
    image->release();
    if (w < 1.f || h < 1.f) return {};
    float k = std::min({1.f, static_cast<float>(maxW) / w, static_cast<float>(maxH) / h});
    for (int i = 0; i < 6; ++i, k *= .8f) {  // detailed screenshots are heavy as PNG: smaller until they fit
        const int tw = std::max(16, static_cast<int>(w * k)), th = std::max(16, static_cast<int>(h * k));
        auto png = fitPng(imageData, tw, th);
        if (png.empty()) return {};
        if (png.size() <= maxBytes) return png;
    }
    return {};
}

} // namespace nexlevel::mod
