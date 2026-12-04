#pragma once
// The NexLevel icon at the top right of the editor (left of GD's Grid button): status dot, ping next
// to it, and a strip with the room status and quick buttons (menu, players, chat, look here).
#include <Geode/Geode.hpp>

namespace nexlevel::mod {

// Once per editor frame. Hidden while this player is playtesting.
void updateEditorBar(EditorUI* ui, bool playtesting);

// The chat key (setting "chat-key") pressed in the editor: opens the room chat. True if handled.
bool editorBarKey(cocos2d::enumKeyCodes key);

} // namespace nexlevel::mod
