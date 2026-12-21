#pragma once

#include "PresentationOverlay.hpp"
#include "EternalSDK/Core/core_abi.h"
#include "mc/deps/core/math/Vec3.h"
#include "mc/network/packet/SpawnParticleEffectPacket.h"
#include "mc/world/level/BlockPos.h"
#include "mc/world/level/BlockSource.h"
#include "mc/world/level/Level.h"
#include "mc/world/level/block/Block.h"
#include "mc/world/level/dimension/DimensionType.h"
#include "mc/world/phys/HitResult.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <initializer_list>
#include <optional>
#include <string>
#include <string_view>

namespace eternal::adapter::personal_particle {
enum class Result { Requested, Busy, LowTps, Location, Disabled };
class Preview final {
    using Clock=std::chrono::steady_clock;
    static constexpr std::size_t window=21; // 20 complete observed tick intervals
    static constexpr auto freshness=std::chrono::milliseconds(250);
    static constexpr auto effectDelay=std::chrono::seconds(1);
    static constexpr auto personalDelay=std::chrono::seconds(5);
    static constexpr std::string_view vanilla="minecraft:basic_portal_particle";
    static constexpr std::string_view slot="ink";
    struct Recent {
        EcPlayerId id{};
        Clock::time_point until{};
    };
    bool optedIn_{};
    std::array<Clock::time_point,window> ticks_{};
    std::size_t nextTick_{},count_{};
    std::array<Recent,32> recent_{};
    Clock::time_point nextEmission_{};

    unsigned measuredTps(Clock::time_point now) const noexcept {
        if(count_!=window) return 0;
        const auto last=ticks_[(nextTick_+window-1)%window];
        if(now<last || now-last>freshness) return 0;
        const double seconds=std::chrono::duration<double>(last-ticks_[nextTick_]).count();
        // No TPS assumption or player-supplied input. A sample above the
        // normal engine cadence is capped by the Presentation contract.
        if(!std::isfinite(seconds) || seconds<=0.0) return 0;
        return static_cast<unsigned>(std::min(2000.0,100.0*static_cast<double>(window-1)/seconds));
    }
    bool admit(EcPlayerId id,Clock::time_point time) noexcept {
        Recent* vacant=nullptr;
        for(auto& item:recent_) {
            if(item.until<=time) {
                if(!vacant) vacant=&item;
            } else if(item.id.low==id.low && item.id.high==id.high) return false;
        }
        if(!vacant) return false;
        *vacant={id,time+personalDelay};
        return true;
    }

    static bool finite(const Vec3& pos) {
        return std::isfinite(pos.x) && std::isfinite(pos.y) && std::isfinite(pos.z) &&
            std::abs(pos.x)<30000000.0f && std::abs(pos.z)<30000000.0f && std::abs(pos.y)<2048.0f;
    }
    static BlockPos block(const Vec3& pos) {
        return BlockPos{static_cast<int>(std::floor(pos.x)),static_cast<int>(std::floor(pos.y)),
                        static_cast<int>(std::floor(pos.z))};
    }
    static std::optional<Vec3> visiblePosition(Player& player) {
        if(static_cast<int>(player.getDimensionId())!=0) return {};
        const int worldTime=player.getLevel().getTime()%24000;
        // This isolated preview deliberately excludes night and roofs. Other
        // light sources/thresholds can be considered only after real client review.
        if(worldTime<2000 || worldTime>10000) return {};
        constexpr float distance=1.25f;
        const auto eye=player.getHeadPos(),direction=player.getViewVector();
        const auto directionSize=direction.x*direction.x+direction.y*direction.y+direction.z*direction.z;
        if(!finite(eye) || !std::isfinite(directionSize) || directionSize<0.95f || directionSize>1.05f)
            return {};
        const Vec3 target{eye.x+direction.x*distance,eye.y+direction.y*distance,eye.z+direction.z*distance};
        if(!finite(target)) return {};
        // The built-in particle can drift down by one block: require room for
        // that motion and for the ray to remain inside already-loaded chunks.
        const Vec3 lower{target.x,target.y-1.05f,target.z};
        const auto from=block(eye),to=block(target),below=block(lower);
        const BlockPos minimum{std::min(from.x,to.x),std::min(from.y,below.y),std::min(from.z,to.z)};
        const BlockPos maximum{std::max(from.x,to.x),std::max(from.y,to.y),std::max(from.z,to.z)};
        const auto& source=player.getDimensionBlockSourceConst();
        if(minimum.y<source.getMinHeight() || maximum.y>=source.getMaxHeight() ||
            !source.areChunksFullyLoaded(minimum,maximum)) return {};
        for(const auto& p:{from,to,below}) {
            if(!source.getChunkAt(p) || !source.getBlock(p).isAir() ||
                !source.getLiquidBlock(p).isAir()) return {};
        }
        const float brightness=source.getBrightness(to);
        if(!source.canSeeSky(to) || !std::isfinite(brightness) ||
           brightness<0.8f || brightness>1.0f || player.traceRay(distance,true,true))
            return {};
        return target;
    }

public:
    void reset(bool optedIn=false) noexcept {
        optedIn_=optedIn;ticks_={};nextTick_=count_=0;recent_={};nextEmission_={};
    }
    bool available() const noexcept {return optedIn_;}
    void tick() noexcept {
        if(!optedIn_) return;
        const auto now=Clock::now();
        if(count_ && now-ticks_[(nextTick_+window-1)%window]>freshness) count_=0;
        ticks_[nextTick_]=now;
        nextTick_=(nextTick_+1)%window;
        count_=std::min(count_+1,window);
    }
    // Caller holds a trusted game-thread scope, matched save and authenticated
    // current session. This isn't possession, unlock, equip or an entity spawn.
    Result request(eternal::host::Host& host,Player& player,EcPlayerId session) {
        if(!optedIn_ || (!session.low && !session.high)) return Result::Disabled;
        const auto when=Clock::now();
        if(when<nextEmission_ || !admit(session,when)) return Result::Busy;
        const auto tps=measuredTps(when);
        if(tps<1600) return Result::LowTps;
        const auto* api=presentation::readApi(host);
        if(!api || !api->particles) return Result::Disabled;
        const auto target=visiblePosition(player);
        if(!target) return Result::Location;
        // Tier is a preview preset only: use the stationary rendering branch,
        // with a total budget of one regardless of tier or configuration.
        const EpParticleView input{sizeof(EpParticleView),EM_STRUCT_VERSION,presentation::now(true),
            presentation::view(slot),3,tps,EP_PARTICLE_ON | EP_PARTICLE_VISIBLE,1};
        presentation::Json plan;
        if(presentation::readObject([&](EpJsonBuffer* out) {return api->particles(&input,out);},plan)!=EM_OK ||
            !plan.contains("count") || !plan.at("count").is_number_unsigned() ||
            plan.at("count").get<uint64_t>()!=1 || presentation::label(plan,"effect",128)!=vanilla)
            return Result::Disabled;
        // Exact vanilla allowlist above. Packet constructor uses no actor
        // attachment or custom variables and is delivered only to the caller.
        nextEmission_=when+effectDelay;
        SpawnParticleEffectPacket packet(*target,std::string(vanilla),std::uint8_t{0},
                                         std::optional<MolangVariableMap>{});
        player.sendNetworkPacket(packet);
        return Result::Requested;
    }
};
} // namespace eternal::adapter::personal_particle
