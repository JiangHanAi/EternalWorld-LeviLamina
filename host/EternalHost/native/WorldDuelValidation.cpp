#include "WorldDuelValidation.hpp"
#include "ll/api/event/EventBus.h"
#include "ll/api/event/entity/ActorHurtEvent.h"
#include "ll/api/service/Bedrock.h"
#include "mc/deps/core/file/PathBuffer.h"
#include "mc/deps/core/math/Vec3.h"
#include "mc/world/actor/Actor.h"
#include "mc/world/actor/ActorDamageSource.h"
#include "mc/world/actor/ActorType.h"
#include "mc/world/actor/player/Player.h"
#include "mc/world/level/Level.h"
#include "mc/world/level/dimension/DimensionType.h"
#include "mc/world/level/storage/LevelStorage.h"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <fstream>
#include <stdexcept>
#include <system_error>
#include <utility>
#include <vector>

namespace eternal::adapter {
namespace {
using Json=nlohmann::json;
namespace fs=std::filesystem;
constexpr char policyFile[]="world-pvp-validation.json";
constexpr int64_t lastUnixMs=253402300799999LL;
constexpr std::size_t maxZones=64;
bool zero(EcId128 id){return !id.low&&!id.high;}
bool usableActorId(ActorUniqueID id){return id.rawID && id!=ActorUniqueID::INVALID_ID();}

struct Zone {
    int32_t dimension{}, x0{}, z0{}, x1{}, z1{};
    bool accepts(const EwBlock& at)const noexcept {
        return at.dimension==dimension&&at.x>=x0&&at.x<x1&&at.z>=z0&&at.z<z1;
    }
};
struct Arena { Zone area; int64_t opens{},closes{}; };
struct Settings {
    std::vector<Zone> safe;
    std::vector<Arena> scheduledArenas;
    uint32_t flags(const EwBlock& at,const EwBlock& other,int64_t now) const noexcept {
        uint32_t bits{};
        for(const auto& zone:safe) {
            if(zone.accepts(at))bits|=EW_PRIMARY_SAFE_ZONE;
            if(zone.accepts(other))bits|=EW_OTHER_SAFE_ZONE;
        }
        // Both players must be inside the same expressly activated arena.
        // One participant or two different arenas are never an exception.
        for(const auto& arena:scheduledArenas)
            if(now>=arena.opens&&now<arena.closes&&arena.area.accepts(at)&&arena.area.accepts(other)) {
                bits|=EW_CURRENT_ARENA_EXCEPTION;break;
            }
        return bits;
    }
};
int64_t number(const Json& raw,int64_t lo,int64_t hi) {
    if(!raw.is_number_integer()||(raw.is_number_unsigned()&&raw.get<uint64_t>()>static_cast<uint64_t>(hi)))
        throw std::runtime_error("PvP policy requires bounded integers");
    const auto value=raw.get<int64_t>();
    if(value<lo||value>hi)throw std::runtime_error("PvP policy integer outside its bound");
    return value;
}
Zone parseZone(const Json& tuple) {
    const auto readCoord=[&](std::size_t i){return static_cast<int32_t>(number(tuple[i],-EW_COORDINATE_LIMIT,EW_COORDINATE_LIMIT));};
    const Zone result{static_cast<int32_t>(number(tuple[0],0,2)),readCoord(1),readCoord(2),readCoord(3),readCoord(4)};
    if(result.x0>=result.x1||result.z0>=result.z1)throw std::runtime_error("Invalid PvP bounds");
    return result;
}
std::optional<Settings> load(const fs::path& dir,std::string_view instance) {
    const auto file=dir/"config"/policyFile;
    std::error_code error;
    const auto status=fs::symlink_status(file,error);
    if(status.type()==fs::file_type::not_found&&(!error||error==std::errc::no_such_file_or_directory))return {};
    if(error||status.type()!=fs::file_type::regular)throw std::runtime_error("Invalid PvP validation file");
    std::ifstream stream(file,std::ios::binary);
    std::array<char,16385> bytes{};
    if(!stream)throw std::runtime_error("Cannot read PvP validation file");
    stream.read(bytes.data(),static_cast<std::streamsize>(bytes.size()));
    const auto count=stream.gcount();
    if(stream.bad()||count<=0||count>=static_cast<std::streamsize>(bytes.size()))
        throw std::runtime_error("PvP validation file exceeds its bound");
    constexpr std::array<std::string_view,4> keys{"schema_version","world_instance_id","safe_bounds","arena_windows"};
    std::array<bool,keys.size()> seen{};
    auto inspect=[&](int depth,Json::parse_event_t event,Json& value) {
        if(depth>3)throw std::runtime_error("Invalid nested PvP policy");
        if(event==Json::parse_event_t::key) {
            const auto& name=value.get_ref<const std::string&>();
            const auto it=std::find(keys.begin(),keys.end(),name);
            if(depth!=1||it==keys.end()||seen[static_cast<std::size_t>(it-keys.begin())])
                throw std::runtime_error("Unknown or duplicate PvP policy key");
            seen[static_cast<std::size_t>(it-keys.begin())]=true;
        }
        return true;
    };
    const auto j=Json::parse(std::string_view(bytes.data(),static_cast<std::size_t>(count)),inspect);
    if(!j.is_object()||j.size()!=keys.size()||number(j.at("schema_version"),1,1)!=1||
       j.at("world_instance_id").get<std::string>()!=instance)
        throw std::runtime_error("PvP policy is not bound to the verified save");
    const auto& safe=j.at("safe_bounds");
    const auto& arenas=j.at("arena_windows");
    if(!safe.is_array()||safe.empty()||safe.size()>maxZones||!arenas.is_array()||arenas.size()>maxZones)
        throw std::runtime_error("PvP policy needs reviewed safe bounds");
    Settings result;
    for(const auto& row:safe) {
        if(!row.is_array()||row.size()!=5)throw std::runtime_error("Invalid PvP safe zone");
        result.safe.push_back(parseZone(row));
    }
    for(const auto& row:arenas) {
        if(!row.is_array()||row.size()!=7)throw std::runtime_error("Invalid timed arena tuple");
        const auto opens=number(row[5],1,lastUnixMs),closes=number(row[6],1,lastUnixMs);
        if(opens>=closes)throw std::runtime_error("Arena window is empty");
        result.scheduledArenas.push_back({parseZone(row),opens,closes});
    }
    return result;
}
const EwNativeApi* worldPolicy(eternal::host::Host& host) noexcept {
    const EmServiceRequest req{sizeof(EmServiceRequest),EM_STRUCT_VERSION,{EW_NATIVE_SERVICE,sizeof(EW_NATIVE_SERVICE)-1,0},
                               EW_NATIVE_MAJOR,EW_NATIVE_MINOR,0,0};
    EmServiceReference ref{sizeof(ref),EM_STRUCT_VERSION};
    if(host.queryService(req,ref)!=EM_OK||!ref.table||ref.table_size<sizeof(EwNativeApi)||
       ref.api_major!=EW_NATIVE_MAJOR)return nullptr;
    const auto* api=static_cast<const EwNativeApi*>(ref.table);
    if(api->struct_size<sizeof(*api)||api->struct_size>ref.table_size||api->struct_version!=EW_NATIVE_STRUCT_VERSION||
       api->api_major!=EW_NATIVE_MAJOR||!api->check)return nullptr;
    return api;
}

std::optional<EwBlock> feet(Player& player,EcId128 instance) {
    const auto dimension=static_cast<int>(player.getDimensionId());
    if(dimension<0||dimension>2)return {};
    const auto at=player.getFeetPos();
    const double x=std::floor(at.x),y=std::floor(at.y),z=std::floor(at.z);
    if(!std::isfinite(x)||!std::isfinite(y)||!std::isfinite(z)||x<-EW_COORDINATE_LIMIT||x>EW_COORDINATE_LIMIT||
       z<-EW_COORDINATE_LIMIT||z>EW_COORDINATE_LIMIT||y<-2048||y>2047)return {};
    return EwBlock{instance,dimension,static_cast<int32_t>(x),static_cast<int32_t>(y),static_cast<int32_t>(z)};
}
} // namespace

struct WorldDuelValidation::State {
    eternal::host::Host& host;
    TravelValidation::Resolve resolve;
    std::atomic_bool active{};
    Level* level{};
    std::string storage;
    EcId128 instance{};
    Settings policy;
    ll::event::ListenerPtr listener;
    State(eternal::host::Host& h,TravelValidation::Resolve actor):host(h),resolve(std::move(actor)){}
    bool bound(Actor& actor)const {
        auto live=ll::service::getLevel();
        return live && &*live==level && &actor.getLevel()==level &&
               live->getLevelStorage().getFullPath().value==storage;
    }
    Actor* find(ActorUniqueID key)const {
        if(!usableActorId(key))return nullptr;
        auto* candidate=level->fetchEntity(key,false);
        return candidate&&bound(*candidate)&&candidate->isInWorld()?candidate:nullptr;
    }
    void check(ll::event::ActorHurtEvent& event) noexcept {
        // Do not touch an already cancelled event or evidence from a different
        // world / thread. The pinned hook is before damage application.
        if(!host.onBoundThread()||!active.load(std::memory_order_acquire)||event.isCancelled())return;
        bool inScope=false;
        try {
            auto& target=event.self();
            if(!target.isPlayer()||!bound(target))return;
            inScope=true;
            const auto& cause=event.source();
            using Damage=SharedTypes::Legacy::ActorDamageCause;
            const auto type=*cause.mCause;
            const bool entity=cause.isEntitySource();
            const bool child=cause.isChildEntitySource();
            const bool projectile=type==Damage::Projectile;
            const bool direct=type==Damage::EntityAttack&&!child&&entity;
            if(!entity&&!child&&!projectile&&type!=Damage::EntityAttack)return;
            Actor* origin{};
            Actor* responsible{};
            if(direct) {
                // A plain melee damage source must identify the same immediate
                // and damaging actor. A known player-owned wolf is also an
                // indirect source, not ordinary vanilla mob melee.
                const auto sourceId=cause.getEntityUniqueID();
                if(sourceId!=cause.getDamagingEntityUniqueID()){event.cancel();return;}
                origin=find(sourceId);
                if(!origin){event.cancel();return;}
                if(origin->isPlayer()) {
                    responsible=origin;
                } else if(origin->isType(ActorType::Wolf)) {
                    const bool tame=origin->isTame();
                    const auto ownerId=origin->getOwnerId();
                    if(!tame&&!usableActorId(ownerId))return; // Ordinary wild wolf.
                    if(!tame){event.cancel();return;}
                    responsible=find(ownerId);
                } else return; // Other known non-player melee is outside this slice.
            } else if(projectile&&entity&&child&&cause.getEntityType()==ActorType::Arrow&&
                       cause.getDamagingEntityType()==ActorType::Player) {
                // Allow only native child-actor arrows with two corroborating
                // records: the damage source's damaging player and the live
                // AbstractArrow source ID. Do not infer the shooter from position.
                const auto shooter=cause.getDamagingEntityUniqueID();
                origin=find(cause.getEntityUniqueID());
                if(!origin||!origin->isType(ActorType::Arrow)||
                   !usableActorId(shooter)||origin->getSourceUniqueID()!=shooter) {
                    event.cancel();return;
                }
                responsible=find(shooter);
            } else {
                // No generic ownership inference for explosions, fireworks,
                // other projectiles, or mixed-source hurt events.
                auto* owner=find((child||projectile)?cause.getDamagingEntityUniqueID():cause.getEntityUniqueID());
                auto* immediate=(entity||child)?find(cause.getEntityUniqueID()):nullptr;
                if(type!=Damage::EntityAttack&&owner&&!owner->isPlayer()&&
                   owner->hasCategory(ActorCategory::Monster)&&!(immediate&&immediate->isPlayer()))return;
                event.cancel();return;
            }
            if(!responsible||!responsible->isPlayer()||!origin||
               static_cast<int>(origin->getDimensionId())!=static_cast<int>(target.getDimensionId())) {
                event.cancel();return;
            }
            auto& attacker=static_cast<Player&>(*responsible);
            auto& victim=static_cast<Player&>(target);
            if(&victim==&attacker||attacker.isSimulatedPlayer()||victim.isSimulatedPlayer()||
               !attacker.isAlive()||!victim.isAlive()||!victim.isInWorld()){
                event.cancel();return;
            }
            auto dispatch=host.guardTrustedDispatch();
            if(!dispatch){event.cancel();return;}
            const auto a=resolve(attacker),b=resolve(victim);
            const auto from=feet(attacker,instance),to=feet(victim,instance);
            const auto* world=worldPolicy(host);
            const auto now=std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::system_clock::now().time_since_epoch()).count();
            if(!a||!b||!a->generation||!b->generation||zero(a->id)||zero(b->id)||
               !from||!to||from->dimension!=to->dimension||!world||now<=0||now>lastUnixMs) {
                event.cancel();return;
            }
            EwPolicyQuery query{};
            query.struct_size=sizeof(query);query.struct_version=EW_NATIVE_STRUCT_VERSION;
            query.action=EW_DUEL;query.actor=a->id;query.peer=b->id;query.at=*from;query.other=*to;
            query.flags=policy.flags(*from,*to,now);query.unix_ms=now;
            if(world->check(&query)!=EC_OK)event.cancel();
        } catch(...) {if(inScope)event.cancel();}
    }
};
WorldDuelValidation::WorldDuelValidation(eternal::host::Host& host,TravelValidation::Resolve resolve)
    :state_(std::make_shared<State>(host,std::move(resolve))){}
WorldDuelValidation::~WorldDuelValidation(){disable();}
void WorldDuelValidation::disable() noexcept {state_->active.store(false,std::memory_order_release);}
void WorldDuelValidation::enable(const fs::path& dir,std::string_view configuredInstance,
                                  EcId128 verifiedInstance,Level& live,std::string_view path) {
    disable();
    auto& state=*state_;
    auto policy=load(dir,configuredInstance);
    if(!policy)return;
    if(!state.host.onBoundThread()||zero(verifiedInstance)||path.empty())
        throw std::runtime_error("PvP opt-in requires the exact live, marker-verified isolated save");
    state.level=&live;state.storage=path;state.instance=verifiedInstance;state.policy=std::move(*policy);
    if(!state.listener) {
        const std::weak_ptr<State> guard=state_;
        state.listener=ll::event::EventBus::getInstance().emplaceListener<ll::event::ActorHurtEvent>(
            [guard](auto& event){if(const auto state=guard.lock())state->check(event);},
            ll::event::EventPriority::Highest);
    }
    if(!state.listener)throw std::runtime_error("Could not install isolated PvP validation listener");
    state.active.store(true,std::memory_order_release);
}
} // namespace eternal::adapter
