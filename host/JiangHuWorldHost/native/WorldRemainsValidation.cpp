#include "WorldRemainsValidation.hpp"
#include "EternalSDK/World/native_remains_abi.h"
#include <cstring>
#include "NativeHandbookOriginal.hpp"
#include "mc/world/actor/Hopper.h"
#include "mc/world/actor/Mob.h"
#include "mc/world/level/BlockSource.h"
#include <functional>
#include <optional>
#include "ll/api/memory/Hook.h"
#include "ll/api/service/Bedrock.h"
#include "mc/deps/core/file/PathBuffer.h"
#include "mc/deps/nbt/CompoundTag.h"
#include "mc/entity/components/ActorUniqueIDComponent.h"
#include "mc/legacy/ActorRuntimeID.h"
#include "mc/world/actor/item/ItemActor.h"
#include "mc/world/actor/player/Inventory.h"
#include "mc/world/actor/player/Player.h"
#include "mc/world/item/SaveContext.h"
#include "mc/world/level/Level.h"
#include "mc/world/level/Spawner.h"
#include "mc/world/level/storage/LevelStorage.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace eternal::adapter {
namespace {
using Clock=std::chrono::steady_clock;
constexpr auto protection=std::chrono::seconds(600);
constexpr auto maxTracking=EW_REMAINS_CAP, maxPerDeath=EW_REMAINS_BATCH, maxNbt=EW_REMAINS_BYTES;
std::int64_t wallMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
}

bool same(EcPlayerId a,EcPlayerId b){return a.low==b.low&&a.high==b.high;}
std::optional<ActorUniqueID> sourceId(Actor& actor) {
    const auto component=actor.getEntityContext().tryGetComponent<ActorUniqueIDComponent>();
    if(!component)return {};
    const auto id=component->mActorUniqueID.get(); // Read existing saved identity; do not allocate.
    if(!id.rawID||id==ActorUniqueID::INVALID_ID()||id.rawID==-1)return {};
    return id;
}
std::string serialize(const ItemStack& item) {
    if(item.isNull()||!item.mCount||item.mCount>item.getMaxStackSize())return {};
    const auto data=item.save(SaveContext{SaveContext::SaveUseCase::SaveToDisk});
    if(!data)return {};
    auto bytes=data->toBinaryNbt();
    return bytes.size()<=maxNbt?std::move(bytes):std::string{};
}
struct NativeObject {
    ActorUniqueID id;
    std::uint64_t runtime{};
    std::uintptr_t originalAddress{}; // Never dereferenced.
    std::string bytes;
};
struct Claim {
    NativeObject original;
    ActorUniqueID source;
    EcPlayerId owner{};
    int dimension{};
    Clock::time_point expires;
};
struct Active {
    eternal::host::Host& host;
    eternal::host::LogSink log;
    Level& level;
    std::string raw;
    TravelValidation::Resolve resolve;
    std::atomic_bool enabled{false};
    std::unordered_map<std::uint64_t,Claim> claims;
    Clock::time_point nextPrune{};
    EcId128 save{};
    std::unordered_map<std::int64_t,Claim> restored;
    const EwRemainsApi* journal() const {
        constexpr char service[]=EW_REMAINS_SERVICE;
        const EmServiceRequest request{sizeof(request),EM_STRUCT_VERSION,
            {service,sizeof(service)-1,0},EW_REMAINS_MAJOR,EW_REMAINS_MINOR,0,0};
        EmServiceReference result{sizeof(result),EM_STRUCT_VERSION};
        if(host.queryService(request,result)!=EM_OK||!result.generation||
           result.table_size<sizeof(EwRemainsApi)||!result.table)return nullptr;
        const auto* api=static_cast<const EwRemainsApi*>(result.table);
        return api->struct_size==sizeof(*api)&&api->struct_version==EW_REMAINS_VERSION&&
               api->api_major==EW_REMAINS_MAJOR&&api->load&&api->keep?api:nullptr;
    }
    void restore(EcId128 selected) {
        if(!selected.low&&!selected.high)return;
        auto dispatch=host.guardTrustedDispatch();
        const auto* api=dispatch?journal():nullptr;
        std::vector<EwRemainsOriginal> entries(maxTracking);
        uint32_t count{};
        if(!api||api->load(selected,entries.data(),maxTracking,&count)!=EC_OK||count>maxTracking)
            throw std::runtime_error("World remains ledger unavailable");
        const auto now=Clock::now();
        const auto wall=wallMs();
        for(uint32_t i=0;i<count;++i) {
            const auto& e=entries[i];
            if(e.died_ms<=0||e.died_ms>wall||wall-e.died_ms>=EW_REMAINS_MS||
               !e.length||e.length>maxNbt||(!e.owner.high&&!e.owner.low))continue;
            ActorUniqueID id{},source{};
            id.rawID=e.entity_id;source.rawID=e.source_id;
            const auto expires=now+std::chrono::milliseconds(EW_REMAINS_MS-(wall-e.died_ms));
            restored.emplace(e.entity_id,Claim{NativeObject{id,0,0,
                std::string(reinterpret_cast<const char*>(e.nbt),e.length)},source,e.owner,e.dimension,expires});
        }
        save=selected;
    }
    void bindRestored(ItemActor& item) {
        if(restored.empty()||!item.hasRuntimeID())return;
        const auto id=sourceId(item);
        if(!id)return;
        const auto found=restored.find(id->rawID);
        if(found==restored.end())return;
        auto& claim=found->second;
        const auto runtime=static_cast<std::uint64_t>(item.getRuntimeID().rawID);
        if(!runtime||claims.contains(runtime)||!bound(item.getLevel())||!item.isInWorld()||
           level.fetchEntity(*id,false)!=&item)return;
        // Never bind by distance, display name or runtime ID alone. Only the
        // reloaded native entity with the same source and serialized stack.
        if(Clock::now()<claim.expires&&item.getSourceUniqueID()==claim.source&&
           static_cast<int>(item.getDimensionId())==claim.dimension&&serialize(item.item())==claim.original.bytes){
            claim.original.runtime=runtime;
            claim.original.originalAddress=reinterpret_cast<std::uintptr_t>(&item);
            claims.try_emplace(runtime,std::move(claim));
        }
        restored.erase(found);
    }
    bool bound(Level& other) const {
        const auto live=ll::service::getLevel();
        return live && &other==&level && &*live==&level&&level.getLevelStorage().getFullPath().value==raw;
    }
    bool onThread() const {return enabled.load(std::memory_order_acquire)&&host.onBoundThread();}
    void prune(Clock::time_point now) {
        if(now<nextPrune)return;
        nextPrune=now+std::chrono::seconds(1);
        std::erase_if(claims,[&](const auto& entry){return entry.second.expires<=now;});
        std::erase_if(restored,[&](const auto& entry){return entry.second.expires<=now;});
    }
    std::optional<ActorUniqueID> persistedOriginal(ItemActor& item,const NativeObject& expected) const {
        if(&item.getLevel()!=&level||!item.isInWorld()||!item.hasRuntimeID()||
           item.getRuntimeID().rawID!=expected.runtime||
           reinterpret_cast<std::uintptr_t>(&item)!=expected.originalAddress)return {};
        const auto unique=sourceId(item);
        if(!unique||*unique!=expected.id||level.fetchEntity(*unique,false)!=&item)return {};
        return unique;
    }
    bool reject(ItemActor& item,Player* picker) {
        if(!onThread()||!item.hasRuntimeID())return false;
        bindRestored(item);
        if(claims.empty())return false;
        const auto runtime=item.getRuntimeID().rawID;
        const auto found=claims.find(runtime);
        if(found==claims.end())return false;
        const auto& claim=found->second;
        if(Clock::now()>=claim.expires){claims.erase(found);return false;}
        // Unrelated/reused/reloaded or changed stack: nothing proves it is the
        // original units, so leave it to vanilla. Never infer from location.
        if(!bound(item.getLevel())||!persistedOriginal(item,claim.original)||
           static_cast<int>(item.getDimensionId())!=claim.dimension||
           item.getSourceUniqueID()!=claim.source||serialize(item.item())!=claim.original.bytes){
            claims.erase(found);return false;
        }
        if(!picker||&picker->getLevel()!=&level||!picker->isInWorld()||!picker->isAlive()||picker->isSimulated())return true;
        try {
            auto dispatch=host.guardTrustedDispatch();
            const auto live=dispatch?resolve(*picker):std::nullopt;
            return !live||!live->generation||!same(live->id,claim.owner);
        }catch(...){return true;} // Proven physical original, unproven requester.
    }
};
std::atomic<std::shared_ptr<Active>> active;

struct Frame {
    Active& owner;
    Player& player;
    WorldTravelSession session;
    ActorUniqueID originalPlayer;
    int dimension{};
    Clock::time_point begins;
    std::int64_t diedMs;
    bool equipment{},adding{},disputed{};
    std::vector<std::string> available;
    std::vector<NativeObject> seen;
    void readInventory() {
        available.clear();
        std::vector<const ItemStack*> read;
        read.reserve(maxPerDeath);
        const auto remember=[&](const ItemStack* stack) {
            if(!stack||read.size()>=maxPerDeath||std::find(read.begin(),read.end(),stack)!=read.end())return;
            read.push_back(stack);
            auto bytes=serialize(*stack);
            if(!bytes.empty())available.push_back(std::move(bytes));
        };
        const auto& inventory=player.getInventory();
        const auto size=inventory.getContainerSize();
        if(size<9||size>36){disputed=true;return;}
        for(int i=0;i<size;++i)remember(&inventory.getItem(i));
        for(const auto* stack:player.getAllEquipment())remember(stack);
        remember(&player.getOffhandSlot());
        // Nesting of the two overloads must not give another source quantity.
        for(const auto& earlier:seen){
            const auto also=std::find(available.begin(),available.end(),earlier.bytes);
            if(also!=available.end())available.erase(also);
        }
    }
};
thread_local Frame* death=nullptr;
struct SwapFrame {
    Frame* previous;
    explicit SwapFrame(Frame* value):previous(std::exchange(death,value)){}
    ~SwapFrame(){death=previous;}
};
struct EquipmentScope {
    Frame* frame{};
    explicit EquipmentScope(Mob& actor) noexcept {
        if(!death||death->disputed||death->equipment||&death->player!=&actor)return;
        frame=death;
        try{frame->readInventory();frame->equipment=!frame->disputed;}
        catch(...){frame->disputed=true;}
    }
    ~EquipmentScope(){if(frame)frame->equipment=false;}
};

LL_TYPE_INSTANCE_HOOK(SampleOriginalPlayerDeath,ll::memory::HookPriority::Lowest,
    Player,&Player::$die,void,const ActorDamageSource& cause) {
    const auto scope=active.load(std::memory_order_acquire);
    if(!scope||!scope->onThread())return origin(cause);
    if(death){
        // Even a re-entrant same-player death is not an attribution continuation.
        death->disputed=true;
        SwapFrame disarm(nullptr);
        return origin(cause);
    }
    std::optional<Frame> observed;
    try{
        scope->prune(Clock::now());
        const auto mode=getPlayerGameType();
        if(!isSimulated()&&isPlayerInitialized()&&!isLoading()&&isInWorld()&&
           (mode==GameType::Survival||mode==GameType::Adventure)&&scope->bound(getLevel())&&
           scope->claims.size()<maxTracking){
            auto guarded=scope->host.guardTrustedDispatch();
            const auto session=guarded?scope->resolve(*this):std::nullopt;
            const auto unique=sourceId(*this);
            const int dimension=static_cast<int>(getDimensionId());
            if(session&&session->generation&&(session->id.low||session->id.high)&&unique&&
               scope->level.fetchEntity(*unique,false)==this&&dimension>=0&&dimension<=2){
                observed.emplace(Frame{*scope,*this,*session,*unique,dimension,Clock::now(),wallMs(),false,false,false,{},{}});
                observed->seen.reserve(maxPerDeath);
                observed->available.reserve(maxPerDeath);
            }
        }
    }catch(...){observed.reset();}
    if(!observed)return origin(cause);
    {
        SwapFrame bind(&*observed);
        origin(cause); // Never cancel or repeat native death/equipment drops.
    }
    try{
        const auto& frame=*observed;
        if(frame.disputed||frame.seen.empty()||!scope->onThread()||active.load()!=scope||
           !scope->bound(scope->level)||scope->claims.size()+frame.seen.size()>maxTracking)return;
        // Re-resolve the player, not the old engine pointer after origin().
        auto* actor=scope->level.fetchEntity(frame.originalPlayer,false);
        if(actor!=this||!actor->isPlayer()||!actor->isDead()||actor->isAlive()||actor->getHealth()!=0||
           static_cast<int>(actor->getDimensionId())!=frame.dimension)return;
        auto guarded=scope->host.guardTrustedDispatch();
        const auto online=guarded?scope->resolve(static_cast<Player&>(*actor)):std::nullopt;
        if(!online||online->generation!=frame.session.generation||!same(online->id,frame.session.id))return;
        const auto expires=frame.begins+protection;
        if(Clock::now()>=expires)return;
        std::vector<EwRemainsOriginal> batch;
        if(scope->save.low||scope->save.high)batch.reserve(frame.seen.size());
        for(auto& spawned:observed->seen) {
            auto* native=scope->level.fetchEntity(spawned.id,false);
            if(!native||reinterpret_cast<std::uintptr_t>(native)!=spawned.originalAddress)continue;
            auto* item=ItemActor::tryGetFromEntity(native->getEntityContext(),false);
            if(!item||!scope->persistedOriginal(*item,spawned)||item->getSourceUniqueID()!=frame.originalPlayer||
               static_cast<int>(item->getDimensionId())!=frame.dimension||serialize(item->item())!=spawned.bytes)continue;
            const auto id=spawned.runtime;
            // Recording is bounded and never evicts another active original.
            const auto [slot,inserted]=scope->claims.try_emplace(id,Claim{
                std::move(spawned),frame.originalPlayer,frame.session.id,frame.dimension,expires});
            if(!inserted||(!scope->save.low&&!scope->save.high))continue;
            const auto& object=slot->second.original;
            auto& entry=batch.emplace_back();
            entry.entity_id=object.id.rawID;entry.source_id=frame.originalPlayer.rawID;
            entry.owner=frame.session.id;entry.dimension=frame.dimension;entry.died_ms=frame.diedMs;
            entry.length=static_cast<uint32_t>(object.bytes.size());
            std::memcpy(entry.nbt,object.bytes.data(),object.bytes.size());
        }
        if(!batch.empty()){
            const auto* api=scope->journal();
            if(!api||api->keep(scope->save,batch.data(),static_cast<uint32_t>(batch.size()))!=EC_OK)
                scope->log(EM_LOG_WARNING,"Remains ledger write rejected, keeping current in-memory claims");
        }
    }catch(...){}
}

// These are the exported 26.60 equipment entry points. Only a nested
// call on the same dying Player can open the inventory observation window.
// A player path that never enters these methods produces no claim.
using DropWithCause=void(Mob::*)(const ActorDamageSource&);
using DropWithoutCause=void(Mob::*)();
LL_TYPE_INSTANCE_HOOK(ScopeDeathEquipmentCause,ll::memory::HookPriority::Lowest,
    Mob,static_cast<DropWithCause>(&Mob::$dropEquipmentOnDeath),void,const ActorDamageSource& cause) {
    EquipmentScope bound(*this);
    return origin(cause);
}
LL_TYPE_INSTANCE_HOOK(ScopeDeathEquipmentDirect,ll::memory::HookPriority::Lowest,
    Mob,static_cast<DropWithoutCause>(&Mob::$dropEquipmentOnDeath),void) {
    EquipmentScope bound(*this);
    return origin();
}
LL_TYPE_INSTANCE_HOOK(ObserveOwnedDeathItemSpawn,ll::memory::HookPriority::Lowest,
    Spawner,&Spawner::$spawnItem,ItemActor*,BlockSource& region,const ItemStack& input,Actor* spawner,
    const Vec3& pos,int throwTime) {
    auto* frame=death;
    if(!frame||frame->disputed||!frame->equipment||frame->adding||spawner!=static_cast<Actor*>(&frame->player)||
       frame->seen.size()>=maxPerDeath)return origin(region,input,spawner,pos,throwTime);
    std::string bytes;
    try{bytes=serialize(input);}catch(...){return origin(region,input,spawner,pos,throwTime);}
    auto used=std::find(frame->available.begin(),frame->available.end(),bytes);
    if(bytes.empty()||used==frame->available.end())return origin(region,input,spawner,pos,throwTime);
    struct Pending {Frame& frame;~Pending(){frame.adding=false;}} pending{*frame};
    frame->adding=true;
    auto* result=origin(region,input,spawner,pos,throwTime); // Return exactly what vanilla spawned.
    try{
        if(!result||frame->disputed||!result->hasRuntimeID()||!result->isInWorld()||
           &result->getLevel()!=&frame->owner.level||serialize(result->item())!=bytes)return result;
        const auto id=sourceId(*result);
        const auto runtime=static_cast<std::uint64_t>(result->getRuntimeID().rawID);
        if(!id||!runtime||frame->owner.level.fetchEntity(*id,false)!=result)return result;
        if(std::any_of(frame->seen.begin(),frame->seen.end(),[&](const NativeObject& item){
            return item.id==*id||item.runtime==runtime;
        })){frame->disputed=true;return result;}
        frame->seen.push_back({*id,runtime,reinterpret_cast<std::uintptr_t>(result),std::move(bytes)});
        frame->available.erase(used);
    }catch(...){frame->disputed=true;}
    return result;
}
// The same Hopper primitive is also used by entity-backed hoppers.
// Never infer a death drop by looking at an adjacent player or block.
using PhysicalItem=std::optional<std::reference_wrapper<ItemActor>>;
LL_TYPE_INSTANCE_HOOK(GuardOriginalHopperIntake,ll::memory::HookPriority::Lowest,
    Hopper,&Hopper::_tryMoveInItem,bool,BlockSource& region,Container& destination,
    const PhysicalItem& originalItem,ItemStack& stack,int slot,int face,int count) {
    const auto scope=active.load(std::memory_order_acquire);
    if(scope&&scope->onThread()){
        try {
            if(scope->bound(region.getLevel())&&(restrictedInventoryItem(stack)||
               (originalItem&&scope->reject(originalItem->get(),nullptr))))return false;
        }catch(...){return false;}
    }
    return origin(region,destination,originalItem,stack,slot,face,count);
}
LL_TYPE_INSTANCE_HOOK(GuardOriginalDeathItemTouch,ll::memory::HookPriority::Lowest,
    ItemActor,&ItemActor::$playerTouch,void,Player& picker) {
    try {
        const auto scope=active.load(std::memory_order_acquire);
        if(scope&&scope->reject(*this,&picker))return;
    }catch(...){}
    return origin(picker);
}
LL_TYPE_INSTANCE_HOOK(GuardOriginalDeathItemTake,ll::memory::HookPriority::Lowest,
    Player,&Player::take,bool,Actor& candidate,int amount,int slot) {
    try{
        const auto scope=active.load(std::memory_order_acquire);
        if(scope&&scope->onThread()&&candidate.hasRuntimeID()&&
           (!scope->restored.empty()||scope->claims.contains(candidate.getRuntimeID().rawID))) {
            auto* physical=ItemActor::tryGetFromEntity(candidate.getEntityContext(),false);
            if(physical&&scope->reject(*physical,this))return false;
        }
    }catch(...){}
    return origin(candidate,amount,slot);
}
} // namespace

struct WorldRemainsValidation::Impl {
    std::atomic<std::shared_ptr<Active>> armed;
    bool die{},equipmentCause{},equipmentDirect{},spawn{},touch{},take{},hopper{};
};
WorldRemainsValidation::WorldRemainsValidation():impl_(std::make_unique<Impl>()){}
WorldRemainsValidation::~WorldRemainsValidation(){disable();}
void WorldRemainsValidation::enable(eternal::host::Host& host,eternal::host::LogSink log,Level& level,
        std::string_view rawStorage,TravelValidation::Resolve resolve,EcId128 durableSave) noexcept {
    disable();
    try{
        if(!host.onBoundThread()||rawStorage.empty()||!resolve)return;
        auto instance=std::shared_ptr<Active>(new Active{host,log,level,std::string(rawStorage),std::move(resolve),false,{},{},{},{}});
        if(!instance->bound(level))return;
        instance->claims.reserve(maxTracking);
        try{instance->restore(durableSave);}
        catch(...){
            instance->restored.clear();
            log(EM_LOG_WARNING,"Isolated remains reload unavailable, current-session protection only");
        }
        auto empty=std::shared_ptr<Active>{};
        if(!active.compare_exchange_strong(empty,instance))return;
        impl_->armed.store(instance,std::memory_order_release);
        const auto require=[](int code,bool& connected){
            if(code!=0)throw std::runtime_error("Missing isolated death-item native endpoint");
            connected=true;
        };
        require(GuardOriginalHopperIntake::hook(),impl_->hopper);
        require(GuardOriginalDeathItemTake::hook(),impl_->take);
        require(GuardOriginalDeathItemTouch::hook(),impl_->touch);
        require(ObserveOwnedDeathItemSpawn::hook(),impl_->spawn);
        require(ScopeDeathEquipmentDirect::hook(),impl_->equipmentDirect);
        require(ScopeDeathEquipmentCause::hook(),impl_->equipmentCause);
        require(SampleOriginalPlayerDeath::hook(),impl_->die);
        instance->enabled.store(true,std::memory_order_release);
        log(EM_LOG_INFO,"Isolated original death item pickup gates enabled; native despawn unchanged");
    }catch(...){
        disable();
        try{log(EM_LOG_WARNING,"Isolated original death item pickup not enabled: native endpoint unavailable");}catch(...){}
    }
}
void WorldRemainsValidation::onTick(Level& level) noexcept {
    try{
        const auto scope=impl_->armed.load(std::memory_order_acquire);
        if(scope&&scope->onThread()&&scope->bound(level))scope->prune(Clock::now());
    }catch(...){}
}
WorldRemainsValidation::CleanupEvidence WorldRemainsValidation::cleanupEvidence(ItemActor& item) const noexcept {
    using Evidence=CleanupEvidence;
    try{
        const auto scope=impl_->armed.load(std::memory_order_acquire);
        if(!scope||!scope->onThread()||!item.hasRuntimeID())return Evidence::NotTracked;
        scope->bindRestored(item);
        const auto found=scope->claims.find(item.getRuntimeID().rawID);
        if(found==scope->claims.end())return Evidence::NotTracked;
        const auto& claim=found->second;
        if(Clock::now()>=claim.expires||!scope->bound(item.getLevel())||!scope->persistedOriginal(item,claim.original)||
           static_cast<int>(item.getDimensionId())!=claim.dimension||
           item.getSourceUniqueID()!=claim.source||serialize(item.item())!=claim.original.bytes)
            return Evidence::ChangedOrUnresolved;
        return Evidence::ExactOriginal;
    }catch(...){return Evidence::ChangedOrUnresolved;}
}
void WorldRemainsValidation::disable() noexcept {
    if(auto scope=impl_->armed.exchange({},std::memory_order_acq_rel)){
        scope->enabled.store(false,std::memory_order_release);
        auto original=scope;
        active.compare_exchange_strong(original,std::shared_ptr<Active>{});
    }
    if(impl_->die){SampleOriginalPlayerDeath::unhook();impl_->die=false;}
    if(impl_->equipmentCause){ScopeDeathEquipmentCause::unhook();impl_->equipmentCause=false;}
    if(impl_->equipmentDirect){ScopeDeathEquipmentDirect::unhook();impl_->equipmentDirect=false;}
    if(impl_->spawn){ObserveOwnedDeathItemSpawn::unhook();impl_->spawn=false;}
    if(impl_->touch){GuardOriginalDeathItemTouch::unhook();impl_->touch=false;}
    if(impl_->take){GuardOriginalDeathItemTake::unhook();impl_->take=false;}
    if(impl_->hopper){GuardOriginalHopperIntake::unhook();impl_->hopper=false;}
}
}
