#pragma once
// The NexLevel menu: one modern panel with tabs (Room / Players / Network / Settings).
// Opened from the editor pause menu. Structure is rebuilt only when it changes (role, players,
// tab); live values (pings, gauge, chart, uptime) update in place twice per second.
#include <Geode/Geode.hpp>
#include <Geode/ui/Popup.hpp>
#include <Geode/ui/TextInput.hpp>

#include "session_manager.hpp"
#include "ui_kit.hpp"

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace nexlevel::mod {

class NexMenu : public geode::Popup {
public:
    // Editor: Room, Players, Chat, History, Network, Settings.
    // Main menu: Room ("Rooms"), Recruit, Forum, Showcase, Profile, Settings (the community server).
    enum class Tab { Room, Players, Chat, History, Network, Settings, Recruit, Forum, Showcase, Profile, Friends };
    // fromEditor = false: opened from the main menu. Hosting/joining needs the level's editor, so the
    // Room tab explains that instead of showing Host/Join (an open room is still shown and managed).
    static NexMenu* create(bool fromEditor = true);
    // Shows a tab (the chat tab also puts the cursor in the message box).
    void openTab(Tab tab);
    // Keeps the fitted size after GD's opening animation (see m_fitScale).
    void show() override;
    // Esc closes the menu (GD's own close button is hidden, which also turned Esc off).
    void keyBackClicked() override;
    void keyDown(cocos2d::enumKeyCodes key, double timestamp) override;

protected:
    bool init() override;
    float m_fitScale = 1.f;  // < 1 on narrow screens, so the menu and the Creators column fit
    void buildTab();
    void refresh(float);
    void updateLive();
    std::string structure() const;

    // placement helpers (coordinates from the panel's bottom-left)
    template <class T>
    T* add(T* node, float x, float y) {
        m_mainLayer->addChildAtPosition(node, geode::Anchor::BottomLeft, {x, y});
        m_dynamic.push_back(node);
        return node;
    }
    template <class T>
    T* addButton(T* node, float x, float y) {
        m_buttonMenu->addChildAtPosition(node, geode::Anchor::BottomLeft, {x, y});
        m_dynamic.push_back(node);
        return node;
    }
    cocos2d::CCLabelTTF* addText(const std::string& s, float size, float x, float y, cocos2d::ccColor3B c = kit::kText,
                                 int weight = 0, cocos2d::CCPoint anchor = {0.f, .5f});

    void buildRoom();
    void buildPlayers();
    void buildNetwork();
    void buildSettings();
    void buildChat();
    // Chat messages only: redrawn when new ones arrive, without touching the message box
    // (rebuilding it would drop the cursor while the player is typing).
    void buildChatLines();
    std::vector<cocos2d::CCNode*> m_chatLines;
    std::size_t m_chatShown = 0;
    void buildHistory();
    void onBans(cocos2d::CCObject*);
    void onReportBug(cocos2d::CCObject*);
    void onOpenRestore(cocos2d::CCObject* sender);
    std::vector<SessionManager::RestorePoint> m_restorePoints;  // behind the History tab's Open buttons
    void onExit() override;

    void onTab(cocos2d::CCObject* sender);
    void onClose2(cocos2d::CCObject*);
    void onHost(cocos2d::CCObject*);
    void onJoin(cocos2d::CCObject*);
    void onPaste(cocos2d::CCObject*);
    void onCopy(cocos2d::CCObject*);
    void onCopyLink(cocos2d::CCObject*);
    void onLeave(cocos2d::CCObject*);
    void onKick(cocos2d::CCObject* sender);
    void onManage(cocos2d::CCObject* sender);
    void onFollow(cocos2d::CCObject* sender);
    void onCopyCredits(cocos2d::CCObject*);
    void onLookHere(cocos2d::CCObject*);
    void onJoinPublic(cocos2d::CCObject* sender);
    void onRefreshRooms(cocos2d::CCObject*);
    void onTogglePublic(cocos2d::CCObject*);
    void onSetVisibility(cocos2d::CCObject* sender);  // tag: SessionManager::Visibility
    // Players / Chat / History when not in a room: what the tab is for (+ Host in the editor).
    void buildEmptyRoomState(const char* icon, const char* title, const char* text);
    void onToggleLock(cocos2d::CCObject*);
    void onMaxPlayers(cocos2d::CCObject* sender);
    void onProfile(cocos2d::CCObject* sender);
    void onToggleIp(cocos2d::CCObject*);
    void onToggleSetting(cocos2d::CCObject* sender);
    void onSettingsPage(cocos2d::CCObject* sender);  // general, hotkeys, notifications
    void onChangeKey(cocos2d::CCObject* sender);
    void onNoticeSettings(cocos2d::CCObject*);
    int m_settingsPage = 0;
    void onSaveRelay(cocos2d::CCObject*);
    void onSendChat(cocos2d::CCObject*);
    void onGoTo(cocos2d::CCObject* sender);
    void onToggleViewOnly(cocos2d::CCObject* sender);
    void onToggleSpectator(cocos2d::CCObject* sender);
    void onTimelapseVideo(cocos2d::CCObject*);
    void onTimelapse(cocos2d::CCObject*);

    // ---- community (main menu; nexmenu_community.cpp) ----
    void buildCommunityHeader();
    void buildRecruit();
    void buildForum();
    void buildShowcase();
    void buildProfile();
    bool communityGate(const char* what);  // false (and a hint) when not logged in
    void onCommunityFilter(cocos2d::CCObject* sender);
    void onCommunityRetry(cocos2d::CCObject*);
    void onRecruitApply(cocos2d::CCObject* sender);
    void onRecruitManage(cocos2d::CCObject* sender);
    void showDiscordOnce();
    void onNewRequest(cocos2d::CCObject*);
    void onShop(cocos2d::CCObject*);
    void onCoins(cocos2d::CCObject*);
    void onAppeal(cocos2d::CCObject*);
    void onForumOpen(cocos2d::CCObject* sender);
    void onForumLike(cocos2d::CCObject* sender);
    void onForumSort(cocos2d::CCObject* sender);
    int m_forumSort = 0;       // 0 newest, 1 most liked
    void onForumSearch(cocos2d::CCObject*);
    void onNewPost(cocos2d::CCObject*);
    void onShowcaseLike(cocos2d::CCObject* sender);
    void onShowcaseOpen(cocos2d::CCObject* sender);
    void onShowWork(cocos2d::CCObject*);
    void onEditProfile(cocos2d::CCObject*);
    void onSupport(cocos2d::CCObject*);
    void onNotifications(cocos2d::CCObject*);         // the bell
    void onAdminNotice(cocos2d::CCObject*);
    void onOpenProfileTab(cocos2d::CCObject*);
    void onCommunityHelp(cocos2d::CCObject* sender);
    void onRules(cocos2d::CCObject*);
    void onOpenAuthor(cocos2d::CCObject* sender);  // someone's profile from Recruit / Showcase
    // Friends tab: search people, GD friends, requests, invites, chats
    void buildFriends();
    void pollFriends();
    void onPeopleSearch(cocos2d::CCObject*);
    void onImportGdFriends(cocos2d::CCObject*);
    void onFriendProfile(cocos2d::CCObject* sender);
    void onFriendButton(cocos2d::CCObject* sender);  // tag: entry * 10 + action
    void onFriendsView(cocos2d::CCObject* sender);   // friends, requests, teams
    void onNewTeam(cocos2d::CCObject*);
    void onInviteFriends(cocos2d::CCObject*);         // a room's friends invite list
    void buildChats();                                // every chat, private and team
    void onOpenChat(cocos2d::CCObject* sender);
    void onFindChat(cocos2d::CCObject*);
    std::string m_chatQuery;
    int m_friendsView = -1;                           // chats, friends, requests, teams (-1: not chosen yet)
    std::string m_peopleQuery;
    geode::TextInput* m_peopleInput = nullptr;
    void maybeShowCommunityIntro();                    // old menu -> new menu, then the tour, the first time
    int m_recruitRole = 0;     // 0 all, 1 decorator, 2 layout, 3 playtester
    int m_forumCategory = 0;   // 0 all, 1 help, 2 feedback, 3 showoff, 4 offtopic
    int m_showcaseSort = 0;    // 0 new, 1 top this week, 2 made with NexLevel
    std::string m_forumQuery;
    geode::TextInput* m_searchInput = nullptr;


    Tab m_tab = Tab::Room;
    bool m_fromEditor = true;
    std::vector<cocos2d::CCNode*> m_dynamic;
    std::string m_structure;
    bool m_showIp = false;

    // header
    cocos2d::CCLabelTTF* m_status = nullptr;
    cocos2d::CCDrawNode* m_statusDot = nullptr;

    // live widgets of the current tab (null when not shown)
    geode::TextInput* m_codeInput = nullptr;
    geode::TextInput* m_relayInput = nullptr;
    geode::TextInput* m_chatInput = nullptr;
    geode::TextInput* m_roomNameInput = nullptr;
    cocos2d::CCLabelTTF* m_communityText = nullptr;  // main menu: downloads / online / rooms
    std::vector<SessionManager::PublicRoomEntry> m_shownRooms;  // rooms behind the list's Join / Ask buttons
    cocos2d::CCLabelTTF* m_codeText = nullptr;
    cocos2d::CCLabelTTF* m_onlineText = nullptr;
    cocos2d::CCLabelTTF* m_statPlayers = nullptr;
    cocos2d::CCLabelTTF* m_statObjects = nullptr;
    cocos2d::CCLabelTTF* m_statUptime = nullptr;
    struct PingRow {
        std::uint16_t peer;
        cocos2d::CCLabelTTF* label;
        kit::Meter* meter;
    };
    std::vector<PingRow> m_pingRows;
    kit::Gauge* m_gauge = nullptr;
    kit::Chart* m_chart = nullptr;
    cocos2d::CCLabelTTF* m_qualityText = nullptr;
    cocos2d::CCLabelTTF* m_tilePing = nullptr;
    cocos2d::CCLabelTTF* m_tileAvg = nullptr;
    cocos2d::CCLabelTTF* m_tileJitter = nullptr;
    cocos2d::CCLabelTTF* m_tileLoss = nullptr;
    cocos2d::CCLabelTTF* m_viaText = nullptr;
    cocos2d::CCLabelTTF* m_ipText = nullptr;
    cocos2d::CCLabelTTF* m_portText = nullptr;
};

// A new hotkey is being picked: the hotkeys themselves do nothing meanwhile.
bool pickingKey();

} // namespace nexlevel::mod
