#include "nexmenu.hpp"

#include "quick_popup.hpp"
#include "community_client.hpp"
#include "community_stats.hpp"
#include "presence_overlay.hpp"
#include "session_manager.hpp"
#include "geode_compat.hpp"
#include "ui_common.hpp"
#include "ban_list.hpp"
#include "toast.hpp"
#include "timelapse.hpp"
#include "creators.hpp"
#include "level_thumbs.hpp"

#include <Geode/modify/EditorPauseLayer.hpp>
#include <Geode/modify/MenuLayer.hpp>
#include <Geode/ui/GeodeUI.hpp>
#include <Geode/utils/web.hpp>

#include <nexlevel/core/sync/level_settings.hpp>

#include <algorithm>
#include <functional>
#include <map>
#include <cctype>
#include <cstdio>

using namespace geode::prelude;
namespace kit = nexlevel::mod::kit;

namespace nexlevel::mod {

namespace {
constexpr float W = 460.f, H = 290.f;
constexpr float kContentTop = H - 84.f;  // below header + tab bar


std::string msText(float v) {
    char b[32];
    std::snprintf(b, sizeof b, "%.0f ms", v);
    return b;
}
std::string uptimeText(int s) {
    char b[32];
    if (s >= 3600) std::snprintf(b, sizeof b, "%d:%02d:%02d", s / 3600, (s / 60) % 60, s % 60);
    else std::snprintf(b, sizeof b, "%d:%02d", s / 60, s % 60);
    return b;
}
float qualityValue(session::Quality q) {
    switch (q) {
        case session::Quality::Demon: return 1.f;
        case session::Quality::Insane: return .8f;
        case session::Quality::High: return .6f;
        case session::Quality::Normal: return .4f;
        case session::Quality::Bad: return .2f;
        case session::Quality::Unknown: break;
    }
    return 0.f;
}
} // namespace

NexMenu* NexMenu::create(bool fromEditor) {
    auto* ret = new NexMenu();
    ret->m_fromEditor = fromEditor;
    if (ret->init()) {
        ret->autorelease();
        return ret;
    }
    delete ret;
    return nullptr;
}

void NexMenu::openTab(Tab tab) {
    m_tab = tab;
    buildTab();
    if (tab == Tab::Chat && m_chatInput) m_chatInput->focus();
}

CCLabelTTF* NexMenu::addText(const std::string& s, float size, float x, float y, ccColor3B c, int weight, CCPoint anchor) {
    auto* l = kit::text(s, size, c, weight);
    l->setAnchorPoint(anchor);
    return add(l, x, y);
}

bool NexMenu::init() {
    if (!Popup::init(W, H, "square02b_001.png", {0, 0, 80, 80})) return false;
    // Our own panel instead of GD's square sprite and close button.
    m_bgSprite->setVisible(false);
    if (m_closeBtn) m_closeBtn->setVisible(false);
    auto* glow = kit::card({W + 6.f, H + 6.f}, 17.f, kit::rgba(kit::kViolet, .10f), kit::rgba(kit::kViolet, .0f), 0.f);
    m_mainLayer->addChildAtPosition(glow, Anchor::Center);
    glow->setZOrder(-12);
    auto* panel = kit::card({W, H}, 14.f, kit::rgba(16, 18, 38, .97f), kit::rgba(kit::kViolet, .5f), .7f);
    m_mainLayer->addChildAtPosition(panel, Anchor::Center);
    panel->setZOrder(-10);

    if (!m_fromEditor) {
        refreshCommunityStats();
        SessionManager::get()->refreshPublicRooms();
        onCommunityRetry(nullptr);  // fresh Recruit / Forum / Showcase lists
        community::refreshMe();
    }
    buildTab();
    // Creators: a scrolling column on the right of the menu. Menu and column are moved left together
    // (and made a bit smaller on narrow screens) so both fit.
    constexpr float kSideW = 96.f, kGap = 6.f;
    if (auto* column = createCreatorsColumn({kSideW, H})) {
        m_mainLayer->addChildAtPosition(column, Anchor::BottomLeft, {W + kGap + kSideW / 2.f, H / 2.f});
        const auto win = CCDirector::sharedDirector()->getWinSize();
        const float scale = std::min(1.f, (win.width - 6.f) / (W + kGap + kSideW));
        m_fitScale = scale;
        m_mainLayer->setScale(scale);
        m_mainLayer->setPositionX(m_mainLayer->getPositionX() - (kGap + kSideW) / 2.f * scale);
        handleTouchPriority(this);
    }
    this->schedule(schedule_selector(NexMenu::refresh), .5f);
    return true;
}

// GD's popup opening animation scales the panel back to 1: keep the fitted size.
void NexMenu::show() {
    Popup::show();
    if (m_fitScale < 1.f) {
        m_mainLayer->stopAllActions();
        m_mainLayer->setScale(m_fitScale);
    }
    maybeShowCommunityIntro();
}

void NexMenu::keyBackClicked() { this->onClose(nullptr); }
void NexMenu::keyDown(enumKeyCodes key, double timestamp) {
    if (key == enumKeyCodes::KEY_Escape) {
        this->onClose(nullptr);
        return;
    }
    Popup::keyDown(key, timestamp);
}

std::string NexMenu::structure() const {
    auto* sm = SessionManager::get();
    std::string s = std::to_string(static_cast<int>(m_tab)) + "|" + std::to_string(static_cast<int>(sm->role())) + "|" +
                    (sm->roomCode() ? "c" : "-") + "|" + (m_showIp ? "i" : "-");
    for (auto& p : sm->peers()) s += "|" + std::to_string(p.id) + p.name + (p.viewOnly ? "v" : "");
    if (m_tab == Tab::History) s += "|h" + std::to_string(sm->historyCount());
    if (m_tab == Tab::Players) s += "|" + std::to_string(sm->presences().size()) + "|f" + std::to_string(sm->following().value_or(0));
    s += "|n" + std::to_string(community::inbox().notifications);  // the bell
    if (!m_fromEditor) {
        s += "|pr" + std::to_string(sm->publicRooms().size()) + (sm->publicRoomsLoading() ? "l" : "");
        // Community: new data from the server, login state, page and filters.
        s += "|cv" + std::to_string(community::dataVersion()) + "|cs" + std::to_string(static_cast<int>(community::state())) + "|p" +
             std::to_string(m_communityPage) + "|f" + std::to_string(m_recruitRole) + std::to_string(m_forumCategory) +
             std::to_string(m_showcaseSort) + m_forumQuery + "|q" + m_peopleQuery;
    }
    return s;
}

void NexMenu::refresh(float) {
    if (m_tab == Tab::Friends) pollFriends();
    if (structure() != m_structure) {
        buildTab();
        return;
    }
    updateLive();
}

void NexMenu::buildTab() {
    // Keep what the player typed across rebuilds.
    std::string typedCode = m_codeInput ? std::string(m_codeInput->getString()) : Mod::get()->getSavedValue<std::string>("last-code", "");
    std::string typedChat = m_chatInput ? std::string(m_chatInput->getString()) : std::string();
    std::string typedSearch = m_searchInput ? std::string(m_searchInput->getString()) : m_forumQuery;  // kept while lists reload
    std::string typedPeople = m_peopleInput ? std::string(m_peopleInput->getString()) : m_peopleQuery;
    for (auto* n : m_dynamic) n->removeFromParent();
    m_dynamic.clear();
    m_codeInput = m_relayInput = m_chatInput = m_roomNameInput = m_searchInput = m_peopleInput = nullptr;
    m_chatLines.clear();
    m_communityText = nullptr;
    m_shownRooms.clear();
    m_restorePoints.clear();
    m_codeText = m_onlineText = m_statPlayers = m_statObjects = m_statUptime = nullptr;
    m_pingRows.clear();
    m_gauge = nullptr;
    m_chart = nullptr;
    m_qualityText = m_tilePing = m_tileAvg = m_tileJitter = m_tileLoss = m_viaText = m_ipText = m_portText = nullptr;
    m_structure = structure();

    // ---- header ----
    // The NexLevel logo (resources/wordmark.png); plain text if it can't be loaded.
    if (auto* logo = CCSprite::create((std::string(GEODE_MOD_ID) + "/wordmark.png").c_str()); logo && logo->getContentSize().height > 0.f) {
        logo->setScale(34.f / logo->getContentSize().height);
        logo->setAnchorPoint({0.f, .5f});
        add(logo, 18.f, H - 30.f);
    } else {
        addText("NEXLEVEL", 17.f, 22.f, H - 24.f, kit::kText, 1);
        addText("Create Together. Build Beyond.  -  Forg3 Studios", 7.f, 23.f, H - 41.f, kit::kMuted);
    }
    if (m_fromEditor) {
        m_statusDot = add(CCDrawNode::create(), W - 270.f, H - 25.f);
        m_status = addText("", 8.f, W - 262.f, H - 25.f, kit::kMuted, 1);
        buildCommunityHeader();  // the player's GD-verified chip, as in the main menu
    } else {
        m_statusDot = nullptr;
        m_status = nullptr;
        buildCommunityHeader();  // Support button + the player's GD-verified chip
    }
    // Report a bug: opens a new GitHub issue with the versions already filled in.
    addButton(kit::button("Bug", {46.f, 22.f}, kit::Style::Ghost, this, menu_selector(NexMenu::onReportBug), 7.5f, "bug"), W - 64.f, H - 24.f);
    addButton(kit::button("", {22.f, 22.f}, kit::Style::Ghost, this, menu_selector(NexMenu::onClose2), 9.f, "close"), W - 24.f, H - 24.f);

    // ---- tab bar ----
    struct TabInfo {
        Tab tab;
        const char* name;
        const char* icon;
    };
    static const TabInfo editorTabs[] = {{Tab::Room, "Room", "room"},         {Tab::Players, "Players", "players"},
                                         {Tab::Chat, "Chat", "chat"},         {Tab::History, "History", "history"},
                                         {Tab::Network, "Network", "network"}, {Tab::Settings, "Settings", "settings"}};
    static const TabInfo menuTabs[] = {{Tab::Room, "Rooms", "room"},         {Tab::Recruit, "Recruit", "players"},
                                       {Tab::Forum, "Forum", "chat"},        {Tab::Showcase, "Showcase", "eye"},
                                       {Tab::Friends, "Friends", "players"}, {Tab::Profile, "Profile", "crown"},
                                       {Tab::Settings, "Settings", "settings"}};
    const TabInfo* tabs = m_fromEditor ? editorTabs : menuTabs;
    const int kTabs = m_fromEditor ? 6 : 7;
    const float tabW = m_fromEditor ? 72.f : 62.f, barW = tabW * kTabs + 8.f;
    add(kit::barBackground({barW, 26.f}), W / 2.f, H - 64.f);
    for (int i = 0; i < kTabs; ++i) {
        const bool sel = m_tab == tabs[i].tab;
        auto* b = kit::button(tabs[i].name, {tabW - 4.f, 20.f}, sel ? kit::Style::Primary : kit::Style::Ghost, this,
                              menu_selector(NexMenu::onTab), 8.f, tabs[i].icon);
        if (!sel) {  // ghost tabs: text only, no outline
            if (auto* bg = b->getNormalImage()) {
                if (auto* children = bg->getChildren(); children && children->count() > 0) {
                    static_cast<CCNode*>(children->objectAtIndex(0))->setVisible(false);
                }
            }
        }
        b->setTag(static_cast<int>(tabs[i].tab));
        addButton(b, W / 2.f - barW / 2.f + 4.f + tabW * (static_cast<float>(i) + .5f), H - 64.f);
    }

    switch (m_tab) {
        case Tab::Room: buildRoom(); break;
        case Tab::Players: buildPlayers(); break;
        case Tab::Chat: buildChat(); break;
        case Tab::History: buildHistory(); break;
        case Tab::Network: buildNetwork(); break;
        case Tab::Settings: buildSettings(); break;
        case Tab::Recruit: buildRecruit(); break;
        case Tab::Forum: buildForum(); break;
        case Tab::Showcase: buildShowcase(); break;
        case Tab::Profile: buildProfile(); break;
        case Tab::Friends: buildFriends(); break;
    }
    if (m_codeInput) m_codeInput->setString(typedCode);
    if (m_chatInput) m_chatInput->setString(typedChat);
    if (m_searchInput) m_searchInput->setString(typedSearch);
    if (m_peopleInput) m_peopleInput->setString(typedPeople);
    SessionManager::get()->setChatOpen(m_tab == Tab::Chat);
    updateLive();
}

// ---------------------------------------------------------------- Room
void NexMenu::buildRoom() {
    auto* sm = SessionManager::get();
    const auto role = sm->role();
    const auto glass = kit::rgba(30, 34, 66, .85f);
    const auto edge = kit::rgba(kit::kViolet, .3f);

    if (role == Role::None) {
        // Host card
        add(kit::card({206.f, 176.f}, 12.f, glass, edge, .8f), 16.f + 103.f, 22.f + 88.f);
        addText("Host a room", 12.f, 30.f, 180.f, kit::kText, 1);
        if (m_fromEditor) {
            addText("Open this level to your friends.", 7.5f, 30.f, 162.f, kit::kMuted);
            addText("They join with a short code,", 7.5f, 30.f, 151.f, kit::kMuted);
            addText("no IP, no router settings.", 7.5f, 30.f, 140.f, kit::kMuted);
            addButton(kit::button("Host room", {150.f, 28.f}, kit::Style::Primary, this, menu_selector(NexMenu::onHost), 10.f),
                      16.f + 103.f, 92.f);
        } else {
            // Main menu: public rooms anyone can join with one tap.
            addButton(kit::button("Refresh", {48.f, 15.f}, kit::Style::Ghost, this, menu_selector(NexMenu::onRefreshRooms), 6.5f),
                      190.f, 180.f);
            const auto& rooms = sm->publicRooms();
            if (rooms.empty()) {
                addText(sm->publicRoomsLoading() ? "Looking for rooms..." : "No rooms right now", 8.f, 16.f + 103.f, 140.f,
                        kit::kMuted, 0, {.5f, .5f});
                addText("Host from your level's editor:", 7.f, 16.f + 103.f, 112.f, kit::kMuted, 0, {.5f, .5f});
                addText("NexLevel icon at the top right > Host", 7.f, 16.f + 103.f, 100.f, kit::kText, 0, {.5f, .5f});
            }
            float ry = 158.f;
            for (std::size_t i = 0; i < rooms.size() && i < 4; ++i, ry -= 24.f) {
                const auto& r = rooms[i];
                auto* t = addText(r.level, 7.5f, 28.f, ry + 4.f, kit::kText, 1);
                if (t->getContentSize().width > 110.f) t->setScale(110.f / t->getContentSize().width);
                // Green stripe + globe: public. Yellow stripe + lock: private (listed, the host decides who comes in).
                const auto kind = r.privateRoom ? kit::kWarn : kit::kGood;
                auto* stripe = CCDrawNode::create();
                auto bar = kit::roundedRectPoints(2.6f, 19.f, 1.3f, 3);  // from (0, 0)
                stripe->drawPolygon(bar.data(), static_cast<unsigned int>(bar.size()), kit::rgba(kind, 1.f), 0.f,
                                    kit::rgba(kind, 0.f));
                add(stripe, 19.7f, ry - 10.5f);
                if (auto* ic = kit::icon(r.privateRoom ? "lock" : "globe", 6.5f, kind)) add(ic, 31.f, ry - 6.f);
                addText(r.host + "  " + std::to_string(r.players) + "/" + std::to_string(r.maxPlayers), 6.3f, 37.f, ry - 6.f, kit::kMuted);
                const bool full = r.players >= r.maxPlayers;
                // Rooms of another NexLevel version can't be joined: shown greyed out.
                const bool otherVersion = r.protocol != static_cast<int>(kProtocolVersion);
                if (otherVersion) {
                    t->setOpacity(110);
                    auto* chip = kit::chip(r.protocol > static_cast<int>(kProtocolVersion) ? "Newer version" : "Older version", kit::kMuted, 5.5f);
                    add(chip, 150.f, ry - 6.f);
                }
                const char* caption = otherVersion ? "-" : full ? "Full" : r.privateRoom ? "Ask" : "Join";
                auto* j = kit::button(caption, {40.f, 17.f},
                                      (full || otherVersion || r.privateRoom) ? kit::Style::Secondary : kit::Style::Primary, this,
                                      menu_selector(NexMenu::onJoinPublic), 7.f);
                j->setTag(static_cast<int>(m_shownRooms.size()));
                m_shownRooms.push_back(r);
                j->setEnabled(!full && !otherVersion);
                addButton(j, 190.f, ry);
            }
        }
        if (m_fromEditor) addText("Up to 16 players - encrypted", 7.f, 16.f + 103.f, 60.f, kit::kMuted, 0, {.5f, .5f});

        // Join card
        add(kit::card({206.f, 176.f}, 12.f, glass, edge, .8f), 238.f + 103.f, 22.f + 88.f);
        addText("Join a room", 12.f, 252.f, 180.f, kit::kText, 1);
        addText("Paste the code your friend sent you.", 7.5f, 252.f, 162.f, kit::kMuted);
        add(kit::card({178.f, 24.f}, 8.f, kit::rgba(12, 14, 30, 1.f), kit::rgba(kit::kTeal, .45f), .7f), 238.f + 103.f, 132.f);
        m_codeInput = TextInput::create(170.f, "ROOM CODE", "chatFont.fnt");
        m_codeInput->hideBG();
        m_codeInput->setFilter("0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ- ");
        m_codeInput->setMaxCharCount(20);
        {
            Ref<NexMenu> self = this;
            m_codeInput->setEnterCallback([self](std::string const&) {
                queueInMainThread([self] {
                    if (self->getParent() && self->m_codeInput) self->onJoin(nullptr);
                });
            });
        }
        add(m_codeInput, 238.f + 103.f, 132.f);
        addButton(kit::button("Paste", {60.f, 22.f}, kit::Style::Secondary, this, menu_selector(NexMenu::onPaste), 8.f), 286.f, 100.f);
        addButton(kit::button("Join", {100.f, 22.f}, kit::Style::Primary, this, menu_selector(NexMenu::onJoin), 9.f), 380.f, 100.f);
        // Join only to watch: no player slot, never edits.
        addText("Join as spectator", 8.f, 252.f, 76.f, kit::kText, 1);
        addText("Watch only, doesn't take a slot", 6.f, 252.f, 66.f, kit::kMuted);
        auto* spec = CCMenuItemSpriteExtra::create(kit::Toggle::create(SessionManager::joinAsSpectator()), this,
                                                   menu_selector(NexMenu::onToggleSpectator));
        addButton(spec, 416.f, 72.f);
        if (m_fromEditor) addText("Joining replaces the level open in your editor", 6.8f, 238.f + 103.f, 48.f, kit::kDanger, 0, {.5f, .5f});
        else addText("Opens the room in a new level - your levels are safe", 6.8f, 238.f + 103.f, 48.f, kit::kGood, 0, {.5f, .5f});
        if (m_fromEditor) {
            addText("Everyone needs the same Geometry Dash version", 7.f, W / 2.f, 12.f, kit::kMuted, 0, {.5f, .5f});
        } else {
            m_communityText = addText("Loading NexLevel stats...", 7.5f, W / 2.f, 12.f, kit::kTeal, 1, {.5f, .5f});
        }
        return;
    }

    // In a room: code card, stats, room settings + buttons (as in the previews).
    const bool host = role == Role::Host;
    add(kit::card({428.f, 70.f}, 12.f, glass, edge, .8f), W / 2.f, kContentTop - 35.f);
    if (host) {
        addText("ROOM CODE", 6.5f, 30.f, kContentTop - 12.f, kit::kMuted, 1);
        m_codeText = addText("Preparing...", 21.f, 30.f, kContentTop - 34.f, kit::kText, 1);
        m_onlineText = addText("", 7.f, 30.f, kContentTop - 56.f, kit::kMuted);
        addButton(kit::button("Copy", {86.f, 24.f}, kit::Style::Primary, this, menu_selector(NexMenu::onCopy), 10.f), W - 72.f, kContentTop - 28.f);
        using V = SessionManager::Visibility;
        const auto vis = sm->visibility();
        auto* chip = kit::chip(vis == V::Public ? "Public" : vis == V::Private ? "Private" : "Hidden",
                               vis == V::Public ? kit::kGood : vis == V::Private ? kit::kWarn : kit::kMuted, 6.f);
        add(chip, W - 108.f + chip->getContentSize().width / 2.f, kContentTop - 56.f);
        addText(vis == V::Hidden ? "code only" : "listed in Rooms", 6.f, W - 104.f + chip->getContentSize().width, kContentTop - 56.f, kit::kMuted);
    } else {
        addText("CONNECTED TO", 6.5f, 30.f, kContentTop - 12.f, kit::kMuted, 1);
        m_codeText = addText(sm->peerName(session::SessionHost::kHostPeer) + "'s room", 17.f, 30.f, kContentTop - 34.f, kit::kText, 1);
        m_onlineText = addText("", 7.f, 30.f, kContentTop - 56.f, kit::kMuted);
    }

    const float tileY = kContentTop - 98.f;
    const char* captions[] = {"PLAYERS", "OBJECTS", "UPTIME"};
    CCLabelTTF** values[] = {&m_statPlayers, &m_statObjects, &m_statUptime};
    for (int i = 0; i < 3; ++i) {
        const float cx = 16.f + 68.f + static_cast<float>(i) * 146.f;
        add(kit::card({136.f, 46.f}, 10.f, glass, edge, .7f), cx, tileY);
        *values[i] = addText("-", 15.f, cx, tileY + 5.f, kit::kText, 1, {.5f, .5f});
        addText(captions[i], 6.f, cx, tileY - 13.f, kit::kMuted, 1, {.5f, .5f});
    }

    // Bottom card: room name + who can join (host), and the buttons.
    const float cardH = host ? 68.f : 40.f;
    add(kit::card({428.f, cardH}, 12.f, glass, edge, .8f), W / 2.f, 10.f + cardH / 2.f);
    if (host) {
        addText("ROOM NAME", 6.f, 30.f, 68.f, kit::kMuted, 1);
        add(kit::card({178.f, 18.f}, 7.f, kit::rgba(12, 14, 30, 1.f), kit::rgba(kit::kTeal, .5f), .6f), 30.f + 89.f, 53.f);
        m_roomNameInput = TextInput::create(168.f, "Level name", "chatFont.fnt");
        m_roomNameInput->hideBG();
        compat::alignLeft(m_roomNameInput);
        m_roomNameInput->setFilter(" !#$%&'()*+,-./0123456789:;<=>?@ABCDEFGHIJKLMNOPQRSTUVWXYZ[]^_abcdefghijklmnopqrstuvwxyz{|}~");
        m_roomNameInput->setMaxCharCount(21);
        m_roomNameInput->setString(SessionManager::roomName());
        m_roomNameInput->setCallback([](std::string const& text) { SessionManager::get()->setRoomName(text); });
        add(m_roomNameInput, 30.f + 89.f, 53.f);
        addText("WHO CAN JOIN", 6.f, 230.f, 68.f, kit::kMuted, 1);
        using V = SessionManager::Visibility;
        const auto vis = sm->visibility();
        const char* names[] = {"Public", "Private", "Hidden"};
        const V kinds[] = {V::Public, V::Private, V::Hidden};
        float x = 230.f;
        for (int i = 0; i < 3; ++i) {
            const bool sel = vis == kinds[i];
            auto* b = kit::button(names[i], {54.f, 18.f}, sel ? kit::Style::Primary : kit::Style::Secondary, this,
                                  menu_selector(NexMenu::onSetVisibility), 7.5f);
            b->setTag(static_cast<int>(kinds[i]));
            addButton(b, x + 27.f, 53.f);
            x += 60.f;
        }
    }
    const float by = 25.f;
    float bx = 26.f;
    if (m_fromEditor) {
        addButton(kit::button("Look here", {80.f, 20.f}, kit::Style::Secondary, this, menu_selector(NexMenu::onLookHere), 8.f), bx + 40.f, by);
        bx += 86.f;
    }
    addButton(kit::button("Invite friends", {94.f, 20.f}, kit::Style::Primary, this, menu_selector(NexMenu::onInviteFriends), 8.f, "players"), bx + 47.f, by);
    bx += 100.f;
    addButton(kit::button("Post in Recruit", {98.f, 20.f}, kit::Style::Secondary, this, menu_selector(NexMenu::onNewRequest), 7.5f), bx + 49.f, by);
    addButton(kit::button(host ? "Close room" : "Leave room", {92.f, 20.f}, kit::Style::Danger, this, menu_selector(NexMenu::onLeave), 8.f),
              W - 70.f, by);
}

// ---------------------------------------------------------------- Players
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
    constexpr std::size_t maxRows = 5;
    for (std::size_t i = 0; i < peers.size() && i < maxRows; ++i) {
        const auto& p = peers[i];
        const float y = kContentTop - 17.f - static_cast<float>(i) * 35.f;
        add(kit::card({428.f, 32.f}, 10.f, kit::rgba(30, 34, 66, .85f), kit::rgba(kit::kViolet, .28f), .6f), W / 2.f, y);
        add(kit::avatar(p.name, ui::peerColor(p.id), 11.f), 36.f, y);
        const bool isSelf = self && p.id == *self;
        auto* name = addText(p.name, 9.f, 54.f, y + 6.f, kit::kText, 1);
        if (name->getContentSize().width > 130.f) name->setScale(130.f / name->getContentSize().width);
        // role chip + what they're doing
        const bool isHost = p.id == session::SessionHost::kHostPeer;
        const char* role = isHost ? "Host" : p.role == session::PeerRole::CoHost ? "Co-host" : p.role == session::PeerRole::Spectator ? "Spectator"
                                 : p.viewOnly ? "View only" : "Player";
        const ccColor3B roleColor = isHost ? kit::kViolet : p.role == session::PeerRole::CoHost ? kit::kTeal
                                    : p.role == session::PeerRole::Spectator ? kit::kWarn : p.viewOnly ? kit::kWarn : kit::kMuted;
        auto* chip = kit::chip(role, roleColor, 5.5f);
        add(chip, 54.f + chip->getContentSize().width / 2.f, y - 7.f);
        std::string doing = isSelf ? "you" : p.role == session::PeerRole::Spectator ? "watching" : "editing";
        if (auto it = placed.find(p.id); it != placed.end()) doing += "  -  " + std::to_string(it->second) + " objects";
        addText(doing, 6.f, 58.f + chip->getContentSize().width, y - 7.f, kit::kMuted);

        if (isSelf) {
            addText("-", 8.f, 238.f, y, kit::kMuted, 0, {.5f, .5f});
        } else if (isHost) {
            addText("host", 7.f, 238.f, y, kit::kMuted, 0, {.5f, .5f});
        } else {
            auto* label = addText("...", 8.f, 238.f, y, kit::kMuted, 1, {.5f, .5f});
            m_pingRows.push_back({p.id, label, nullptr});
        }
        if (isSelf) continue;
        if (m_fromEditor) {
            bool here = false;
            for (auto& pr : sm->presences()) here = here || pr.peer == p.id;
            if (here) {
                const bool following = sm->following() == p.id;
                auto* fl = kit::button(following ? "Stop" : "Follow", {54.f, 18.f}, following ? kit::Style::Primary : kit::Style::Secondary, this,
                                       menu_selector(NexMenu::onFollow), 7.5f);
                fl->setTag(p.id);
                addButton(fl, 292.f, y);
            }
        }
        if (p.accountId != 0) {
            auto* b = kit::button("Profile", {54.f, 18.f}, kit::Style::Secondary, this, menu_selector(NexMenu::onProfile), 7.5f);
            b->setTag(static_cast<int>(p.accountId));
            addButton(b, 352.f, y);
        }
        // Host: everyone; co-host: players who are not the host or another co-host.
        const bool canManage = host ? !isHost : sm->selfCoHost() && !isHost && p.role != session::PeerRole::CoHost;
        if (canManage) {
            auto* b = kit::button("Manage", {54.f, 18.f}, kit::Style::Danger, this, menu_selector(NexMenu::onManage), 7.5f);
            b->setTag(p.id);
            addButton(b, 412.f, y);
        }
    }
    if (peers.size() > maxRows) addText("+" + std::to_string(peers.size() - maxRows) + " more", 7.f, W / 2.f, 14.f, kit::kMuted, 0, {.5f, .5f});
    addButton(kit::button("Copy credits", {78.f, 16.f}, kit::Style::Ghost, this, menu_selector(NexMenu::onCopyCredits), 6.5f), 60.f, 14.f);
    if (host) {
        addText("Bans: " + std::to_string(sm->savedBans().size()), 6.5f, W - 128.f, 14.f, kit::kMuted, 0, {1.f, .5f});
        addButton(kit::button("Bans", {60.f, 16.f}, kit::Style::Secondary, this, menu_selector(NexMenu::onBans), 7.f), W - 82.f, 14.f);
    }
}

// ---------------------------------------------------------------- Network
void NexMenu::buildNetwork() {
    const auto glass = kit::rgba(30, 34, 66, .85f);
    const auto edge = kit::rgba(kit::kViolet, .3f);
    auto* sm = SessionManager::get();
    // Connection: how, your ping, quality, loss.
    add(kit::card({428.f, 88.f}, 12.f, glass, edge, .8f), W / 2.f, kContentTop - 44.f);
    addText("CONNECTION", 6.5f, 30.f, kContentTop - 12.f, kit::kMuted, 1);
    addButton(kit::button(m_showIp ? "Hide IP" : "Show IP", {52.f, 14.f}, kit::Style::Ghost, this, menu_selector(NexMenu::onToggleIp), 6.f),
              W - 52.f, kContentTop - 12.f);
    const char* captions[] = {"connection", "your ping", "quality", "packet loss"};
    CCLabelTTF** values[] = {&m_viaText, &m_tilePing, &m_qualityText, &m_tileLoss};
    for (int i = 0; i < 4; ++i) {
        const float x = 30.f + static_cast<float>(i) * 104.f;
        *values[i] = addText("-", 12.f, x, kContentTop - 36.f, kit::kText, 1);
        addText(captions[i], 6.5f, x, kContentTop - 52.f, kit::kMuted);
    }
    addText("Encrypted end to end - the relay only passes data, it can't read your level.", 6.f, 30.f, kContentTop - 74.f, kit::kMuted);
    m_ipText = addText("", 6.f, W - 30.f, kContentTop - 74.f, kit::kMuted, 0, {1.f, .5f});

    // Ping of each player.
    add(kit::card({428.f, 104.f}, 12.f, glass, edge, .8f), W / 2.f, 8.f + 52.f);
    addText("PING OF EACH PLAYER", 6.5f, 30.f, 102.f, kit::kMuted, 1);
    std::vector<const session::PeerInfo*> others;
    const auto self = sm->selfId();
    const auto& peers = sm->peers();
    for (const auto& p : peers) {
        if (!(self && p.id == *self) && p.id != session::SessionHost::kHostPeer) others.push_back(&p);
    }
    if (others.empty()) {
        addText(sm->inSession() ? "Nobody else in the room yet" : "Not in a room", 7.5f, W / 2.f, 60.f, kit::kMuted, 0, {.5f, .5f});
    }
    for (std::size_t i = 0; i < others.size() && i < 4; ++i) {
        const float y = 84.f - static_cast<float>(i) * 19.f;
        auto* n = addText(others[i]->name, 7.5f, 30.f, y, kit::kText, 1);
        if (n->getContentSize().width > 90.f) n->setScale(90.f / n->getContentSize().width);
        auto* meter = add(kit::Meter::create({240.f, 6.f}), 250.f, y);
        auto* label = addText("...", 7.5f, W - 30.f, y, kit::kMuted, 1, {1.f, .5f});
        m_pingRows.push_back({others[i]->id, label, meter});
    }
}

// ---------------------------------------------------------------- Settings
// ---------------------------------------------------------------- settings
namespace {

struct SettingRow {
    const char* key;
    const char* title;
    const char* desc;
};
// Switches of the Settings tab; onToggleSetting finds them by index.
constexpr SettingRow kSwitches[] = {
    {"show-ping", "Ping in the editor", "Your ping, shown at the top while you are in a room"},
    {"show-frames", "Players' view", "Coloured corners with each player's name where they work"},
    {"show-trails", "Watch playtests", "See others play in your editor and the trail they leave, in their colour"},
    {"quiet-playing", "Don't disturb while playing", "Notifications wait until you leave the level, then you see them"},
    {"toast-sound", "Notification sound", "A soft sound with each notification"},
};
constexpr SettingRow kKeys[] = {
    {"key-menu", "Open NexLevel", "In the main menu and in the editor. Press it again to close"},
    {"key-look", "Look here", "Shows everyone in the room the spot where your mouse is"},
    {"key-chat", "Room chat", "In the editor, while you are in a room"},
};

std::vector<Keybind> keysOf(const char* setting) {
    auto s = cast::typeinfo_pointer_cast<KeybindSettingV3>(Mod::get()->getSetting(setting));
    return s ? s->getValue() : std::vector<Keybind>{};
}
void setKeys(const char* setting, std::vector<Keybind> keys) {
    if (auto s = cast::typeinfo_pointer_cast<KeybindSettingV3>(Mod::get()->getSetting(setting))) s->setValue(std::move(keys));
}

bool g_pickingKey = false;

// "Press a key": the next key (with Ctrl, Shift or Alt) becomes the hotkey. Esc: no change.
class PickKeyPopup : public geode::Popup {
public:
    static void open(int index, std::function<void()> done) {
        auto* ret = new PickKeyPopup();
        ret->m_index = index;
        ret->m_done = std::move(done);
        if (ret->init()) {
            ret->autorelease();
            ret->show();
        } else {
            delete ret;
        }
    }

private:
    int m_index = 0;
    std::function<void()> m_done;
    bool init() override {
        constexpr float w = 260.f, h = 116.f;
        if (!Popup::init(w, h, "square02b_001.png", {0, 0, 80, 80})) return false;
        m_bgSprite->setVisible(false);
        if (m_closeBtn) m_closeBtn->setVisible(false);
        auto* panel = kit::card({w, h}, 14.f, kit::rgba(16, 18, 38, .98f), kit::rgba(kit::kViolet, 1.f), 1.f);
        m_mainLayer->addChildAtPosition(panel, Anchor::Center);
        panel->setZOrder(-10);
        m_mainLayer->addChildAtPosition(kit::text(kKeys[m_index].title, 8.f, kit::kTeal, 1), Anchor::Top, {0.f, -20.f});
        m_mainLayer->addChildAtPosition(kit::text("Press a key", 14.f, kit::kText, 1), Anchor::Top, {0.f, -42.f});
        m_mainLayer->addChildAtPosition(kit::text("You can hold Ctrl, Shift or Alt. Esc: no change", 6.8f, kit::kMuted), Anchor::Top, {0.f, -60.f});
        m_buttonMenu->addChildAtPosition(kit::button("No key", {74.f, 18.f}, kit::Style::Secondary, this, menu_selector(PickKeyPopup::onNone), 7.5f), Anchor::Bottom, {-42.f, 24.f});
        m_buttonMenu->addChildAtPosition(kit::button("Default", {74.f, 18.f}, kit::Style::Secondary, this, menu_selector(PickKeyPopup::onDefault), 7.5f), Anchor::Bottom, {42.f, 24.f});
        return true;
    }
    void onEnter() override {
        Popup::onEnter();
        g_pickingKey = true;
    }
    void onExit() override {
        g_pickingKey = false;
        Popup::onExit();
    }
    void finish(std::vector<Keybind> keys) {
        setKeys(kKeys[m_index].key, std::move(keys));
        auto done = std::exchange(m_done, nullptr);
        this->onClose(nullptr);
        if (done) queueInMainThread(done);
    }
    void keyDown(enumKeyCodes key, double timestamp) override {
        if (key == enumKeyCodes::KEY_Escape) {
            this->onClose(nullptr);
            return;
        }
        switch (key) {  // held together with another key
            case enumKeyCodes::KEY_Shift: case enumKeyCodes::KEY_LeftShift: case enumKeyCodes::KEY_RightShift:
            case enumKeyCodes::KEY_Control: case enumKeyCodes::KEY_LeftControl: case enumKeyCodes::KEY_RightControl:
            case enumKeyCodes::KEY_Alt: case enumKeyCodes::KEY_None: return;
            default: break;
        }
        std::uint8_t mods = KeyboardModifier::None;
        if (auto* kb = CCKeyboardDispatcher::get()) {
            if (kb->getControlKeyPressed()) mods |= KeyboardModifier::Control;
            if (kb->getShiftKeyPressed()) mods |= KeyboardModifier::Shift;
            if (kb->getAltKeyPressed()) mods |= KeyboardModifier::Alt;
        }
        finish({Keybind(key, KeyboardModifier(mods))});
    }
    void onNone(CCObject*) { finish({}); }
    void onDefault(CCObject*) {
        auto s = cast::typeinfo_pointer_cast<KeybindSettingV3>(Mod::get()->getSetting(kKeys[m_index].key));
        finish(s ? s->getDefaultValue() : std::vector<Keybind>{});
    }
};

// A key as it looks on a keyboard.
CCNode* keyCap(const std::string& s) {
    auto* label = kit::text(s, 7.5f, kit::kText, 1);
    const CCSize size{std::max(18.f, label->getContentSize().width + 11.f), 17.f};
    auto* node = kit::card(size, 5.f, kit::rgba(12, 14, 30, 1.f), kit::rgba(kit::kTeal, .4f), .7f);
    label->setPosition({size.width / 2.f, size.height / 2.f});
    node->addChild(label, 3);
    return node;
}

} // namespace

bool pickingKey() { return g_pickingKey; }

void NexMenu::buildSettings() {
    const auto glass = kit::rgba(30, 34, 66, .85f);
    const auto edge = kit::rgba(kit::kViolet, .25f);
    const char* pages[] = {"General", "Hotkeys", "Notifications"};
    float x = 16.f;
    for (int i = 0; i < 3; ++i) {
        auto* b = kit::button(pages[i], {i == 2 ? 78.f : 60.f, 17.f}, m_settingsPage == i ? kit::Style::Primary : kit::Style::Secondary, this,
                              menu_selector(NexMenu::onSettingsPage), 7.5f);
        const float w = b->getContentSize().width;
        b->setTag(i);
        addButton(b, x + w / 2.f, kContentTop - 6.f);
        x += w + 5.f;
    }
    float y = kContentTop - 35.f;
    auto row = [&](const char* title, const char* desc) {
        add(kit::card({428.f, 31.f}, 10.f, glass, edge, .6f), W / 2.f, y);
        addText(title, 8.8f, 32.f, y + 6.f, kit::kText, 1);
        addText(desc, 6.6f, 32.f, y - 6.f, kit::kMuted);
    };
    auto switches = [&](int from, int to) {
        for (int i = from; i < to; ++i, y -= 34.f) {
            row(kSwitches[i].title, kSwitches[i].desc);
            auto* item = CCMenuItemSpriteExtra::create(kit::Toggle::create(Mod::get()->getSettingValue<bool>(kSwitches[i].key)), this,
                                                       menu_selector(NexMenu::onToggleSetting));
            item->m_scaleMultiplier = 1.05f;
            item->setTag(i);
            addButton(item, W - 44.f, y);
        }
    };
    auto version = [&] {
        addText("NexLevel " + Mod::get()->getVersion().toVString() + "  -  protocol v" + std::to_string(kProtocolVersion), 6.5f, W / 2.f, 11.f, kit::kMuted, 0, {.5f, .5f});
    };

    if (m_settingsPage == 1) {
        for (int i = 0; i < 3; ++i, y -= 34.f) {
            row(kKeys[i].title, kKeys[i].desc);
            auto* change = kit::button("Change", {52.f, 16.f}, kit::Style::Secondary, this, menu_selector(NexMenu::onChangeKey), 7.f);
            change->setTag(i);
            addButton(change, W - 54.f, y);
            const auto keys = keysOf(kKeys[i].key);
            auto* cap = keyCap(keys.empty() ? std::string("None") : keys.front().toString());
            add(cap, W - 86.f - cap->getContentSize().width / 2.f, y);
        }
        version();
        return;
    }
    if (m_settingsPage == 2) {
        switches(3, 5);
        row("What to show", "Replies and likes, applications, requests that fit your skills");
        addButton(kit::button("Choose", {52.f, 16.f}, kit::Style::Secondary, this, menu_selector(NexMenu::onNoticeSettings), 7.f), W - 54.f, y);
        version();
        return;
    }
    switches(0, 3);
    if (SessionManager::get()->role() == Role::Host) {
        // Room settings (host): public listing, level settings lock, max players.
        auto* sm = SessionManager::get();
        add(kit::card({428.f, 52.f}, 10.f, glass, edge, .6f), W / 2.f, y - 10.f);
        using V = SessionManager::Visibility;
        const auto vis = sm->visibility();
        addText("Room list", 8.5f, 32.f, y + 4.f, kit::kText, 1);
        addText(vis == V::Public ? "Anyone joins from the list" : vis == V::Private ? "Listed - players ask you" : "Not listed - code only", 6.3f, 32.f,
                y - 7.f, kit::kMuted);
        auto* pub = kit::button(vis == V::Public ? "Public" : vis == V::Private ? "Private" : "Hidden", {50.f, 17.f},
                                vis == V::Public ? kit::Style::Primary : kit::Style::Secondary, this, menu_selector(NexMenu::onTogglePublic), 7.f);
        addButton(pub, 160.f, y - 2.f);
        addText("Lock level settings", 8.5f, 200.f, y + 4.f, kit::kText, 1);
        addText("Only you change colours, song...", 6.3f, 200.f, y - 7.f, kit::kMuted);
        auto* lock = CCMenuItemSpriteExtra::create(kit::Toggle::create(sm->settingsLocked()), this, menu_selector(NexMenu::onToggleLock));
        addButton(lock, 330.f, y - 2.f);
        addText("Max players", 7.f, 404.f, y + 8.f, kit::kMuted, 1, {.5f, .5f});
        auto* minus = kit::button("-", {16.f, 16.f}, kit::Style::Secondary, this, menu_selector(NexMenu::onMaxPlayers), 9.f);
        minus->setTag(-1);
        addButton(minus, 382.f, y - 8.f);
        addText(std::to_string(sm->maxPlayers()), 10.f, 404.f, y - 8.f, kit::kText, 1, {.5f, .5f});
        auto* plus = kit::button("+", {16.f, 16.f}, kit::Style::Secondary, this, menu_selector(NexMenu::onMaxPlayers), 9.f);
        plus->setTag(1);
        addButton(plus, 426.f, y - 8.f);
        version();
        return;
    }
    // Private relay
    add(kit::card({428.f, 52.f}, 10.f, glass, edge, .6f), W / 2.f, y - 10.f);
    addText("Private relay (optional)", 9.f, 32.f, y + 7.f, kit::kText, 1);
    addText("Leave empty to use the official relays", 6.8f, 32.f, y - 5.f, kit::kMuted);
    add(kit::card({250.f, 18.f}, 7.f, kit::rgba(12, 14, 30, 1.f), kit::rgba(kit::kTeal, .4f), .6f), 32.f + 125.f, y - 22.f);
    m_relayInput = TextInput::create(240.f, "host or host:port (empty = official relays)", "chatFont.fnt");
    m_relayInput->hideBG();
    compat::alignLeft(m_relayInput);
    m_relayInput->setFilter("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-:");
    m_relayInput->setMaxCharCount(64);
    m_relayInput->setString(Mod::get()->getSettingValue<std::string>("relay-server"));
    add(m_relayInput, 32.f + 125.f, y - 22.f);
    addButton(kit::button("Save", {60.f, 18.f}, kit::Style::Primary, this, menu_selector(NexMenu::onSaveRelay), 8.f), 330.f, y - 22.f);
    version();
}

// ---------------------------------------------------------------- live values
void NexMenu::updateLive() {
    auto* sm = SessionManager::get();
    const auto role = sm->role();
    if (m_tab == Tab::Chat && m_chatInput && sm->chatCount() != m_chatShown) buildChatLines();

    if (m_communityText) {
        const auto& st = communityStats();
        auto num = [](const std::optional<int>& v) { return v ? std::to_string(*v) : std::string("-"); };
        kit::setTextIfChanged(m_communityText, num(st.online) + " online   |   " + num(st.rooms) + " rooms (" + num(st.inRooms) +
                                                   " in rooms)   |   " + num(st.downloads) + " downloads");
    }

    // Header status.
    ccColor3B dot = kit::kMuted;
    std::string status = "OFFLINE";
    if (role == Role::Host) { status = "HOSTING"; dot = kit::kGood; }
    else if (role == Role::Client) {
        status = sm->inSession() ? "CONNECTED" : "CONNECTING";
        dot = sm->inSession() ? kit::kGood : kit::kWarn;
    }
    kit::setTextIfChanged(m_status, status);
    if (m_status) m_status->setColor(dot);
    if (m_statusDot) {
        kit::clearDraw(m_statusDot);
        kit::fillCircle(m_statusDot, {0, 0}, 5.f, kit::rgba(dot, .2f));
        kit::fillCircle(m_statusDot, {0, 0}, 3.f, kit::rgba(dot, 1.f));
    }

    // Room tab.
    if (m_codeText && role == Role::Host) {
        auto code = sm->roomCode();
        kit::setTextIfChanged(m_codeText, code ? *code : "Preparing...");
        m_codeText->setColor(code ? kit::kText : kit::kMuted);
    }
    if (m_onlineText) {
        std::string t = role == Role::Host ? sm->onlineText() : sm->statusText();
        kit::setTextIfChanged(m_onlineText, t);
        m_onlineText->setColor(t.rfind("Online", 0) == 0 || t.rfind("Connected", 0) == 0 ? kit::kGood : kit::kMuted);
    }
    if (m_statPlayers) kit::setTextIfChanged(m_statPlayers, std::to_string(sm->peers().size()) + "/16");
    if (m_statObjects) kit::setTextIfChanged(m_statObjects, std::to_string(sm->objectCount()));
    if (m_statUptime) kit::setTextIfChanged(m_statUptime, uptimeText(sm->roomSeconds()));

    // Players tab.
    for (auto& row : m_pingRows) {
        auto ms = sm->pingOf(row.peer);
        kit::setTextIfChanged(row.label, ms ? std::to_string(*ms) + " ms" : "...");
        const auto c = ms ? ui::pingColor(*ms) : kit::kMuted;
        row.label->setColor(c);
        if (row.meter) row.meter->setValue(ms ? 1.f - std::min(*ms, 250) / 250.f : 0.f, c);
    }

    // Network tab.
    if (m_gauge || m_chart || m_qualityText) {
        auto info = sm->connectionInfo();
        const auto q = session::qualityFor(info.ping);
        if (m_gauge) {
            m_gauge->setValue(qualityValue(q), ui::qualityColor(q), info.ping.ms ? msText(*info.ping.ms) : "-",
                              role == Role::Host && !info.pingSubject.empty() ? info.pingSubject : "ping");
        }
        if (m_qualityText) {
            kit::setTextIfChanged(m_qualityText, role == Role::None ? "Not in a room" : session::toString(q));
            m_qualityText->setColor(ui::qualityColor(q));
        }
        if (m_chart) m_chart->setData(info.ping.history, 100.f);
        kit::setTextIfChanged(m_tilePing, info.ping.ms ? msText(*info.ping.ms) : "-");
        kit::setTextIfChanged(m_tileAvg, info.ping.ms ? msText(info.ping.avgMs) : "-");
        kit::setTextIfChanged(m_tileJitter, info.ping.ms ? msText(info.ping.jitterMs) : "-");
        kit::setTextIfChanged(m_tileLoss, info.ping.ms ? std::to_string(static_cast<int>(info.ping.lossPercent + .5f)) + "%" : "-");
        kit::setTextIfChanged(m_viaText, info.via.empty() ? std::string("-") : info.via);
        if (m_viaText && m_viaText->getContentSize().width > 96.f) m_viaText->setScale(96.f / m_viaText->getContentSize().width);
        kit::setTextIfChanged(m_ipText, "IP: " + (m_showIp ? info.localIp + (info.publicIp.empty() ? "" : " / " + info.publicIp) : std::string("hidden")));
        kit::setTextIfChanged(m_portText, "PORT: " + (info.port ? std::to_string(info.port) : std::string("-")));
    }
}

// ---------------------------------------------------------------- actions
void NexMenu::onTab(CCObject* sender) {
    m_tab = static_cast<Tab>(static_cast<CCNode*>(sender)->getTag());
    m_communityPage = 0;
    buildTab();
}

void NexMenu::onClose2(CCObject* sender) { this->onClose(sender); }

void NexMenu::onHost(CCObject*) {
    // The host chooses what the others edit: this level itself, or a copy (original stays untouched).
    Ref<NexMenu> self = this;
    ui::quickPopup(
        "Host which level?",
        "<cg>This level</c>: everyone edits the level you have open.\n"
        "<cy>A copy</c>: a new level <cy>\"name (NL)\"</c> is made and edited instead. Your original stays exactly as it is.",
        "This level", "A copy",
        [self](FLAlertLayer*, bool copy) {
            std::string err;
            if (SessionManager::get()->hostRoom(&err, copy)) notify("Room open - share the room code", NotificationIcon::Success);
            else notify(err, NotificationIcon::Error);
            if (self->getParent()) self->buildTab();
        });  // Esc = cancel, no room
}

void NexMenu::onJoin(CCObject*) {
    if (!m_codeInput) return;
    std::string code = m_codeInput->getString();
    if (code.empty()) {
        notify("Enter the room code", NotificationIcon::Warning);
        return;
    }
    std::string error;
    auto* sm = SessionManager::get();
    const bool ok = m_fromEditor ? sm->join(code, &error) : sm->joinFromMenu(code, &error);
    if (!ok) {
        notify(error, NotificationIcon::Error);
        return;
    }
    Mod::get()->setSavedValue<std::string>("last-code", code);
    if (m_fromEditor) buildTab();
    else this->onClose(nullptr);  // the editor opens for the room
}

void NexMenu::onPaste(CCObject*) {
    if (!m_codeInput) return;
    std::string cleaned;
    for (char c : utils::clipboard::read()) {
        if (std::isalnum(static_cast<unsigned char>(c)) || c == '-') cleaned += c;
    }
    m_codeInput->setString(cleaned.substr(0, 20));
}

void NexMenu::onCopy(CCObject*) {
    if (auto code = SessionManager::get()->roomCode()) {
        utils::clipboard::write(*code);
        notify("Room code copied", NotificationIcon::Success);
    }
}

void NexMenu::onLeave(CCObject*) {
    if (SessionManager::get()->role() == Role::Host) {
        Ref<NexMenu> self = this;
        ui::quickPopup("Close room?", "Everyone in the room will be disconnected.", "Cancel", "Close", [self](FLAlertLayer*, bool close) {
            if (!close) return;
            SessionManager::get()->leave();
            self->buildTab();
        });
        return;
    }
    Ref<NexMenu> self = this;
    ui::quickPopup("Leave the room?", "This level closes, it stays with the host. You can join again with the room code.", "Cancel", "Leave", [self](FLAlertLayer*, bool yes) {
        if (!yes) return;
        SessionManager::get()->leave();
        if (self->getParent()) self->buildTab();
    });
}

void NexMenu::buildChat() {
    auto* sm = SessionManager::get();
    if (!sm->inSession()) {
        buildEmptyRoomState("chat", "Chat", "Talk with everyone in your room. In the editor, press T.");
        return;
    }
    add(kit::card({428.f, 160.f}, 12.f, kit::rgba(30, 34, 66, .85f), kit::rgba(kit::kViolet, .3f), .8f), W / 2.f, kContentTop - 80.f);
    m_chatLines.clear();
    buildChatLines();
    add(kit::card({344.f, 24.f}, 12.f, kit::rgba(12, 14, 30, 1.f), kit::rgba(kit::kTeal, .55f), .7f), 16.f + 172.f, 24.f);
    // Bigger text, written from the left like a chat box (scaled up, so created narrower).
    constexpr float kChatScale = 1.35f;
    m_chatInput = TextInput::create(326.f / kChatScale, "Write a message...  (@name to mention, /mute name)", "chatFont.fnt");
    m_chatInput->setScale(kChatScale);
    compat::alignLeft(m_chatInput);
    m_chatInput->hideBG();
    m_chatInput->setCommonFilter(compat::kChatFilter);
    m_chatInput->setMaxCharCount(static_cast<int>(session::kMaxChatLen));
    {  // Enter sends (on the next frame: never inside the text box's own callback)
        Ref<NexMenu> self = this;
        m_chatInput->setEnterCallback([self](std::string const&) {
            queueInMainThread([self] {
                if (!self->getParent() || !self->m_chatInput) return;
                self->onSendChat(nullptr);
                if (self->m_chatInput) self->m_chatInput->focus();
            });
        });
    }
    add(m_chatInput, 16.f + 172.f, 24.f);
    addButton(kit::button("Send", {72.f, 24.f}, kit::Style::Primary, this, menu_selector(NexMenu::onSendChat), 9.f), 406.f, 24.f);
}

// Messages as bubbles under the sender's name (newest at the bottom; a name is not repeated for
// messages in a row from the same player).
void NexMenu::buildChatLines() {
    auto* sm = SessionManager::get();
    for (auto* n : m_chatLines) {
        n->removeFromParent();
        m_dynamic.erase(std::remove(m_dynamic.begin(), m_dynamic.end(), n), m_dynamic.end());
    }
    m_chatLines.clear();
    m_chatShown = sm->chatCount();
    auto keep = [this](CCNode* n) { m_chatLines.push_back(n); return n; };
    const auto& log = sm->chatLog();
    if (log.empty()) {
        keep(addText("No messages yet - say hi!", 8.f, W / 2.f, kContentTop - 80.f, kit::kMuted, 0, {.5f, .5f}));
        return;
    }
    constexpr float kTop = kContentTop - 8.f, kBottom = 44.f, kBubble = 15.f, kName = 10.f, kGap = 3.f;
    // From the newest back: how many fit.
    std::size_t first = log.size();
    float used = 0.f;
    while (first > 0) {
        const bool named = first - 1 == 0 || log[first - 2].peer != log[first - 1].peer;
        const float h = kBubble + kGap + (named ? kName : 0.f);
        if (used + h > kTop - kBottom) break;
        used += h;
        --first;
    }
    float y = kTop;
    for (std::size_t i = first; i < log.size(); ++i) {
        const auto& line = log[i];
        const bool named = i == first || log[i - 1].peer != line.peer;
        if (named) {
            keep(addText(line.name, 6.8f, 30.f, y - 4.f, ui::peerColor(line.peer), 1));
            y -= kName;
        }
        auto* text = kit::text(line.text, 7.5f, kit::kText);
        float tw = text->getContentSize().width;
        if (tw > 380.f) {
            text->setScale(380.f / tw);
            tw = 380.f;
        }
        const bool mention = line.text.find('@') != std::string::npos;
        const auto self = sm->selfId();
        keep(add(mention ? kit::card({tw + 14.f, kBubble}, 7.f, kit::rgba(kit::kViolet, .35f), kit::rgba(kit::kViolet, .9f), .6f)
                         : kit::bubble({tw + 14.f, kBubble}, self && line.peer == *self),
                 28.f + (tw + 14.f) / 2.f, y - kBubble / 2.f));
        text->setAnchorPoint({0.f, .5f});
        keep(add(text, 35.f, y - kBubble / 2.f));
        y -= kBubble + kGap;
    }
}

// ---------------------------------------------------------------- History
void NexMenu::buildHistory() {
    auto* sm = SessionManager::get();
    if (!sm->inSession()) {
        buildEmptyRoomState("history", "History", "Who placed, deleted and edited what, and the host's restore points.");
        if (!sm->timeline().empty()) {  // the last session can still be replayed
            addButton(kit::button("Last session's timelapse", {150.f, 22.f}, kit::Style::Secondary, this, menu_selector(NexMenu::onTimelapse), 8.f),
                      W / 2.f, 40.f);
        }
        return;
    }
    const bool host = sm->role() == Role::Host;
    const float listW = host ? 272.f : 428.f;
    const float listX = 16.f + listW / 2.f;
    add(kit::card({listW, 194.f}, 12.f, kit::rgba(30, 34, 66, .85f), kit::rgba(kit::kViolet, .3f), .8f), listX, kContentTop - 97.f);
    addText("WHO DID WHAT", 6.5f, 30.f, kContentTop - 12.f, kit::kMuted, 1);
    if (!host) {
        addButton(kit::button("Session timelapse", {96.f, 15.f}, kit::Style::Ghost, this, menu_selector(NexMenu::onTimelapse), 6.5f),
                  16.f + listW - 56.f, kContentTop - 12.f);
    }
    const auto& log = sm->history();
    if (log.empty()) addText("Nothing changed yet", 8.f, listX, kContentTop - 97.f, kit::kMuted, 0, {.5f, .5f});
    constexpr std::size_t kLines = 10;
    const std::size_t first = log.size() > kLines ? log.size() - kLines : 0;
    float y = kContentTop - 30.f;
    for (std::size_t i = log.size(); i-- > first; y -= 16.5f) {  // newest on top
        const auto& line = log[i];
        addText(line.time, 6.3f, 30.f, y, kit::kMuted);
        auto* dot = CCDrawNode::create();
        kit::fillCircle(dot, {0.f, 0.f}, 2.6f, kit::rgba(ui::peerColor(line.peer), 1.f));
        add(dot, 62.f, y);
        auto* who = addText(line.name, 7.f, 69.f, y, ui::peerColor(line.peer), 1);
        if (who->getContentSize().width > 80.f) who->setScale(80.f / who->getContentSize().width);
        const float whoW = std::min(who->getContentSize().width * who->getScale(), 80.f);
        auto* what = addText(line.text, 7.f, 69.f + whoW + 5.f, y, kit::kText);
        const float room = listW - 70.f - whoW;
        if (what->getContentSize().width > room) what->setScale(room / what->getContentSize().width);
    }
    if (!host) return;
    // Restore points: copies of the room every 5 minutes; "Open" makes one a level in My Levels.
    const float rw = 148.f, rx = W - 16.f - rw / 2.f;
    add(kit::card({rw, 194.f}, 12.f, kit::rgba(30, 34, 66, .85f), kit::rgba(kit::kViolet, .3f), .8f), rx, kContentTop - 97.f);
    addText("RESTORE POINTS", 6.5f, rx - rw / 2.f + 12.f, kContentTop - 12.f, kit::kMuted, 1);
    m_restorePoints = sm->restorePoints();
    if (m_restorePoints.empty()) {
        addText("Every 5 minutes", 7.f, rx, kContentTop - 80.f, kit::kMuted, 0, {.5f, .5f});
        addText("while you host", 7.f, rx, kContentTop - 92.f, kit::kMuted, 0, {.5f, .5f});
    }
    float ry = kContentTop - 36.f;
    for (std::size_t i = 0; i < m_restorePoints.size() && i < 5; ++i, ry -= 27.f) {
        add(kit::card({rw - 16.f, 23.f}, 7.f, kit::rgba(40, 44, 84, .9f), kit::rgba(kit::kViolet, .3f), .5f), rx, ry);
        auto* l = addText(m_restorePoints[i].label, 7.f, rx - rw / 2.f + 14.f, ry, kit::kText, 1);
        if (l->getContentSize().width > 80.f) l->setScale(80.f / l->getContentSize().width);
        auto* b = kit::button("Open", {38.f, 16.f}, kit::Style::Secondary, this, menu_selector(NexMenu::onOpenRestore), 7.f);
        b->setTag(static_cast<int>(i));
        addButton(b, rx + rw / 2.f - 30.f, ry);
    }
    addButton(kit::button("Session timelapse", {rw - 20.f, 18.f}, kit::Style::Secondary, this, menu_selector(NexMenu::onTimelapse), 7.5f), rx, 24.f);
}

void NexMenu::buildEmptyRoomState(const char* icon, const char* title, const char* text) {
    add(kit::card({428.f, 150.f}, 14.f, kit::rgba(30, 34, 66, .6f), kit::rgba(kit::kViolet, .25f), .6f), W / 2.f, kContentTop - 86.f);
    auto* circle = CCDrawNode::create();
    kit::fillCircle(circle, {0.f, 0.f}, 18.f, kit::rgba(kit::kViolet, .8f));
    kit::fillCircle(circle, {0.f, 0.f}, 16.8f, kit::rgba(28, 26, 60, 1.f));
    add(circle, W / 2.f, kContentTop - 40.f);
    if (auto* ic = kit::icon(icon, 16.f, kit::kViolet)) add(ic, W / 2.f, kContentTop - 40.f);
    addText(std::string(title) + " - no room yet", 11.f, W / 2.f, kContentTop - 74.f, kit::kText, 1, {.5f, .5f});
    addText(text, 7.f, W / 2.f, kContentTop - 90.f, kit::kMuted, 0, {.5f, .5f});
    if (m_fromEditor) {
        addButton(kit::button("Host room", {120.f, 22.f}, kit::Style::Primary, this, menu_selector(NexMenu::onHost), 9.f), W / 2.f, kContentTop - 120.f);
    }
}

void NexMenu::onBans(CCObject*) { showBanList(); }
void NexMenu::onTimelapse(CCObject*) { showTimelapse(); }
void NexMenu::onToggleSpectator(CCObject* sender) {
    const bool on = !SessionManager::joinAsSpectator();
    SessionManager::setJoinAsSpectator(on);
    if (auto* t = typeinfo_cast<kit::Toggle*>(static_cast<CCMenuItemSpriteExtra*>(sender)->getNormalImage())) t->setOn(on);
}

namespace {
std::string urlEncode(const std::string& s) {
    static const char* hex = "0123456789ABCDEF";
    std::string out;
    for (unsigned char c : s) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') out += static_cast<char>(c);
        else {
            out += '%';
            out += hex[c >> 4];
            out += hex[c & 15];
        }
    }
    return out;
}
} // namespace

void NexMenu::onReportBug(CCObject*) {
    const std::string body = "**NexLevel:** " + Mod::get()->getVersion().toVString() + " (protocol v" + std::to_string(kProtocolVersion) +
                             ")\n**Geometry Dash:** " GEODE_GD_VERSION_STRING "\n**Geode:** " + Loader::get()->getVersion().toVString() +
                             "\n\n**What happened?**\n\n\n**How can we make it happen again?**\n1. \n\n"
                             "**If the game crashed:** attach the newest file from the Geode `logs` folder.\n";
    const std::string url = "https://github.com/MrPiatto/NexLevel/issues/new?title=" + urlEncode("[Bug] ") + "&body=" + urlEncode(body);
    ui::quickPopup("Report a bug", "This opens <cy>GitHub</c> in your browser with a bug report ready to fill in (you need a GitHub account).",
                            "Cancel", "Open", [url](FLAlertLayer*, bool open) {
                                if (open) geode::utils::web::openLinkInBrowser(url);
                            });
}

void NexMenu::onOpenRestore(CCObject* sender) {
    const auto i = static_cast<std::size_t>(static_cast<CCNode*>(sender)->getTag());
    if (i >= m_restorePoints.size()) return;
    const auto point = m_restorePoints[i];
    ui::quickPopup("Open restore point?",
                            "The room as it was at <cy>" + point.label + "</c> becomes a <cg>new level</c> in My Levels. The room itself is not changed.",
                            "Cancel", "Open", [point](FLAlertLayer*, bool open) {
                                if (!open) return;
                                std::string name;
                                if (SessionManager::get()->openRestorePoint(point, &name)) {
                                    toast("Restore point saved", "\"" + name + "\" is in My Levels", ToastKind::Success);
                                } else {
                                    toast("Could not open it", "The restore point file is missing or damaged", ToastKind::Error);
                                }
                            });
}

void NexMenu::onSendChat(CCObject*) {
    if (!m_chatInput) return;
    std::string text = m_chatInput->getString();
    if (text.empty()) return;
    SessionManager::get()->sendChat(text);
    m_chatInput->setString("");
    buildTab();
}

void NexMenu::onGoTo(CCObject* sender) {
    const auto peer = static_cast<std::uint16_t>(static_cast<CCNode*>(sender)->getTag());
    if (focusOnPlayer(peer)) this->onClose(nullptr);
    else notify("That player is not in the editor right now", NotificationIcon::Info);
}

void NexMenu::onToggleViewOnly(CCObject* sender) {
    const auto peer = static_cast<std::uint16_t>(static_cast<CCNode*>(sender)->getTag());
    auto* sm = SessionManager::get();
    sm->setViewOnly(peer, !sm->isViewOnly(peer));
    buildTab();
}

void NexMenu::onExit() {
    SessionManager::get()->setChatOpen(false);
    Popup::onExit();
}

void NexMenu::onJoinPublic(CCObject* sender) {
    const auto i = static_cast<std::size_t>(static_cast<CCNode*>(sender)->getTag());
    auto* sm = SessionManager::get();
    if (i >= m_shownRooms.size()) return;
    const auto room = m_shownRooms[i];
    if (room.privateRoom) {  // the host gets a request; joining happens once they accept
        sm->askToJoin(room, m_fromEditor);
        return;
    }
    std::string error;
    const std::string code = sm->codeFor(room);
    const bool ok = m_fromEditor ? sm->join(code, &error) : sm->joinFromMenu(code, &error);
    if (!ok) {
        notify(error, NotificationIcon::Error);
        return;
    }
    if (m_fromEditor) buildTab();
    else this->onClose(nullptr);
}

void NexMenu::onRefreshRooms(CCObject*) {
    SessionManager::get()->refreshPublicRooms();
    buildTab();
}

void NexMenu::onSetVisibility(CCObject* sender) {
    using V = SessionManager::Visibility;
    const auto v = static_cast<V>(static_cast<CCNode*>(sender)->getTag());
    auto* sm = SessionManager::get();
    if (sm->visibility() == v) return;
    sm->setVisibility(v);
    notify(v == V::Public    ? "Public room - anyone can join it from the main menu"
           : v == V::Private ? "Private room - listed, players ask you to join"
                             : "Hidden room - only people with the code can join",
           NotificationIcon::Info);
    m_structure.clear();  // rebuilt by the next refresh (not inside this button's own click)
}

void NexMenu::onTogglePublic(CCObject*) {
    auto* sm = SessionManager::get();
    using V = SessionManager::Visibility;
    // Private -> Public -> Hidden -> Private
    const auto next = sm->visibility() == V::Private ? V::Public : sm->visibility() == V::Public ? V::Hidden : V::Private;
    sm->setVisibility(next);
    notify(next == V::Public    ? "Public room - anyone can join it from the main menu"
           : next == V::Private ? "Private room - listed, players ask you to join"
                                : "Hidden room - only people with the code can join",
           NotificationIcon::Info);
    m_structure.clear();  // rebuilt by the next refresh (not inside this button's own click)
}

void NexMenu::onToggleLock(CCObject* sender) {
    auto* sm = SessionManager::get();
    sm->setSettingsLocked(!sm->settingsLocked());
    if (auto* t = typeinfo_cast<kit::Toggle*>(static_cast<CCMenuItemSpriteExtra*>(sender)->getNormalImage())) t->setOn(sm->settingsLocked());
}

void NexMenu::onMaxPlayers(CCObject* sender) {
    auto* sm = SessionManager::get();
    sm->setMaxPlayers(sm->maxPlayers() + static_cast<CCNode*>(sender)->getTag());
    buildTab();
}

void NexMenu::onFollow(CCObject* sender) {
    const auto peer = static_cast<sync::PeerId>(static_cast<CCNode*>(sender)->getTag());
    auto* sm = SessionManager::get();
    if (sm->following() == peer) {
        sm->setFollow(std::nullopt);
        buildTab();
        return;
    }
    sm->setFollow(peer);
    notify("Following " + sm->peerName(peer) + " - touch the editor to stop", NotificationIcon::Info);
    this->onClose(nullptr);
}

void NexMenu::onCopyCredits(CCObject*) {
    utils::clipboard::write(SessionManager::get()->creditsText());
    notify("Credits copied - paste them in your level description", NotificationIcon::Success);
}

void NexMenu::onLookHere(CCObject*) {
    SessionManager::get()->sendMarker();
    this->onClose(nullptr);
}

// Host: everything about one player, as a short chain of two-choice popups (Esc cancels).
void NexMenu::onManage(CCObject* sender) {
    const auto peer = static_cast<sync::PeerId>(static_cast<CCNode*>(sender)->getTag());
    auto* sm = SessionManager::get();
    const std::string name = sm->peerName(peer);
    const bool host = sm->hosting();
    Ref<NexMenu> self = this;
    auto refresh = [self] { if (self->getParent()) self->buildTab(); };
    // Kick / ban, shared by host and co-hosts.
    auto kickBan = [peer, name, refresh] {
        ui::quickPopup(("Kick or ban " + name + "?"),
            "<cy>Kick</c>: they can join again.\n<cr>Ban</c>: never in this room again.", "Kick", "Ban",
            [peer, refresh](FLAlertLayer*, bool ban) {
                auto* sm = SessionManager::get();
                if (sm->manage(ban ? session::ManageAction::Ban : session::ManageAction::Kick, peer)) {
                    notify(ban ? "Player banned" : "Player removed", NotificationIcon::Info);
                }
                refresh();
            });
    };
    auto toggleViewOnly = [peer, refresh] {
        auto* sm = SessionManager::get();
        const bool viewOnly = sm->isViewOnly(peer);
        sm->manage(viewOnly ? session::ManageAction::ViewOnlyOff : session::ManageAction::ViewOnlyOn, peer);
        refresh();
    };
    const bool viewOnly = sm->isViewOnly(peer);
    const bool spectator = sm->isSpectator(peer);
    if (!host) {  // co-host: editing on/off, kick, ban
        ui::quickPopup(("Manage " + name),
            std::string(viewOnly ? "<cy>Allow editing</c>: let them build again." : "<cy>View only</c>: they can watch but not edit.") +
                "\n<cr>Kick / Ban</c>: remove them from the room.",
            viewOnly ? "Allow editing" : "View only", "Kick / Ban",
            [toggleViewOnly, kickBan](FLAlertLayer*, bool remove) {
                if (remove) kickBan();
                else toggleViewOnly();
            });
        return;
    }
    const bool coHost = sm->isCoHost(peer);
    ui::quickPopup(("Manage " + name),
        "<cy>Permissions</c>: editing on/off, co-host.\n<cr>Remove...</c>: undo their work, kick or ban.",
        "Permissions", "Remove...",
        [peer, name, viewOnly, coHost, spectator, refresh, toggleViewOnly, kickBan](FLAlertLayer*, bool remove) {
            if (!remove) {
                if (spectator) {  // spectators never edit: only removing makes sense
                    notify(name + " is a spectator - they only watch", NotificationIcon::Info);
                    return;
                }
                ui::quickPopup(("Permissions: " + name),
                    std::string(viewOnly ? "<cy>Allow editing</c>: let them build again." : "<cy>View only</c>: they can watch but not edit.") +
                        (coHost ? "\n<co>Remove co-host</c>: back to a normal player." : "\n<co>Make co-host</c>: they can turn editing off, kick and ban players."),
                    viewOnly ? "Allow editing" : "View only", coHost ? "Remove co-host" : "Make co-host",
                    [peer, coHost, refresh, toggleViewOnly](FLAlertLayer*, bool co) {
                        if (co) {
                            SessionManager::get()->setCoHost(peer, !coHost);
                            refresh();
                        } else {
                            toggleViewOnly();
                        }
                    });
                return;
            }
            ui::quickPopup(("Remove " + name),
                "<co>Undo work</c>: delete every object they placed, for everyone.\n<cr>Kick / Ban</c>: remove them from the room.",
                "Undo work", "Kick / Ban",
                [peer, name, refresh, kickBan](FLAlertLayer*, bool kb) {
                    if (kb) {
                        kickBan();
                        return;
                    }
                    const auto n = SessionManager::get()->undoPlayer(peer);
                    notify("Removed " + std::to_string(n) + " objects placed by " + name, NotificationIcon::Success);
                    refresh();
                });
        });
}

void NexMenu::onKick(CCObject* sender) {
    auto peer = static_cast<sync::PeerId>(static_cast<CCNode*>(sender)->getTag());
    if (SessionManager::get()->kick(peer)) notify("Player removed", NotificationIcon::Info);
    buildTab();
}

void NexMenu::onProfile(CCObject* sender) {
    const int account = static_cast<CCNode*>(sender)->getTag();
    if (account <= 0) return;
    ProfilePage::create(account, account == GJAccountManager::sharedState()->m_accountID)->show();
}

void NexMenu::onToggleIp(CCObject*) {
    m_showIp = !m_showIp;
    buildTab();
}

void NexMenu::onToggleSetting(CCObject* sender) {
    auto* item = static_cast<CCMenuItemSpriteExtra*>(sender);
    const int i = item->getTag();
    if (i < 0 || i >= static_cast<int>(std::size(kSwitches))) return;
    const bool on = !Mod::get()->getSettingValue<bool>(kSwitches[i].key);
    Mod::get()->setSettingValue<bool>(kSwitches[i].key, on);
    if (auto* t = typeinfo_cast<kit::Toggle*>(item->getNormalImage())) t->setOn(on);
}

void NexMenu::onSettingsPage(CCObject* sender) {
    m_settingsPage = static_cast<CCNode*>(sender)->getTag();
    Ref<NexMenu> self = this;
    queueInMainThread([self] {
        if (self->getParent()) self->buildTab();
    });
}
void NexMenu::onChangeKey(CCObject* sender) {
    Ref<NexMenu> self = this;
    PickKeyPopup::open(std::clamp(static_cast<CCNode*>(sender)->getTag(), 0, 2), [self] {
        if (self->getParent()) self->buildTab();
    });
}

void NexMenu::onSaveRelay(CCObject*) {
    if (!m_relayInput) return;
    Mod::get()->setSettingValue<std::string>("relay-server", std::string(m_relayInput->getString()));
    notify("Relay saved - used for the next room", NotificationIcon::Success);
}

} // namespace nexlevel::mod

// NexLevel logo button, top right of the main menu: opens the menu (no Host/Join there).
class $modify(NLMenuLayerButton, MenuLayer) {
    bool init() {
        if (!MenuLayer::init()) return false;
        nexlevel::mod::startOnlinePresence();
        nexlevel::mod::community::autoLogin();  // silent: uses the GD account the player is logged in with
        nexlevel::mod::community::startBackground();  // system notices + notifications as toasts
        constexpr float kSize = 38.f;
        auto* face = CCNode::create();
        face->setContentSize({kSize, kSize});
        auto* bg = kit::card({kSize, kSize}, 9.f, kit::rgba(14, 16, 34, .92f), kit::rgba(kit::kTeal, .8f), 1.2f);
        bg->setPosition({kSize / 2.f, kSize / 2.f});
        face->addChild(bg);
        if (auto* logo = geode::createModLogo(Mod::get())) {
            const float side = std::max(logo->getContentSize().width, logo->getContentSize().height);
            if (side > 0.f) logo->setScale((kSize - 8.f) / side);
            logo->setAnchorPoint({.5f, .5f});
            logo->setPosition({kSize / 2.f, kSize / 2.f});
            face->addChild(logo);
        }
        auto* btn = CCMenuItemSpriteExtra::create(face, this, menu_selector(NLMenuLayerButton::onNexLevelMenu));
        auto* menu = CCMenu::create();
        menu->addChild(btn);
        menu->setID("nexlevel-main-menu"_spr);
        auto win = CCDirector::sharedDirector()->getWinSize();
        menu->setPosition({win.width - kSize / 2.f - 8.f, win.height - kSize / 2.f - 8.f});
        this->addChild(menu, 10);
        return true;
    }

    void onNexLevelMenu(CCObject*) {
        if (auto* menu = nexlevel::mod::NexMenu::create(false)) menu->show();
    }
};

// Editor pause menu (Esc): players can't save the host's level. (NexLevel itself opens from the
// bar at the top of the editor, see editor_bar.cpp.)
class $modify(NLEditorPauseLayer, EditorPauseLayer) {
    // Players in someone else's room can't save it: the room (and the level) stays the host's.
    // Every way GD saves from here is blocked (Save, Save and Play, Save and Exit, and the play steps
    // that Save and Play goes through): any of them would write the room into the player's level.
    bool blocked() {
        auto* sm = nexlevel::mod::SessionManager::get();
        if (!m_editorLayer || !sm->saveLocked(m_editorLayer->m_level)) return false;
        nexlevel::mod::notify("Only the host saves this level - use Exit to leave", NotificationIcon::Info);
        sm->sendAlert(nexlevel::session::AlertKind::CopyAttempt);
        return true;
    }
    // Players don't even see Save / Save and Play / Save and Exit: only Resume and Exit, centred,
    // with a line saying why. (Found by their labels, which are the same in every GD version.)
    bool init(LevelEditorLayer* layer) {
        if (layer && !nexlevel::mod::SessionManager::get()->saveLocked(layer->m_level)) nexlevel::mod::captureLevelThumb(layer);  // own levels only: the level's picture for Recruit / Showcase
        if (!EditorPauseLayer::init(layer)) return false;
        if (!layer || !nexlevel::mod::SessionManager::get()->saveLocked(layer->m_level)) return true;
        auto labelOf = [](CCNode* item) {
            std::string found;
            std::function<void(CCNode*)> walk = [&](CCNode* n) {
                if (!found.empty() || !n) return;
                if (auto* l = typeinfo_cast<CCLabelBMFont*>(n)) found = l->getString();
                if (auto* ch = n->getChildren()) for (auto* c : CCArrayExt<CCNode*>(ch)) walk(c);
            };
            walk(item);
            return found;
        };
        std::function<void(CCNode*)> visit = [&](CCNode* node) {
            auto* menu = typeinfo_cast<CCMenu*>(node);
            if (menu && menu->getChildren()) {
                std::vector<CCNode*> items, keep;
                bool hid = false;
                for (auto* c : CCArrayExt<CCNode*>(menu->getChildren())) {
                    if (!typeinfo_cast<CCMenuItem*>(c)) continue;
                    items.push_back(c);
                    if (labelOf(c).rfind("Save", 0) == 0) {
                        c->setVisible(false);
                        static_cast<CCMenuItem*>(c)->setEnabled(false);
                        hid = true;
                    } else if (c->isVisible()) {
                        keep.push_back(c);
                    }
                }
                if (hid && items.size() >= 2 && !keep.empty()) {
                    // Same spacing as GD's column, centred where the column was.
                    float top = -1e9f, bottom = 1e9f;
                    for (auto* c : items) top = std::max(top, c->getPositionY()), bottom = std::min(bottom, c->getPositionY());
                    const float step = (top - bottom) / static_cast<float>(items.size() - 1);
                    const float centre = (top + bottom) / 2.f;
                    std::sort(keep.begin(), keep.end(), [](CCNode* a, CCNode* b) { return a->getPositionY() > b->getPositionY(); });
                    float y = centre + step * static_cast<float>(keep.size() - 1) / 2.f;
                    for (auto* c : keep) { c->setPositionY(y); y -= step; }
                    auto* note = kit::card({170.f, 18.f}, 8.f, kit::rgba(22, 14, 44, .95f), kit::rgba(kit::kViolet, 1.f), .8f);
                    auto* text = kit::text("Only the host can save this level", 7.f, kit::kText, 1);
                    text->setPosition(note->getContentSize() / 2.f);
                    note->addChild(text);
                    auto* last = keep.back();
                    const auto world = menu->convertToWorldSpace(last->getPosition());
                    if (auto* parent = menu->getParent()) {
                        auto at = parent->convertToNodeSpace(world);
                        note->setPosition({at.x, at.y - last->getScaledContentSize().height / 2.f - 16.f});
                        parent->addChild(note, menu->getZOrder() + 1);
                    }
                }
                return;
            }
            if (auto* ch = node->getChildren()) for (auto* c : CCArrayExt<CCNode*>(ch)) visit(c);
        };
        visit(this);
        return true;
    }
    void onSave(CCObject* sender) {
        if (blocked()) return;
        EditorPauseLayer::onSave(sender);
    }
    void onSaveAndPlay(CCObject* sender) {
        if (blocked()) return;
        EditorPauseLayer::onSaveAndPlay(sender);
    }
    void onSaveAndExit(CCObject* sender) {
        if (blocked()) return;
        EditorPauseLayer::onSaveAndExit(sender);
    }
    void playStep2() {
        if (blocked()) return;
        EditorPauseLayer::playStep2();
    }
    void playStep3() {
        if (blocked()) return;
        EditorPauseLayer::playStep3();
    }
};
