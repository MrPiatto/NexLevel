#pragma once
// The session timelapse as an MP4, ready for TikTok, Shorts or YouTube (Windows).
namespace nexlevel::mod {
bool canExportTimelapse();   // this system can write videos
void showTimelapseExport();  // needs the room's editor open (says so if it isn't)
}
