#include "WorldFireValidation.hpp"
#include "runtime/Host.hpp"
#include "ll/api/event/EventBus.h"
#include "ll/api/event/world/FireSpreadEvent.h"
#include "ll/api/memory/Hook.h"
#include "ll/api/service/Bedrock.h"
#include "mc/deps/core/file/PathBuffer.h"
#include "mc/world/level/BlockPos.h"
#include "mc/world/level/BlockSource.h"
#include "mc/world/level/Level.h"
#include "mc/world/level/block/FireBlock.h"
#include "mc/world/level/dimension/DimensionType.h"
#include "mc/world/level/storage/LevelStorage.h"
#include <atomic>
#include <stdexcept>
#include <string>
#include <utility>

namespace eternal::adapter {
namespace fire {
struct Scope {
    eternal::host::Host& host;
    Level& level;
    const std::string raw;
    const EcId128 instance;
    const public_terrain::Snapshot publicTerrain;

    bool matches(BlockSource& source) const {
        const auto live=ll::service::getLevel();
        return live && &*live==&level && &source.getLevel()==&level &&
            live->getLevelStorage().getFullPath().value==raw;
    }

    bool permitted(BlockSource& source,const BlockPos& target,const BlockPos* igniter) const {
        const auto minor=igniter ? EW_NATIVE_MINOR : EW_NATIVE_FIRE_PLACEMENT_MINOR;
        auto dispatch=host.guardTrustedDispatch();
        if (!dispatch) return false;
        const auto dimension=static_cast<int>(source.getDimensionId());
        if (dimension<0 || dimension>2) return false;
        if (publicTerrain && (publicTerrain->contains(dimension,target.x,target.z) ||
            (igniter && publicTerrain->contains(dimension,igniter->x,igniter->z)))) return false;
        const EmServiceRequest request{sizeof(request),EM_STRUCT_VERSION,
            {EW_NATIVE_SERVICE,sizeof(EW_NATIVE_SERVICE)-1,0},EW_NATIVE_MAJOR,minor,0,0};
        EmServiceReference ref{sizeof(ref),EM_STRUCT_VERSION};
        if (host.queryService(request,ref)!=EM_OK || !ref.table || !ref.generation ||
            ref.api_major!=EW_NATIVE_MAJOR || ref.api_minor<minor ||
            ref.table_size<sizeof(EwNativeApi)) return false;
        const auto* api=static_cast<const EwNativeApi*>(ref.table);
        if (api->struct_size<sizeof(*api) || api->struct_size>ref.table_size ||
            api->struct_version!=EW_NATIVE_STRUCT_VERSION || api->api_major!=EW_NATIVE_MAJOR ||
            api->api_minor<minor || !api->check) return false;
        EwPolicyQuery query{};
        query.struct_size=sizeof(query);
        query.struct_version=EW_NATIVE_STRUCT_VERSION;
        query.action=igniter ? EW_FIRE : EW_FIRE_PLACEMENT;
        query.at={instance,dimension,target.x,target.y,target.z};
        if (igniter) query.other={instance,dimension,igniter->x,igniter->y,igniter->z};
        return api->check(&query)==EC_OK;
    }
};
} // namespace fire

namespace {
std::atomic<std::shared_ptr<fire::Scope>> activeFire{};
using Burn=void (FireBlock::*)(BlockSource&,const BlockPos&,int,IRandom&,int,const BlockPos&) const;
constexpr Burn nativeBurn=&FireBlock::checkBurn;

LL_TYPE_INSTANCE_HOOK(
    IsolatedWorldFireBoundary,ll::memory::HookPriority::Normal,FireBlock,nativeBurn,void,
    BlockSource& region,const BlockPos& target,int chance,IRandom& random,int age,const BlockPos& igniter
) {
    const auto scope=activeFire.load(std::memory_order_acquire);
    if (!scope || !scope->host.onBoundThread()) return origin(region,target,chance,random,age,igniter);
    try {
        if (scope->matches(region)) {
            // Both positions are passed by this engine call, not reconstructed
            // from the triggering tick, neighbors, a player, or a radius.
            if (!scope->permitted(region,target,&igniter) ||
                activeFire.load(std::memory_order_acquire)!=scope) return;
        }
    } catch (...) {
        // Do not run this burn attempt in an opted-in scope on lookup failure.
        return;
    }
    origin(region,target,chance,random,age,igniter);
}
} // namespace

WorldFireValidation::~WorldFireValidation() { disable(); }

void WorldFireValidation::enable(eternal::host::Host& host,Level& live,std::string_view path,EcId128 world,
                                 public_terrain::Snapshot protectedAreas) {
    disable();
    if (!host.onBoundThread() || path.empty() || (!world.low && !world.high))
        throw std::runtime_error("Fire validation requires a verified isolated save");
    auto scope=std::make_shared<fire::Scope>(fire::Scope{host,live,std::string(path),world,std::move(protectedAreas)});
    auto expected=std::shared_ptr<fire::Scope>{};
    if (!activeFire.compare_exchange_strong(expected,scope,std::memory_order_acq_rel))
        throw std::runtime_error("An isolated fire scope is already active");
    try {
        if (IsolatedWorldFireBoundary::hook()!=0)
            throw std::runtime_error("Could not attach isolated fire boundary");
        hooked_=true;
        scope_=scope;
        spread_=ll::event::EventBus::getInstance().emplaceListener<ll::event::FireSpreadEvent>(
            [access=std::weak_ptr<fire::Scope>(scope)](ll::event::FireSpreadEvent& event) {
                const auto armed=access.lock();
                if (!armed || event.isCancelled() || activeFire.load(std::memory_order_acquire)!=armed ||
                    !armed->host.onBoundThread()) return;
                bool matched=false;
                try {
                    auto& source=event.blockSource();
                    matched=armed->matches(source);
                    // The pinned event only provides the real placement
                    // target. Do not infer where the fire came from.
                    if (matched && (!armed->permitted(source,event.pos(),nullptr) ||
                                    activeFire.load(std::memory_order_acquire)!=armed)) event.cancel();
                } catch (...) {
                    if (matched) event.cancel();
                }
            },ll::event::EventPriority::Highest);
        if (!spread_) throw std::runtime_error("Could not attach isolated fire placement boundary");
    } catch (...) {
        (void)activeFire.compare_exchange_strong(scope,{},std::memory_order_acq_rel);
        disable();
        throw;
    }
}

void WorldFireValidation::disable() noexcept {
    if (scope_) {
        auto previous=scope_;
        (void)activeFire.compare_exchange_strong(previous,{},std::memory_order_acq_rel);
        scope_.reset();
    }
    if (spread_) {
        try {
            (void)ll::event::EventBus::getInstance().removeListener<ll::event::FireSpreadEvent>(spread_);
        } catch (...) {} // The captured weak scope is already revoked.
        spread_.reset();
    }
    if (hooked_) {
        (void)IsolatedWorldFireBoundary::unhook();
        hooked_=false;
    }
}
} // namespace eternal::adapter
