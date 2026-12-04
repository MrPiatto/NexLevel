#include "ping_hud.hpp"

namespace nexlevel::mod {

namespace {
std::uint16_t g_selectionCreator = 0;
}

void setSelectionCreator(std::uint16_t peer) { g_selectionCreator = peer; }
std::uint16_t selectionCreator() { return g_selectionCreator; }

} // namespace nexlevel::mod
