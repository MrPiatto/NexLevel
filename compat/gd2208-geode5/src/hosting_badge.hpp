#pragma once
// The "Hosting" card, fixed in the top-right corner while this player hosts a room and is out of the
// editor: who is inside, the room code, back to the editor, close the room. It can be made small.
// Never while a level is played, in the editor (it has its own panel) or under a popup.
// Lives in Geode's OverlayManager, so it survives scene changes.
namespace nexlevel::mod {
void updateHostingBadge();   // twice a second: makes it when needed, refreshes it
float hostingCardSpace();    // points it takes from the top of the screen (0: not shown); notifications start below
}
