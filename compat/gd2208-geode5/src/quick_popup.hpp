#pragma once
// Yes/no questions in NexLevel's own style: same arguments as geode::createQuickPopup, so the two
// can be swapped. Lines that start with a colour tag ("<cy>Kick</c>: they can join again") show the
// coloured words as a small heading.
#include <Geode/Geode.hpp>

#include <functional>
#include <string>

namespace nexlevel::mod::ui {

using QuickAnswer = std::function<void(FLAlertLayer*, bool second)>;
// Esc or the close button: nothing happens (the answer isn't called).
void quickPopup(const std::string& title, const std::string& content, const std::string& first, const std::string& second, QuickAnswer answer);

} // namespace nexlevel::mod::ui
