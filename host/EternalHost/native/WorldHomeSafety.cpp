#include "WorldHomeSafety.hpp"
#include "mc/common/FacingID.h"
#include "mc/world/actor/player/Player.h"
#include "mc/world/level/BlockSource.h"
#include "mc/world/level/ChunkPos.h"
#include "mc/world/level/block/Block.h"
#include "mc/world/level/block/BlockType.h"
#include "mc/world/level/chunk/ChunkState.h"
#include "mc/world/level/chunk/ChunkSource.h"
#include "mc/world/level/chunk/LevelChunk.h"
#include "mc/world/level/dimension/DimensionType.h"
#include "mc/world/level/dimension/Dimension.h"
#include "mc/world/phys/AABB.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <iterator>
#include <memory>
#include <string_view>
#include <utility>

namespace eternal::adapter {
namespace {
constexpr float footTolerance=0.015f;
constexpr double shapeTolerance=0.0001;
// Keep the footprint in a range where the engine's float AABB can still
// resolve quarter-block positions reliably. This is not a claimed world border.
constexpr double preciseLimit=1048576.0;
constexpr std::string_view secureFloor[]{
    "minecraft:stone","minecraft:cobblestone","minecraft:deepslate","minecraft:cobbled_deepslate",
    "minecraft:grass_block","minecraft:grass","minecraft:dirt","minecraft:coarse_dirt","minecraft:rooted_dirt",
    "minecraft:bedrock","minecraft:brick_block","minecraft:bricks","minecraft:stone_bricks",
    "minecraft:oak_planks","minecraft:spruce_planks","minecraft:birch_planks","minecraft:jungle_planks",
    "minecraft:acacia_planks","minecraft:dark_oak_planks","minecraft:mangrove_planks",
    "minecraft:cherry_planks","minecraft:bamboo_planks","minecraft:pale_oak_planks"
};

bool loaded(const BlockSource& source,const BlockPos& position) {
    const auto* chunk=source.getChunkAt(position);
    return chunk && !chunk->mIsCurrentLoadStateIndeterminate.get().load(std::memory_order_acquire) &&
        chunk->mLoadState.get().load(std::memory_order_acquire)==ChunkState::Loaded;
}

bool same(double got,double expected) noexcept {
    return std::isfinite(got) && std::abs(got-expected)<=shapeTolerance;
}
bool cubeAt(const AABB& box,double x,double y,double z) noexcept {
    return same(box.min.x,x) && same(box.min.y,y) && same(box.min.z,z) &&
           same(box.max.x,x+1.0) && same(box.max.y,y+1.0) && same(box.max.z,z+1.0);
}

bool air(const Block& block) {
    return block.isAir() && block.getTypeName()=="minecraft:air";
}
bool empty(const BlockSource& source,const BlockPos& position) {
    // Air is a deliberately strict subset of replaceable. An empty main
    // block is not evidence that its second (fluid) layer is empty.
    return air(source.getBlock(position)) && air(source.getExtraBlock(position));
}
bool fullSupport(const BlockSource& source,const BlockPos& position) {
    const auto& block=source.getBlock(position);
    const std::string_view type(block.getTypeName());
    if (std::find(std::begin(secureFloor),std::end(secureFloor),type)==std::end(secureFloor) ||
        !block.canProvideFullSupport(static_cast<uchar>(FacingID::Up)) ||
        !air(source.getExtraBlock(position))) return false;
    const auto shape=block.getBlockType().getCollisionShape(block,source,position,std::nullopt);
    // Only a complete cube is safe. An AABB not exactly in the block-local
    // or requested translated frame (or with missing extents) cannot prove
    // support. Reject short slabs, outliers, and degenerate shapes.
    return cubeAt(shape,0,0,0) || cubeAt(shape,position.x,position.y,position.z);
}
bool platform(const BlockSource& source,const BlockPos& at) {
    if (std::abs(static_cast<double>(at.x))>=preciseLimit-2.0 ||
        std::abs(static_cast<double>(at.z))>=preciseLimit-2.0 ||
        static_cast<double>(at.y)-1.0<source.getMinHeight() ||
        static_cast<double>(at.y)+1.0>=source.getMaxHeight()) return false;
    // Read a complete loaded 3x3 platform and its two-block-high empty volume.
    // This is present geometry, not a permission to teleport later.
    for (int dx=-1;dx<=1;++dx) for (int dz=-1;dz<=1;++dz) {
        const BlockPos base{at.x+dx,at.y-1,at.z+dz};
        const BlockPos above{base.x,at.y,base.z};
        const BlockPos head{base.x,at.y+1,base.z};
        if (!loaded(source,base) || !fullSupport(source,base) ||
            !empty(source,above) || !empty(source,head)) return false;
    }
    return true;
}
} // namespace

std::optional<BlockPos> inspectPrivateHome(const Player& player) {
    // Start in the Overworld only. Other dimensions/potential special terrain
    // are not included in this isolated placement policy.
    if (static_cast<int>(player.getDimensionId())!=0 || !player.isOnGround() ||
        player.getVehicle() || player.isSwimming() || player.isGliding()) return {};
    const auto feet=player.getFeetPos();
    if (!std::isfinite(feet.x) || !std::isfinite(feet.y) || !std::isfinite(feet.z) ||
        std::abs(feet.x)>=preciseLimit-2.0 || std::abs(feet.z)>=preciseLimit-2.0) return {};
    const double y=std::round(feet.y);
    const auto& source=player.getDimensionBlockSourceConst();
    if (std::abs(feet.y-y)>footTolerance ||
        y-1.0<source.getMinHeight() || y+1.0>=source.getMaxHeight()) return {};
    const BlockPos at{static_cast<int>(std::floor(feet.x)),static_cast<int>(y),
                      static_cast<int>(std::floor(feet.z))};

    return platform(source,at) ? std::optional<BlockPos>{at} : std::nullopt;
}

bool inspectLoadedOverworldLanding(const Player& player,const BlockPos& candidate) {
    return static_cast<int>(player.getDimensionId())==0 &&
        platform(player.getDimensionBlockSourceConst(),candidate);
}
bool inspectPrivateHomeLanding(const Player& player,int dimension,const BlockPos& candidate) {
    return dimension==0 && inspectLoadedOverworldLanding(player,candidate);
}
bool inspectLoadedLandFootprint(const Player& player,int x0,int z0,int x1,int z1) {
    if (static_cast<int>(player.getDimensionId())!=0 ||
        x0<=-preciseLimit || z0<=-preciseLimit || x1>=preciseLimit || z1>=preciseLimit ||
        x1<=x0 || z1<=z0 || x1-x0>96 || z1-z0>96) return false;
    const auto& source=player.getDimensionBlockSourceConst();
    auto& chunks=source.getDimensionConst().getChunkSource();
    const ChunkPos first(BlockPos{x0,0,z0}),last(BlockPos{x1-1,0,z1-1});
    for (int x=first.x;x<=last.x;++x) for (int z=first.z;z<=last.z;++z) {
        const ChunkPos key(BlockPos{x*16,0,z*16});
        const auto chunk=chunks.getAvailableChunk(key);
        if (!chunk || chunk->mIsCurrentLoadStateIndeterminate.get().load(std::memory_order_acquire) ||
            chunk->mLoadState.get().load(std::memory_order_acquire)!=ChunkState::Loaded ||
            source.getChunkAt(BlockPos{x*16,0,z*16})!=chunk.get()) return false;
    }
    return true;
}

std::optional<BlockPos> inspectNaturalRoamingColumn(const Player& player,int x,int z) {
    if (static_cast<int>(player.getDimensionId())!=0 ||
        std::abs(static_cast<double>(x))>=preciseLimit-2 || std::abs(static_cast<double>(z))>=preciseLimit-2)
        return {};
    const auto& source=player.getDimensionBlockSourceConst();
    auto& chunks=source.getDimensionConst().getChunkSource();
    // The pinned getAvailableChunk delegates to getExistingChunk, never to
    // createNewChunk or getOrLoadChunk. Hold strong references for this read.
    std::array<std::shared_ptr<LevelChunk>,4> pins{};
    std::array<std::optional<ChunkPos>,4> keys{};
    std::size_t count=0;
    for (int dx:{-1,1}) for (int dz:{-1,1}) {
        const BlockPos column{x+dx,0,z+dz};
        const ChunkPos key(column);
        bool already=false;
        for (std::size_t i=0;i<count;++i) already=already||(keys[i] && *keys[i]==key);
        if (already) continue;
        auto chunk=chunks.getAvailableChunk(key);
        if (!chunk || chunk->mIsCurrentLoadStateIndeterminate.get().load(std::memory_order_acquire) ||
            chunk->mLoadState.get().load(std::memory_order_acquire)!=ChunkState::Loaded ||
            source.getChunkAt(column)!=chunk.get()) return {};
        keys[count]=key;
        pins[count++]=std::move(chunk);
    }
    // The engine reports the top candidate including water and leaves; a
    // height hint alone never establishes safety. Do not scan below a hazard.
    const int y=source.getAboveTopSolidBlock(x,z,true,true);
    if (y<source.getMinHeight()+8 || y>source.getMaxHeight()-8) return {};
    const BlockPos at{x,y,z};
    if (!platform(source,at)) return {};
    constexpr std::array<std::string_view,8> natural{
        "minecraft:stone","minecraft:deepslate","minecraft:grass_block","minecraft:grass",
        "minecraft:dirt","minecraft:coarse_dirt","minecraft:rooted_dirt","minecraft:bedrock"};
    // Exclude a single floating platform, man-made wood floors, editable
    // border blocks and cavities. Even an approved cell can fail the live read.
    for (int dx=-1;dx<=1;++dx) for (int dz=-1;dz<=1;++dz) {
        if (source.hasBorderBlock(BlockPos{x+dx,y,z+dz})) return {};
        for (int depth=1;depth<=3;++depth) {
            const BlockPos p{x+dx,y-depth,z+dz};
            const auto& block=source.getBlock(p);
            const std::string_view name(block.getTypeName());
            if (std::find(natural.begin(),natural.end(),name)==natural.end() || !fullSupport(source,p)) return {};
        }
    }
    return at;
}
} // namespace eternal::adapter
