#pragma once
// Differences between the Geode SDKs NexLevel builds with: Geode v5 (GD 2.2081) and Geode v6
// (GD 2.2091). Everything else is the same code for both. NEXLEVEL_GEODE_MAJOR comes from CMake.
#include <Geode/Geode.hpp>
#include <Geode/ui/TextInput.hpp>

#include <chrono>
#include <filesystem>
#include <string>

#if NEXLEVEL_GEODE_MAJOR >= 6
#include <Geode/ui/Label.hpp>
#include <asp/fs/std.hpp>
#include <asp/time/Duration.hpp>
#endif

namespace nexlevel::mod::compat {

#if NEXLEVEL_GEODE_MAJOR >= 6
// v6: GD's own string type is std::string, Geode paths are asp::fs::Path.
using GdString = std::string;
// toStdPath can fail (UTF-16 conversion): an empty path then, which the callers treat as "no folder".
template <class P>
std::filesystem::path stdPath(const P& p) {
    auto r = p.toStdPath();
    return r ? std::move(r).unwrap() : std::filesystem::path{};
}
// v6: compressString takes an encryption key too (unused without encryption).
inline std::string compressLevel(const std::string& s) { return cocos2d::ZipUtils::compressString(s, false, 0, 11); }
// v6: GManager::save(async). NexLevel always saves right away.
inline void saveLocalLevels() { if (auto* lm = LocalLevelManager::sharedState()) lm->save(false); }
// v6: web timeouts are asp::Duration.
inline auto seconds(int s) { return asp::Duration::fromSecs(s); }
inline void alignLeft(geode::TextInput* input) { input->setAlignment(geode::Label::Alignment::Left); }
// v6: "Any" means bigFont characters only; "Text" adds accents, other alphabets and emoji.
inline constexpr auto kChatFilter = geode::CommonFilter::Text;
#else
using GdString = gd::string;
inline std::filesystem::path stdPath(const std::filesystem::path& p) { return p; }
inline std::string compressLevel(const std::string& s) { return std::string(cocos2d::ZipUtils::compressString(s, false, 0)); }
inline void saveLocalLevels() { if (auto* lm = LocalLevelManager::sharedState()) lm->save(); }
inline auto seconds(int s) { return std::chrono::seconds(s); }
inline void alignLeft(geode::TextInput* input) { input->setTextAlign(geode::TextInputAlign::Left); }
inline constexpr auto kChatFilter = geode::CommonFilter::Any;
#endif

} // namespace nexlevel::mod::compat
