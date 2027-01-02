// Geode APIs: utils::web::WebRequest, geode::async::spawn, Mod saved values, matjson.
// Argon (GlobedGD/argon): argon::getGameAccountData (main thread), argon::startAuth, argon::clearToken.
// GD: GJAccountManager (m_accountID, m_username), GameManager::m_playerUserID.
#include "quick_popup.hpp"
#include "community_client.hpp"
#include "crash_report.hpp"
#include "geode_compat.hpp"
#include "session_manager.hpp"
#include "toast.hpp"

#include <nexlevel/core/relay/build_key.hpp>

#include <Geode/utils/web.hpp>
#include <argon.hpp>

#include <algorithm>
#include <chrono>
#include <deque>
#include <map>
#include <optional>
#include <set>
#include <utility>
#include <vector>

using namespace geode::prelude;

namespace nexlevel::mod { void showCommunityRules(); }  // nexmenu_community.cpp

namespace nexlevel::mod::community {

namespace {

State g_state = State::Off;
std::uint32_t g_account = 0;
std::string g_username;
std::string g_session;
bool g_dev = false;
std::deque<arc::TaskHandle<void>> g_tasks;  // keeps requests alive until they finish
matjson::Value g_me;                         // the player's profile (null when not logged in)
int g_version = 0;
int g_placed = 0;                            // objects placed in rooms, not sent yet
Inbox g_inbox;
std::set<std::int64_t> g_seenInvites;
std::map<std::int64_t, std::int64_t> g_seenMessage;  // account -> newest message id already announced
std::int64_t g_openChat = 0;
bool g_inboxFirst = true;
std::string g_lastPresence;
int g_presenceTicks = 0;

constexpr std::int64_t kRefreshBefore = 2 * 86400;  // log in again when the session has < 2 days left

std::int64_t unixNow() {
    return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

void keep(arc::TaskHandle<void> task) {
    g_tasks.push_back(std::move(task));
    while (g_tasks.size() > 256) g_tasks.pop_front();  // dropping a handle cancels its request: keep plenty
}

int gdAccount() {
    auto* am = GJAccountManager::sharedState();
    return am ? am->m_accountID : 0;
}

void saveSession(std::int64_t expires) {
    auto* mod = Mod::get();
    mod->setSavedValue<std::string>("community-session", g_session);
    mod->setSavedValue<std::int64_t>("community-account", g_account);
    mod->setSavedValue<std::int64_t>("community-expires", expires);
}

void clearSession() {
    g_session.clear();
    g_dev = false;
    g_me = matjson::Value();
    ++g_version;
    auto* mod = Mod::get();
    mod->setSavedValue<std::string>("community-session", "");
    mod->setSavedValue<std::int64_t>("community-expires", 0);
}

void readProfile(matjson::Value const& p) {
    g_me = p;
    ++g_version;
    g_username = p["username"].asString().unwrapOr(g_username);
    g_dev = false;
    if (auto badges = p["badges"].asArray(); badges.isOk()) {
        for (auto const& b : badges.unwrap()) g_dev = g_dev || b.asString().unwrapOr("") == "dev";
    }
}

web::WebRequest request() {
    auto req = web::WebRequest();
    req.timeout(compat::seconds(12)).header("User-Agent", "NexLevel-mod/" + Mod::get()->getVersion().toVString()).header("Content-Type", "application/json");
    if (!g_session.empty()) req.header("Authorization", "Bearer " + g_session);
    return req;
}

// Requests refused because the session ended (staff sessions are short): sent again once logged in.
struct Waiting {
    std::function<void()> again;
    Callback cb;
};
std::vector<Waiting> g_waiting;
void settle(bool loggedIn) {
    for (auto& w : std::exchange(g_waiting, {})) {
        if (loggedIn) w.again();
        else if (w.cb) w.cb(401, matjson::makeObject({{"error", "Couldn't check your account, try again"}}));
    }
}

// used: the session it was sent with. again: sends it once more (null when this was the second time).
void finish(web::WebResponse& res, Callback const& cb, std::string const& used, std::function<void()> again) {
    const int status = res.code();
    matjson::Value body = matjson::Value::object();
    if (auto json = res.json(); json.isOk()) body = std::move(json).unwrap();
    if (status == 401 && !used.empty()) {  // session gone (expired, too old for the staff panel, server reset)
        if (g_session == used) {
            clearSession();
            g_state = State::Failed;
            autoLogin();
        }
        if (again && g_state == State::LoggedIn) return again();
        if (again && g_state == State::Working) {
            g_waiting.push_back({std::move(again), cb});
            return;
        }
    }
    if (status == 403 && body["code"].asString().unwrapOr("") == "rules") showCommunityRules();  // to accept before posting
    if (cb) cb(status, body);
}

// The server checks the Argon token and gives its own session. nonce, proof: this is an official build.
void sendLogin(std::string const& token, int account, int userId, std::string const& name, std::string const& nonce, std::string const& proof) {
    auto body = matjson::makeObject({{"account_id", account}, {"user_id", userId}, {"username", name}, {"argon_token", token},
                                     {"nonce", nonce}, {"proof", proof}});
    auto req = request();
    req.bodyJSON(body);
    keep(geode::async::spawn(req.post(std::string(kServerUrl) + "/v1/auth"), [account](web::WebResponse res) {
        auto json = res.json();
        if (!res.ok() || json.isErr()) {
            log::warn("NexLevel community: login refused (HTTP {})", res.code());
            if (json.isOk()) {  // not an official build: say so, once per game start
                const auto said = json.unwrap();
                const auto code = said["code"].asString().unwrapOr("");
                static bool told = false;
                if ((code == "update" || code == "denied") && !std::exchange(told, true)) {
                    toast(code == "denied" ? "Access denied" : "NexLevel", said["error"].asString().unwrapOr(""), ToastKind::Error);
                }
            }
            if (res.code() == 401) argon::clearToken();  // stale Argon token: a fresh one next time
            g_state = State::Failed;
            ++g_version;
            settle(false);
            return;
        }
        const auto data = std::move(json).unwrap();
        g_session = data["session"].asString().unwrapOr("");
        if (g_session.empty() || gdAccount() != account) {  // switched GD account meanwhile
            g_state = State::Failed;
            ++g_version;
            settle(false);
            return;
        }
        g_account = static_cast<std::uint32_t>(account);
        readProfile(data["profile"]);
        saveSession(unixNow() + data["expires_in"].asInt().unwrapOr(0));
        g_state = State::LoggedIn;
        ++g_version;
        log::info("NexLevel community: logged in as {}", g_username);
        settle(true);
    }));
}

// First the server's question, answered with this build's key; then the login.
void loginWithToken(std::string const& token, int account, int userId, std::string const& name) {
    auto req = request();
    keep(geode::async::spawn(req.get(std::string(kServerUrl) + "/v1/challenge"), [token, account, userId, name](web::WebResponse res) {
        std::string nonce;
        if (auto json = res.json(); res.ok() && json.isOk()) nonce = json.unwrap()["nonce"].asString().unwrapOr("");
        sendLogin(token, account, userId, name, nonce, relay::proveLogin(nonce, std::to_string(account) + ":" + token));
    }));
}

} // namespace

State state() { return g_state; }
matjson::Value const& me() { return g_me; }
int dataVersion() { return g_version; }
std::string authorization() { return g_session.empty() ? std::string() : "Bearer " + g_session; }
void bump() { ++g_version; }
void countPlacedObject() { ++g_placed; }

void refreshMe() {
    if (g_state != State::LoggedIn) return;
    get("/v1/me", [](int status, matjson::Value const& body) {
        if (status == 200) readProfile(body);
    });
}
std::uint32_t accountId() { return g_state == State::LoggedIn ? g_account : 0; }
std::string username() { return g_username; }
bool isDev() { return g_state == State::LoggedIn && g_dev; }
bool isStaff() { return isDev() || (g_state == State::LoggedIn && !me()["staff"]["role"].asString().unwrapOr("").empty()); }

std::string stateText() {
    switch (g_state) {
        case State::Off: return "Community coming soon";
        case State::NoGdAccount: return "Log in to Geometry Dash to post";
        case State::Working: return "Logging in...";
        case State::LoggedIn: return "GD verified";
        case State::Failed: return "Couldn't log in - retrying later";
    }
    return "";
}

void forget() {
    clearSession();
    g_account = 0;
    g_username.clear();
    argon::clearToken();
    g_state = State::NoGdAccount;
}

void autoLogin() {
    if (std::string(kServerUrl).empty()) {
        g_state = State::Off;
        return;
    }
    if (g_state == State::Working) return;
    const int account = gdAccount();
    if (account <= 0) {  // not logged in to GD: nothing to verify
        if (g_account != 0) forget();
        if (g_state != State::NoGdAccount) ++g_version;
        g_state = State::NoGdAccount;
        return;
    }
    if (g_state == State::LoggedIn && g_account == static_cast<std::uint32_t>(account)) return;

    // A saved session for this same account, not about to run out: use it (no Argon round trip).
    auto* mod = Mod::get();
    const auto savedAccount = mod->getSavedValue<std::int64_t>("community-account", 0);
    const auto expires = mod->getSavedValue<std::int64_t>("community-expires", 0);
    const auto saved = mod->getSavedValue<std::string>("community-session", "");
    if (!saved.empty() && savedAccount == account && expires - unixNow() > kRefreshBefore) {
        g_session = saved;
        g_account = static_cast<std::uint32_t>(account);
        g_state = State::LoggedIn;
        ++g_version;
        get("/v1/me", [](int status, matjson::Value const& body) {
            if (status == 200) readProfile(body);
        });
        return;
    }

    // First time (or new account / old session): Argon checks the GD account, in the background.
    clearSession();
    g_state = State::Working;
    ++g_version;
    auto* am = GJAccountManager::sharedState();
    const std::string name = am ? std::string(am->m_username) : "";
    const int userId = GameManager::sharedState()->m_playerUserID.value();
    argon::overrideAccount(argon::getGameAccountData());  // read here, on the main thread
    keep(geode::async::spawn(argon::startAuth(), [account, userId, name](Result<std::string> res) {
        if (res.isErr()) {
            log::warn("NexLevel community: GD account check failed: {}", res.unwrapErr());
            g_state = State::Failed;
            ++g_version;
            settle(false);
            return;
        }
        loginWithToken(res.unwrap(), account, userId, name);
    }));
}

// ---------------------------------------------------------------- background
namespace {

class Poller : public cocos2d::CCObject {
public:
    void tick(float) {
        if (std::string(kServerUrl).empty()) return;
        // System notice from Forg3 Studios: each one is shown once.
        get("/v1/notice", [](int status, matjson::Value const& body) {
            if (status != 200 || !body["notice"].isObject()) return;
            const auto& n = body["notice"];
            const std::int64_t id = n["id"].asInt().unwrapOr(0);
            if (id <= 0 || id == Mod::get()->getSavedValue<std::int64_t>("seen-notice", 0)) return;
            Mod::get()->setSavedValue<std::int64_t>("seen-notice", id);
            toast("NexLevel", n["text"].asString().unwrapOr(""), ToastKind::Warning);
        });
        if (g_state != State::LoggedIn) return;
        notifications();
        activity();
    }

    // Every 12 s: invites + messages; your status for friends when it changes (or every minute).
    void fast(float) {
        rememberDoing(SessionManager::get()->inSession() ? "in a room" : PlayLayer::get() ? "playing a level" : LevelEditorLayer::get() ? "in the editor" : "in the main menu");
        if (std::string(kServerUrl).empty() || g_state != State::LoggedIn) return;
        auto* sm = SessionManager::get();
        std::string status = "menu", level, code;
        if (sm->inSession()) {
            status = "room";
            if (auto c = sm->roomCode()) code = *c;
        } else if (PlayLayer::get()) {
            status = "playing";
        } else if (LevelEditorLayer::get()) {
            status = "editor";
        }
        if (auto* lel = LevelEditorLayer::get(); lel && lel->m_level) level = std::string(lel->m_level->m_levelName);
        const std::string key = status + "|" + level + "|" + code;
        if (key != g_lastPresence || ++g_presenceTicks >= 5) {
            g_lastPresence = key;
            g_presenceTicks = 0;
            send("POST", "/v1/me/presence", matjson::makeObject({{"status", status}, {"level", level}, {"code", code}}), nullptr);
        }
        refreshInbox();
    }

private:
    Role m_lastRole = Role::None;
    bool m_collabCounted = false;

    // New notifications since the last one seen (the first time: just how many are unread).
    void notifications() {
        const auto after = Mod::get()->getSavedValue<std::int64_t>("seen-notification", 0);
        get("/v1/notifications?after=" + std::to_string(after), [after](int status, matjson::Value const& body) {
            if (status != 200) return;
            auto list = body["notifications"].asArray();
            if (list.isErr()) return;
            std::int64_t newest = after;
            std::vector<matjson::Value> fresh;
            for (auto const& n : list.unwrap()) {
                newest = std::max<std::int64_t>(newest, n["id"].asInt().unwrapOr(0));
                if (n["read"].asInt().unwrapOr(0) == 0) fresh.push_back(n);  // read in the bell already: no card
            }
            if (newest == after) return;
            Mod::get()->setSavedValue<std::int64_t>("seen-notification", newest);
            if (after == 0) {  // first run on this PC: no flood of old ones
                const std::int64_t unread = body["unread"].asInt().unwrapOr(0);
                if (unread > 0) toast("NexLevel community", std::to_string(unread) + " unread notification(s)", ToastKind::Info);
                return;
            }
            // Newest first from the server: show at most 3, oldest of them first.
            const std::size_t n = std::min<std::size_t>(fresh.size(), 3);
            for (std::size_t i = n; i-- > 0;) showNotice(fresh[i]);
            if (fresh.size() > 3) toast("Notifications", "+" + std::to_string(fresh.size() - 3) + " more - see the bell in NexLevel", ToastKind::Info);
        });
    }

    // Profile stats: rooms hosted, rooms joined (collabs), objects placed in rooms.
    void activity() {
        auto* sm = SessionManager::get();
        const auto role = sm->role();
        if (role == Role::Host && m_lastRole != Role::Host) {
            send("POST", "/v1/me/activity", matjson::makeObject({{"kind", "room_hosted"}}), nullptr);
        }
        if (role == Role::Client && sm->inSession() && !m_collabCounted) {
            m_collabCounted = true;
            send("POST", "/v1/me/activity", matjson::makeObject({{"kind", "collab"}}), nullptr);
        }
        if (role != Role::Client) m_collabCounted = false;
        m_lastRole = role;
        if (g_placed > 0) {
            send("POST", "/v1/me/activity", matjson::makeObject({{"kind", "objects"}, {"count", g_placed}}), nullptr);
            g_placed = 0;
        }
    }
};

} // namespace

void startBackground() {
    static Poller* poller = nullptr;
    if (poller) return;
    poller = new Poller();  // lives for the whole game
    auto* scheduler = cocos2d::CCDirector::sharedDirector()->getScheduler();
    scheduler->scheduleSelector(schedule_selector(Poller::tick), poller, 90.f, false);
    scheduler->scheduleSelector(schedule_selector(Poller::fast), poller, 12.f, false);
    poller->tick(0.f);
}

Inbox const& inbox() { return g_inbox; }
void clearUnreadNotifications() {
    g_inbox.notifications = 0;
    ++g_version;
}
void setOpenChat(std::int64_t account) { g_openChat = account; }
void dismissInvite(std::int64_t id) {
    std::erase_if(g_inbox.invites, [id](matjson::Value const& v) { return v["id"].asInt().unwrapOr(0) == id; });
    send("DELETE", "/v1/invites/" + std::to_string(id), matjson::Value::object(), nullptr);
    ++g_version;
}

bool joinFriendRoom(std::string const& code) {
    if (LevelEditorLayer::get() || PlayLayer::get()) {
        toast("Join from the main menu", "Leave this level first, then open NexLevel > Friends", ToastKind::Info);
        return false;
    }
    std::string error;
    if (!SessionManager::get()->joinFromMenu(code, &error)) {
        toast("Couldn't join", error, ToastKind::Error);
        return false;
    }
    return true;
}

namespace {
void announceInvite(matjson::Value const& inv) {
    const auto id = inv["id"].asInt().unwrapOr(0);
    const std::string code = inv["code"].asString().unwrapOr("");
    showInviteNotice(inv, [id, code] {
        if (joinFriendRoom(code)) dismissInvite(id);
    });
}
} // namespace

void refreshInbox() {
    if (g_state != State::LoggedIn) return;
    get("/v1/inbox", [](int status, matjson::Value const& body) {
        if (status != 200) return;
        Inbox box;
        if (auto list = body["invites"].asArray(); list.isOk()) box.invites = list.unwrap();
        if (auto list = body["unread"].asArray(); list.isOk()) box.unread = list.unwrap();
        if (auto list = body["teams"].asArray(); list.isOk()) box.teams = list.unwrap();
        box.teamInvites = static_cast<int>(body["team_invites"].asInt().unwrapOr(0));
        box.notifications = static_cast<int>(body["notifications"].asInt().unwrapOr(0));
        box.friendRequests = static_cast<int>(body["friend_requests"].asInt().unwrapOr(0));
        const bool first = g_inboxFirst;
        g_inboxFirst = false;
        for (auto const& inv : box.invites) {
            const auto id = inv["id"].asInt().unwrapOr(0);
            if (g_seenInvites.insert(id).second && !first) announceInvite(inv);
        }
        for (auto const& u : box.unread) {
            const auto who = u["account_id"].asInt().unwrapOr(0);
            const auto last = u["last"].asInt().unwrapOr(0);
            auto& seen = g_seenMessage[who];
            if (last > seen) {
                if (who != g_openChat && !first) {
                    const auto n = u["n"].asInt().unwrapOr(1);
                    showMessageNotice(u, n);
                }
                seen = last;
            }
        }
        for (auto const& t : box.teams) {
            const auto id = -t["id"].asInt().unwrapOr(0);  // teams share the map with accounts, as negative numbers
            const auto last = t["last_id"].asInt().unwrapOr(0);
            auto& seen = g_seenMessage[id];
            if (last > seen) {
                if (id != g_openChat && !first) showTeamNotice(t);
                seen = last;
            }
        }
        if (first && !box.unread.empty()) toast("Private messages", std::to_string(box.unread.size()) + " chat(s) with new messages", ToastKind::Chat);
        g_inbox = std::move(box);
        // Redraw only when something changed (a redraw would take the cursor out of a text box).
        static std::string shown;
        std::string now = body.dump(matjson::NO_INDENTATION);
        if (now != shown) {
            shown = std::move(now);
            ++g_version;
        }
    });
}

namespace {
void transmit(std::string const& method, std::string const& path, std::optional<matjson::Value> const& body, Callback const& cb, bool first) {
    if (std::string(kServerUrl).empty()) {
        if (cb) cb(0, matjson::Value::object());
        return;
    }
    auto req = request();
    if (body) req.bodyJSON(*body);
    std::function<void()> again;
    if (first) again = [method, path, body, cb] { transmit(method, path, body, cb, false); };
    keep(geode::async::spawn(req.send(method, std::string(kServerUrl) + path),
                             [cb, used = g_session, again](web::WebResponse res) { finish(res, cb, used, again); }));
}
} // namespace

void get(std::string const& path, Callback cb) { transmit("GET", path, std::nullopt, cb, true); }
void send(std::string const& method, std::string const& path, matjson::Value const& body, Callback cb) { transmit(method, path, body, cb, true); }

} // namespace nexlevel::mod::community
