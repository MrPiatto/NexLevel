#pragma once
// "Happy New Year 2027" with fireworks over the whole screen: once, the first time NexLevel's menu opens
// until 8 January 2027.
#include <Geode/Geode.hpp>

#include <functional>

namespace nexlevel::mod {

// true: it is playing over `popup`, with `panel` (the menu) hidden until it ends. A tap skips it. `done` runs at
// the end; not at all if the popup is closed first. false: not the time for it, `done` is not used.
bool playNewYear(cocos2d::CCNode* popup, cocos2d::CCNode* panel, std::function<void()> done);

} // namespace nexlevel::mod
