#pragma once

#include "EternalSDK/World/native_world_abi.h"
#include "mc/world/level/BlockPos.h"
#include "mc/world/level/BlockSource.h"
#include "mc/world/level/block/Block.h"
#include "mc/world/level/block/BlockType.h"
#include "mc/world/level/chunk/ChunkState.h"
#include "mc/world/level/chunk/LevelChunk.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <string_view>

namespace eternal::adapter {
namespace fixtures {
enum class Family { Other, Bed, Door, Control };
enum class Evidence { NotFixture, Verified, Uncertain };
struct Footprint {
    Evidence evidence{Evidence::Uncertain};
    Family family{Family::Other};
    std::array<BlockPos,2> cells{};
    std::size_t count{};
};
inline Family family(const Block& block) {
    const std::string_view key=block.getTypeName();
    if (key=="minecraft:bed") return Family::Bed;
    if (key=="minecraft:wooden_door" || key=="minecraft:iron_door") return Family::Door;
    if (key=="minecraft:lever" || key=="minecraft:stone_button" || key=="minecraft:wooden_button")
        return Family::Control;
    return Family::Other;
}
inline bool same(const BlockPos& a,const BlockPos& b) noexcept {
    return a.x==b.x && a.y==b.y && a.z==b.z;
}
inline bool coordinate(const BlockSource& source,const BlockPos& p) {
    return p.x >= -EW_COORDINATE_LIMIT && p.x < EW_COORDINATE_LIMIT &&
           p.z >= -EW_COORDINATE_LIMIT && p.z < EW_COORDINATE_LIMIT &&
           p.y>=source.getMinHeight() && p.y<source.getMaxHeight();
}
inline bool loaded(const BlockSource& source,const BlockPos& p) {
    if (!coordinate(source,p)) return false;
    const auto* chunk=source.getChunkAt(p);
    return chunk && !chunk->mIsCurrentLoadStateIndeterminate.get().load(std::memory_order_acquire) &&
        chunk->mLoadState.get().load(std::memory_order_acquire)==ChunkState::Loaded;
}
struct Adjacent {
    std::array<BlockPos,4> cells;
    std::size_t count;
    bool present(const BlockPos& other) const noexcept {
        return std::any_of(cells.begin(),cells.begin()+count,
            [&](const BlockPos& p) { return same(p,other); });
    }
    bool alreadyLoaded(const BlockSource& source) const {
        return std::all_of(cells.begin(),cells.begin()+count,
            [&](const BlockPos& p) { return !coordinate(source,p) || loaded(source,p); });
    }
};
inline Adjacent candidates(Family kind,const BlockPos& p) {
    if (kind==Family::Bed)
        return {{BlockPos{p.x-1,p.y,p.z},BlockPos{p.x+1,p.y,p.z},
                 BlockPos{p.x,p.y,p.z-1},BlockPos{p.x,p.y,p.z+1}},4};
    return {{BlockPos{p.x,p.y-1,p.z},BlockPos{p.x,p.y+1,p.z},p,p},2};
}

// Read only. Never load a chunk or infer the other half from player yaw or click
// direction. The pinned BedBlock and DoorBlock supply the engine's exact second
// part; we first ensure their bounded candidate chunks are already loaded.
inline Footprint inspect(const BlockSource& source,const BlockPos& at,const Block* reported=nullptr) {
    if (!loaded(source,at)) {
        if (reported && family(*reported)==Family::Other)
            return {Evidence::NotFixture,Family::Other,{},0};
        return {};
    }
    const auto& current=source.getBlock(at);
    const auto kind=family(current);
    if (reported && (kind!=Family::Other || family(*reported)!=Family::Other) &&
        &reported->getBlockType()!=&current.getBlockType()) return {};
    if (kind==Family::Other) return {Evidence::NotFixture,kind,{},0};

    Footprint proof{Evidence::Verified,kind,{at,at},1};
    if (kind==Family::Control) return proof;
    const auto steps=candidates(kind,at);
    if (!steps.alreadyLoaded(source)) return {};
    BlockPos other=at;
    const auto& type=current.getBlockType();
    if (!type.getSecondPart(source,at,other) || !steps.present(other) ||
        !loaded(source,other)) return {};

    const auto& peer=source.getBlock(other);
    if (&peer.getBlockType()!=&type || !candidates(kind,other).alreadyLoaded(source)) return {};
    // The peer's class must independently point back, not just have the same
    // material. Check both bounded neighborhoods before invoking native code.
    BlockPos reverse=other;
    if (!peer.getBlockType().getSecondPart(source,other,reverse) || !same(reverse,at)) return {};
    proof.cells[proof.count++]=other;
    return proof;
}
} // namespace fixtures
} // namespace eternal::adapter
