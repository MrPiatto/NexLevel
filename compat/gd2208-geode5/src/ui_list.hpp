#pragma once
// Lists of cards: ScrollList (mouse wheel, dragging, thin bar) and HoverCard (lights up a card under
// the mouse). Shared by the community pages and the Creators column.
#include "ui_kit.hpp"

#include <Geode/Geode.hpp>
#include <Geode/ui/ScrollLayer.hpp>

#include <algorithm>
#include <optional>
#include <string>
#include <vector>

namespace nexlevel::mod {

using namespace geode::prelude;

inline bool mouseInside(CCNode* n, CCPoint mouse) {
    const auto p = n->convertToNodeSpace(mouse);
    const auto s = n->getContentSize();
    return p.x >= 0.f && p.y >= 0.f && p.x <= s.width && p.y <= s.height;
}
// Is this node in the popup on top (not under another one)?
inline bool inTopWindow(CCNode* node) {
    auto* scene = CCDirector::sharedDirector()->getRunningScene();
    if (!scene) return false;
    CCNode* top = nullptr;
    for (auto* child : CCArrayExt<CCNode*>(scene->getChildren())) {
        if (typeinfo_cast<FLAlertLayer*>(child) && (!top || child->getZOrder() >= top->getZOrder())) top = child;
    }
    for (auto* n = node; n; n = n->getParent()) {
        if (n == top) return true;
    }
    return false;
}
// Lights up a card you can open while the mouse is on it. Put it right after the card, under what
// the card shows. Only in the window on top, and only where the list isn't cut off.
class HoverCard : public CCNode {
public:
    static HoverCard* create(CCSize size, float radius, CCNode* list) {
        auto* ret = new HoverCard();
        ret->init();
        ret->autorelease();
        ret->setContentSize(size);
        ret->setAnchorPoint({.5f, .5f});
        ret->m_list = list;
        ret->m_light = kit::highlight(size, radius);
        if (ret->m_light) {
            ret->m_light->setPosition({size.width / 2.f, size.height / 2.f});
            ret->m_light->setVisible(false);
            ret->addChild(ret->m_light);
#ifdef GEODE_IS_DESKTOP
            ret->schedule(schedule_selector(HoverCard::check), 0.f);
#endif
        }
        return ret;
    }

private:
    CCNode* m_list = nullptr;  // an ancestor: lives longer than this
    CCNode* m_light = nullptr;
    float m_shown = 0.f;

    void check(float dt) {
        const auto mouse = geode::cocos::getMousePos();
        const bool on = mouseInside(this, mouse) && (!m_list || mouseInside(m_list, mouse)) && inTopWindow(this);
        const float step = std::min(dt, .05f) / .1f;  // a tenth of a second to light up
        m_shown = std::clamp(m_shown + (on ? step : -step), 0.f, 1.f);
        m_light->setVisible(m_shown > 0.f);
        if (auto* c = typeinfo_cast<CCRGBAProtocol*>(m_light)) c->setOpacity(static_cast<GLubyte>(255.f * m_shown));
    }
};

// A list that scrolls: mouse wheel, dragging, and a thin bar on the right. Rows are added from the
// top; each one has its own menu, so what is scrolled out of view can't be tapped.
class ScrollList : public CCNode {
public:
    struct Row {
        CCNode* node = nullptr;
        CCMenu* menu = nullptr;
        void put(CCNode* n, float x, float y) const {
            n->setPosition({x, y});
            node->addChild(n);
        }
        void button(CCMenuItemSpriteExtra* b, float x, float y) const {
            b->setPosition({x, y});
            menu->addChild(b);
        }
        CCLabelTTF* text(const std::string& s, float size, float x, float y, ccColor3B c = kit::kText, int weight = 0, float maxW = 0.f,
                         CCPoint anchor = {0.f, .5f}) const {
            auto* l = kit::text(s, size, c, weight);
            l->setAnchorPoint(anchor);
            if (maxW > 0.f && l->getContentSize().width > maxW) l->setScale(maxW / l->getContentSize().width);
            put(l, x, y);
            return l;
        }
    };
    // remember: where the list was scrolled to, kept when it is built again.
    static ScrollList* create(CCSize size, float* remember = nullptr) {
        auto* ret = new ScrollList();
        ret->init();
        ret->autorelease();
        ret->setContentSize(size);
        ret->setAnchorPoint({0.f, 0.f});
        ret->m_remember = remember;
        ret->m_scroll = ScrollLayer::create(size);
        ret->m_scroll->setAnchorPoint({0.f, 0.f});
        ret->m_scroll->setPosition({0.f, 0.f});
        ret->addChild(ret->m_scroll);
        ret->schedule(schedule_selector(ScrollList::tick), 0.f);
        return ret;
    }
    float rowWidth() const { return getContentSize().width - 7.f; }  // the bar's place on the right
    Row row(float height, float gap = 3.5f) {
        Row r;
        r.node = CCNode::create();
        r.node->setContentSize({rowWidth(), height});
        r.node->setAnchorPoint({0.f, 0.f});
        r.menu = CCMenu::create();
        r.menu->setContentSize({rowWidth(), height});
        r.menu->ignoreAnchorPointForPosition(false);
        r.menu->setAnchorPoint({0.f, 0.f});
        r.menu->setPosition({0.f, 0.f});
        r.node->addChild(r.menu, 10);
        m_scroll->m_contentLayer->addChild(r.node);
        m_rows.push_back(r);
        m_gaps.push_back(gap);
        return r;
    }
    void clear() {
        m_scroll->m_contentLayer->removeAllChildren();
        m_rows.clear();
        m_gaps.clear();
    }
    float fromTop() const { return m_scroll->getScrollFromTop(); }
    float contentHeight() const { return m_scroll->m_contentLayer->getContentSize().height; }
    // After the last row. bottom: show the end (chats), or fromEnd points above it.
    void finish(bool bottom = false, std::optional<float> fromEnd = std::nullopt) {
        const CCSize view = getContentSize();
        float total = 0.f;
        for (std::size_t i = 0; i < m_rows.size(); ++i) total += m_rows[i].node->getContentSize().height + m_gaps[i];
        const float full = std::max(total, view.height);
        m_scroll->m_contentLayer->setContentSize({view.width, full});
        float y = bottom ? total : full;  // a short chat sits at the bottom, a short list at the top
        for (std::size_t i = 0; i < m_rows.size(); ++i) {
            y -= m_rows[i].node->getContentSize().height;
            m_rows[i].node->setPosition({0.f, y});
            y -= m_gaps[i];
        }
        m_scroll->scrollToFromTop(bottom && fromEnd ? std::max(0.f, full - *fromEnd) : bottom ? full : m_remember ? *m_remember : 0.f);
        if (m_track) m_track->removeFromParent();
        if (m_thumb) m_thumb->removeFromParent();
        m_track = m_thumb = nullptr;
        if (total > view.height + 1.f) {
            m_track = kit::pill({2.6f, view.height}, kit::rgba(42, 45, 85, 1.f), ccColor4F{0, 0, 0, 0}, 0.f);
            m_track->setPosition({view.width - 1.5f, view.height / 2.f});
            addChild(m_track, 5);
            m_thumb = kit::pill({2.6f, std::max(14.f, view.height * view.height / total)}, kit::rgba(kit::kViolet, 1.f), ccColor4F{0, 0, 0, 0}, 0.f);
            addChild(m_thumb, 6);
        }
        m_settle = 8;
        tick(0.f);
    }

private:
    ScrollLayer* m_scroll = nullptr;
    std::vector<Row> m_rows;
    std::vector<float> m_gaps;
    float* m_remember = nullptr;
    CCNode* m_track = nullptr;
    CCNode* m_thumb = nullptr;
    int m_settle = 0;

    void tick(float) {
        const float view = getContentSize().height, content = m_scroll->m_contentLayer->getContentSize().height;
        const float top = m_scroll->getScrollFromTop();
        if (m_remember) *m_remember = std::max(0.f, top);
        if (m_thumb) {
            const float h = m_thumb->getContentSize().height, range = std::max(1.f, content - view);
            m_thumb->setPosition({getContentSize().width - 1.5f, view - h / 2.f - std::clamp(top / range, 0.f, 1.f) * (view - h)});
        }
        const float y0 = m_scroll->m_contentLayer->getPositionY();
        for (auto& r : m_rows) {
            const float mid = y0 + r.node->getPositionY() + r.node->getContentSize().height / 2.f;
            r.menu->setEnabled(mid > 0.f && mid < view);  // half hidden rows don't take taps outside the list
        }
        if (m_settle > 0 && isRunning()) {  // buttons before the list itself, so a tap isn't taken for a drag
            --m_settle;
            auto* dispatcher = CCDirector::sharedDirector()->getTouchDispatcher();
            if (auto* mine = dispatcher->findHandler(m_scroll)) {
                const int prio = mine->getPriority();
                for (auto& r : m_rows) {
                    if (auto* h = dispatcher->findHandler(r.menu); h && h->getPriority() != prio - 1) dispatcher->setPriority(prio - 1, r.menu);
                }
            }
        }
    }
};

} // namespace nexlevel::mod
