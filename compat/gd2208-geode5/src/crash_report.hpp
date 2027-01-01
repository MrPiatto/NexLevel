#pragma once
// After a crash: asks the player to send Geode's crash report to the staff. Nothing is ever sent without a yes.
#include <string>

namespace nexlevel::mod {
// In the main menu, once per new crash report.
void askAboutCrash();
// What the player is doing ("in a room", "in the editor"...), kept in a small file: after a crash it says when it happened.
void rememberDoing(std::string const& doing);
}
