#pragma once
// The first time NexLevel 2.1 is opened: the menu everyone knows (v1.1.4, a picture) is there, it
// shakes, a violet beam sweeps across it and leaves the new menu in its place.
#include <Geode/Geode.hpp>

#include <functional>

namespace nexlevel::mod {

// Plays over `popup` while `panel` (the new menu) stays hidden until the beam. A tap skips it.
// `done` runs once at the end; not at all if the popup is closed first.
void playMenuIntro(cocos2d::CCNode* popup, cocos2d::CCNode* panel, float scale, std::function<void()> done);

} // namespace nexlevel::mod
