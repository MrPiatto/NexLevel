#pragma once
// NexLevel notifications: small cards in the top-right corner, one colour for each kind, with the
// player's picture, buttons (Join, Reply, Open) and a bar with the time left. They stack (newest on
// top) and survive scene changes.
// Nothing shows up while a level is being played (setting "quiet-playing"): it waits for the end.
#include <Geode/Geode.hpp>

#include <functional>
#include <string>
#include <vector>

namespace nexlevel::mod {

enum class ToastKind { Info, Success, Warning, Error, Chat };

struct ToastAction {
    std::string caption;
    std::function<void()> run;  // may be empty: the button just closes the card
};
struct Toast {
    std::string title, text;
    ToastKind kind = ToastKind::Info;
    std::function<cocos2d::CCNode*()> face;  // instead of the kind's icon (a player's picture, about 17 points)
    std::vector<ToastAction> actions;        // at most 2; the first one is highlighted
    bool stale = false;  // only makes sense right now ("Bob joined"): dropped, not kept, while playing
};

// Safe from any thread and during scene changes (shown on the next frame).
void toast(const std::string& title, const std::string& text = "", ToastKind kind = ToastKind::Info);
void toast(Toast t);
// The same with the picture of a player (their GD account; 0: the first letter of the name).
void playerToast(std::uint32_t account, const std::string& name, const std::string& title, const std::string& text,
                 ToastKind kind = ToastKind::Info, bool stale = false);

// A level is being played (or tested in the editor) and the player wants no interruptions.
bool playingQuietly();
// Every frame: shows what was kept while playing.
void toastsTick();

} // namespace nexlevel::mod
