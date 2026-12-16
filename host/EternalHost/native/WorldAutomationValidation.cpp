#include "WorldAutomationValidation.hpp"
#include "WorldContainerFootprint.hpp"
#include "WorldFixtureFootprint.hpp"
#include "runtime/Host.hpp"
#include "ll/api/memory/Hook.h"
#include "ll/api/service/Bedrock.h"
#include "mc/deps/core/file/PathBuffer.h"
#include "mc/world/level/BlockSource.h"
#include "mc/world/level/Level.h"
#include "mc/world/level/block/actor/PistonBlockActor.h"
#include "mc/world/level/block/actor/HopperBlockActor.h"
#include "mc/world/level/storage/LevelStorage.h"
#include "mc/world/level/dimension/DimensionType.h"
#include <array>
#include <atomic>
#include <stdexcept>
#include <string>
#include <utility>

namespace eternal::adapter {
namespace automation {
struct Scope {
    eternal::host::Host& host;
    Level& level;
    std::string storage;
    EcId128 world;
    public_terrain::Snapshot areas;
    bool matches(BlockSource& region) const {
        auto live=ll::service::getLevel();
        return live && &*live==&level && &region.getLevel()==&level &&
            live->getLevelStorage().getFullPath().value==storage;
    }
    const EwNativeApi* policy() const {
        const EmServiceRequest request{sizeof(request),EM_STRUCT_VERSION,
            {EW_NATIVE_SERVICE,sizeof(EW_NATIVE_SERVICE)-1,0},EW_NATIVE_MAJOR,EW_NATIVE_AUTOMATION_MINOR,0,0};
        EmServiceReference ref{sizeof(ref),EM_STRUCT_VERSION};
        if(host.queryService(request,ref)!=EM_OK || !ref.table || !ref.generation ||
           ref.api_major!=EW_NATIVE_MAJOR || ref.api_minor<EW_NATIVE_AUTOMATION_MINOR ||
           ref.table_size<sizeof(EwNativeApi))return nullptr;
        const auto* api=static_cast<const EwNativeApi*>(ref.table);
        return api->struct_size>=sizeof(*api)&&api->struct_size<=ref.table_size&&
            api->struct_version==EW_NATIVE_STRUCT_VERSION&&api->api_major==EW_NATIVE_MAJOR&&
            api->api_minor>=EW_NATIVE_AUTOMATION_MINOR&&api->check?api:nullptr;
    }
    bool allowed(const EwNativeApi& api,BlockSource& region,uint32_t action,
                 const BlockPos& base,const BlockPos& other) const {
        const int dim=static_cast<int>(region.getDimensionId());
        if(dim<0||dim>2||!fixtures::loaded(region,base)||!fixtures::loaded(region,other)||
           (areas&&(areas->contains(dim,base.x,base.z)||areas->contains(dim,other.x,other.z))))return false;
        EwPolicyQuery q{};
        q.struct_size=sizeof(q);q.struct_version=EW_NATIVE_STRUCT_VERSION;q.action=action;
        q.at={world,dim,base.x,base.y,base.z};q.other={world,dim,other.x,other.y,other.z};
        return api.check(&q)==EC_OK;
    }
    bool piston(BlockSource& region,PistonBlockActor& actor) const {
        auto dispatch=host.guardTrustedDispatch();
        const auto* api=dispatch?policy():nullptr;
        const auto base=actor.getPosition();
        if(!api||!fixtures::loaded(region,base)||region.getBlockEntity(base)!=&actor)return false;
        const auto facing=actor.getFacingDir(region);
        if(!((facing.x==1||facing.x==-1)&&!facing.y&&!facing.z) &&
           !((facing.y==1||facing.y==-1)&&!facing.x&&!facing.z) &&
           !((facing.z==1||facing.z==-1)&&!facing.x&&!facing.y))return false;
        const auto adjacent=[&](const BlockPos& p,int sign){
            return BlockPos{p.x+sign*facing.x,p.y+sign*facing.y,p.z+sign*facing.z};
        };
        const auto cell=[&](const BlockPos& p) {
            // Both directions are conservative: this does not infer whether
            // the current native plan is expansion or sticky retraction.
            return allowed(*api,region,EW_PISTON,base,p)&&
                allowed(*api,region,EW_PISTON,base,adjacent(p,1))&&
                allowed(*api,region,EW_PISTON,base,adjacent(p,-1));
        };
        const auto& attached=actor.mAttachedBlocks.get();
        const auto& broken=actor.mBreakBlocks.get();
        if(attached.size()>64||broken.size()>64||!cell(base))return false;
        for(const auto& p:attached)if(!cell(p))return false;
        for(const auto& p:broken)if(!allowed(*api,region,EW_PISTON,base,p))return false;
        return true;
    }
    bool hopper(BlockSource& region,HopperBlockActor& actor) const {
        auto dispatch=host.guardTrustedDispatch();
        const auto* api=dispatch?policy():nullptr;
        const auto base=actor.getPosition();
        if(!api||!fixtures::loaded(region,base)||region.getBlockEntity(base)!=&actor)return false;
        const std::array neighbors{base,BlockPos{base.x-1,base.y,base.z},BlockPos{base.x+1,base.y,base.z},
            BlockPos{base.x,base.y-1,base.z},BlockPos{base.x,base.y+1,base.z},
            BlockPos{base.x,base.y,base.z-1},BlockPos{base.x,base.y,base.z+1}};
        for(const auto& p:neighbors){
            if(!allowed(*api,region,EW_CONTAINER_AUTOMATION,base,p))return false;
            const auto storageProof=inspectWorldContainer(region,p);
            if(storageProof.evidence==ContainerEvidence::Uncertain)return false;
            for(std::size_t i=0;i<storageProof.count;++i)
                if(!allowed(*api,region,EW_CONTAINER_AUTOMATION,base,storageProof.cells[i]))return false;
        }
        return true;
    }
};
}
namespace {
std::atomic<std::shared_ptr<automation::Scope>> active{};
LL_TYPE_INSTANCE_HOOK(IsolatedPistonPlan,ll::memory::HookPriority::Normal,
    PistonBlockActor,&PistonBlockActor::_checkAttachedBlocks,bool,BlockSource& region) {
    auto s=active.load(std::memory_order_acquire);
    if(!s||!s->host.onBoundThread())return origin(region);
    bool matched=false;
    try{matched=s->matches(region);}catch(...){return false;}
    if(!matched)return origin(region);
    // Call native planning exactly once, never spawn/move a block ourselves.
    if(!origin(region))return false;
    try{return active.load(std::memory_order_acquire)==s&&s->piston(region,*this);}
    catch(...){return false;}
}
LL_TYPE_INSTANCE_HOOK(IsolatedBlockHopperTick,ll::memory::HookPriority::Normal,
    HopperBlockActor,&HopperBlockActor::_tick,void,BlockSource& region,int maxRecursion) {
    auto s=active.load(std::memory_order_acquire);
    if(s&&s->host.onBoundThread()){
        try{
            if(s->matches(region)&&(!s->hopper(region,*this)||active.load(std::memory_order_acquire)!=s))return;
        }catch(...){return;}
    }
    origin(region,maxRecursion);
}
}
WorldAutomationValidation::~WorldAutomationValidation(){disable();}
void WorldAutomationValidation::enable(eternal::host::Host& host,Level& level,std::string_view raw,
                                        EcId128 world,public_terrain::Snapshot areas){
    disable();
    if(!host.onBoundThread()||raw.empty()||(!world.low&&!world.high))
        throw std::runtime_error("Invalid isolated automation scope");
    auto s=std::make_shared<automation::Scope>(automation::Scope{host,level,std::string(raw),world,std::move(areas)});
    std::shared_ptr<automation::Scope> expected;
    if(!active.compare_exchange_strong(expected,s,std::memory_order_acq_rel))
        throw std::runtime_error("Automation scope already active");
    scope_=s;
    try{
        if(IsolatedPistonPlan::hook()!=0)throw std::runtime_error("Piston plan hook unavailable");
        piston_=true;
        if(IsolatedBlockHopperTick::hook()!=0)throw std::runtime_error("Hopper tick hook unavailable");
        hopper_=true;
    }catch(...){disable();throw;}
}
void WorldAutomationValidation::disable() noexcept{
    if(scope_){auto expected=scope_;active.compare_exchange_strong(expected,{});scope_.reset();}
    if(hopper_){IsolatedBlockHopperTick::unhook();hopper_=false;}
    if(piston_){IsolatedPistonPlan::unhook();piston_=false;}
}
}
