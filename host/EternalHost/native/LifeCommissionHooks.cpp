#include "LifeCommissionHooks.hpp"
#include "HarvestPolicy.hpp"
#include "EternalSDK/Content/commissions_abi.h"
#include "ll/api/event/EventBus.h"
#include "ll/api/event/entity/MobDieEvent.h"
#include "ll/api/memory/Hook.h"
#include "ll/api/service/Bedrock.h"
#include "mc/common/Globals.h"
#include "mc/deps/core/file/PathBuffer.h"
#include "mc/entity/components/ActorOwnerComponent.h"
#include "mc/entity/components/MoveInputComponent.h"
#include "mc/entity/components/MobHurtTimeComponent.h"
#include "mc/entity/components/PlayerPreMobTravelComponent.h"
#include "mc/deps/core/string/HashedString.h"
#include "mc/world/gamemode/SurvivalMode.h"
#include "mc/world/level/BlockPos.h"
#include "mc/world/level/ChunkBlockPos.h"
#include "mc/world/level/chunk/LevelChunk.h"
#include "mc/world/level/dimension/Dimension.h"
#include "mc/world/level/levelgen/feature/OreFeature.h"
#include "mc/world/level/BlockSource.h"
#include "mc/world/level/ShapeType.h"
#include "mc/world/level/block/Block.h"
#include "mc/world/actor/Mob.h"
#include "mc/world/actor/player/Player.h"
#include "mc/world/actor/player/PlayerMovementSettings.h"
#include "mc/world/actor/provider/PlayerMovement.h"
#include "mc/world/level/Level.h"
#include "mc/world/level/Tick.h"
#include "mc/world/level/dimension/DimensionType.h"
#include "mc/world/level/storage/LevelStorage.h"
#include "mc/world/phys/HitResult.h"
#include <nlohmann/json.hpp>
#include <array>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cmath>
#include <fstream>
#include <mutex>
#include <stdexcept>
#include <cstdint>
#include <string_view>
#include <unordered_map>
#include <utility>

namespace eternal::adapter {
namespace {
using Steady=std::chrono::steady_clock;
std::int64_t wall() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
}
namespace fs=std::filesystem;
std::string readPrivate(const fs::path& path) {
    if (fs::symlink_status(path).type()!=fs::file_type::regular)
        throw std::runtime_error("Expected regular commission configuration");
    std::array<char,4097> buffer{};
    std::ifstream input(path,std::ios::binary);
    if (!input) throw std::runtime_error("Commission configuration unreadable");
    input.read(buffer.data(),static_cast<std::streamsize>(buffer.size()));
    const auto size=input.gcount();
    if (input.bad() || !input.eof() || size<=0 || size>=static_cast<std::streamsize>(buffer.size()))
        throw std::runtime_error("Invalid commission configuration size");
    return {buffer.data(),static_cast<std::size_t>(size)};
}
struct OptIn {fs::path storage;std::string marker;EcId128 instance{};};
std::optional<OptIn> optIn(const fs::path& modDirectory) {
    const auto file=modDirectory/"config"/"life"/"commission-observer.json";
    std::error_code error;
    const auto status=fs::symlink_status(file,error);
    if (status.type()==fs::file_type::not_found &&
        (!error || error==std::errc::no_such_file_or_directory)) return {};
    if (error) throw std::runtime_error("Cannot inspect commission configuration");
    bool invalid{};
    std::array<bool,3> seen{};
    const auto object=nlohmann::json::parse(readPrivate(file),[&](int,nlohmann::json::parse_event_t event,
                                                               nlohmann::json& token){
        if (event==nlohmann::json::parse_event_t::key) {
            const auto& name=token.get_ref<const std::string&>();
            const auto field=name=="mode"?0u:name=="storage_path"?1u:name=="world_instance_id"?2u:3u;
            if (field>=seen.size() || seen[field]) invalid=true;
            else seen[field]=true;
        }
        return true;
    });
    if (invalid || !object.is_object() || object.size()!=3 || object.at("mode")!="isolated-test")
        throw std::runtime_error("Expected explicit isolated-test setting");
    const auto name=object.at("storage_path").get<std::string>();
    if (name.empty() || name.size()>1024 || name.find('\0')!=std::string::npos)
        throw std::runtime_error("Invalid configured save path");
    OptIn result{};
    result.storage=fs::path(std::u8string(name.begin(),name.end()));
    result.marker=object.at("world_instance_id").get<std::string>();
    if (!result.storage.is_absolute() || result.marker.size()!=32 ||
        result.marker.find_first_not_of("0123456789abcdef")!=std::string::npos)
        throw std::runtime_error("Invalid configured save identity");
    const auto* key=result.marker.data();
    const auto high=std::from_chars(key,key+16,result.instance.high,16);
    const auto low=std::from_chars(key+16,key+32,result.instance.low,16);
    if (high.ec!=std::errc{} || low.ec!=std::errc{} || (!result.instance.high && !result.instance.low))
        throw std::runtime_error("Invalid configured save namespace");
    return result;
}
const ElCommissionIngress* ingress(eternal::host::Host& host) {
    const EmServiceRequest request{sizeof(EmServiceRequest),EM_STRUCT_VERSION,
        {EL_COMMISSIONS_NATIVE_SERVICE,sizeof(EL_COMMISSIONS_NATIVE_SERVICE)-1,0},
        EL_COMMISSIONS_NATIVE_MAJOR,EL_COMMISSIONS_NATIVE_MINOR,0,0};
    EmServiceReference reference{sizeof(EmServiceReference),EM_STRUCT_VERSION};
    if (host.queryService(request,reference)!=EM_OK || !reference.table ||
        reference.table_size<sizeof(ElCommissionIngress) || reference.api_major!=EL_COMMISSIONS_NATIVE_MAJOR)
        return nullptr;
    const auto* api=static_cast<const ElCommissionIngress*>(reference.table);
    return api->struct_size>=sizeof(*api) && api->struct_size<=reference.table_size &&
        api->struct_version==EL_COMMISSIONS_NATIVE_VERSION && api->api_major==EL_COMMISSIONS_NATIVE_MAJOR &&
        api->bind_world && api->observe_defeat && api->flush?api:nullptr;
}
bool contentEnabled(eternal::host::Host& host) {
    const EmServiceRequest request{sizeof(EmServiceRequest),EM_STRUCT_VERSION,
        {ETERNAL_COMMISSIONS_SERVICE_ID,sizeof(ETERNAL_COMMISSIONS_SERVICE_ID)-1,0},
        ETERNAL_COMMISSIONS_API_MAJOR,ETERNAL_COMMISSIONS_API_MINOR,0,0};
    EmServiceReference reference{sizeof(EmServiceReference),EM_STRUCT_VERSION};
    return host.queryService(request,reference)==EM_OK;
}
const ElEncounterCommissionApi* encounterApi(eternal::host::Host& host) {
    const EmServiceRequest query{sizeof(EmServiceRequest),EM_STRUCT_VERSION,
        {EL_ENCOUNTER_COMMISSION_SERVICE,sizeof(EL_ENCOUNTER_COMMISSION_SERVICE)-1,0},
        EL_COMMISSIONS_NATIVE_MAJOR,EL_COMMISSIONS_NATIVE_MINOR,0,0};
    EmServiceReference ref{sizeof(ref),EM_STRUCT_VERSION};
    if(host.queryService(query,ref)!=EM_OK||!ref.table||ref.table_size<sizeof(ElEncounterCommissionApi)||
       ref.api_major!=EL_COMMISSIONS_NATIVE_MAJOR||!ref.generation)return nullptr;
    const auto* api=static_cast<const ElEncounterCommissionApi*>(ref.table);
    return api->struct_size>=sizeof(*api)&&api->struct_size<=ref.table_size&&
        api->struct_version==EL_COMMISSIONS_NATIVE_VERSION&&api->api_major==EL_COMMISSIONS_NATIVE_MAJOR&&
        api->freeze&&api->commit?api:nullptr;
}
const ElMatureWheatApi* wheatApi(eternal::host::Host& host) {
    const EmServiceRequest request{sizeof(request),EM_STRUCT_VERSION,
        {EL_MATURE_WHEAT_SERVICE,sizeof(EL_MATURE_WHEAT_SERVICE)-1,0},
        EL_COMMISSIONS_NATIVE_MAJOR,EL_COMMISSIONS_NATIVE_MINOR,0,0};
    EmServiceReference ref{sizeof(ref),EM_STRUCT_VERSION};
    if (host.queryService(request,ref)!=EM_OK||!ref.table||!ref.generation||
        ref.table_size<sizeof(ElMatureWheatApi)||ref.api_major!=EL_COMMISSIONS_NATIVE_MAJOR) return nullptr;
    const auto* api=static_cast<const ElMatureWheatApi*>(ref.table);
    return api->struct_size>=sizeof(*api)&&api->struct_size<=ref.table_size&&
        api->struct_version==EL_COMMISSIONS_NATIVE_VERSION&&api->api_major==EL_COMMISSIONS_NATIVE_MAJOR&&
        api->observe&&api->flush?api:nullptr;
}
bool markerMatches(const fs::path& storage,std::string_view filename,std::string_view expected) {
    auto value=readPrivate(storage/fs::u8path(filename));
    if (!value.empty()&&value.back()=='\n') {
        value.pop_back();
        if (!value.empty()&&value.back()=='\r') value.pop_back();
    }
    return value==expected;
}
bool wheatMarker(const fs::path& storage,std::string_view expected) {
    return markerMatches(storage,".eternalworld-commission-wheat-id",expected);
}
bool sameId(EcId128 left,EcId128 right) noexcept {
    return left.low==right.low&&left.high==right.high;
}
struct WheatScope {
    eternal::host::Host& host;
    Level& level;
    std::string raw,marker;
    fs::path path;
    EcId128 world;
    LifeCommissionHooks::LiveActor actor;
    bool moreCrops{};
    struct Candidate {Player* player; EcPlayerId id; BlockPos pos; bool extra;};
    bool approved(bool extra) const {
        return fs::equivalent(path,fs::canonical(fs::u8path(raw)))&&wheatMarker(path,marker)&&
            (!extra||(moreCrops&&markerMatches(path,".eternalworld-commission-crops-id",marker)));
    }

    bool inSave(Player& player) const {
        const auto live=ll::service::getLevel();
        if (!live||&*live!=&level||player.isSimulated()||!player.isPlayerInitialized()||
            player.isLoading()||!player.isInWorld()||!player.isAlive()||
            &player.getLevel()!=&level||static_cast<int>(player.getDimensionId())!=0||
            level.getLevelStorage().getFullPath().value!=raw) return false;
        const auto mode=player.getPlayerGameType();
        return mode==GameType::Survival||mode==GameType::Adventure;
    }
    const Block* loadedCell(Player& player,const BlockPos& pos) const {
        constexpr int border=30000000;
        if (pos.x < -border||pos.x>border||pos.z < -border||pos.z>border||
            pos.y < -2048||pos.y>2047) return nullptr;
        const auto& region=player.getDimensionBlockSourceConst();
        if (pos.y<region.getMinHeight()||pos.y>=region.getMaxHeight()||!region.getChunkAt(pos)) return nullptr;
        return &region.getBlock(pos);
    }
    std::optional<Candidate> before(Player& player,const BlockPos& pos) const {
        if (!inSave(player)) return {};
        const auto* block=loadedCell(player,pos);
        if (!block) return {};
        const auto& type=block->getTypeName();
        if (!harvest::eligible(type,7,moreCrops)) return {};
        const bool extra=type!="minecraft:wheat";
        const auto* state=block->getBlockType().getBlockState(HashedString{std::string_view{"growth"}});
        if (!state||!harvest::eligible(type,block->getState<int>(*state).value_or(-1),moreCrops)) return {};
        const auto eye=player.getEyePos();
        const Vec3 center{static_cast<float>(pos.x)+.5f,static_cast<float>(pos.y)+.5f,static_cast<float>(pos.z)+.5f};
        const double dx=static_cast<double>(eye.x)-center.x,dy=static_cast<double>(eye.y)-center.y,
                     dz=static_cast<double>(eye.z)-center.z;
        const auto distance=dx*dx+dy*dy+dz*dz;
        if (!std::isfinite(distance)||distance>36.0||!player.canSee(center,ShapeType::Collision)) return {};
        if (!approved(extra)) return {};
        const auto current=actor(player);
        if (!current||(!current->low&&!current->high)) return {};
        return Candidate{&player,*current,pos,extra};
    }
    void after(const Candidate& observed) const {
        // Never dereference the pre-break Player after an engine callback.
        // Resolve the original live connection by pointer then authenticate.
        const auto live=ll::service::getLevel();
        if (!live||&*live!=&level) return;
        live->forEachPlayer([&](Player& candidate) {
            if (&candidate!=observed.player||!inSave(candidate)) return true;
            const auto current=actor(candidate);
            const auto* block=loadedCell(candidate,observed.pos);
            if (current&&sameId(*current,observed.id)&&block&&block->isAir()&&approved(observed.extra)) {
                if (const auto* api=wheatApi(host)) {
                    const ElVerifiedMatureWheat proof{sizeof(proof),EL_COMMISSIONS_NATIVE_VERSION,world,*current,
                        wall(),observed.pos.x,observed.pos.y,observed.pos.z,0};
                    (void)api->observe(&proof);
                }
            }
            return false;
        });
    }
};
std::atomic<std::shared_ptr<WheatScope>> activeWheat{};
// The event API is pre-break/cancellable. Observe the actual protected
// SurvivalMode operation without altering its return value or outcome.
LL_TYPE_INSTANCE_HOOK(
    IsolatedMatureWheatBreak,ll::memory::HookPriority::Normal,
    SurvivalMode,&SurvivalMode::$destroyBlock,bool,BlockPos const& pos,uchar face
) {
    const auto scope=activeWheat.load(std::memory_order_acquire);
    if (!scope || face>=6 || !scope->host.onBoundThread()) return origin(pos,face);
    auto dispatch=scope->host.guardTrustedDispatch();
    if (!dispatch || activeWheat.load(std::memory_order_acquire)!=scope) return origin(pos,face);
    std::optional<WheatScope::Candidate> prior;
    try {prior=scope->before(this->mPlayer,pos);} catch (...) {}
    const auto applied=origin(pos,face);
    if (applied && prior && activeWheat.load(std::memory_order_acquire)==scope) {
        try {scope->after(*prior);} catch (...) {}
    }
    return applied;
}
const ElNaturalIronApi* ironApi(eternal::host::Host& host) {
    const EmServiceRequest request{sizeof(request),EM_STRUCT_VERSION,
        {EL_NATURAL_IRON_SERVICE,sizeof(EL_NATURAL_IRON_SERVICE)-1,0},
        EL_COMMISSIONS_NATIVE_MAJOR,EL_COMMISSIONS_NATIVE_MINOR,0,0};
    EmServiceReference ref{sizeof(ref),EM_STRUCT_VERSION};
    if (host.queryService(request,ref)!=EM_OK||!ref.table||!ref.generation||
        ref.table_size<sizeof(ElNaturalIronApi)||ref.api_major!=EL_COMMISSIONS_NATIVE_MAJOR) return nullptr;
    const auto* api=static_cast<const ElNaturalIronApi*>(ref.table);
    return api->struct_size>=sizeof(*api)&&api->struct_size<=ref.table_size&&
        api->struct_version==EL_COMMISSIONS_NATIVE_VERSION&&api->api_major==EL_COMMISSIONS_NATIVE_MAJOR&&
        api->observe&&api->flush?api:nullptr;
}
unsigned ironKind(const Block& block) {
    const auto& name=block.getTypeName();
    if (name=="minecraft:iron_ore") return 1;
    if (name=="minecraft:deepslate_iron_ore") return 2;
    return 0;
}
struct NativeIronScope;
struct IronWrite {
    const LevelChunk* chunk;
    ChunkBlockPos local;
    std::uint64_t sequence;
};
struct GenerationFrame {
    NativeIronScope& scope;
    GenerationFrame* parent;
    std::vector<IronWrite> writes;
};
struct IronBreak {
    NativeIronScope& scope;
    IronBreak* parent;
    IronWrite write;
    BlockPos pos;
    Player* player;
    EcPlayerId id;
    unsigned kind;
};
thread_local GenerationFrame* oreFrame{};
thread_local IronBreak* oreBreak{};
struct NativeIronScope {
    eternal::host::Host& host;
    Level& level;
    std::string raw,marker;
    fs::path path;
    EcId128 world;
    LifeCommissionHooks::LiveActor liveActor;
    enum class Stage { Pending, Generated, Ready, Reserved, Breaking, Broken };
    struct Site {std::uint64_t sequence;unsigned kind;Stage stage;};
    std::mutex mutex;
    std::unordered_map<const LevelChunk*,std::unordered_map<ChunkBlockPos,Site>> chunks;
    std::size_t tracked{};
    std::uint64_t serial{};
    NativeIronScope(eternal::host::Host& h,Level& l,std::string r,std::string m,fs::path p,EcId128 w,
                    LifeCommissionHooks::LiveActor a)
        : host(h),level(l),raw(std::move(r)),marker(std::move(m)),path(std::move(p)),world(w),liveActor(std::move(a)) {}
    bool inScope(const LevelChunk& chunk) const {
        return &chunk.mLevel==static_cast<const ILevel*>(&level)&&
            static_cast<int>(chunk.mDimension.getDimensionId())==0;
    }
    bool inSave(Player& player) const {
        const auto live=ll::service::getLevel();
        if (!live||&*live!=&level||player.isSimulated()||!player.isPlayerInitialized()||player.isLoading()||
            !player.isInWorld()||!player.isAlive()||&player.getLevel()!=&level||
            static_cast<int>(player.getDimensionId())!=0||level.getLevelStorage().getFullPath().value!=raw)
            return false;
        const auto mode=player.getPlayerGameType();
        return mode==GameType::Survival||mode==GameType::Adventure;
    }
    Site* find(const LevelChunk* chunk,const ChunkBlockPos& local) {
        const auto group=chunks.find(chunk);
        if (group==chunks.end()) return nullptr;
        const auto site=group->second.find(local);
        return site==group->second.end()?nullptr:&site->second;
    }
    void erase(const LevelChunk* chunk,const ChunkBlockPos& local) {
        if (const auto group=chunks.find(chunk);group!=chunks.end()) {
            tracked-=group->second.erase(local);
            if (group->second.empty()) chunks.erase(group);
        }
    }
    void forget(const LevelChunk* chunk) {
        std::lock_guard lock(mutex);
        if (const auto found=chunks.find(chunk);found!=chunks.end()) {
            tracked-=found->second.size();chunks.erase(found);
        }
    }
    std::optional<IronWrite> startWrite(LevelChunk& chunk,const ChunkBlockPos& local,const Block& next) {
        if (!inScope(chunk)) return {};
        const bool expectedBreak=oreBreak && &oreBreak->scope==this&&oreBreak->write.chunk==&chunk&&
            oreBreak->write.local==local&&next.isAir();
        const auto state=chunk.mLoadState.get().load(std::memory_order_acquire);
        const bool inGenerator=state==ChunkState::Generating||state==ChunkState::DecorationPostProcessing;
        // OreFeature run on an already loaded chunk (for example an operator
        // feature placement) is not natural chunk generation.
        const auto kind=inGenerator&&oreFrame && &oreFrame->scope==this ? ironKind(next) : 0u;
        const Block* before=expectedBreak||kind?&chunk.getBlock(local):nullptr;
        const auto oldKind=expectedBreak?ironKind(*before):0;
        const bool originalMaterial=kind&&(before->getTypeName()=="minecraft:stone"||
                                          before->getTypeName()=="minecraft:deepslate");
        std::lock_guard lock(mutex);
        auto* existing=find(&chunk,local);
        if (existing&&expectedBreak&&existing->sequence==oreBreak->write.sequence&&
            (existing->stage==Stage::Reserved||existing->stage==Stage::Breaking)&&oldKind==existing->kind) {
            existing->stage=Stage::Breaking;
            return oreBreak->write;
        }
        erase(&chunk,local);
        if (!originalMaterial||tracked>=32768||oreFrame->writes.size()>=128) return {};
        if (++serial==0) return {};
        const IronWrite write{&chunk,local,serial};
        oreFrame->writes.push_back(write);
        chunks[&chunk].emplace(local,Site{serial,kind,Stage::Pending});
        ++tracked;
        return write;
    }
    void finishWrite(const IronWrite& write,bool air,unsigned kind) {
        std::lock_guard lock(mutex);
        auto* stored=find(write.chunk,write.local);
        if (!stored||stored->sequence!=write.sequence) return;
        if (stored->stage==Stage::Breaking&&air) {stored->stage=Stage::Broken;return;}
        if (stored->stage==Stage::Pending&&kind==stored->kind) {stored->stage=Stage::Generated;return;}
        if (stored->stage==Stage::Broken&&air) return;
        erase(write.chunk,write.local);
    }
    void finishVein(const GenerationFrame& frame,bool succeeded) {
        std::lock_guard lock(mutex);
        for (const auto& write:frame.writes) {
            auto* stored=find(write.chunk,write.local);
            if (!stored||stored->sequence!=write.sequence) continue;
            if (succeeded&&stored->stage==Stage::Generated) stored->stage=Stage::Ready;
            else erase(write.chunk,write.local);
        }
    }
    std::optional<IronBreak> reserve(Player& player,const BlockPos& pos) {
        if (!inSave(player)||pos.x < -30000000||pos.x>30000000||pos.z < -30000000||pos.z>30000000) return {};
        const auto& region=player.getDimensionBlockSourceConst();
        if (pos.y<region.getMinHeight()||pos.y>=region.getMaxHeight()) return {};
        const auto* chunk=region.getChunkAt(pos);
        if (!chunk||!inScope(*chunk)||chunk->mLoadState.get().load(std::memory_order_acquire)!=ChunkState::Loaded)
            return {};
        const auto kind=ironKind(region.getBlock(pos));
        if (!kind) return {};
        const auto eye=player.getEyePos();
        const Vec3 center{static_cast<float>(pos.x)+.5f,static_cast<float>(pos.y)+.5f,static_cast<float>(pos.z)+.5f};
        const double dx=static_cast<double>(eye.x)-center.x,dy=static_cast<double>(eye.y)-center.y,
                     dz=static_cast<double>(eye.z)-center.z;
        const auto reach=dx*dx+dy*dy+dz*dz;
        if (!std::isfinite(reach)||reach>36) return {};
        const BlockPos eyeCell{static_cast<int>(std::floor(eye.x)),static_cast<int>(std::floor(eye.y)),
                               static_cast<int>(std::floor(eye.z))};
        const BlockPos minimum{std::min(eyeCell.x,pos.x),std::min(eyeCell.y,pos.y),std::min(eyeCell.z,pos.z)};
        const BlockPos maximum{std::max(eyeCell.x,pos.x),std::max(eyeCell.y,pos.y),std::max(eyeCell.z,pos.z)};
        if (minimum.y<region.getMinHeight()||maximum.y>=region.getMaxHeight()||
            !region.areChunksFullyLoaded(minimum,maximum)) return {};
        const auto hit=region.clip(eye,center,false,ShapeType::Collision,7,false,false,&player,
                                   [](const BlockSource&,const Block&,bool){return true;},false);
        if (hit.mType!=HitResultType::Tile||hit.mBlock!=pos||
            !fs::equivalent(path,fs::canonical(fs::u8path(raw)))||
            !markerMatches(path,".eternalworld-commission-id",marker)||
            !markerMatches(path,".eternalworld-commission-natural-iron-id",marker)) return {};
        const auto id=liveActor(player);
        if (!id||(!id->high&&!id->low)) return {};
        const ChunkBlockPos local{pos,region.getMinHeight()};
        std::lock_guard lock(mutex);
        auto* original=find(chunk,local);
        if (!original||original->stage!=Stage::Ready||original->kind!=kind) return {};
        original->stage=Stage::Reserved;
        return IronBreak{*this,oreBreak,{chunk,local,original->sequence},pos,&player,*id,kind};
    }
    bool take(const IronWrite& write) {
        std::lock_guard lock(mutex);
        const auto* original=find(write.chunk,write.local);
        if (!original||original->sequence!=write.sequence) return false;
        const bool exact=original->stage==Stage::Broken;
        erase(write.chunk,write.local);
        return exact;
    }
    void report(const IronBreak& candidate) {
        const auto live=ll::service::getLevel();
        if (!live||&*live!=&level) return;
        live->forEachPlayer([&](Player& player) {
            if (&player!=candidate.player||!inSave(player)) return true;
            const auto id=liveActor(player);
            const auto& source=player.getDimensionBlockSourceConst();
            if (id&&sameId(*id,candidate.id)&&source.getChunkAt(candidate.pos)==candidate.write.chunk&&
                source.getBlock(candidate.pos).isAir()) {
                if (const auto* api=ironApi(host)) {
                    const ElVerifiedNaturalIron proof{sizeof(proof),EL_COMMISSIONS_NATIVE_VERSION,world,*id,wall(),
                        candidate.pos.x,candidate.pos.y,candidate.pos.z,candidate.kind};
                    (void)api->observe(&proof);
                }
            }
            return false;
        });
    }
};
std::atomic<std::shared_ptr<NativeIronScope>> activeIron{};
LL_TYPE_INSTANCE_HOOK(
    IsolatedOreFeature,ll::memory::HookPriority::Normal,OreFeature,&OreFeature::$place,std::optional<BlockPos>,
    IFeature::PlacementContext const& context
) {
    const auto scope=activeIron.load(std::memory_order_acquire);
    if (!scope) return origin(context);
    GenerationFrame frame{*scope,oreFrame,{}};
    oreFrame=&frame;
    try {
        auto result=origin(context);
        oreFrame=frame.parent;
        try {scope->finishVein(frame,result.has_value());} catch (...) {}
        return result;
    } catch (...) {
        oreFrame=frame.parent;
        try {scope->finishVein(frame,false);} catch (...) {}
        throw;
    }
}
LL_TYPE_INSTANCE_HOOK(
    IsolatedIronChunkSet,ll::memory::HookPriority::Normal,LevelChunk,&LevelChunk::setBlock,const Block&,
    ChunkBlockPos const& pos,Block const& block,BlockSource* source,std::shared_ptr<BlockActor> actor,
    BlockChangeContext const& change
) {
    const auto scope=activeIron.load(std::memory_order_acquire);
    std::optional<IronWrite> witness;
    if (scope) try {witness=scope->startWrite(*this,pos,block);}
    catch (...) {try {scope->forget(this);} catch (...) {}}
    const auto& result=origin(pos,block,source,std::move(actor),change);
    if (witness) try {
        const auto& after=this->getBlock(pos);
        scope->finishWrite(*witness,after.isAir(),ironKind(after));
    } catch (...) {try {scope->forget(this);} catch (...) {}}
    return result;
}
LL_TYPE_INSTANCE_HOOK(
    IsolatedIronChunkSetSimple,ll::memory::HookPriority::Normal,LevelChunk,&LevelChunk::setBlockSimple,void,
    ChunkBlockPos const& pos,Block const& block
) {
    const auto scope=activeIron.load(std::memory_order_acquire);
    std::optional<IronWrite> witness;
    if (scope) try {witness=scope->startWrite(*this,pos,block);}
    catch (...) {try {scope->forget(this);} catch (...) {}}
    origin(pos,block);
    if (witness) try {
        const auto& after=this->getBlock(pos);
        scope->finishWrite(*witness,after.isAir(),ironKind(after));
    } catch (...) {try {scope->forget(this);} catch (...) {}}
}
LL_TYPE_INSTANCE_HOOK(
    IsolatedIronChunkReplace,ll::memory::HookPriority::Normal,LevelChunk,&LevelChunk::setBlockVolume,void,
    BlockVolume const& blocks,uint yOffset
) {
    if (const auto scope=activeIron.load(std::memory_order_acquire)) try {scope->forget(this);} catch (...) {}
    origin(blocks,yOffset);
    if (const auto scope=activeIron.load(std::memory_order_acquire)) try {scope->forget(this);} catch (...) {}
}
LL_TYPE_INSTANCE_HOOK(
    IsolatedIronChunkLegacyReplace,ll::memory::HookPriority::Normal,LevelChunk,&LevelChunk::setAllBlockTypeIDAndData,void,
    buffer_span<BlockID> ids,buffer_span<NibblePair> data
) {
    if (const auto scope=activeIron.load(std::memory_order_acquire)) try {scope->forget(this);} catch (...) {}
    origin(std::move(ids),std::move(data));
    if (const auto scope=activeIron.load(std::memory_order_acquire)) try {scope->forget(this);} catch (...) {}
}
LL_TYPE_INSTANCE_HOOK(
    IsolatedIronChunkUnload,ll::memory::HookPriority::Normal,LevelChunk,&LevelChunk::$dtor,void
) {
    if (const auto scope=activeIron.load(std::memory_order_acquire)) try {scope->forget(this);} catch (...) {}
    origin();
}
LL_TYPE_INSTANCE_HOOK(
    IsolatedNaturalIronBreak,ll::memory::HookPriority::Low,SurvivalMode,&SurvivalMode::$destroyBlock,bool,
    BlockPos const& pos,uchar face
) {
    const auto scope=activeIron.load(std::memory_order_acquire);
    if (!scope||face>=6||!scope->host.onBoundThread()) return origin(pos,face);
    auto guard=scope->host.guardTrustedDispatch();
    if (!guard||activeIron.load(std::memory_order_acquire)!=scope) return origin(pos,face);
    std::optional<IronBreak> candidate;
    try {
        if (auto reserved=scope->reserve(this->mPlayer,pos)) candidate.emplace(std::move(*reserved));
    } catch (...) {}
    if (!candidate) return origin(pos,face);
    oreBreak=&*candidate;
    try {
        const auto result=origin(pos,face);
        oreBreak=candidate->parent;
        try {if (scope->take(candidate->write)&&result) scope->report(*candidate);} catch (...) {}
        return result;
    } catch (...) {
        oreBreak=candidate->parent;
        try {(void)scope->take(candidate->write);} catch (...) {}
        throw;
    }
}
const ElWalkingApi* walkingApi(eternal::host::Host& host) {
    const EmServiceRequest request{sizeof(request),EM_STRUCT_VERSION,
        {EL_WALKING_SERVICE,sizeof(EL_WALKING_SERVICE)-1,0},
        EL_COMMISSIONS_NATIVE_MAJOR,EL_COMMISSIONS_NATIVE_MINOR,0,0};
    EmServiceReference ref{sizeof(ref),EM_STRUCT_VERSION};
    if (host.queryService(request,ref)!=EM_OK||!ref.table||!ref.generation||
        ref.table_size<sizeof(ElWalkingApi)||ref.api_major!=EL_COMMISSIONS_NATIVE_MAJOR) return nullptr;
    const auto* api=static_cast<const ElWalkingApi*>(ref.table);
    return api->struct_size>=sizeof(*api)&&api->struct_size<=ref.table_size&&
        api->struct_version==EL_COMMISSIONS_NATIVE_VERSION&&api->api_major==EL_COMMISSIONS_NATIVE_MAJOR&&
        api->observe&&api->flush?api:nullptr;
}
struct WalkingScope {
    eternal::host::Host& host;
    Level& level;
    std::string raw,marker;
    fs::path path;
    EcId128 world;
    LifeCommissionHooks::LiveActor actor;
    struct Route {
        EcPlayerId player{};
        std::uint64_t tick{};
        Vec3 end{};
        bool primed{};
        ElVerifiedWalkSlice slice{};
    };
    std::unordered_map<const Player*,Route> routes;
    Steady::time_point nextDrain{Steady::now()+std::chrono::milliseconds(900)};
    bool allowed{true};
    bool matchesSave() const {
        try {
            const auto live=ll::service::getLevel();
            return live && &*live==&level && level.getLevelStorage().getFullPath().value==raw &&
                fs::equivalent(path,fs::canonical(fs::u8path(raw)))&&
                markerMatches(path,".eternalworld-commission-id",marker)&&
                markerMatches(path,".eternalworld-commission-walking-id",marker);
        } catch (...) {return false;}
    }
    static bool coordinates(const Vec3& v) noexcept {
        return std::isfinite(v.x)&&std::isfinite(v.y)&&std::isfinite(v.z)&&
               std::abs(v.x)<30000000&&std::abs(v.z)<30000000&&std::abs(v.y)<2047;
    }
    static bool equal(const Vec3& a,const Vec3& b) noexcept {
        return a.x==b.x&&a.y==b.y&&a.z==b.z;
    }
    void record(Player& player,const Vec3& start) {
        if (!allowed||&player.getLevel()!=&level) return;
        const auto at=routes.find(&player);
        const auto unprime=[&](){if (at!=routes.end()) at->second.primed=false;};
        if (player.isSimulated()||!player.isPlayerInitialized()||player.isLoading()||
            !player.isInWorld()||!player.isAlive()||player.isDead()||
            static_cast<int>(player.getDimensionId())!=0||player.isInsidePortal()||
            !player.isOnGround()||player.isSleeping()||player.getVehicle()||player.hasPassenger()||
            player.isCrawling()||player.isSwimming()||player.isGliding()||player.isFlying()||
            player.isJumping()||player.onClimbableBlock()||player.isInWater()||
            player.isUnderLiquid(SharedTypes::v1_26_20::MaterialType::Lava)) {unprime();return;}
        const auto mode=player.getPlayerGameType();
        const auto& settings=player.getMovementSettings();
        const auto& context=player.getEntityContext();
        const auto input=context.tryGetComponent<MoveInputComponent>();
        const auto hurt=context.tryGetComponent<MobHurtTimeComponent>();
        const auto position=PlayerMovement::getPositionMode(context);
        if ((mode!=GameType::Survival&&mode!=GameType::Adventure)||
            !settings.mPlayerTickConfig.get().mIsStrictMovement||
            settings.mReplay.get().mMode==ReplayStateMode::Off||
            position!=PlayerPositionModeComponent::PositionMode::Normal||
            !input||(hurt&&hurt->mValue>0)) {unprime();return;}
        const auto& desired=input->mMove.get();
        const auto intent=desired.x*desired.x+desired.y*desired.y;
        if (!std::isfinite(intent)||intent<0.0001f||intent>2.01f) {unprime();return;}
        const auto finish=player.getPosition();
        if (!coordinates(start)||!coordinates(finish)) {unprime();return;}
        const auto dx=static_cast<double>(finish.x)-start.x;
        const auto dz=static_cast<double>(finish.z)-start.z;
        const auto horizontal=std::hypot(dx,dz);
        if (std::abs(static_cast<double>(finish.y)-start.y)>.625||
            horizontal>static_cast<double>(EL_WALK_MAX_STEP_MM)/1000.0) {unprime();return;}
        const auto& region=player.getDimensionBlockSourceConst();
        const auto block=[](const Vec3& v) {
            return BlockPos{static_cast<int>(std::floor(v.x)),static_cast<int>(std::floor(v.y)),
                            static_cast<int>(std::floor(v.z))};
        };
        const auto startCell=block(start),endCell=block(finish);
        if (!region.getChunkAt(startCell)||!region.getChunkAt(endCell)) {unprime();return;}
        const auto current=actor(player);
        if (!current||(!current->low&&!current->high)) {unprime();return;}
        if (at==routes.end()&&routes.size()>=EL_WALK_MAX_SLICES) return;
        auto& route=routes.try_emplace(&player).first->second;
        if (!sameId(route.player,*current)) {route=Route{};route.player=*current;}
        const auto tick=level.getCurrentTick().tickID;
        if (route.primed&&tick<=route.tick) return; // Never credit replay/catch-up steps twice per server tick.
        const bool continuous=route.primed&&tick-route.tick==1&&equal(route.end,start);
        route.primed=true;
        route.tick=tick;
        route.end=finish;
        const auto mm=static_cast<std::uint32_t>(horizontal*1000.0);
        if (!continuous||!mm) return;
        const auto timestamp=wall();
        if (timestamp<=0) return;
        auto& slice=route.slice;
        if (!slice.steps) {
            slice={sizeof(slice),EL_COMMISSIONS_NATIVE_VERSION,world,*current,timestamp,timestamp,0,0};
        }
        if (timestamp<slice.last_at_unix_ms||timestamp-slice.first_at_unix_ms>1000||
            slice.steps>=EL_WALK_MAX_SLICE_STEPS) return;
        slice.last_at_unix_ms=timestamp;
        slice.milliblocks+=mm;
        ++slice.steps;
    }
    EcStatus drain(bool persist) {
        const auto now=Steady::now();
        if (!persist&&now<nextDrain) return EC_OK;
        nextDrain=now+std::chrono::milliseconds(900);
        allowed=matchesSave();
        if (!allowed) {routes.clear();return EC_DENIED;}
        auto guard=host.guardTrustedDispatch();
        const auto* api=guard?walkingApi(host):nullptr;
        if (!api) {routes.clear();return EC_NOT_READY;}
        std::array<ElVerifiedWalkSlice,EL_WALK_MAX_SLICES> observations;
        std::uint32_t count=0;
        for (auto& [_,route]:routes) {
            if (!route.slice.steps) continue;
            // The provider owns accepted batches/retries; Host never resends motions.
            observations[count++]=std::exchange(route.slice,{});
        }
        EcStatus status=count?api->observe(observations.data(),count):EC_OK;
        if (persist) {
            if (const auto saved=api->flush();saved!=EC_OK) status=saved;
        }
        return status;
    }
};
std::atomic<std::shared_ptr<WalkingScope>> activeWalking{};
LL_STATIC_HOOK(
    IsolatedOverworldTravel,ll::memory::HookPriority::Normal,&doPlayerMovementStatsEventSystem,void,
    StrictEntityContext& context,ActorOwnerComponent& owner,
    PlayerPreMobTravelComponent const& pre,StateVectorComponent const& state
) {
    // This is the native movement stats system's pre-travel position and
    // current server state, not client positions or two sampled tick endpoints.
    const auto scope=activeWalking.load(std::memory_order_acquire);
    if (scope&&scope->host.onBoundThread()) {
        try {
            auto* self=owner.mActor.get();
            // The ECS travel output must be the actual active server
            // actor's state vector, never a detached simulation snapshot.
            if (self&&!self->isClientSide()&&self->isPlayer() && &state.mPos.get()==&self->getPosition())
                scope->record(static_cast<Player&>(*self),pre.mPos.get());
        } catch (...) {}
    }
    origin(context,owner,pre,state);
}
} // namespace

struct LifeCommissionHooks::Impl {
    eternal::host::Host& host;
    eternal::host::LogSink log;
    LiveActor liveActor;
    ll::event::ListenerPtr deaths;
    std::atomic<std::shared_ptr<WheatScope>> wheat{};
    std::atomic_bool wheatHooked{false};
    std::atomic<std::shared_ptr<WalkingScope>> walking{};
    std::atomic_bool walkingHooked{false};
    std::atomic<std::shared_ptr<NativeIronScope>> iron{};
    std::mutex ironRegistration;
    std::size_t ironHooks{};
    struct IronHook {int (*arm)();bool (*disarm)();};
    inline static const std::array ironHooksList{
        IronHook{[](){return IsolatedIronChunkSet::hook();},[](){return IsolatedIronChunkSet::unhook();}},
        IronHook{[](){return IsolatedIronChunkSetSimple::hook();},[](){return IsolatedIronChunkSetSimple::unhook();}},
        IronHook{[](){return IsolatedIronChunkReplace::hook();},[](){return IsolatedIronChunkReplace::unhook();}},
        IronHook{[](){return IsolatedIronChunkLegacyReplace::hook();},[](){return IsolatedIronChunkLegacyReplace::unhook();}},
        IronHook{[](){return IsolatedIronChunkUnload::hook();},[](){return IsolatedIronChunkUnload::unhook();}},
        IronHook{[](){return IsolatedNaturalIronBreak::hook();},[](){return IsolatedNaturalIronBreak::unhook();}},
        IronHook{[](){return IsolatedOreFeature::hook();},[](){return IsolatedOreFeature::unhook();}},
    };
    std::atomic_bool active{false};
    const Level* optedLevel{};
    std::string rawStorage,optedMarker;
    fs::path optedStorage;
    EcId128 optedInstance{};
    Steady::time_point lastFlush{Steady::now()}, lastWarning{Steady::now()-std::chrono::minutes(1)};
    struct Candidate {
        EcPlayerId killer;
        std::int64_t observedAt;
        Steady::time_point observedSteady;
    };
    std::unordered_map<std::int64_t,Candidate> candidates;

    Impl(eternal::host::Host& h,eternal::host::LogSink sink,LiveActor actor)
        : host(h),log(std::move(sink)),liveActor(std::move(actor)) {}

    void warning(std::string_view text) noexcept {
        const auto now=Steady::now();
        if (now-lastWarning>=std::chrono::minutes(1)) {
            lastWarning=now;
            try {log(EM_LOG_WARNING,text);} catch (...) {}
        }
    }
    void stopWheat() noexcept {
        auto current=wheat.exchange({},std::memory_order_acq_rel);
        if (current) (void)activeWheat.compare_exchange_strong(current,{},std::memory_order_acq_rel);
        if (wheatHooked.exchange(false,std::memory_order_acq_rel)) (void)IsolatedMatureWheatBreak::unhook();
    }
    void armWheat(Level& level) {
        if (!wheatApi(host)||!wheatMarker(optedStorage,optedMarker)) return;
        auto scope=std::make_shared<WheatScope>(WheatScope{host,level,rawStorage,optedMarker,optedStorage,optedInstance,liveActor});
        std::error_code error;
        if (fs::symlink_status(optedStorage/".eternalworld-commission-crops-id",error).type()==fs::file_type::regular) {
            try { scope->moreCrops=markerMatches(optedStorage,".eternalworld-commission-crops-id",optedMarker); }
            catch (...) { warning("Unverified additional crop marker, keeping only wheat"); }
        }
        std::shared_ptr<WheatScope> expected;
        if (!activeWheat.compare_exchange_strong(expected,scope,std::memory_order_acq_rel)) return;
        try {
            if (IsolatedMatureWheatBreak::hook()!=0) throw std::runtime_error("Mature wheat hook unavailable");
            wheat.store(scope,std::memory_order_release);
            wheatHooked.store(true,std::memory_order_release);
            if (!active.load(std::memory_order_acquire)) {stopWheat();return;}
            try {log(EM_LOG_INFO,scope->moreCrops?"Life mature crop observer active for one isolated save":
                "Life mature wheat observer active for one isolated save");} catch (...) {}
        } catch (...) {
            (void)activeWheat.compare_exchange_strong(scope,{},std::memory_order_acq_rel);
            warning("Life could not enable the mature wheat observer");
        }
    }
    void flushWheat() {
        if (!wheat.load(std::memory_order_acquire)) return;
        if (const auto* api=wheatApi(host);api && api->flush()!=EC_OK)
            warning("Life mature wheat batch not saved");
    }
    void stopIronLocked() noexcept {
        auto scope=iron.exchange({},std::memory_order_acq_rel);
        if (scope) (void)activeIron.compare_exchange_strong(scope,{},std::memory_order_acq_rel);
        while (ironHooks) (void)ironHooksList[--ironHooks].disarm();
    }
    void stopIron() noexcept {
        std::lock_guard lock(ironRegistration);
        stopIronLocked();
    }
    void armIron(Level& level) {
        std::lock_guard lock(ironRegistration);
        if (ironHooks||!active.load(std::memory_order_acquire)||!ironApi(host)||!markerMatches(optedStorage,".eternalworld-commission-natural-iron-id",optedMarker)) return;
        auto scope=std::make_shared<NativeIronScope>(host,level,rawStorage,optedMarker,optedStorage,optedInstance,liveActor);
        // Mutations and unload must be observable before any natural generation is admitted.
        for (const auto& hook:ironHooksList) {
            if (hook.arm()!=0) {
                stopIronLocked();warning("Life natural iron observation unavailable");return;
            }
            ++ironHooks;
        }
        std::shared_ptr<NativeIronScope> expected;
        if (!active.load(std::memory_order_acquire)||
            !activeIron.compare_exchange_strong(expected,scope,std::memory_order_acq_rel)) {stopIronLocked();return;}
        iron.store(scope,std::memory_order_release);
        try {log(EM_LOG_INFO,"Life native natural iron observer active for one isolated save");} catch (...) {}
    }
    void flushIron() {
        if (!iron.load(std::memory_order_acquire)) return;
        if (const auto* api=ironApi(host);api&&api->flush()!=EC_OK)
            warning("Life natural iron batch not saved");
    }
    void stopWalking() noexcept {
        auto current=walking.exchange({},std::memory_order_acq_rel);
        if (current) (void)activeWalking.compare_exchange_strong(current,{},std::memory_order_acq_rel);
        if (walkingHooked.exchange(false,std::memory_order_acq_rel)) (void)IsolatedOverworldTravel::unhook();
    }
    void armWalking(Level& level) {
        if (!walkingApi(host)||!markerMatches(optedStorage,".eternalworld-commission-walking-id",optedMarker)) return;
        auto scope=std::make_shared<WalkingScope>(WalkingScope{
            host,level,rawStorage,optedMarker,optedStorage,optedInstance,liveActor});
        std::shared_ptr<WalkingScope> expected;
        if (!activeWalking.compare_exchange_strong(expected,scope,std::memory_order_acq_rel)) return;
        try {
            if (IsolatedOverworldTravel::hook()!=0) throw std::runtime_error("Overworld travel hook unavailable");
            walking.store(scope,std::memory_order_release);
            walkingHooked.store(true,std::memory_order_release);
            if (!active.load(std::memory_order_acquire)) {stopWalking();return;}
            try {log(EM_LOG_INFO,"Life grounded Overworld walking observer active for one isolated save");} catch (...) {}
        } catch (...) {
            (void)activeWalking.compare_exchange_strong(scope,{},std::memory_order_acq_rel);
            warning("Life could not enable the Overworld walking observer");
        }
    }
    void drainWalking(bool persist) {
        const auto scope=walking.load(std::memory_order_acquire);
        if (!scope) return;
        const auto status=scope->drain(persist);
        if (status!=EC_OK) warning("Life Overworld walking batch declined or pending retry");
    }
    bool inScope(Level& level) const {
        return &level==optedLevel && level.getLevelStorage().getFullPath().value==rawStorage;
    }
    bool encounterScope(Level& level,EcId128 world) const {
        if(!host.onBoundThread()||!active.load(std::memory_order_acquire)||!inScope(level)||
           world.low!=optedInstance.low||world.high!=optedInstance.high)return false;
        const auto canonical=fs::canonical(fs::u8path(rawStorage));
        if(!fs::equivalent(canonical,optedStorage))return false;
        auto marker=readPrivate(canonical/".eternalworld-commission-id");
        if(!marker.empty()&&marker.back()=='\n') {
            marker.pop_back();
            if(!marker.empty()&&marker.back()=='\r')marker.pop_back();
        }
        return marker==optedMarker;
    }
    void observe(ll::event::MobDieEvent& event) {
        if (!active.load(std::memory_order_acquire) || !host.onBoundThread()) return;
        if (candidates.size()>=256) {warning("Life hostile defeat confirmation queue is full");return;}
        auto& victim=event.self();
        const auto& damage=event.source();
        if (victim.isClientSide() || victim.isPlayer() || !victim.hasCategory(ActorCategory::Monster) ||
            !damage.isEntitySource() || damage.isChildEntitySource() ||
            damage.mCause!=SharedTypes::Legacy::ActorDamageCause::EntityAttack ||
            damage.getDamagingEntityIsCreative() || damage.getDamagingEntityIsWorldBuilder()) return;
        const auto attacker=damage.getEntityUniqueID();
        if (attacker==ActorUniqueID::INVALID_ID() || attacker!=damage.getDamagingEntityUniqueID() ||
            victim.mTargetId.get()!=attacker) return;
        auto& level=victim.getLevel();
        if (!inScope(level)) return;
        auto* entity=level.fetchEntity(attacker,false);
        if (!entity || !entity->isPlayer() || !entity->isAlive() ||
            static_cast<int>(entity->getDimensionId())!=static_cast<int>(victim.getDimensionId())) return;
        auto& player=static_cast<Player&>(*entity);
        const auto mode=player.getPlayerGameType();
        if (mode!=GameType::Survival && mode!=GameType::Adventure) return;
        const auto authenticated=liveActor(player);
        if (!authenticated) return;
        const auto victimId=victim.getOrCreateUniqueID();
        if (victimId==ActorUniqueID::INVALID_ID() || !victimId.rawID) return;
        // Levi's MobDieEvent is published BEFORE native Mob::die executes.
        // Only save a candidate; resolve by world and ID on a subsequent server tick.
        candidates.try_emplace(victimId.rawID,Candidate{*authenticated,wall(),Steady::now()});
    }
    void poll(Level& level) {
        if (!inScope(level)) return;
        auto dispatch=host.guardTrustedDispatch();
        if (!dispatch) return;
        const auto now=Steady::now();
        const auto* api=ingress(host);
        const bool flushDue=now-lastFlush>=std::chrono::minutes(1);
        if (flushDue) {flushWheat();flushIron();}
        if (!api) { candidates.clear();lastFlush=now;return; }
        for (auto at=candidates.begin();at!=candidates.end();) {
            const auto id=at->first;
            const auto candidate=at->second;
            if (now-candidate.observedSteady>std::chrono::seconds(2)) {
                at=candidates.erase(at);
                continue;
            }
            at=candidates.erase(at);
            const auto* victim=level.fetchEntity(ActorUniqueID{id},false);
            if (!victim || victim->isAlive() || !victim->isDead() || victim->getHealth()!=0 ||
                victim->isPlayer() || !victim->hasCategory(ActorCategory::Monster)) continue;
            const ElVerifiedHostileDefeat fact{sizeof(ElVerifiedHostileDefeat),EL_COMMISSIONS_NATIVE_VERSION,
                optedInstance,candidate.killer,static_cast<std::uint64_t>(id),candidate.observedAt};
            const auto result=api->observe_defeat(&fact);
            if (result!=EC_OK && result!=EC_NOT_READY && result!=EC_EXPIRED)
                warning("Life verified defeat was declined");
        }
        if (flushDue) {
            lastFlush=now;
            if (api->flush()!=EC_OK) warning("Life verified defeats not saved; batch retained");
        }
    }
};

LifeCommissionHooks::LifeCommissionHooks(eternal::host::Host& host,eternal::host::LogSink log,LiveActor actor)
    : impl_(std::make_shared<Impl>(host,std::move(log),std::move(actor))) {}
LifeCommissionHooks::~LifeCommissionHooks() {disable();}
void LifeCommissionHooks::enable(const std::filesystem::path& modDirectory) noexcept {
    try {
        if (!impl_->host.onBoundThread()) return;
        impl_->active.store(false,std::memory_order_release);
        impl_->stopWheat();
        impl_->stopWalking();
        impl_->stopIron();
        if (!contentEnabled(impl_->host)) return;
        const auto selection=optIn(modDirectory);
        if (!selection) return;
        const auto live=ll::service::getLevel();
        if (!live) return;
        const auto raw=live->getLevelStorage().getFullPath().value;
        if (raw.empty()) return;
        const auto storage=fs::canonical(fs::u8path(raw));
        std::error_code mismatch;
        if (!fs::equivalent(selection->storage,storage,mismatch) || mismatch) {
            impl_->warning("Life commission observer inactive: storage does not match the isolated save");
            return;
        }
        auto marker=readPrivate(storage/".eternalworld-commission-id");
        if (!marker.empty() && marker.back()=='\n') {
            marker.pop_back();
            if (!marker.empty() && marker.back()=='\r') marker.pop_back();
        }
        if (marker!=selection->marker) {
            impl_->warning("Life commission observer inactive: save marker mismatch");
            return;
        }
        auto dispatch=impl_->host.guardTrustedDispatch();
        const auto* api=dispatch?ingress(impl_->host):nullptr;
        if (!api || api->bind_world(selection->instance)!=EC_OK) {
            impl_->warning("Life commission observer could not bind the isolated save");
            return;
        }
        impl_->candidates.clear();
        impl_->optedLevel=&*live;
        impl_->rawStorage=raw;
        impl_->optedStorage=storage;
        impl_->optedMarker=selection->marker;
        impl_->optedInstance=selection->instance;
        if (!impl_->deaths) {
            const std::weak_ptr<Impl> access=impl_;
            impl_->deaths=ll::event::EventBus::getInstance().emplaceListener<ll::event::MobDieEvent>(
                [access](ll::event::MobDieEvent& e) {
                    if (const auto owner=access.lock()) {
                        try {owner->observe(e);}
                        catch (...) {owner->warning("Life could not verify a hostile death");}
                    }
                });
        }
        if (impl_->deaths) {
            impl_->active.store(true,std::memory_order_release);
            try {
                impl_->log(EM_LOG_INFO,"Life commission observer active for one isolated save");
                if (fs::symlink_status(storage/".eternalworld-commission-wheat-id").type()==fs::file_type::regular)
                    impl_->armWheat(*live);
            }
            catch (...) {}
            try {
                if (fs::symlink_status(storage/".eternalworld-commission-walking-id").type()==fs::file_type::regular)
                    impl_->armWalking(*live);
            } catch (...) {}
            try {
                if (fs::symlink_status(storage/".eternalworld-commission-natural-iron-id").type()==fs::file_type::regular)
                    impl_->armIron(*live);
            } catch (...) {impl_->stopIron();}
        } else impl_->warning("Life hostile defeat observer unavailable");
    } catch (...) {impl_->warning("Life hostile defeat observer unavailable");}
}
void LifeCommissionHooks::onTick(Level& level) noexcept {
    if (!impl_->active.load(std::memory_order_acquire) || !impl_->host.onBoundThread()) return;
    try {
        const auto due=Steady::now()-impl_->lastFlush>=std::chrono::minutes(1);
        if (&level==impl_->optedLevel) impl_->drainWalking(due);
        if (impl_->candidates.empty()&&!due) return;
        impl_->poll(level);
    } catch (...) {impl_->warning("Life hostile defeat processing interrupted");}
}
std::optional<ElEncounterCommissionFact> LifeCommissionHooks::freezeEncounter(
    Level& level,const ElVerifiedHostileDefeat& fact) noexcept {
    try {
        if(!impl_->encounterScope(level,fact.world_instance))return {};
        auto guard=impl_->host.guardTrustedDispatch();
        const auto* api=guard?encounterApi(impl_->host):nullptr;
        ElEncounterCommissionFact snapshot{};
        if(!api||api->freeze(&fact,&snapshot)!=EC_OK)return {};
        return snapshot;
    } catch(...) {return {};}
}
EcStatus LifeCommissionHooks::commitEncounter(Level& level,const ElEncounterCommissionFact& fact) noexcept {
    try {
        if(!impl_->encounterScope(level,fact.defeat.world_instance))return EC_DENIED;
        auto guard=impl_->host.guardTrustedDispatch();
        const auto* api=guard?encounterApi(impl_->host):nullptr;
        return api?api->commit(&fact):EC_NOT_READY;
    } catch(...) {return EC_INTERNAL_ERROR;}
}
std::optional<EcId128> LifeCommissionHooks::rewardWorld(Level& level) noexcept {
    try {
        const auto live=ll::service::getLevel();
        if (!live || &*live!=&level || !impl_->encounterScope(level,impl_->optedInstance)) return {};
        return impl_->optedInstance;
    } catch (...) {return {};}
}
void LifeCommissionHooks::resetWalking(const Player* player) noexcept {
    if (!impl_->host.onBoundThread()) return;
    try {
        if (const auto scope=impl_->walking.load(std::memory_order_acquire)) scope->routes.erase(player);
    } catch (...) {}
}
void LifeCommissionHooks::flush() noexcept {
    if (!impl_->active.load(std::memory_order_acquire) || !impl_->host.onBoundThread()) return;
    try {
        auto dispatch=impl_->host.guardTrustedDispatch();
        if (!dispatch) return;
        if (const auto* api=ingress(impl_->host);api && api->flush()!=EC_OK)
            impl_->warning("Life verified defeats not saved; batch retained");
        impl_->flushWheat();
        impl_->flushIron();
        impl_->drainWalking(true);
    } catch (...) {impl_->warning("Life verified defeat flush interrupted");}
}
void LifeCommissionHooks::disable() noexcept {
    flush();
    // LL can start Disable before the game thread exits. Do not touch its
    // queue or remove a listener concurrently. The weak callback becomes inert.
    impl_->active.store(false,std::memory_order_release);
    impl_->stopWheat();
    impl_->stopWalking();
    impl_->stopIron();
}
} // namespace eternal::adapter
