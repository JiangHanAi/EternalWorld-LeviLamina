#include "NativeOrbMergeWatch.hpp"
#include "ll/api/memory/Hook.h"
#include "ll/api/service/Bedrock.h"
#include "mc/deps/core/file/PathBuffer.h"
#include "mc/world/actor/item/ExperienceOrb.h"
#include "mc/world/level/BlockSource.h"
#include "mc/world/level/Level.h"
#include "mc/world/level/dimension/DimensionType.h"
#include "mc/world/level/storage/LevelStorage.h"
#include "mc/world/phys/AABB.h"
#include <atomic>
#include <limits>
#include <stdexcept>
#include <string>

namespace eternal::adapter {
// The pinned 26.60 server has no public merge-result API. Never infer
// merge success from spawn calls or XP changes. The previous observer
// requires a build whose server API exports the exact merge function.
#if defined(ETERNAL_LL_HAS_ORB_MERGE_RESULT)
namespace {
struct Scope {
    eternal::host::Host& host;
    Level& level;
    std::string raw;
    int dimension;
    AABB box;
    std::atomic_bool enabled{false};
    NativeOrbMergeWatch::Counts counts;
    bool bound(Level& candidate) const {
        if(!enabled.load(std::memory_order_acquire)||!host.onBoundThread()||&candidate!=&level)return false;
        const auto live=ll::service::getLevel();
        return live&& &*live==&level&&level.getLevelStorage().getFullPath().value==raw;
    }
    bool accepts(BlockSource& region,const Vec3& p) const {
        return bound(region.getLevel())&&static_cast<int>(region.getDimensionId())==dimension&&
            p.x>=box.min.x&&p.x<box.max.x&&p.y>=box.min.y&&p.y<box.max.y&&p.z>=box.min.z&&p.z<box.max.z;
    }
    void record(bool reported) noexcept {
        if(counts.attempts==std::numeric_limits<std::uint64_t>::max()){counts.saturated=true;return;}
        ++counts.attempts;
        if(reported)++counts.reportedTrue;
    }
};
std::atomic<std::shared_ptr<Scope>> active;
thread_local bool observing=false;
LL_TYPE_STATIC_HOOK(ObserveNativeOrbMergeOutcome,ll::memory::HookPriority::Lowest,
    ExperienceOrb,&ExperienceOrb::_tryMergeIntoExistingOrbs,bool,BlockSource& region,const Vec3& pos,int xp) {
    if(observing)return origin(region,pos,xp); // Nested calls still run untouched; no duplicate probe logging.
    const auto scope=active.load(std::memory_order_acquire);
    bool capture=false;
    try{capture=scope&&xp>0&&scope->accepts(region,pos);}catch(...){}
    if(!capture)return origin(region,pos,xp);
    struct End { ~End(){observing=false;} } end;
    observing=true;
    // Always let vanilla decide exactly once. Skip observation, not the call,
    // on unfamiliar inputs. No additional call to try-merge or spawn.
    const bool reported=origin(region,pos,xp);
    try{
        if(active.load(std::memory_order_acquire)==scope&&scope->accepts(region,pos))scope->record(reported);
    }catch(...){}
    return reported;
}
}

struct NativeOrbMergeWatch::Impl {
    std::atomic<std::shared_ptr<Scope>> armed;
    std::atomic_bool installed{false};
};
NativeOrbMergeWatch::NativeOrbMergeWatch():impl_(std::make_unique<Impl>()){}
NativeOrbMergeWatch::~NativeOrbMergeWatch(){disable();}
void NativeOrbMergeWatch::enable(eternal::host::Host& host,eternal::host::LogSink log,Level& level,
        std::string_view raw,int dimension,const AABB& box) noexcept {
    disable();
    try {
        if(!host.onBoundThread()||raw.empty()||dimension<0||dimension>2)return;
        const auto live=ll::service::getLevel();
        if(!live||&*live!=&level||level.getLevelStorage().getFullPath().value!=raw)return;
        auto scope=std::shared_ptr<Scope>(new Scope{host,level,std::string(raw),dimension,box,false,{}});
        auto expected=std::shared_ptr<Scope>{};
        if(!active.compare_exchange_strong(expected,scope))return;
        impl_->armed.store(scope,std::memory_order_release);
        if(ObserveNativeOrbMergeOutcome::hook()!=0)throw std::runtime_error("Missing native orb merge symbol");
        impl_->installed.store(true,std::memory_order_release);
        scope->enabled.store(true,std::memory_order_release);
        log(EM_LOG_INFO,"隔离原生经验球合并观测已启用；只计函数返回，不记录 XP、不改变玩法。");
    }catch(...){
        disable();
        try{log(EM_LOG_WARNING,"隔离原生经验球合并观测未启用；原版行为未改。");}catch(...){}
    }
}
void NativeOrbMergeWatch::disable() noexcept {
    if(auto scope=impl_->armed.exchange({},std::memory_order_acq_rel)){
        scope->enabled.store(false,std::memory_order_release);
        auto expected=scope;
        active.compare_exchange_strong(expected,std::shared_ptr<Scope>{});
    }
    if(impl_->installed.exchange(false,std::memory_order_acq_rel))ObserveNativeOrbMergeOutcome::unhook();
}
std::optional<NativeOrbMergeWatch::Counts> NativeOrbMergeWatch::read(Level& level) const noexcept {
    try{
        const auto scope=impl_->armed.load(std::memory_order_acquire);
        if(scope&&scope->bound(level))return scope->counts;
    }catch(...){}
    return {};
}
#else
struct NativeOrbMergeWatch::Impl {};
NativeOrbMergeWatch::NativeOrbMergeWatch()=default;
NativeOrbMergeWatch::~NativeOrbMergeWatch()=default;
void NativeOrbMergeWatch::enable(eternal::host::Host&,eternal::host::LogSink log,Level&,
        std::string_view,int,const AABB&) noexcept {
    try{log(EM_LOG_WARNING,"当前加载器不提供经验球合并结果，未启用此观测。清扫预演仍只读。");}catch(...){}
}
void NativeOrbMergeWatch::disable() noexcept {}
std::optional<NativeOrbMergeWatch::Counts> NativeOrbMergeWatch::read(Level&) const noexcept {
    return std::nullopt;
}
#endif
} // namespace eternal::adapter
