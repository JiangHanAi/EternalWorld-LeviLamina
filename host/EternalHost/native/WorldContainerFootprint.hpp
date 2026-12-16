#pragma once
#include "mc/world/level/BlockPos.h"
#include <array>
#include <cstddef>

class Block;
class BlockSource;

namespace eternal::adapter {
enum class ContainerEvidence { NotStorage, Verified, Uncertain };
struct WorldContainerFootprint {
    ContainerEvidence evidence{ContainerEvidence::Uncertain};
    std::array<BlockPos,5> cells{};
    std::size_t count{};
};

// Game-thread read only. No load, packet, inventory, or gameplay side effect.
// "reported" is the pinned LL use-event block snapshot when it is present.
WorldContainerFootprint inspectWorldContainer(
    const BlockSource&, const BlockPos&, const Block* reported=nullptr);
} // namespace eternal::adapter
