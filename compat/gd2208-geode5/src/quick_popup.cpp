// Geode: Popup, Anchor layout.
#include "quick_popup.hpp"

#include "ui_kit.hpp"

#include <Geode/ui/Popup.hpp>

#include <algorithm>
#include <sstream>
#include <utility>
#include <vector>

using namespace geode::prelude;

namespace nexlevel::mod::ui {

namespace {

ccColor3B tagColor(char c) {
    switch (c) {
        case 'r': return kit::kDanger;
        case 'g': return kit::kGood;
        case 'y': return kit::kWarn;
        case 'o': return {255, 165, 75};
        default: return kit::kTeal;
    }
}
std::string withoutTags(std::string s) {
    for (std::size_t i = 0; (i = s.find('<', i)) != std::string::npos;) {
        const auto end = s.find('>', i);
        const bool tag = end != std::string::npos && (s.compare(i, 4, "</c>") == 0 || (end == i + 3 && s[i + 1] == 'c'));
        if (tag) s.erase(i, end - i + 1);
        else ++i;
    }
    return s;
}
// What can't be taken back (or hurts someone) is pink.
bool dangerous(const std::string& caption) {
    for (const char* word : {"Close", "Leave", "Kick", "Ban", "Remove", "Delete", "Hide", "Clear", "Report"}) {
        if (caption.rfind(word, 0) == 0 && caption != "Report a bug") return true;
    }
    return false;
}

class QuickPopup : public geode::Popup {
public:
    static QuickPopup* create(std::string title, std::string content, std::string first, std::string second, QuickAnswer answer) {
        auto* ret = new QuickPopup();
        ret->m_title = std::move(title);
        ret->m_content = std::move(content);
        ret->m_first = std::move(first);
        ret->m_second = std::move(second);
        ret->m_answer = std::move(answer);
        if (ret->init()) {
            ret->autorelease();
            return ret;
        }
        delete ret;
        return nullptr;
    }

private:
    static constexpr float kW = 320.f;
    std::string m_title, m_content, m_first, m_second;
    QuickAnswer m_answer;

    bool init() override {
        std::vector<std::pair<CCNode*, float>> rows;  // label, space under it
        std::stringstream in(m_content);
        for (std::string line; std::getline(in, line);) {
            const auto close = line.find("</c>");
            const bool heading = line.size() > 4 && line[0] == '<' && line[1] == 'c' && line[3] == '>' && close != std::string::npos && line.compare(close + 4, 1, ":") == 0;
            if (heading) {
                rows.push_back({kit::text(withoutTags(line.substr(4, close - 4)), 8.5f, tagColor(line[2]), 1), 1.f});
                line = line.substr(std::min(line.size(), close + 5));
                line.erase(0, line.find_first_not_of(' ') == std::string::npos ? 0 : line.find_first_not_of(' '));
                if (!line.empty()) line[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(line[0])));
            }
            line = withoutTags(line);
            if (line.empty()) continue;
            auto* label = kit::text(line, 8.f, {205, 209, 235});
            if (label->getContentSize().width > kW - 44.f) label = kit::wrappedText(line, 8.f, kW - 44.f, {205, 209, 235});
            rows.push_back({label, 6.f});
        }
        float body = 0.f;
        for (auto& [n, gap] : rows) body += n->getContentSize().height + gap;
        const float h = std::max(118.f, 44.f + body + 44.f);
        if (!Popup::init(kW, h, "square02b_001.png", {0, 0, 80, 80})) return false;
        m_bgSprite->setVisible(false);
        if (m_closeBtn) m_closeBtn->setVisible(false);
        auto* panel = kit::card({kW, h}, 14.f, kit::rgba(16, 18, 38, .98f), kit::rgba(kit::kViolet, 1.f), 1.f);
        m_mainLayer->addChildAtPosition(panel, Anchor::Center);
        panel->setZOrder(-10);
        auto* title = kit::text(m_title, 12.f, kit::kText, 1);
        if (title->getContentSize().width > kW - 70.f) title->setScale((kW - 70.f) / title->getContentSize().width);
        m_mainLayer->addChildAtPosition(title, Anchor::Top, {0.f, -22.f});
        m_buttonMenu->addChildAtPosition(kit::button("", {20.f, 16.f}, kit::Style::Ghost, this, menu_selector(QuickPopup::onLater), 8.f, "close"), Anchor::TopRight,
                                         {-21.f, -20.f});
        float y = h - 40.f - std::max(0.f, (h - 88.f - body) / 2.f);
        for (auto& [n, gap] : rows) {
            n->setAnchorPoint({0.f, 1.f});
            m_mainLayer->addChildAtPosition(n, Anchor::BottomLeft, {22.f, y});
            y -= n->getContentSize().height + gap;
        }
        const float bw = (kW - 52.f) / 2.f;
        m_buttonMenu->addChildAtPosition(kit::button(m_first, {bw, 22.f}, kit::Style::Secondary, this, menu_selector(QuickPopup::onFirst), 8.5f), Anchor::Bottom,
                                         {-bw / 2.f - 4.f, 24.f});
        m_buttonMenu->addChildAtPosition(kit::button(m_second, {bw, 22.f}, dangerous(m_second) ? kit::Style::Danger : kit::Style::Primary, this,
                                                     menu_selector(QuickPopup::onSecond), 8.5f),
                                         Anchor::Bottom, {bw / 2.f + 4.f, 24.f});
        return true;
    }
    void finish(bool second) {
        // closed first: the answer often opens the next popup
        Ref<QuickPopup> keep = this;
        auto answer = std::exchange(m_answer, nullptr);
        this->onClose(nullptr);
        if (answer) answer(keep.data(), second);
    }
    void onFirst(CCObject*) { finish(false); }
    void onSecond(CCObject*) { finish(true); }
    void onLater(CCObject*) { this->onClose(nullptr); }
};

} // namespace

void quickPopup(const std::string& title, const std::string& content, const std::string& first, const std::string& second, QuickAnswer answer) {
    if (auto* p = QuickPopup::create(title, content, first, second, std::move(answer))) p->show();
}

} // namespace nexlevel::mod::ui
