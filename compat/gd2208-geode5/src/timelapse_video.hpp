#pragma once
// The session timelapse as an MP4, ready for TikTok, Shorts or YouTube (Windows). While the room is open it is made
// in the room's editor; afterwards from a copy of the last session, kept until the next one.
#include "session_manager.hpp"

namespace nexlevel::mod {
bool canExportTimelapse();   // this system can write videos
void showTimelapseExport();  // this session, or the last one if no room is open

// The last session: kept when a room closes. A room this player hosted is also kept after closing GD; someone
// else's is only in memory.
void keepLastSession(bool ask);  // the room must still be there. ask: "do you want the video?" when it's a good moment
bool hasLastSession();
std::vector<SessionManager::TimelineEntry> const& sessionTimeline();  // what the timelapse shows
void videoTick(float dt);
}
