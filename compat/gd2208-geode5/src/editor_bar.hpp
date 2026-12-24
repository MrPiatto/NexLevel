#pragma once
// The NexLevel icon at the top right of the editor (left of GD's Grid button): status dot, ping next
// to it, and a strip with the room status and quick buttons (menu, players, chat, look here).
#include <Geode/Geode.hpp>

namespace nexlevel::mod {

// Once per editor frame. Hidden while this player is playtesting.
void updateEditorBar(EditorUI* ui, bool playtesting);

// Opens the NexLevel menu over the editor (chat: on the Chat tab). False if another popup is open.
bool editorOpenMenu(bool chat);

} // namespace nexlevel::mod
