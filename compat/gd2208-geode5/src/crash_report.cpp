// Geode: dirs::getCrashlogsDir, Popup. The report is the text file Geode itself writes when the game crashes.
#include "crash_report.hpp"
#include "community_client.hpp"
#include "geode_compat.hpp"
#include "toast.hpp"
#include "ui_kit.hpp"
#include "ui_list.hpp"

#include <Geode/Geode.hpp>
#include <Geode/loader/Dirs.hpp>
#include <Geode/ui/Popup.hpp>
#include <Geode/modify/MenuLayer.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <regex>
#include <sstream>

using namespace geode::prelude;

namespace nexlevel::mod {
namespace {

std::filesystem::path doingFile() { return compat::stdPath(Mod::get()->getSaveDir()) / "doing.txt"; }

// What was written there before this run of the game started.
std::string const& before() {
    static const std::string text = [] {
        std::ifstream in(doingFile());
        std::string line;
        std::getline(in, line);
        return line.substr(0, 60);
    }();
    return text;
}

struct Report {
    std::string file, text;
};
// The newest crash report, only its useful parts, without the Windows user name.
std::optional<Report> newest() {
    namespace fs = std::filesystem;
    std::error_code ec;
    fs::path best;
    fs::file_time_type when{};
    for (auto const& e : fs::directory_iterator(compat::stdPath(dirs::getCrashlogsDir()), ec)) {
        std::error_code bad;
        if (e.path().extension() != ".log" || !e.is_regular_file(bad)) continue;
        const auto t = e.last_write_time(bad);
        if (!bad && (best.empty() || t > when)) {
            best = e.path();
            when = t;
        }
    }
    if (best.empty() || fs::file_time_type::clock::now() - when > std::chrono::hours(48)) return std::nullopt;
    std::ifstream in(best, std::ios::binary);
    std::stringstream all;
    all << in.rdbuf();
    // Registers and disassembly are left out: they don't help us and make it long.
    std::string out, line;
    bool keep = true;
    while (std::getline(all, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.starts_with("===")) keep = line.find("Register") == std::string::npos && line.find("Disassembly") == std::string::npos;
        if (!keep) continue;
        out += line.substr(0, 400) + "\n";
        if (out.size() > 11000) break;
    }
    static const std::regex user(R"(([A-Za-z]:[\\/]+[Uu]sers[\\/]+)[^\\/\n]+)");
    out = std::regex_replace(out, user, "$1...");
    return Report{best.filename().string(), out};
}

CCNode* panel(CCSize size) { return kit::card(size, 14.f, kit::rgba(16, 18, 38, .98f), kit::rgba(kit::kViolet, .9f), 1.f); }

// The whole text, as it is sent.
class ReportTextPopup : public geode::Popup {
public:
    static void open(std::string const& text) {
        auto* ret = new ReportTextPopup();
        ret->m_text = text;
        if (ret->init()) {
            ret->autorelease();
            ret->show();
        } else {
            delete ret;
        }
    }

private:
    std::string m_text;
    bool init() override {
        constexpr float w = 420.f, h = 270.f;
        if (!Popup::init(w, h, "square02b_001.png", {0, 0, 80, 80})) return false;
        m_bgSprite->setVisible(false);
        if (m_closeBtn) m_closeBtn->setVisible(false);
        auto* back = panel({w, h});
        m_mainLayer->addChildAtPosition(back, Anchor::Center);
        back->setZOrder(-10);
        auto* title = kit::text("What is sent", 11.f, kit::kText, 1);
        title->setAnchorPoint({0.f, .5f});
        m_mainLayer->addChildAtPosition(title, Anchor::TopLeft, {16.f, -19.f});
        m_buttonMenu->addChildAtPosition(kit::button("", {20.f, 16.f}, kit::Style::Secondary, this, menu_selector(ReportTextPopup::onDone), 8.f, "close"), Anchor::TopRight, {-22.f, -19.f});
        auto* list = ScrollList::create({w - 30.f, h - 48.f});
        m_mainLayer->addChildAtPosition(list, Anchor::BottomLeft, {16.f, 12.f});
        std::istringstream in(m_text);
        std::string line;
        while (std::getline(in, line)) {
            list->row(8.4f, 0.f).text(line.empty() ? " " : line, 5.8f, 0.f, 4.f, line.starts_with("===") ? kit::kTeal : ccColor3B{205, 209, 236}, 0, w - 42.f);
        }
        list->finish();
        return true;
    }
    void onDone(CCObject*) { this->onClose(nullptr); }
};

class CrashPopup : public geode::Popup {
public:
    static void open(Report report, std::string doing) {
        auto* ret = new CrashPopup();
        ret->m_report = std::move(report);
        ret->m_doing = std::move(doing);
        if (ret->init()) {
            ret->autorelease();
            ret->show();
        } else {
            delete ret;
        }
    }

private:
    static constexpr float kW = 340.f, kH = 216.f;
    Report m_report;
    std::string m_doing;
    bool m_busy = false;

    void line(std::string const& s, float size, float y, ccColor3B c, int weight = 0) {
        auto* l = kit::text(s, size, c, weight);
        l->setAnchorPoint({0.f, .5f});
        if (l->getContentSize().width > kW - 48.f) l->setScale((kW - 48.f) / l->getContentSize().width);
        m_mainLayer->addChildAtPosition(l, Anchor::BottomLeft, {26.f, y});
    }
    bool init() override {
        if (!Popup::init(kW, kH, "square02b_001.png", {0, 0, 80, 80})) return false;
        m_bgSprite->setVisible(false);
        if (m_closeBtn) m_closeBtn->setVisible(false);
        auto* back = panel({kW, kH});
        m_mainLayer->addChildAtPosition(back, Anchor::Center);
        back->setZOrder(-10);
        if (auto* bug = kit::icon("bug", 17.f, kit::kText)) m_mainLayer->addChildAtPosition(bug, Anchor::BottomLeft, {28.f, kH - 25.f});
        auto* title = kit::text("Geometry Dash crashed last time", 12.f, kit::kText, 1);
        title->setAnchorPoint({0.f, .5f});
        m_mainLayer->addChildAtPosition(title, Anchor::BottomLeft, {43.f, kH - 25.f});
        line("Send us the report? It helps us also when it isn't NexLevel's fault.", 7.6f, kH - 44.f, {213, 217, 242});
        m_mainLayer->addChildAtPosition(kit::card({kW - 36.f, 72.f}, 9.f, kit::rgba(30, 34, 66, 1.f), kit::rgba(kit::kViolet, .35f), .6f), Anchor::BottomLeft, {kW / 2.f, kH - 92.f});
        line("What we get", 7.6f, kH - 67.f, kit::kText, 1);
        line("The crash report, the list of your mods" + (m_doing.empty() ? std::string() : ", and that you were " + m_doing), 7.f, kH - 79.f, {190, 195, 226});
        line("What we never get", 7.6f, kH - 99.f, kit::kText, 1);
        line("Your levels, your chats, room codes, your Windows name", 7.f, kH - 111.f, {190, 195, 226});
        m_buttonMenu->addChildAtPosition(kit::button("See what is sent", {88.f, 16.f}, kit::Style::Ghost, this, menu_selector(CrashPopup::onSee), 7.f, "eye"), Anchor::BottomLeft, {62.f, 64.f});
        m_buttonMenu->addChildAtPosition(kit::button("Never ask again", {78.f, 16.f}, kit::Style::Ghost, this, menu_selector(CrashPopup::onNever), 7.f), Anchor::BottomLeft, {152.f, 64.f});
        m_buttonMenu->addChildAtPosition(kit::button("Don't send", {84.f, 23.f}, kit::Style::Secondary, this, menu_selector(CrashPopup::onNo), 8.5f), Anchor::BottomLeft, {62.f, 27.f});
        m_buttonMenu->addChildAtPosition(kit::button("Send the report", {112.f, 23.f}, kit::Style::Primary, this, menu_selector(CrashPopup::onSendIt), 8.5f), Anchor::BottomRight, {-76.f, 27.f});
        return true;
    }
    void onSee(CCObject*) { ReportTextPopup::open(m_report.text); }
    void onNo(CCObject*) { this->onClose(nullptr); }
    void onNever(CCObject*) {
        Mod::get()->setSavedValue<bool>("crash-never", true);
        toast("Ok", "We won't ask again", ToastKind::Info);
        this->onClose(nullptr);
    }
    void onSendIt(CCObject*) {
        if (m_busy) return;
        m_busy = true;
        Ref<CrashPopup> self = this;
        community::send("POST", "/v1/crash",
                        matjson::makeObject({{"text", m_report.text}, {"doing", m_doing}, {"version", Mod::get()->getVersion().toVString()}}), [self](int status, matjson::Value const&) {
                            self->m_busy = false;
                            if (status == 200) toast("Thank you!", "We'll look at it", ToastKind::Success);
                            else toast("Couldn't send it", "Maybe next time", ToastKind::Error);
                            if (self->getParent()) self->onClose(nullptr);
                        });
    }
};

class Asker : public CCObject {
public:
    void look(float) {
        auto* scene = CCDirector::sharedDirector()->getRunningScene();
        if (!scene || typeinfo_cast<CCTransitionScene*>(scene) || !scene->getChildByType<MenuLayer>(0)) return;  // not in the main menu: a bit later
        for (auto* child : CCArrayExt<CCNode*>(scene->getChildren())) {
            if (typeinfo_cast<FLAlertLayer*>(child)) return;  // another window is open
        }
        CCDirector::sharedDirector()->getScheduler()->unscheduleSelector(schedule_selector(Asker::look), this);
        CrashPopup::open(report, doing);
        this->release();
    }
    Report report;
    std::string doing;
};

} // namespace

void rememberDoing(std::string const& doing) {
    before();
    static std::string last;
    if (doing == last) return;
    last = doing;
    std::ofstream(doingFile(), std::ios::trunc) << doing << "\n";
}

void askAboutCrash() {
    static bool looked = false;
    if (looked || std::string(community::kServerUrl).empty()) return;
    looked = true;
    const std::string doing = before();
    auto* mod = Mod::get();
    auto report = newest();
    const auto seen = mod->getSavedValue<std::string>("crash-seen", "");
    if (!report || report->file == seen) {
        rememberDoing("in the main menu");
        return;
    }
    mod->setSavedValue<std::string>("crash-seen", report->file);
    rememberDoing("in the main menu");
    if (mod->getSavedValue<bool>("crash-never", false) || report->text.size() < 40) return;
    auto* asker = new Asker();  // released once it has asked
    asker->report = std::move(*report);
    asker->doing = doing;
    CCDirector::sharedDirector()->getScheduler()->scheduleSelector(schedule_selector(Asker::look), asker, 1.f, false);
}

} // namespace nexlevel::mod

class $modify(NLCrashMenuLayer, MenuLayer) {
    bool init() {
        if (!MenuLayer::init()) return false;
        nexlevel::mod::askAboutCrash();
        return true;
    }
};
