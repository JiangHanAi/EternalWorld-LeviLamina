#pragma once
#include "mc/world/level/BlockPos.h"
#include <optional>

class Player;

namespace eternal::adapter {
// Snapshot of a private home mark in the player's currently observed world.
// Only call on the authenticated Host game thread. Not a teleport approval.
std::optional<BlockPos> inspectPrivateHome(const Player& player);
// Inspects an already-authorized candidate in the current live dimension.
// Reads loaded geometry only; never moves the player or requests a chunk.
bool inspectPrivateHomeLanding(const Player& player,int dimension,const BlockPos& candidate);
// Also used for the separately operator-approved, same-Overworld free Hub.
bool inspectLoadedOverworldLanding(const Player& player,const BlockPos& candidate);
// Checks every touched existing server chunk in a bounded half-open
// Overworld footprint. Does not read or change block content.
bool inspectLoadedLandFootprint(const Player&,int x0,int z0,int x1,int z1);
// Existing server chunks and one naturally supported, dry surface only.
std::optional<BlockPos> inspectNaturalRoamingColumn(const Player&,int x,int z);
} // namespace eternal::adapter
