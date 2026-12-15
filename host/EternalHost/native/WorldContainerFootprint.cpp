#include "WorldContainerFootprint.hpp"
#include "EternalSDK/World/native_world_abi.h"
#include "mc/world/level/BlockSource.h"
#include "mc/world/level/block/Block.h"
#include "mc/world/level/block/actor/BlockActor.h"
#include "mc/world/level/block/actor/ChestBlockActor.h"
#include "mc/world/level/chunk/ChunkState.h"
#include "mc/world/level/chunk/LevelChunk.h"
#include <atomic>
#include <cstdlib>

namespace eternal::adapter {
namespace {
enum class Kind { Other, Storage, Chest, Inconclusive };

bool knownStorage(BlockActorType type) noexcept {
    switch (type) {
    case BlockActorType::Furnace: case BlockActorType::BlastFurnace: case BlockActorType::Smoker:
    case BlockActorType::BrewingStand: case BlockActorType::Dispenser: case BlockActorType::Dropper:
    case BlockActorType::Hopper: case BlockActorType::EnderChest: case BlockActorType::ShulkerBox:
    case BlockActorType::BarrelBlock: case BlockActorType::ChiseledBookshelf:
    case BlockActorType::DecoratedPot: case BlockActorType::Crafter: case BlockActorType::Shelf:
        return true;
    default: return false;
    }
}

Kind kind(const Block& block,const BlockActor* actor) {
    const auto& type=block.getBlockType();
    const auto declared=type.getBlockEntityType();
    const auto actual=actor ? actor->getType() : BlockActorType::Undefined;
    // The isolated announcement-board adapter owns lectern use. This batch
    // does not define rules for taking its book through another path.
    if (declared==BlockActorType::Lectern && (!actor || actual==BlockActorType::Lectern))
        return Kind::Other;
    if (type.isChestBlock() || declared==BlockActorType::Chest || actual==BlockActorType::Chest)
        return Kind::Chest;
    // A custom/data-driven actor may have a topology other than one verified
    // vanilla block; do not grant it single-cell access by inference.
    if (declared==BlockActorType::DataDriven || actual==BlockActorType::DataDriven)
        return Kind::Inconclusive;
    if (type.isContainerBlock() || knownStorage(declared) || knownStorage(actual)) return Kind::Storage;
    if (actor && (actor->mContainer.get() || actor->mRandomizableContainer.get()))
        return Kind::Storage;
    return Kind::Other;
}

bool equal(const BlockPos& a,const BlockPos& b) noexcept {
    return a.x==b.x && a.y==b.y && a.z==b.z;
}

bool loaded(const BlockSource& source,const BlockPos& at) {
    if (at.x < -EW_COORDINATE_LIMIT || at.x >= EW_COORDINATE_LIMIT ||
        at.z < -EW_COORDINATE_LIMIT || at.z >= EW_COORDINATE_LIMIT ||
        at.y<source.getMinHeight() || at.y>=source.getMaxHeight()) return false;
    const auto* chunk=source.getChunkAt(at);
    return chunk && !chunk->mIsCurrentLoadStateIndeterminate.get().load(std::memory_order_acquire) &&
        chunk->mLoadState.get().load(std::memory_order_acquire)==ChunkState::Loaded;
}

const ChestBlockActor* chestAt(const BlockSource& source,const BlockPos& at) {
    const auto* actor=source.getBlockEntity(at);
    if (!actor || actor->getType()!=BlockActorType::Chest || !equal(actor->getPosition(),at)) return nullptr;
    // Pinned upstream BlockActor::refresh uses this same native Chest tag
    // invariant. Never cast or dereference a raw remote half pointer before
    // fetching and type-checking the live block entity at its saved position.
    return static_cast<const ChestBlockActor*>(actor);
}

bool neighborOf(const BlockPos& a,const BlockPos& b) noexcept {
    const auto dx=static_cast<long long>(a.x)-b.x, dz=static_cast<long long>(a.z)-b.z;
    return a.y==b.y && std::abs(dx)+std::abs(dz)==1;
}
} // namespace

WorldContainerFootprint inspectWorldContainer(const BlockSource& source,const BlockPos& at,
                                              const Block* reported) {
    if (!loaded(source,at)) return {};
    const auto& actual=source.getBlock(at);
    const auto* blockActor=source.getBlockEntity(at);
    const auto realKind=kind(actual,blockActor);
    const auto reportedKind=reported ? kind(*reported,nullptr) : Kind::Other;
    if (realKind==Kind::Inconclusive ||
        (reported && (realKind!=Kind::Other || reportedKind!=Kind::Other) &&
         reported->getTypeName()!=actual.getTypeName())) return {};
    if (realKind==Kind::Other) return {ContainerEvidence::NotStorage,{},0};

    WorldContainerFootprint result{ContainerEvidence::Verified,{},1};
    result.cells[0]=at;
    if (realKind!=Kind::Chest) return result;

    const auto* chest=chestAt(source,at);
    if (!chest || chest->mDeferredPairLoad) return {};
    const auto* paired=chest->mLargeChestPaired.get();
    if (paired) {
        const auto& other=chest->mLargeChestPairedPosition.get();
        if (!neighborOf(at,other) || !loaded(source,other)) return {};
        const auto* actualOther=chestAt(source,other);
        if (!actualOther || actualOther!=paired || actualOther->mDeferredPairLoad ||
            kind(source.getBlock(other),actualOther)!=Kind::Chest ||
            actualOther->mLargeChestPaired.get()!=chest ||
            !equal(actualOther->mLargeChestPairedPosition.get(),at)) return {};
        result.cells[result.count++]=other;
        return result;
    }

    // A null pair pointer is not proof that a just-loaded neighbor cannot
    // pair during origin(). Check all possible horizontal chest neighbors.
    // Unloaded/inconclusive candidates deny rather than relying on one half.
    const std::array neighbors{BlockPos{at.x-1,at.y,at.z},BlockPos{at.x+1,at.y,at.z},
                               BlockPos{at.x,at.y,at.z-1},BlockPos{at.x,at.y,at.z+1}};
    for (const auto& other:neighbors) {
        if (!loaded(source,other)) return {};
        const auto& neighbor=source.getBlock(other);
        const auto neighboring=kind(neighbor,source.getBlockEntity(other));
        if (neighboring==Kind::Inconclusive) return {};
        if (neighboring==Kind::Chest) {
            const auto* potential=chestAt(source,other);
            if (!potential || potential->mDeferredPairLoad) return {};
            result.cells[result.count++]=other;
        }
    }
    return result;
}
} // namespace eternal::adapter
