#pragma once
// Creators: people who make videos about NexLevel. The list comes from creators.json in the
// NexLevel repository (so new names show up without an update), with a built-in copy as fallback.
// Each row shows the TikTok profile picture and opens the profile in the browser.
#include <Geode/Geode.hpp>

namespace nexlevel::mod {
// The scrolling Creators column shown on the right of the NexLevel menu.
cocos2d::CCNode* createCreatorsColumn(cocos2d::CCSize size);
}
