#pragma once
#include "mc/world/level/BlockPos.h"
#include <optional>

class Player;

namespace eternal::adapter {
// Snapshot of a private home mark in the player's currently observed world.
// Only call on the authenticated Host game thread. Not a teleport approval.
std::optional<BlockPos> inspectPrivateHome(const Player& player);
} // namespace eternal::adapter
