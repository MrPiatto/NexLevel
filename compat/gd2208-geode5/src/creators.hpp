#pragma once
// Creators: people who make videos about NexLevel, in a column next to the menu. The owner edits it
// in Staff panel > Creators (community server); creators.json in the NexLevel repository and a
// built-in copy are used when the server can't be reached.
#include <Geode/Geode.hpp>

#include <cstdint>
#include <string>

namespace nexlevel::mod {
cocos2d::CCNode* createCreatorsColumn(cocos2d::CCSize size);
// Their round picture with the turning TikTok-coloured ring (imageId: on the community server, 0: from TikTok).
cocos2d::CCNode* creatorFace(std::string const& name, std::string const& handle, std::int64_t imageId, float radius);
// The column as the server sends it (after the owner changed it): shown at once.
void setCreators(matjson::Value const& body);
// The link that opens a room's code on the website ("": the website is off, so no links).
std::string roomLink(std::string const& code);
// The Discord invite set in Staff panel > Creators ("": none, or not loaded yet).
std::string discordLink();
}
