#pragma once
// Shows where the other players are looking: a coloured frame of their view with their name,
// drawn over the level (matching its position and zoom) but outside it, so camera effects leave it alone.
#include <Geode/Geode.hpp>

#include <nexlevel/core/sync/netid.hpp>

#include <optional>
#include <vector>

namespace nexlevel::mod {

// Call once per editor frame: sends this player's position and redraws the others.
void updatePresence(LevelEditorLayer* layer, bool paused, bool linked);

// Moves the editor camera to where another player is working. False if they are not in an editor.
bool focusOnPlayer(std::uint16_t peer);
bool focusOnSpot(float x, float y);  // level coordinates

// Editor lookups (editor_tracker.cpp): an object's rectangle in level coordinates, and what the
// local player has selected (as room ids). Empty outside a linked editor.
std::optional<cocos2d::CCRect> objectRectOf(sync::NetId id);
std::vector<sync::NetId> selectedNetIds();

} // namespace nexlevel::mod
