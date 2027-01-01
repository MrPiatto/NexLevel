// Zones (a part of the level only its owner changes while they are in the room) and notes (a few words on a spot).
// The host keeps them (core: session::Board); the overlay draws them over the level.
#include "board_popup.hpp"
#include "community_client.hpp"
#include "geode_compat.hpp"
#include "presence_overlay.hpp"
#include "session_manager.hpp"
#include "toast.hpp"
#include "ui_common.hpp"
#include "ui_kit.hpp"
#include "ui_list.hpp"

#include <Geode/ui/Popup.hpp>
#include <Geode/ui/TextInput.hpp>

#include <algorithm>
#include <cmath>

using namespace geode::prelude;

namespace nexlevel::mod {
std::vector<sync::NetId> selectedNetIds();                // editor_tracker.cpp
std::optional<CCRect> objectRectOf(sync::NetId id);

namespace {

using Action = session::BoardAction;

class BoardPopup : public geode::Popup {
public:
    static BoardPopup* create() {
        auto* ret = new BoardPopup();
        if (ret->init()) {
            ret->autorelease();
            return ret;
        }
        delete ret;
        return nullptr;
    }

private:
    static constexpr float kW = 400.f, kH = 260.f;
    std::vector<CCNode*> m_dyn;
    std::vector<session::Zone> m_zones;
    std::vector<session::Note> m_notes;
    session::Board m_seen;
    TextInput* m_input = nullptr;
    float m_noteAt = 0.f, m_zoneAt = 0.f;

    bool init() override {
        if (!Popup::init(kW, kH, "square02b_001.png", {0, 0, 80, 80})) return false;
        m_bgSprite->setVisible(false);
        if (m_closeBtn) m_closeBtn->setVisible(false);
        auto* panel = kit::card({kW, kH}, 14.f, kit::rgba(16, 18, 38, .98f), kit::rgba(kit::kViolet, .9f), 1.f);
        m_mainLayer->addChildAtPosition(panel, Anchor::Center);
        panel->setZOrder(-10);
        text("Zones and notes", 12.f, {16.f, kH - 20.f}, kit::kText, 1, false);
        m_buttonMenu->addChildAtPosition(kit::button("", {20.f, 16.f}, kit::Style::Secondary, this, menu_selector(BoardPopup::onDone), 8.f, "close"), Anchor::TopRight, {-22.f, -20.f});
        box({220.f, 212.f}, {122.f, 118.f});
        box({148.f, 212.f}, {314.f, 118.f});
        text("Notes", 9.f, {22.f, 212.f}, kit::kText, 1, false);
        text("Zones", 9.f, {250.f, 212.f}, kit::kText, 1, false);
        // a new note goes in the middle of the screen
        m_mainLayer->addChildAtPosition(kit::card({152.f, 20.f}, 5.f, kit::rgba(12, 14, 30, 1.f), kit::rgba(kit::kViolet, .5f), .6f), Anchor::BottomLeft, {97.f, 38.f});
        m_input = TextInput::create(142.f, "More glow here...", "chatFont.fnt");
        m_input->hideBG();
        compat::alignLeft(m_input);
        m_input->setCommonFilter(compat::kChatFilter);
        m_input->setMaxCharCount(static_cast<int>(session::kMaxNoteLen));
        Ref<BoardPopup> self = this;
        m_input->setEnterCallback([self](std::string const&) { queueInMainThread([self] { self->onNote(nullptr); }); });
        m_mainLayer->addChildAtPosition(m_input, Anchor::BottomLeft, {97.f, 38.f});
        m_buttonMenu->addChildAtPosition(kit::button("Leave it", {50.f, 20.f}, kit::Style::Good, this, menu_selector(BoardPopup::onNote), 7.5f), Anchor::BottomLeft, {203.f, 38.f});
        text("It goes in the middle of your screen", 6.f, {22.f, 20.f}, kit::kMuted, 0, false);
        m_buttonMenu->addChildAtPosition(kit::button("New zone for me", {132.f, 20.f}, kit::Style::Primary, this, menu_selector(BoardPopup::onZone), 8.f), Anchor::BottomLeft, {314.f, 38.f});
        text("What you selected, or your screen", 6.f, {250.f, 20.f}, kit::kMuted, 0, false);
        rebuild();
        this->schedule(schedule_selector(BoardPopup::look), .3f);
        return true;
    }
    void box(CCSize size, CCPoint at) { m_mainLayer->addChildAtPosition(kit::card(size, 8.f, kit::rgba(30, 34, 66, 1.f), kit::rgba(kit::kViolet, .3f), .6f), Anchor::BottomLeft, at); }
    void text(const std::string& s, float size, CCPoint at, ccColor3B c, int weight, bool dyn = true, float maxW = 0.f) {
        auto* l = kit::text(s, size, c, weight);
        l->setAnchorPoint({0.f, .5f});
        if (maxW > 0.f && l->getContentSize().width > maxW) l->setScale(maxW / l->getContentSize().width);
        m_mainLayer->addChildAtPosition(l, Anchor::BottomLeft, at);
        if (dyn) m_dyn.push_back(l);
    }
    void look(float) {
        const auto* b = SessionManager::get()->board();
        if (!b) {
            this->onClose(nullptr);
            return;
        }
        if (!(*b == m_seen)) rebuild();
    }
    void rebuild() {
        for (auto* n : m_dyn) n->removeFromParent();
        m_dyn.clear();
        auto* sm = SessionManager::get();
        const auto* b = sm->board();
        if (!b) return;
        m_seen = *b;
        m_notes = b->notes;
        std::stable_sort(m_notes.begin(), m_notes.end(), [](auto const& x, auto const& y) { return x.done < y.done; });
        m_zones = b->zones;
        std::sort(m_zones.begin(), m_zones.end(), [](auto const& x, auto const& y) { return x.x0 < y.x0; });
        const auto self = sm->selfId().value_or(0xFFFE);
        const bool boss = sm->hosting() || sm->selfCoHost();
        const auto here = sm->peers();
        const auto isHere = [&](sync::PeerId id) { return std::any_of(here.begin(), here.end(), [&](auto const& p) { return p.id == id; }); };

        if (m_notes.empty()) text("No notes yet", 7.5f, {100.f, 128.f}, kit::kMuted, 0);
        auto* notes = ScrollList::create({206.f, 148.f}, &m_noteAt);
        m_mainLayer->addChildAtPosition(notes, Anchor::BottomLeft, {20.f, 54.f});
        m_dyn.push_back(notes);
        const float w = notes->rowWidth();
        for (std::size_t i = 0; i < m_notes.size(); ++i) {
            auto const& n = m_notes[i];
            auto* body = kit::wrappedText(n.text, 6.8f, w - 14.f, n.done ? kit::kMuted : kit::kText);
            const float h = body->getContentSize().height + 32.f;
            auto r = notes->row(h, 4.f);
            r.put(kit::card({w, h}, 6.f, kit::rgba(20, 23, 47, 1.f), kit::rgba(n.done ? kit::kGood : kit::kViolet, .4f), .6f), w / 2.f, h / 2.f);
            r.put(community::accountAvatar(n.accountId, n.name, ui::peerColor(n.author), 5.f), 11.f, h - 9.f);
            r.text(n.name, 6.6f, 20.f, h - 9.f, kit::kText, 1, 100.f);
            if (n.done) r.text("Done", 6.2f, w - 7.f, h - 9.f, kit::kGood, 1, 0.f, {1.f, .5f});
            body->setAnchorPoint({0.f, 1.f});
            r.put(body, 7.f, h - 17.f);
            float x = 6.f;
            auto button = [&](const char* s, float bw, kit::Style st, SEL_MenuHandler sel) {
                auto* btn = kit::button(s, {bw, 11.f}, st, this, sel, 5.8f);
                btn->setTag(static_cast<int>(i));
                r.button(btn, x + bw / 2.f, 8.f);
                x += bw + 4.f;
            };
            button("Go there", 42.f, kit::Style::Secondary, menu_selector(BoardPopup::onGoNote));
            button(n.done ? "Not done" : "Done", 42.f, n.done ? kit::Style::Secondary : kit::Style::Good, menu_selector(BoardPopup::onTick));
            if (boss || n.author == self || !isHere(n.author)) button("Remove", 38.f, kit::Style::Danger, menu_selector(BoardPopup::onRemoveNote));
        }
        notes->finish();

        if (m_zones.empty()) text("No zones: everyone", 7.f, {258.f, 134.f}, kit::kMuted, 0);
        if (m_zones.empty()) text("builds everywhere", 7.f, {258.f, 124.f}, kit::kMuted, 0);
        auto* zones = ScrollList::create({134.f, 148.f}, &m_zoneAt);
        m_mainLayer->addChildAtPosition(zones, Anchor::BottomLeft, {248.f, 54.f});
        m_dyn.push_back(zones);
        const float zw = zones->rowWidth();
        for (std::size_t i = 0; i < m_zones.size(); ++i) {
            auto const& z = m_zones[i];
            auto r = zones->row(34.f, 4.f);
            const bool mine = z.owner == self, on = isHere(z.owner);
            r.put(kit::card({zw, 34.f}, 6.f, kit::rgba(20, 23, 47, 1.f), kit::rgba(mine ? kit::kWarn : kit::kViolet, .5f), .6f), zw / 2.f, 17.f);
            r.put(community::accountAvatar(z.accountId, z.name, ui::peerColor(z.owner), 5.f), 11.f, 25.f);
            r.text(mine ? "You" : z.name, 6.8f, 20.f, 25.f, kit::kText, 1, 62.f);
            r.text(on ? std::to_string(static_cast<int>(std::lround((z.x1 - z.x0) / 30.f))) + " blocks" : "not here", 5.8f, zw - 6.f, 25.f, kit::kMuted, 0, 42.f, {1.f, .5f});
            auto* go = kit::button("Go there", {44.f, 11.f}, kit::Style::Secondary, this, menu_selector(BoardPopup::onGoZone), 5.8f);
            go->setTag(static_cast<int>(i));
            r.button(go, 28.f, 9.f);
            if (boss || mine) {
                auto* rm = kit::button("Remove", {40.f, 11.f}, kit::Style::Danger, this, menu_selector(BoardPopup::onRemoveZone), 5.8f);
                rm->setTag(static_cast<int>(i));
                r.button(rm, 74.f, 9.f);
            }
        }
        zones->finish();
    }
    static CCPoint middle() {
        auto* layer = LevelEditorLayer::get();
        const auto win = CCDirector::sharedDirector()->getWinSize();
        return layer && layer->m_objectLayer ? layer->m_objectLayer->convertToNodeSpace({win.width / 2.f, win.height / 2.f}) : CCPoint{0.f, 0.f};
    }
    void ask(session::BoardRequest req, const char* no) {
        if (!SessionManager::get()->changeBoard(req)) toast("Zones and notes", no, ToastKind::Info);
    }
    void onNote(CCObject*) {
        const std::string what = m_input->getString();
        if (what.empty()) return;
        const auto at = middle();
        ask({Action::AddNote, 0, at.x, at.y, what}, "Too many notes: remove some first");
        m_input->setString("");
    }
    void onZone(CCObject*) {
        float x0 = 0.f, x1 = 0.f;
        bool any = false;
        for (auto id : selectedNetIds()) {
            if (const auto r = objectRectOf(id)) {
                x0 = any ? std::min(x0, r->getMinX()) : r->getMinX();
                x1 = any ? std::max(x1, r->getMaxX()) : r->getMaxX();
                any = true;
            }
        }
        if (!any || x1 - x0 < session::kMinZone) {  // nothing much selected: what is on screen
            auto* layer = LevelEditorLayer::get();
            if (!layer || !layer->m_objectLayer) return;
            x0 = layer->m_objectLayer->convertToNodeSpace({0.f, 0.f}).x;
            x1 = layer->m_objectLayer->convertToNodeSpace({CCDirector::sharedDirector()->getWinSize().width, 0.f}).x;
        }
        auto* sm = SessionManager::get();
        const auto* b = sm->board();
        const auto here = sm->peers();
        const auto self = sm->selfId();
        for (auto const& z : b ? b->zones : std::vector<session::Zone>{}) {
            if (z.owner == self || x0 >= z.x1 || x1 <= z.x0 || std::none_of(here.begin(), here.end(), [&](auto const& p) { return p.id == z.owner; })) continue;
            toast("That's " + z.name + "'s zone", "Pick a part of the level that isn't taken", ToastKind::Warning);
            return;
        }
        ask({Action::AddZone, 0, x0, x1, ""}, "Too many zones");
    }
    template <class T>
    static T const* at(std::vector<T> const& all, CCObject* s) {
        const auto i = static_cast<std::size_t>(static_cast<CCNode*>(s)->getTag());
        return i < all.size() ? &all[i] : nullptr;
    }
    void go(float x, float y) {
        SessionManager::get()->setFollow(std::nullopt);
        focusOnSpot(x, y);
        this->onClose(nullptr);
    }
    void onGoNote(CCObject* s) {
        if (auto* n = at(m_notes, s)) go(n->x, n->y + 20.f);
    }
    void onGoZone(CCObject* s) {
        if (auto* z = at(m_zones, s)) go((z->x0 + z->x1) / 2.f, middle().y);
    }
    void onTick(CCObject* s) {
        if (auto* n = at(m_notes, s)) ask({n->done ? Action::NoteOpen : Action::NoteDone, n->id, 0.f, 0.f, ""}, "It isn't there anymore");
    }
    void onRemoveNote(CCObject* s) {
        if (auto* n = at(m_notes, s)) ask({Action::RemoveNote, n->id, 0.f, 0.f, ""}, "It isn't there anymore");
    }
    void onRemoveZone(CCObject* s) {
        if (auto* z = at(m_zones, s)) ask({Action::RemoveZone, z->id, 0.f, 0.f, ""}, "It isn't there anymore");
    }
    void onDone(CCObject*) { this->onClose(nullptr); }
};

} // namespace

void openBoard() {
    auto* sm = SessionManager::get();
    if (!sm->inSession()) return;
    if (!sm->board()) {
        toast("Zones and notes", "The host needs NexLevel 2.4 or newer", ToastKind::Info);
        return;
    }
    if (auto* p = BoardPopup::create()) p->show();
}

} // namespace nexlevel::mod
