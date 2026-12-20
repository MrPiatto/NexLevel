// Geode APIs: utils::web::WebRequest, geode::async::spawn, Mod saved values, matjson.
// Argon (GlobedGD/argon): argon::getGameAccountData (main thread), argon::startAuth, argon::clearToken.
// GD: GJAccountManager (m_accountID, m_username), GameManager::m_playerUserID.
#include "community_client.hpp"
#include "geode_compat.hpp"

#include <Geode/utils/web.hpp>
#include <argon/argon.hpp>

#include <chrono>
#include <deque>

using namespace geode::prelude;

namespace nexlevel::mod::community {

namespace {

State g_state = State::Off;
std::uint32_t g_account = 0;
std::string g_username;
std::string g_session;
bool g_dev = false;
std::deque<arc::TaskHandle<void>> g_tasks;  // keeps requests alive until they finish

constexpr std::int64_t kRefreshBefore = 2 * 86400;  // log in again when the session has < 2 days left

std::int64_t unixNow() {
    return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

void keep(arc::TaskHandle<void> task) {
    g_tasks.push_back(std::move(task));
    while (g_tasks.size() > 64) g_tasks.pop_front();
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
    auto* mod = Mod::get();
    mod->setSavedValue<std::string>("community-session", "");
    mod->setSavedValue<std::int64_t>("community-expires", 0);
}

void readProfile(matjson::Value const& p) {
    g_username = p["username"].asString().unwrapOr(g_username);
    g_dev = false;
    if (auto badges = p["badges"].asArray(); badges.isOk()) {
        for (auto const& b : badges.unwrap()) g_dev = g_dev || b.asString().unwrapOr("") == "dev";
    }
}

web::WebRequest request() {
    auto req = web::WebRequest();
    req.timeout(compat::seconds(12)).header("User-Agent", "NexLevel-mod").header("Content-Type", "application/json");
    if (!g_session.empty()) req.header("Authorization", "Bearer " + g_session);
    return req;
}

void finish(web::WebResponse& res, Callback const& cb) {
    const int status = res.code();
    matjson::Value body = matjson::Value::object();
    if (auto json = res.json(); json.isOk()) body = std::move(json).unwrap();
    if (status == 401 && !g_session.empty()) {  // session gone (expired, banned, server reset)
        clearSession();
        g_state = State::Failed;
        autoLogin();
    }
    if (cb) cb(status, body);
}

// The server checks the Argon token and gives its own session.
void loginWithToken(std::string const& token, int account, int userId, std::string const& name) {
    auto body = matjson::makeObject({{"account_id", account}, {"user_id", userId}, {"username", name}, {"argon_token", token}});
    auto req = request();
    req.bodyJSON(body);
    keep(geode::async::spawn(req.post(std::string(kServerUrl) + "/v1/auth"), [account](web::WebResponse res) {
        auto json = res.json();
        if (!res.ok() || json.isErr()) {
            log::warn("NexLevel community: login refused (HTTP {})", res.code());
            if (res.code() == 401) argon::clearToken();  // stale Argon token: a fresh one next time
            g_state = State::Failed;
            return;
        }
        const auto data = std::move(json).unwrap();
        g_session = data["session"].asString().unwrapOr("");
        if (g_session.empty() || gdAccount() != account) {  // switched GD account meanwhile
            g_state = State::Failed;
            return;
        }
        g_account = static_cast<std::uint32_t>(account);
        readProfile(data["profile"]);
        saveSession(unixNow() + data["expires_in"].asInt().unwrapOr(0));
        g_state = State::LoggedIn;
        log::info("NexLevel community: logged in as {}", g_username);
    }));
}

} // namespace

State state() { return g_state; }
std::uint32_t accountId() { return g_state == State::LoggedIn ? g_account : 0; }
std::string username() { return g_username; }
bool isDev() { return g_state == State::LoggedIn && g_dev; }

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
        get("/v1/me", [](int status, matjson::Value const& body) {
            if (status == 200) readProfile(body);
        });
        return;
    }

    // First time (or new account / old session): Argon checks the GD account, in the background.
    clearSession();
    g_state = State::Working;
    auto* am = GJAccountManager::sharedState();
    const std::string name = am ? std::string(am->m_username) : "";
    const int userId = GameManager::sharedState()->m_playerUserID.value();
    keep(geode::async::spawn(argon::startAuth(argon::getGameAccountData()), [account, userId, name](Result<std::string> res) {
        if (res.isErr()) {
            log::warn("NexLevel community: GD account check failed: {}", res.unwrapErr());
            g_state = State::Failed;
            return;
        }
        loginWithToken(res.unwrap(), account, userId, name);
    }));
}

void get(std::string const& path, Callback cb) {
    if (std::string(kServerUrl).empty()) {
        if (cb) cb(0, matjson::Value::object());
        return;
    }
    keep(geode::async::spawn(request().get(std::string(kServerUrl) + path), [cb](web::WebResponse res) { finish(res, cb); }));
}

void send(std::string const& method, std::string const& path, matjson::Value const& body, Callback cb) {
    if (std::string(kServerUrl).empty()) {
        if (cb) cb(0, matjson::Value::object());
        return;
    }
    auto req = request();
    req.bodyJSON(body);
    keep(geode::async::spawn(req.send(method, std::string(kServerUrl) + path), [cb](web::WebResponse res) { finish(res, cb); }));
}

} // namespace nexlevel::mod::community
