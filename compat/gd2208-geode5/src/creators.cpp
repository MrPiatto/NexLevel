// Geode: ScrollLayer, LazySprite (profile pictures), web (creators.json), openLinkInBrowser.
// cocos2d: CCClippingNode (round pictures).
#include "creators.hpp"

#include "geode_compat.hpp"
#include "ui_common.hpp"
#include "ui_kit.hpp"

#include <Geode/ui/LazySprite.hpp>
#include <Geode/ui/ScrollLayer.hpp>
#include <Geode/utils/web.hpp>

#include <algorithm>
#include <cctype>
#include <cstdint>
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
// ttl=1h: when a creator changes their TikTok picture, the new one shows up within an hour.
std::string pictureUrl(const Creator& c) { return "https://unavatar.io/tiktok/" + c.handle + "?ttl=1h"; }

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
            auto* fallback = kit::avatar(c.name, ui::peerColor(static_cast<std::uint16_t>(i + 1)), r);
            fallback->setPosition({cx, py});
            content->addChild(fallback, 1);
            auto* stencil = CCDrawNode::create();
            kit::fillCircle(stencil, {0.f, 0.f}, r, kit::rgba(255, 255, 255, 1.f));
            auto* clip = CCClippingNode::create(stencil);
            clip->setPosition({cx, py});
            content->addChild(clip, 1);
            auto* pic = LazySprite::create({r * 2.f, r * 2.f}, false);
            pic->setAutoResize(true);
            Ref<CCNode> fb = fallback;
            pic->setLoadCallback([fb](Result<> res) {
                if (res.isOk()) fb->setVisible(false);
            });
            pic->loadFromUrl(pictureUrl(c), LazySprite::Format::kFmtUnKnown, true);  // never the copy from last time
            clip->addChild(pic);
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
        updateArrow(0.f);
    }

private:
    ScrollLayer* m_scroll = nullptr;
    CCMenuItemSpriteExtra* m_arrow = nullptr;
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
        auto* bg = kit::card(size, 12.f, kit::rgba(16, 18, 38, .97f), kit::rgba(kit::kViolet, .5f), .7f);
        bg->setPosition({size.width / 2.f, size.height / 2.f});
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
        m_scroll->setPosition({5.f, 16.f});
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
        rebuild();
        return true;
    }

    void onOpen(CCObject* sender) {
        const auto i = static_cast<std::size_t>(static_cast<CCNode*>(sender)->getTag());
        if (i < g_creators.size()) geode::utils::web::openLinkInBrowser(profileUrl(g_creators[i]));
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
