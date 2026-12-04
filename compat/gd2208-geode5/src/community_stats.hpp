#pragma once
// Public NexLevel numbers for the main-menu NexLevel menu: downloads (GitHub releases + Geode index)
// and how many players / rooms are live on the official relays right now.
#include <optional>

namespace nexlevel::mod {

struct CommunityStats {
    std::optional<int> downloads;  // total .geode downloads (not unique players)
    std::optional<int> online;     // games with NexLevel open (heartbeats), or players in rooms on older relays
    std::optional<int> inRooms;    // hosts + players connected through the official relays
    std::optional<int> rooms;      // rooms open on the official relays
};

const CommunityStats& communityStats();
void refreshCommunityStats();  // at most once a minute; results arrive asynchronously
// "The mod is open" heartbeat to the official relay, every 2 minutes for the whole game (setting
// "count-online"; when off, the relay is only asked for the numbers). Call once, from the main menu.
void startOnlinePresence();
// Did the last heartbeat reach the official relay? Empty until the first one has finished.
std::optional<bool> relayReachable();

} // namespace nexlevel::mod
