#pragma once
// Differences between the Geode SDKs NexLevel builds with: Geode v5 (GD 2.2081) and Geode v6
// (GD 2.2091). Everything else is the same code for both. NEXLEVEL_GEODE_MAJOR comes from CMake.
#include <Geode/Geode.hpp>
#include <Geode/ui/TextInput.hpp>

#include <filesystem>
#include <string>

#if NEXLEVEL_GEODE_MAJOR >= 6
#include <Geode/ui/Label.hpp>
#include <asp/fs/std.hpp>
#endif

namespace nexlevel::mod::compat {

#if NEXLEVEL_GEODE_MAJOR >= 6
// v6: GD's own string type is std::string, Geode paths are asp::fs::Path.
using GdString = std::string;
template <class P>
std::filesystem::path stdPath(const P& p) { return p.toStdPath(); }
inline void alignLeft(geode::TextInput* input) { input->setAlignment(geode::Label::Alignment::Left); }
// v6: "Any" means bigFont characters only; "Text" adds accents, other alphabets and emoji.
inline constexpr auto kChatFilter = geode::CommonFilter::Text;
#else
using GdString = gd::string;
inline std::filesystem::path stdPath(const std::filesystem::path& p) { return p; }
inline void alignLeft(geode::TextInput* input) { input->setTextAlign(geode::TextInputAlign::Left); }
inline constexpr auto kChatFilter = geode::CommonFilter::Any;
#endif

} // namespace nexlevel::mod::compat
