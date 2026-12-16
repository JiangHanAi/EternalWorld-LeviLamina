#include "WorldExplosionValidation.hpp"
#include "runtime/Host.hpp"
#include "ll/api/memory/Hook.h"
#include "ll/api/service/Bedrock.h"
#include "mc/deps/core/file/PathBuffer.h"
#include "mc/world/events/BlockEventCoordinator.h"
#include "mc/world/events/ExplosionStartedEvent.h"
#include "mc/world/level/Level.h"
#include "mc/world/level/dimension/Dimension.h"
#include "mc/world/level/dimension/DimensionType.h"
#include "mc/world/level/storage/LevelStorage.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>

namespace eternal::adapter {
namespace blast {
struct Scope {
    eternal::host::Host& host;
    Level& level;
    BlockEventCoordinator& coordinator;
    const std::string rawStorage;
    const EcId128 instance;
    const public_terrain::Snapshot publicTerrain;

    bool matches(const ExplosionStartedEvent& event) const {
        const auto live=ll::service::getLevel();
        return live && &*live==&level &&
            &event.mDimension.mLevel==static_cast<ILevel*>(&level) &&
            live->getLevelStorage().getFullPath().value==rawStorage;
    }
};
} // namespace blast

namespace {
constexpr std::size_t blockLimit=2048;
constexpr std::size_t columnLimit=256;

const EwNativeApi* terrainPolicy(eternal::host::Host& host) noexcept {
    const EmServiceRequest request{sizeof(EmServiceRequest),EM_STRUCT_VERSION,
        {EW_NATIVE_SERVICE,sizeof(EW_NATIVE_SERVICE)-1,0},EW_NATIVE_MAJOR,EW_NATIVE_MINOR,0,0};
    EmServiceReference ref{sizeof(ref),EM_STRUCT_VERSION};
    if (host.queryService(request,ref)!=EM_OK || !ref.table ||
        ref.api_major!=EW_NATIVE_MAJOR || ref.table_size<sizeof(EwNativeApi)) return nullptr;
    const auto* api=static_cast<const EwNativeApi*>(ref.table);
    if (api->struct_size<sizeof(*api) || api->struct_size>ref.table_size ||
        api->struct_version!=EW_NATIVE_STRUCT_VERSION || api->api_major!=EW_NATIVE_MAJOR ||
        !api->check) return nullptr;
    return api;
}

bool allowsTerrain(const blast::Scope& scope,const ExplosionStartedEvent& event) {
    const auto& actual=event.mBlocks.get();
    // No modified blocks were supplied; do not guess nearby targets or harm.
    if (actual.empty()) return true;
    if (actual.size()>blockLimit) return false;
    const auto dimension=static_cast<int>(event.mDimension.getDimensionId());
    if (dimension<0 || dimension>2) return false;
    auto dispatch=scope.host.guardTrustedDispatch();
    if (!dispatch) return false;
    const auto* api=terrainPolicy(scope.host);
    if (!api) return false;
    // EW_EXPLOSION is environmental and checks a claim horizontally across
    // all heights. Consume only this event's positions and coalesce columns;
    // no actor inference from mSource, no chunk lookup or block read.
    std::array<std::pair<int32_t,int32_t>,columnLimit> columns{};
    std::size_t unique{};
    for (const auto& p:actual) {
        const auto column=std::pair<int32_t,int32_t>{p.x,p.z};
        if (std::find(columns.begin(),columns.begin()+unique,column)!=columns.begin()+unique) continue;
        if (unique==columns.size()) return false;
        if (scope.publicTerrain && scope.publicTerrain->contains(dimension,p.x,p.z)) return false;
        EwPolicyQuery query{};
        query.struct_size=sizeof(query);
        query.struct_version=EW_NATIVE_STRUCT_VERSION;
        query.action=EW_EXPLOSION;
        query.at={scope.instance,dimension,p.x,p.y,p.z};
        if (api->check(&query)!=EC_OK) return false;
        columns[unique++]=column;
    }
    return true;
}

using MutableBlockRef=EventRef<MutableBlockGameplayEvent<CoordinatorResult>>;
using SendMutable=CoordinatorResult (BlockEventCoordinator::*)(MutableBlockRef);
constexpr SendMutable coordinatorMutableSend=static_cast<SendMutable>(&BlockEventCoordinator::sendEvent);
std::atomic<std::shared_ptr<blast::Scope>> activeBlast{};

LL_TYPE_INSTANCE_HOOK(
    IsolatedWorldBlastBoundary, ll::memory::HookPriority::Normal,
    BlockEventCoordinator, coordinatorMutableSend, CoordinatorResult, MutableBlockRef event
) {
    const auto scope=activeBlast.load(std::memory_order_acquire);
    if (!scope || !scope->host.onBoundThread() || &scope->coordinator!=this) return origin(event);
    auto* blast=event.get().visit([](auto& entry) -> ExplosionStartedEvent* {
        using T=std::remove_reference_t<decltype(entry.value())>;
        if constexpr (std::is_same_v<T,ExplosionStartedEvent>) return &entry.value();
        else return nullptr;
    });
    if (!blast) return origin(event); // Retain the unrelated player-break path.
    bool matched=false;
    try { matched=scope->matches(*blast); }
    catch (...) { return CoordinatorResult::Cancel; }
    if (!matched) return origin(event);

    // The mutable reference points to the caller's before-event. Let the
    // original coordinator run its registered filters first; then protect the
    // set they leave before returning Continue to the native terrain caller.
    const auto result=origin(event);
    if (result!=CoordinatorResult::Continue) return result;
    try {
        if (activeBlast.load(std::memory_order_acquire)!=scope || !scope->matches(*blast) ||
            !allowsTerrain(*scope,*blast)) return CoordinatorResult::Cancel;
    } catch (...) { return CoordinatorResult::Cancel; }
    return result;
}
} // namespace

WorldExplosionValidation::~WorldExplosionValidation() { disable(); }

void WorldExplosionValidation::enable(Level& live,std::string_view path,EcId128 world,
                                      public_terrain::Snapshot protectedAreas) {
    disable();
    if (!host_.onBoundThread() || path.empty() || (!world.low && !world.high))
        throw std::runtime_error("Explosion validation requires a verified isolated save");
    auto scope=std::make_shared<blast::Scope>(
        blast::Scope{host_,live,live.getBlockEventCoordinator(),std::string(path),world,std::move(protectedAreas)});
    auto expected=std::shared_ptr<blast::Scope>{};
    if (!activeBlast.compare_exchange_strong(expected,scope,std::memory_order_acq_rel))
        throw std::runtime_error("An isolated explosion scope is already active");
    try {
        if (IsolatedWorldBlastBoundary::hook()!=0)
            throw std::runtime_error("Could not attach isolated explosion boundary");
        hooked_=true;
        scope_=std::move(scope);
    } catch (...) {
        (void)activeBlast.compare_exchange_strong(scope,{},std::memory_order_acq_rel);
        throw;
    }
}
void WorldExplosionValidation::disable() noexcept {
    if (scope_) {
        auto previous=scope_;
        (void)activeBlast.compare_exchange_strong(previous,{},std::memory_order_acq_rel);
        scope_.reset();
    }
    if (hooked_) {
        (void)IsolatedWorldBlastBoundary::unhook();
        hooked_=false;
    }
}
} // namespace eternal::adapter
