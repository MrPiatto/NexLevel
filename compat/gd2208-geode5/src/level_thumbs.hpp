#pragma once
// Pictures of the player's levels for Recruit and Showcase: taken in the editor (without the
// editor's buttons) each time the pause menu opens, kept in the mod's save folder by level name.
#include <Geode/Geode.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace nexlevel::mod {

// Called before the editor's pause menu shows (at most once a minute per level).
void captureLevelThumb(LevelEditorLayer* editor);
// The saved picture (PNG bytes) of a level of the player, by its name (any case). Empty if none.
std::vector<std::uint8_t> levelThumbPng(const std::string& levelName);

} // namespace nexlevel::mod
