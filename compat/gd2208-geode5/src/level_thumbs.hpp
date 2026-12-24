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
// Any PNG/JPG picked by the player, cut to a square of `size` pixels and saved as PNG (profile
// pictures). Empty if it can't be read. Main thread only.
std::vector<std::uint8_t> squarePng(std::vector<std::uint8_t> const& imageData, int size);
// Same, cut to w x h ("cover": the middle is kept). Main thread only.
std::vector<std::uint8_t> fitPng(std::vector<std::uint8_t> const& imageData, int w, int h);
// The whole picture, made smaller until it fits maxW x maxH and maxBytes. Main thread only.
std::vector<std::uint8_t> shrinkPng(std::vector<std::uint8_t> const& imageData, int maxW, int maxH, std::size_t maxBytes);

} // namespace nexlevel::mod
