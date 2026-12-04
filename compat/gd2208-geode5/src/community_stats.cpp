#include "community_stats.hpp"
#include "geode_compat.hpp"

#include "relay_directory.hpp"

#include <Geode/Geode.hpp>
#include <Geode/utils/web.hpp>

#include <nexlevel/core/relay/protocol.hpp>

#include <chrono>
#include <random>
#include <thread>

using namespace geode::prelude;

namespace nexlevel::mod {

namespace {

CommunityStats g_stats;
bool g_heartbeatOnline = false;
std::optional<bool> g_reachable;  // last heartbeat answered (main thread only)  // the relay answered a heartbeat: `online` is games with the mod open
int g_githubDownloads = -1;
int g_indexDownloads = -1;
std::chrono::steady_clock::time_point g_lastRefresh{};
bool g_refreshedOnce = false;
arc::TaskHandle<void> g_github;
arc::TaskHandle<void> g_index;

void updateDownloads() {
    if (g_githubDownloads < 0 && g_indexDownloads < 0) return;
    g_stats.downloads = std::max(0, g_githubDownloads) + std::max(0, g_indexDownloads);
}

} // namespace

const CommunityStats& communityStats() { return g_stats; }

void refreshCommunityStats() {
    const auto now = std::chrono::steady_clock::now();
    if (g_refreshedOnce && now - g_lastRefresh < std::chrono::minutes(1)) return;
    g_refreshedOnce = true;
    g_lastRefresh = now;

    // Downloads of the official .geode on GitHub (every release).
    g_github = geode::async::spawn(
        web::WebRequest().timeout(nexlevel::mod::compat::seconds(10)).header("User-Agent", "NexLevel-mod")
            .get("https://api.github.com/repos/MrPiatto/NexLevel/releases?per_page=100"),
        [](web::WebResponse res) {
            if (!res.ok()) return;
            auto json = res.json();
            if (json.isErr()) return;
            const matjson::Value releases = std::move(json).unwrap();
            auto list = releases.asArray();
            if (list.isErr()) return;
            int total = 0;
            for (const auto& r : list.unwrap()) {
                auto assets = r["assets"].asArray();
                if (assets.isErr()) continue;
                for (const auto& a : assets.unwrap()) {
                    if (const auto n = a["name"].asString().unwrapOr(""); n == "forg3studios.nexlevel.geode" || n == "forg3studios.nexlevel-2.2091.geode") {
                        total += static_cast<int>(a["download_count"].asInt().unwrapOr(0));
                    }
                }
            }
            g_githubDownloads = total;
            updateDownloads();
        });
    // Downloads through the Geode index (once the mod is listed there).
    g_index = geode::async::spawn(
        web::WebRequest().timeout(nexlevel::mod::compat::seconds(10)).get("https://api.geode-sdk.org/v1/mods/forg3studios.nexlevel"),
        [](web::WebResponse res) {
            if (!res.ok()) return;
            auto json = res.json();
            if (json.isErr()) return;
            const matjson::Value j = std::move(json).unwrap();
            auto n = j["payload"]["download_count"].asInt();
            if (n.isErr()) return;
            g_indexDownloads = static_cast<int>(n.unwrap());
            updateDownloads();
        });
    // Live players and rooms: ask every official relay (blocking query, so on a worker thread).
    std::thread([relays = relayDirectory()] {
        auto counters = relay::queryRelayStats(relays, std::chrono::milliseconds(3000));
        int players = 0, rooms = 0;
        bool any = false;
        for (auto& c : counters) {
            if (!c) continue;
            any = true;
            players += static_cast<int>(c->players);
            rooms += static_cast<int>(c->rooms);
        }
        geode::queueInMainThread([any, players, rooms] {
            if (!any) return;
            g_stats.inRooms = players;
            g_stats.rooms = rooms;
            if (!g_heartbeatOnline) g_stats.online = players;  // relay without heartbeats yet
        });
    }).detach();
}

namespace {
// Random per game start: tells the relay "one more game" without saying whose.
std::uint64_t instanceId() {
    static const std::uint64_t id = [] {
        std::random_device rd;
        std::uint64_t v = 0;
        while (v == 0) v = (static_cast<std::uint64_t>(rd()) << 32) ^ rd();
        return v;
    }();
    return id;
}

void beatNow() {
    auto relays = relayDirectory();
    if (relays.empty()) return;
    const std::uint64_t instance = Mod::get()->getSettingValue<bool>("count-online") ? instanceId() : 0;
    // All games beat to the first official relay, so each one is counted once.
    std::thread([relay = relays.front(), instance] {
        auto c = relay::sendHeartbeat(relay, instance, std::chrono::milliseconds(4000));
        if (!c) {
            geode::queueInMainThread([] { g_reachable = false; });
            return;
        }
        const int online = static_cast<int>(c->online);
        geode::queueInMainThread([online] {
            g_heartbeatOnline = true;
            g_reachable = true;
            g_stats.online = std::max(online, g_stats.inRooms.value_or(0));
        });
    }).detach();
}

class Heartbeat : public CCObject {
public:
    void tick(float) { beatNow(); }
};
} // namespace

std::optional<bool> relayReachable() { return g_reachable; }

void startOnlinePresence() {
    static Heartbeat* beat = nullptr;
    if (beat) return;
    beat = new Heartbeat();  // lives for the whole game
    CCScheduler::get()->scheduleSelector(schedule_selector(Heartbeat::tick), beat, 120.f, false);
    beatNow();
}

} // namespace nexlevel::mod
