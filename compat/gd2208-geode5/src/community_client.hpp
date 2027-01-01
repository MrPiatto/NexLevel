#pragma once
// The NexLevel community server (profiles, Recruit, Showcase, Forum): automatic login with the
// player's Geometry Dash account, checked with Argon. No button: as soon as the player is logged in
// to GD, NexLevel logs in too, and keeps the session (30 days) in its own saved data.
#include <Geode/Geode.hpp>

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace nexlevel::mod::community {

// Address of the community server. Empty: community features stay off (server not online yet).
inline constexpr const char* kServerUrl = "https://community.forg3studios.online";
// "Buy us a coffee" page (Ko-fi). Empty: the Support popup says it's coming soon.
inline constexpr const char* kSupportUrl = "";

enum class State {
    Off,          // no server address yet
    NoGdAccount,  // not logged in to Geometry Dash: community is read-only
    Working,      // checking the account (a few seconds, the first time)
    LoggedIn,
    Failed,       // couldn't verify; tried again next time the main menu opens
};

State state();
std::string stateText();          // short text for the menu ("Logging in...", "Log in to GD to post"...)
std::uint32_t accountId();        // 0 when not logged in
std::string username();
bool isDev();                     // the developer star (given by the server, never by the mod)

bool isStaff();                   // the owner, or someone the owner made staff (the server checks every action)

// Silent: call it whenever the main menu shows. Does nothing if already logged in with the same
// GD account; logs in again if the account changed or the session ran out.
void autoLogin();
// After the player logs out of / switches GD account.
void forget();

// The logged-in player's profile as the server last sent it (null when not logged in).
matjson::Value const& me();
void refreshMe();
// Goes up whenever community data changes (login, lists loaded...): the menu redraws on change.
int dataVersion();
// "Bearer <session>" while logged in, otherwise empty (for picture downloads).
std::string authorization();
void bump();

// Background (every 90 s, from the first main menu on): system notices from Forg3 Studios
// ("server restart in 10 minutes") and the player's notifications, shown as toasts; profile stats.
void startBackground();
// Editor: an object placed while in a room (profile "objects placed", sent in batches).
void countPlacedObject();

// Friends: room invites and unread private messages (checked every 12 s while logged in; your
// status - menu / editor / in a room - is shared with friends at the same time).
struct Inbox {
    std::vector<matjson::Value> invites;  // {id, account_id, username, avatar, code, level}
    std::vector<matjson::Value> unread;   // {account_id, username, avatar, n, last}
    std::vector<matjson::Value> teams;    // teams with new messages: {id, name, unread, last, last_id}
    int friendRequests = 0;
    int teamInvites = 0;
    int notifications = 0;                // not read yet (the bell)
};
Inbox const& inbox();
void refreshInbox();
void clearUnreadNotifications();  // the bell's number, right away
// A round picture of the player with this GD account: their NexLevel one (it appears as soon as it is
// loaded), or the first letter of the name.
cocos2d::CCNode* accountAvatar(std::int64_t account, std::string const& name, cocos2d::ccColor3B color, float radius);
// The same when only the GD name is known (public rooms).
cocos2d::CCNode* nameAvatar(std::string const& name, cocos2d::ccColor3B color, float radius);
// A picture on the community server, round; null while it downloads (ask again).
cocos2d::CCTexture2D* roundPictureById(std::int64_t id);
// A picture file (PNG, JPEG) cut to a circle with a soft edge; null if it can't be read.
cocos2d::CCTexture2D* roundTexture(std::vector<std::uint8_t> const& bytes, cocos2d::CCImage::EImageFormat format);
// The colour this player bought for their mouse pointer, once their profile is known.
std::optional<cocos2d::ccColor3B> pointerColor(std::int64_t account);
void openPlayer(std::int64_t account);  // NexLevel profile; GD's own page if they don't have one
// Cards for what comes from the server (nexmenu_community.cpp: they need the pictures and the chats).
void showNotice(matjson::Value const& notification);
void showMessageNotice(matjson::Value const& from, std::int64_t messages);
void showTeamNotice(matjson::Value const& team);
void showInviteNotice(matjson::Value const& invite, std::function<void()> join);
void dismissInvite(std::int64_t id);
// Joins a friend's room from the main menu (false + a message when not possible right now).
bool joinFriendRoom(std::string const& code);
// The private chat with this account is open (a team: -its ID, 0: none): its messages don't make toasts.
void setOpenChat(std::int64_t account);

// Requests to the server, with the session when there is one. On 401 the session is dropped and
// an automatic login starts again. status 0 = no answer.
using Callback = std::function<void(int status, matjson::Value const& body)>;
void get(std::string const& path, Callback cb);
void send(std::string const& method, std::string const& path, matjson::Value const& body, Callback cb);

} // namespace nexlevel::mod::community
