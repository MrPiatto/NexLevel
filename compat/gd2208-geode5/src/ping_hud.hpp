#pragma once
// The ping itself is drawn by the editor bar ("42 ms" next to the NexLevel icon, setting "show-ping").
#include <cstdint>

namespace nexlevel::mod {

// Who placed the single selected object (0 = nothing selected / not a room object). Set by the tracker,
// shown under the editor icon.
void setSelectionCreator(std::uint16_t peer);
std::uint16_t selectionCreator();

} // namespace nexlevel::mod
