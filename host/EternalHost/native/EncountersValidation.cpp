#include "EncountersValidation.hpp"
#include "CounterStrike.hpp"
#include "mc/world/level/ShapeType.h"
#include "EternalSDK/Core/native_authorized_reward_ledger_abi.h"
#include "EternalSDK/Encounters/native_encounter_items_abi.h"
#include "EternalSDK/Encounters/encounter_item.hpp"
#include "ll/api/event/EventBus.h"
#include "ll/api/event/entity/MobDieEvent.h"
#include "ll/api/event/world/ServerLevelTickEvent.h"
#include "ll/api/memory/Hook.h"
#include "ll/api/service/Bedrock.h"
#include "mc/deps/core/file/PathBuffer.h"
#include "mc/legacy/ActorRuntimeID.h"
#include "mc/world/actor/ActorDamageSource.h"
#include "mc/world/actor/ActorDefinitionIdentifier.h"
#include "mc/world/actor/ActorHurtResult.h"
#include "mc/world/actor/ActorType.h"
#include "mc/world/actor/HurtParameters.h"
#include "mc/world/actor/Mob.h"
#include "mc/world/actor/player/Player.h"
#include "mc/world/actor/player/Inventory.h"
#include "mc/world/item/Item.h"
#include "mc/world/item/ItemStack.h"
#include "mc/world/item/SaveContext.h"
#include "mc/deps/nbt/CompoundTag.h"
#include "mc/world/attribute/AttributeInstance.h"
#include "mc/world/attribute/AttributeInstanceConstRef.h"
#include "mc/world/attribute/AttributeModifier.h"
#include "mc/world/attribute/BaseAttributeMap.h"
#include "mc/world/attribute/MutableAttributeWithContext.h"
#include "mc/world/attribute/SharedAttributes.h"
#include "mc/world/attribute/TemporalAttributeBuff.h"
#include "mc/world/level/BlockSource.h"
#include "mc/world/level/Level.h"
#include "mc/world/level/Spawner.h"
#include "mc/world/level/dimension/DimensionType.h"
#include "mc/deps/core/math/Vec3.h"
#include "mc/world/level/storage/LevelStorage.h"
#include "mc/world/phys/AABB.h"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstring>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <system_error>
#include <utility>

namespace eternal::adapter {
namespace {
namespace fs=std::filesystem;
using Clock=std::chrono::steady_clock;
constexpr auto configFile="encounters-validation.json";
constexpr auto markerFile=".eternalworld-encounters-validation-id";
constexpr auto flushInterval=std::chrono::seconds(60);
constexpr auto workDeadline=std::chrono::seconds(10);
struct HealthPlan {int64_t initial{},maximum{};};
struct ShapePlan {int64_t width{},height{};}; // Units: 1/16 block, exactly representable.
struct Settings {
    fs::path storage;
    std::string marker,definition,entityType;
    EcId128 round{};
    ActorUniqueID entity{};
    int64_t revision{};
    bool consoleSpawn{};
    std::optional<HealthPlan> spawnHealth;
    std::optional<ShapePlan> spawnShape;
    std::optional<encounter::CounterPlan> counter;
    std::optional<encounter::CounterPhase> lowHealth;
};
bool same(EcId128 a,EcId128 b){return a.low==b.low&&a.high==b.high;}
bool zero(EcId128 a){return !a.low&&!a.high;}
int64_t unixMs(){return std::chrono::duration_cast<std::chrono::milliseconds>(
                      std::chrono::system_clock::now().time_since_epoch()).count();}
std::string readBounded(const fs::path& file) {
    if(fs::symlink_status(file).type()!=fs::file_type::regular)throw std::runtime_error("Not a regular file");
    std::ifstream stream(file,std::ios::binary);
    std::array<char,4097> buffer{};
    if(!stream)throw std::runtime_error("Cannot read Encounters validation file");
    stream.read(buffer.data(),static_cast<std::streamsize>(buffer.size()));
    const auto n=stream.gcount();
    if(stream.bad()||n>=static_cast<std::streamsize>(buffer.size()))throw std::runtime_error("File too large");
    return {buffer.data(),static_cast<std::size_t>(n)};
}
EcId128 id(std::string_view value) {
    if(value.size()!=32||value.find_first_not_of("0123456789abcdef")!=value.npos)
        throw std::runtime_error("Invalid Encounters validation ID");
    EcId128 out{};
    const auto high=std::from_chars(value.data(),value.data()+16,out.high,16);
    const auto low=std::from_chars(value.data()+16,value.data()+32,out.low,16);
    if(high.ec!=std::errc{}||low.ec!=std::errc{}||zero(out))
        throw std::runtime_error("Empty Encounters validation ID");
    return out;
}
int64_t integer(std::string_view value){
    int64_t out{};
    const auto parsed=std::from_chars(value.data(),value.data()+value.size(),out);
    if(parsed.ec!=std::errc{}||parsed.ptr!=value.data()+value.size()||!out)
        throw std::runtime_error("Invalid Encounters validation integer");
    return out;
}
std::optional<Settings> readSettings(const fs::path& config) {
    std::error_code error;
    const auto file=config/"config"/configFile;
    if(fs::symlink_status(file,error).type()==fs::file_type::not_found&&
        (!error||error==std::errc::no_such_file_or_directory))return {};
    if(error)throw std::runtime_error("Cannot inspect Encounters validation configuration");
    constexpr std::array<std::string_view,17> keys{
        "mode","storage_path","world_instance_id","round_key","actor_unique_id",
        "template_key","template_revision","entity_type","spawn_initial_health","spawn_maximum_health",
        "spawn_width_sixteenths","spawn_height_sixteenths","counter_warning_ms","counter_cooldown_ms",
        "counter_low_health_percent","counter_low_warning_ms","counter_low_cooldown_ms"};
    bool malformed=false;
    std::array<bool,keys.size()> seen{};
    auto onKey=[&](int depth,nlohmann::json::parse_event_t event,nlohmann::json& key){
        if(event==nlohmann::json::parse_event_t::key) {
            const auto& name=key.get_ref<const std::string&>();
            std::size_t i=0;
            while(i<keys.size()&&keys[i]!=name)++i;
            if(name=="spawn_anchor_unique_id")i=4;
            if(depth!=1||i==keys.size()||seen[i])malformed=true;
            else seen[i]=true;
        }
        return true;
    };
    const auto j=nlohmann::json::parse(readBounded(file),onKey);
    if(malformed||!j.is_object()||!std::all_of(seen.begin(),seen.begin()+8,[](bool b){return b;})||
       seen[14]!=seen[15]||seen[14]!=seen[16]||(seen[14]&&!seen[12])||seen[8]!=seen[9]||
       seen[12]!=seen[13]||(seen[12]&&!seen[8])||
       seen[10]!=seen[11]||(seen[10]&&!seen[8]))
        throw std::runtime_error("Invalid Encounters validation configuration");
    Settings out;
    const auto mode=j.at("mode").get<std::string>();
    if(mode!="isolated-test"&&mode!="isolated-spawn-test")
        throw std::runtime_error("Invalid Encounters validation mode");
    out.consoleSpawn=mode=="isolated-spawn-test";
    if(seen[8]) {
        if(!out.consoleSpawn)throw std::runtime_error("Health plan requires explicit isolated console spawn");
        const auto readHp=[&](const char* name) {
            const auto text=j.at(name).get<std::string>();
            if(text.empty()||text.size()>8||text.find_first_not_of("0123456789")!=text.npos||
               text.front()=='0')throw std::runtime_error("Health requires exact positive decimal values");
            const auto hp=integer(text);
            if(hp<1||hp>16777216)throw std::runtime_error("Health is outside the exact native float integer range");
            return hp;
        };
        const HealthPlan hp{readHp("spawn_initial_health"),readHp("spawn_maximum_health")};
        if(hp.initial>hp.maximum)throw std::runtime_error("Initial health exceeds approved maximum");
        out.spawnHealth=hp;
    }
    if(seen[12]) {
        const auto duration=[&](const char* key){
            const auto value=j.at(key).get<std::string>();
            if(value.empty()||value.size()>6||value.front()=='0'||value.find_first_not_of("0123456789")!=value.npos)
                throw std::runtime_error("Counter timing must be positive decimal milliseconds");
            return static_cast<int>(integer(value));
        };
        out.counter=encounter::CounterPlan{duration("counter_warning_ms"),duration("counter_cooldown_ms")};
        if(!out.counter->valid())throw std::runtime_error("Unsafe counter timing");
        if(seen[14]){
            out.lowHealth=encounter::CounterPhase{duration("counter_low_health_percent"),
                {duration("counter_low_warning_ms"),duration("counter_low_cooldown_ms")}};
            if(!out.lowHealth->valid())throw std::runtime_error("Unsafe low-health counter");
        }
    }
    if(seen[10]) {
        const auto readDimension=[&](const char* name) {
            const auto text=j.at(name).get<std::string>();
            if(text.empty()||text.size()>3||text.find_first_not_of("0123456789")!=text.npos||text.front()=='0')
                throw std::runtime_error("Collision size requires exact positive units");
            const auto units=integer(text);
            if(units<1||units>256)throw std::runtime_error("Collision size outside isolated validation bounds");
            return units;
        };
        out.spawnShape=ShapePlan{readDimension("spawn_width_sixteenths"),readDimension("spawn_height_sixteenths")};
    }
    const auto path=j.at("storage_path").get<std::string>();
    if(path.empty()||path.size()>1024||path.find('\0')!=path.npos)
        throw std::runtime_error("Invalid Encounters validation path");
    out.storage=fs::canonical(fs::u8path(path));
    if(!fs::u8path(path).is_absolute()||!fs::is_directory(out.storage))
        throw std::runtime_error("Encounters needs an absolute isolated save path");
    out.marker=j.at("world_instance_id").get<std::string>();
    const auto worldId=id(out.marker);
    out.round=id(j.at("round_key").get<std::string>());
    if(same(out.round,worldId))throw std::runtime_error("Round must not alias the save marker");
    out.entity.rawID=integer(j.at(out.consoleSpawn?"spawn_anchor_unique_id":"actor_unique_id").get<std::string>());
    out.revision=integer(j.at("template_revision").get<std::string>());
    out.definition=j.at("template_key").get<std::string>();
    out.entityType=j.at("entity_type").get<std::string>();
    const auto allowed=[](std::string_view v,std::string_view punctuation){
        if(v.empty()||v.size()>64)return false;
        for(const char c:v)
            if(!((c>='0'&&c<='9')||(c>='a'&&c<='z')||punctuation.find(c)!=punctuation.npos))return false;
        return true;
    };
    const auto colon=out.entityType.find(':');
    if(out.revision<=0||!allowed(out.definition,"_-")||!allowed(out.entityType,"_-.:")||
       colon==0||colon==out.entityType.npos||colon+1==out.entityType.size()||
       out.entityType.find(':',colon+1)!=out.entityType.npos||out.entityType=="minecraft:player")
        throw std::runtime_error("Invalid Encounters target template");
    return out;
}
bool matchesMarker(const Settings& config) {
    auto marker=readBounded(config.storage/markerFile);
    if(!marker.empty()&&marker.back()=='\n'){
        marker.pop_back();
        if(!marker.empty()&&marker.back()=='\r')marker.pop_back();
    }
    return marker==config.marker;
}
const EeNativeApi* service(eternal::host::Host& host,uint64_t& generation) noexcept {
    const EmServiceRequest query{sizeof(EmServiceRequest),EM_STRUCT_VERSION,
        {EE_NATIVE_SERVICE_ID,sizeof(EE_NATIVE_SERVICE_ID)-1,0},EE_NATIVE_MAJOR,EE_NATIVE_MINOR,0,0};
    EmServiceReference ref{sizeof(ref),EM_STRUCT_VERSION};
    if(host.queryService(query,ref)!=EM_OK||!ref.table||ref.table_size<sizeof(EeNativeApi)||
       ref.api_major!=EE_NATIVE_MAJOR||!ref.generation)return nullptr;
    const auto* api=static_cast<const EeNativeApi*>(ref.table);
    if(api->struct_size<sizeof(*api)||api->struct_size>ref.table_size||
       api->struct_version!=EE_NATIVE_VERSION||api->api_major!=EE_NATIVE_MAJOR||
       !api->spawn||!api->hits||!api->finish||!api->poll)return nullptr;
    generation=ref.generation;
    return api;
}
const EeNativeIsolatedSpawnApi* isolatedService(eternal::host::Host& host,uint64_t& generation) noexcept {
    const EmServiceRequest query{sizeof(EmServiceRequest),EM_STRUCT_VERSION,
        {EE_NATIVE_ISOLATED_SPAWN_SERVICE_ID,sizeof(EE_NATIVE_ISOLATED_SPAWN_SERVICE_ID)-1,0},
        EE_NATIVE_MAJOR,EE_NATIVE_MINOR,0,0};
    EmServiceReference ref{sizeof(ref),EM_STRUCT_VERSION};
    if(host.queryService(query,ref)!=EM_OK||!ref.table||ref.table_size<sizeof(EeNativeIsolatedSpawnApi)||
       ref.api_major!=EE_NATIVE_MAJOR||!ref.generation)return nullptr;
    const auto* api=static_cast<const EeNativeIsolatedSpawnApi*>(ref.table);
    if(api->struct_size<sizeof(*api)||api->struct_size>ref.table_size||
       api->struct_version!=EE_NATIVE_VERSION||api->api_major!=EE_NATIVE_MAJOR||!api->reserve||!api->bind)
        return nullptr;
    generation=ref.generation;
    return api;
}
const EeNativeOperatorApi* operatorService(eternal::host::Host& host,uint64_t& generation) noexcept {
    const EmServiceRequest query{sizeof(EmServiceRequest),EM_STRUCT_VERSION,
        {EE_NATIVE_OPERATOR_SERVICE_ID,sizeof(EE_NATIVE_OPERATOR_SERVICE_ID)-1,0},EE_NATIVE_MAJOR,EE_NATIVE_MINOR,0,0};
    EmServiceReference ref{sizeof(ref),EM_STRUCT_VERSION};
    if(host.queryService(query,ref)!=EM_OK||!ref.table||ref.table_size<sizeof(EeNativeOperatorApi)||
       ref.api_major!=EE_NATIVE_MAJOR||!ref.generation)return nullptr;
    const auto* api=static_cast<const EeNativeOperatorApi*>(ref.table);
    if(api->struct_size<sizeof(*api)||api->struct_size>ref.table_size||api->struct_version!=EE_NATIVE_VERSION||
       api->api_major!=EE_NATIVE_MAJOR||!api->audit||!api->abort)return nullptr;
    generation=ref.generation;
    return api;
}
const EeNativeScopedRoundApi* scopedService(eternal::host::Host& host,uint64_t& generation) noexcept {
    const EmServiceRequest query{sizeof(EmServiceRequest),EM_STRUCT_VERSION,
        {EE_NATIVE_SCOPED_ROUND_SERVICE_ID,sizeof(EE_NATIVE_SCOPED_ROUND_SERVICE_ID)-1,0},
        EE_NATIVE_MAJOR,EE_NATIVE_MINOR,0,0};
    EmServiceReference ref{sizeof(ref),EM_STRUCT_VERSION};
    if(host.queryService(query,ref)!=EM_OK||!ref.table||ref.table_size<sizeof(EeNativeScopedRoundApi)||
       ref.api_major!=EE_NATIVE_MAJOR||!ref.generation)return nullptr;
    const auto* api=static_cast<const EeNativeScopedRoundApi*>(ref.table);
    if(api->struct_size<sizeof(*api)||api->struct_size>ref.table_size||
       api->struct_version!=EE_NATIVE_VERSION||api->api_major!=EE_NATIVE_MAJOR||
       !api->observe||!api->bind_reserved||!api->close_unmonitored)return nullptr;
    generation=ref.generation;
    return api;
}
const EeNativeCommissionApi* commissionService(eternal::host::Host& host,uint64_t& generation) noexcept {
    const EmServiceRequest query{sizeof(EmServiceRequest),EM_STRUCT_VERSION,
        {EE_NATIVE_COMMISSION_SERVICE_ID,sizeof(EE_NATIVE_COMMISSION_SERVICE_ID)-1,0},
        EE_NATIVE_MAJOR,EE_NATIVE_MINOR,0,0};
    EmServiceReference ref{sizeof(ref),EM_STRUCT_VERSION};
    if(host.queryService(query,ref)!=EM_OK||!ref.table||ref.table_size<sizeof(EeNativeCommissionApi)||
       ref.api_major!=EE_NATIVE_MAJOR||!ref.generation)return nullptr;
    const auto* api=static_cast<const EeNativeCommissionApi*>(ref.table);
    if(api->struct_size<sizeof(*api)||api->struct_size>ref.table_size||
       api->struct_version!=EE_NATIVE_VERSION||api->api_major!=EE_NATIVE_MAJOR||!api->finish||!api->read)return nullptr;
    generation=ref.generation;
    return api;
}
template<class Api>
const Api* payoutService(eternal::host::Host& host,std::string_view name,uint32_t version,uint32_t major,
                         uint32_t minor,uint64_t& generation) {
    const EmServiceRequest query{sizeof(EmServiceRequest),EM_STRUCT_VERSION,
        {name.data(),static_cast<uint32_t>(name.size()),0},major,minor,0,0};
    EmServiceReference ref{sizeof(ref),EM_STRUCT_VERSION};
    if(host.queryService(query,ref)!=EM_OK||!ref.table||ref.table_size<sizeof(Api)||
       ref.api_major!=major||ref.api_minor<minor||!ref.generation)return nullptr;
    const auto* api=static_cast<const Api*>(ref.table);
    if(api->struct_size<sizeof(Api)||api->struct_size>ref.table_size||api->struct_version!=version||
       api->api_major!=major||api->api_minor<minor)return nullptr;
    generation=ref.generation;
    return api;
}
const EeNativeSpawnHealthApi* healthService(eternal::host::Host& host,uint64_t& generation) {
    const auto* api=payoutService<EeNativeSpawnHealthApi>(host,EE_NATIVE_SPAWN_HEALTH_SERVICE_ID,
        EE_NATIVE_VERSION,EE_NATIVE_MAJOR,EE_NATIVE_MINOR,generation);
    return api&&api->reserve&&api->bind&&api->audit?api:nullptr;
}
const EeNativeSpawnShapeApi* shapeService(eternal::host::Host& host,uint64_t& generation) {
    const auto* api=payoutService<EeNativeSpawnShapeApi>(host,EE_NATIVE_SPAWN_SHAPE_SERVICE_ID,
        EE_NATIVE_VERSION,EE_NATIVE_MAJOR,EE_NATIVE_MINOR,generation);
    return api&&api->reserve&&api->bind&&api->audit?api:nullptr;
}
struct Anchor {
    Level* level{};
    BlockSource* region{};
    uint64_t runtime{};
    Vec3 position{};
    std::string storage;
    bool matches(const Anchor& other) const {
        return level==other.level&&region==other.region&&runtime==other.runtime&&storage==other.storage&&
               position.x==other.position.x&&position.y==other.position.y&&position.z==other.position.z;
    }
};
std::optional<Anchor> anchorInVerifiedSave(const Settings& settings) {
    auto live=ll::service::getLevel();
    if(!live)return {};
    const auto raw=live->getLevelStorage().getFullPath().value;
    if(raw.empty()||!fs::equivalent(settings.storage,fs::canonical(fs::u8path(raw)))||
       !matchesMarker(settings))return {};
    auto* anchor=live->fetchEntity(settings.entity,false);
    if(!anchor||!anchor->isInWorld()||anchor->isDead()||&anchor->getLevel()!=&*live||
       anchor->getTypeName()!="minecraft:armor_stand"||!anchor->getRuntimeID().rawID)return {};
    const Vec3 position=anchor->getPosition();
    if(!std::isfinite(position.x)||!std::isfinite(position.y)||!std::isfinite(position.z))return {};
    return Anchor{&*live,&anchor->getDimensionBlockSource(),anchor->getRuntimeID().rawID,position,raw};
}
std::optional<float> health(Actor& mob) {
    const auto ref=mob.getAttribute(SharedAttributes::HEALTH());
    const auto* value=ref.mPtr;
    if(!value)return {};
    const auto hp=value->mCurrentValue;
    return std::isfinite(hp)&&hp>=0?std::optional<float>{hp}:std::nullopt;
}
struct HealthValues {float current{},maximum{},defaultMaximum{},minimum{};};
std::optional<HealthValues> nativeHealth(Actor& mob,bool verifyNoModifiers=false) {
    const auto& attribute=SharedAttributes::HEALTH();
    const auto ref=mob.getAttribute(attribute);
    const auto* data=ref.mPtr;
    if(!data||data->mAttribute!=&attribute)return {};
    if(verifyNoModifiers&&(!data->mModifierList->empty()||!data->mTemporalBuffs->empty()))return {};
    const HealthValues out{data->mCurrentValue,data->mCurrentMaxValue,data->mDefaultMaxValue,data->mCurrentMinValue};
    if(!std::isfinite(out.current)||!std::isfinite(out.maximum)||!std::isfinite(out.defaultMaximum)||
       !std::isfinite(out.minimum)||out.minimum<0||out.current<out.minimum||out.current>out.maximum)return {};
    return out;
}
bool exactHealthMaximum(Actor& actor,const std::optional<HealthPlan>& approved) {
    if(!approved)return true;
    const auto observed=nativeHealth(actor);
    return observed&&observed->maximum==static_cast<float>(approved->maximum)&&
        observed->defaultMaximum==observed->maximum&&actor.getMaxHealth()==approved->maximum;
}
EcUtf8View view(std::string_view text){return {text.data(),static_cast<uint32_t>(text.size()),0};}
std::optional<std::string> storageBinding(const Settings& settings,std::string_view raw) {
    if(raw.empty())return {};
    const auto canonical=fs::canonical(fs::u8path(raw));
    if(!fs::equivalent(settings.storage,canonical)||!matchesMarker(settings))return {};
    const auto encoded=canonical.u8string();
    if(encoded.empty()||encoded.size()>4096)return {};
    return std::string(reinterpret_cast<const char*>(encoded.data()),encoded.size());
}
EeNativeScopedRound selectedRound(const Settings& settings,std::string_view path,int64_t now) {
    return {{sizeof(EeNativeSpawn),EE_NATIVE_VERSION,settings.round,
             {settings.round.low|1,settings.round.high},view(settings.definition),view(settings.entityType),
             settings.revision,now,0},id(settings.marker),view(path)};
}
Actor* sameSpawnedActor(Level& level,Actor* spawned,const Settings& settings,uint64_t runtime) {
    const auto live=ll::service::getLevel();
    if(!spawned||!runtime||!live||&*live!=&level||
       !storageBinding(settings,live->getLevelStorage().getFullPath().value))return nullptr;
    auto* entity=level.fetchEntity(settings.entity,false);
    if(!entity||entity!=spawned||entity->getRuntimeID().rawID!=runtime||!entity->isInWorld()||
       entity->isClientSide()||entity->isPlayer()||!entity->isAlive()||entity->isDead()||!entity->hasDimension()||
       &entity->getLevel()!=&level||!entity->hasCategory(ActorCategory::Monster)||
       entity->getTypeName()!=settings.entityType)return nullptr;
    return entity;
}
bool applyApprovedHealth(Level& level,Actor* spawned,const Settings& settings,uint64_t runtime) {
    if(!spawned||!settings.spawnHealth||!runtime)return false;
    const auto current=static_cast<float>(settings.spawnHealth->initial);
    const auto maximum=static_cast<float>(settings.spawnHealth->maximum);
    const auto fresh=[&]{return sameSpawnedActor(level,spawned,settings,runtime);};
    const auto observe=[&]()->std::optional<HealthValues> {
        auto* actor=fresh();
        return actor?nativeHealth(*actor,true):std::nullopt;
    };
    const auto original=observe();
    if(!original||original->current<=0||original->defaultMaximum!=original->maximum||
       current<original->minimum||maximum<original->minimum)return false;
    // The server exposes the mutable map through the engine's attribute
    // context, not the client-only mutable getAttributes() overload.
    const auto withHealthMap=[&](auto apply) {
        auto* actor=fresh();
        if(!actor)return false;
        const auto& attribute=SharedAttributes::HEALTH();
        const auto native=actor->getMutableAttribute(attribute);
        auto* map=native.mContext->mAttributeMap;
        const auto* instance=native.mInstance->mPtr;
        return map&&map==actor->getAttributes().get()&&instance&&instance->mAttribute==&attribute&&
               apply(*map,attribute);
    };
    const auto setCurrent=[&](float value) {
        return withHealthMap([&](auto& map,const auto& attribute){return map.setCurrentValue(attribute,value);});
    };
    const auto setMaximum=[&](float value) {
        return withHealthMap([&](auto& map,const auto& attribute){return map.setMaxValue(attribute,value);});
    };
    // The pinned LL setMaxValue does not clamp values down to the new
    // maximum. Lower the actual value first only if decreasing would make
    // it invalid. Re-fetch identity after every potentially reentrant setter.
    float expectedCurrent=original->current;
    if(expectedCurrent>maximum) {
        if(!setCurrent(current))return false;
        const auto checked=observe();
        if(!checked||checked->current!=current||checked->maximum!=original->maximum||
           checked->defaultMaximum!=original->maximum||checked->minimum!=original->minimum)return false;
        expectedCurrent=current;
    }
    if(original->maximum!=maximum) {
        if(!setMaximum(maximum))return false;
        const auto checked=observe();
        if(!checked||checked->current!=expectedCurrent||checked->maximum!=maximum||
           checked->defaultMaximum!=maximum||checked->minimum!=original->minimum)return false;
    }
    if(expectedCurrent!=current&&!setCurrent(current))return false;
    const auto final=observe();
    auto* actor=fresh();
    return final&&actor&&final->minimum==original->minimum&&final->current==current&&
        final->maximum==maximum&&final->defaultMaximum==maximum&&
        actor->getHealth()==settings.spawnHealth->initial&&actor->getMaxHealth()==settings.spawnHealth->maximum;
}
float shapeBlocks(int64_t sixteenths) {return static_cast<float>(sixteenths)/16.0f;}
bool finite(const Vec3& v) {return std::isfinite(v.x)&&std::isfinite(v.y)&&std::isfinite(v.z);}
double roundingPair(float a,float b) {
    const auto spacing=[](float n) {
        const auto magnitude=std::abs(n);
        return static_cast<double>(std::nextafter(magnitude,std::numeric_limits<float>::infinity()))-magnitude;
    };
    return spacing(a)+spacing(b);
}
bool extent(float min,float max,float expected) {
    if(!std::isfinite(min)||!std::isfinite(max)||max<=min)return false;
    const double tolerance=roundingPair(min,max);
    // Refuse distant position ranges where float rounding could make one
    // configured 1/16 unit indistinguishable from a different unit.
    return tolerance<1.0/64&&std::abs(static_cast<double>(max)-min-expected)<=tolerance;
}
bool measuredShape(const AABB& bb,float width,float height) {
    return extent(bb.min.x,bb.max.x,width)&&extent(bb.min.y,bb.max.y,height)&&extent(bb.min.z,bb.max.z,width);
}
bool exactShape(Actor& actor,const std::optional<ShapePlan>& approved) {
    if(!approved)return true;
    const auto width=shapeBlocks(approved->width),height=shapeBlocks(approved->height);
    const auto& configured=*actor.mBuiltInComponents->mAABBShapeComponent->mBBDim;
    return configured.x==width&&configured.y==height&&measuredShape(actor.getAABB(),width,height);
}
bool applyApprovedShape(Actor* spawned,const Settings& settings,const Anchor& anchor,ActorUniqueID anchorId,uint64_t runtime) {
    if(!settings.spawnShape)return false;
    auto* actor=sameSpawnedActor(*anchor.level,spawned,settings,runtime);
    auto* origin=anchor.level->fetchEntity(anchorId,false);
    if(!actor||!origin||origin==actor||origin->getRuntimeID().rawID!=anchor.runtime||
       origin->getTypeName()!="minecraft:armor_stand"||&actor->getDimensionBlockSource()!=anchor.region)return false;
    const auto originalPos=actor->getPosition();
    const AABB previous=actor->getAABB();
    if(!finite(originalPos)||!finite(previous.min)||!finite(previous.max)||
       previous.min.x>=previous.max.x||previous.min.y>=previous.max.y||previous.min.z>=previous.max.z)return false;
    const auto center=[](float a,float b){return (static_cast<double>(a)+b)/2;};
    const auto width=shapeBlocks(settings.spawnShape->width),height=shapeBlocks(settings.spawnShape->height);
    const auto cx=center(previous.min.x,previous.max.x),cz=center(previous.min.z,previous.max.z);
    const AABB projected{Vec3{static_cast<float>(cx-width/2),previous.min.y,static_cast<float>(cz-width/2)},
        Vec3{static_cast<float>(cx+width/2),previous.min.y+height,static_cast<float>(cz+width/2)}};
    if(!measuredShape(projected,width,height))return false;
    const auto free=[&](const AABB& box,Actor* candidate) {
        if(!anchor.region->hasChunksAt(box,true)||anchor.region->containsAnySolidBlocking(box)||
           anchor.region->containsAnyLiquid(box))return false;
        // The already verified armor-stand marker is the only other actor
        // allowed at the origin. Never resize through a player/other mob.
        const auto occupied=anchor.region->fetchEntities(candidate,box,true,true);
        return std::all_of(occupied.begin(),occupied.end(),[&](const auto& other){return other.get()==origin;});
    };
    if(!free(projected,actor)||sameSpawnedActor(*anchor.level,spawned,settings,runtime)!=actor)return false;
    actor->synchronousSetSize(width,height);
    actor=sameSpawnedActor(*anchor.level,spawned,settings,runtime);
    if(!actor||&actor->getDimensionBlockSource()!=anchor.region||!exactShape(*actor,settings.spawnShape))return false;
    const auto now=actor->getPosition();
    const auto& actual=actor->getAABB();
    const auto close=[](float a,float b){return std::abs(static_cast<double>(a)-b)<=roundingPair(a,b);};
    return now.x==originalPos.x&&now.y==originalPos.y&&now.z==originalPos.z&&
        close(actual.min.x,projected.min.x)&&close(actual.min.y,projected.min.y)&&close(actual.min.z,projected.min.z)&&
        close(actual.max.x,projected.max.x)&&close(actual.max.y,projected.max.y)&&close(actual.max.z,projected.max.z)&&
        anchor.level->fetchEntity(anchorId,false)==origin&&free(actual,actor);
}
std::string bossStackFingerprint(const ItemStack& stack) {
    const auto tag=stack.save(SaveContext{SaveContext::SaveUseCase::SaveToDisk});
    if(!tag)return {};
    const auto binary=tag->toBinaryNbt();
    if(binary.empty()||binary.size()>(EC_COMMERCE_INVENTORY_MAX_NBT-8)/2)return {};
    constexpr char hex[]="0123456789abcdef";
    std::string out="bds-le1:";
    for(unsigned char b:binary) {out+=hex[b>>4];out+=hex[b&15];}
    return out;
}
struct BossItemWork {
    Player* player{};
    std::function<bool()> active;
    std::string item,wire;
    uint32_t count{};
    int slot{-1};
    std::optional<ItemStack> stack;
    std::string canonical;
};
bool prepareBossStack(BossItemWork& w) {
    if(!w.active()||!eternal::sdk::encounterItemAllowed(w.item,w.count))return false;
    ItemStack native;
    native.reinit(w.item,static_cast<int>(w.count),0);
    if(native.isNull()||native.getTypeName()!=w.item||native.getAuxValue()!=0||native.mCount!=w.count||
       w.count>native.getMaxStackSize())return false;
    const auto tag=native.save(SaveContext{SaveContext::SaveUseCase::SaveToDisk});
    if(!tag)return false;
    const auto roundtrip=ItemStack::fromTag(*tag);
    if(roundtrip.isNull()||roundtrip.getTypeName()!=w.item||roundtrip.mCount!=w.count||roundtrip.getAuxValue()!=0)return false;
    w.canonical=bossStackFingerprint(native);
    if(w.canonical.empty()||bossStackFingerprint(roundtrip)!=w.canonical)return false;
    auto& inv=w.player->getInventory();
    const int inventorySize=inv.getContainerSize();
    for(int i=0;i<std::min(36,inventorySize);++i) {
        if(inv.getItem(i).isNull()) {w.slot=i;w.stack=native;return true;}
    }
    return false;
}
bool originalBossStack(BossItemWork& w,EcUtf8View item,EcUtf8View wire) {
    return w.active()&&w.stack&&w.slot>=0&&w.slot<36&&w.slot<w.player->getInventory().getContainerSize()&&
        w.player->getInventory().getItem(w.slot).isNull()&&item.data&&wire.data&&!item.reserved&&!wire.reserved&&
        std::string_view(item.data,item.length)==w.item&&std::string_view(wire.data,wire.length)==w.wire&&
        eternal::sdk::encounterNativeStack(w.item,w.wire)==w.count&&bossStackFingerprint(*w.stack)==w.canonical;
}
uint32_t EC_CALL prepareBossParcel(void* raw,EcUtf8View item,EcUtf8View wire,EcCommerceClaimPlan* out) noexcept {
    try {
        if(!raw||!out||out->struct_size!=sizeof(*out)||out->reserved)return EC_COMMERCE_INVENTORY_UNCHANGED;
        auto& w=*static_cast<BossItemWork*>(raw);
        if(!originalBossStack(w,item,wire))return EC_COMMERCE_INVENTORY_UNCHANGED;
        out->slot=static_cast<uint32_t>(w.slot);out->expected_after=view(w.canonical);
        return EC_COMMERCE_INVENTORY_APPLIED;
    } catch(...) {return EC_COMMERCE_INVENTORY_UNCHANGED;}
}
uint32_t EC_CALL applyBossParcel(void* raw,uint32_t apply,EcUtf8View item,EcUtf8View wire) noexcept {
    bool touched=false;
    try {
        if(!raw||apply!=1)return EC_COMMERCE_INVENTORY_UNCHANGED;
        auto& w=*static_cast<BossItemWork*>(raw);
        if(!originalBossStack(w,item,wire))return EC_COMMERCE_INVENTORY_UNCHANGED;
        touched=true;
        auto& inv=w.player->getInventory();
        inv.setItem(w.slot,*w.stack);
        if(bossStackFingerprint(inv.getItem(w.slot))!=w.canonical)return EC_COMMERCE_INVENTORY_UNKNOWN;
        w.player->sendInventory(false);
        return EC_COMMERCE_INVENTORY_APPLIED; // Memory only. Commerce still requires saved proof.
    } catch(...) {return touched?EC_COMMERCE_INVENTORY_UNKNOWN:EC_COMMERCE_INVENTORY_UNCHANGED;}
}

// Keep values only: origin() may remove or replace either actor. None of
// these transient engine/session identifiers enter the worker or ledger.
struct Attribution {
    ActorUniqueID origin,responsible;
    uint64_t originRuntime,playerRuntime;
    EncountersValidation::Session session;
    int dimension;
    uint32_t kind;
    bool matches(const std::optional<Attribution>& other) const {
        return other&&origin==other->origin&&responsible==other->responsible&&
               originRuntime==other->originRuntime&&playerRuntime==other->playerRuntime&&
               session.generation==other->session.generation&&same(session.id,other->session.id)&&
               dimension==other->dimension&&kind==other->kind;
    }
};
struct Observation {
    std::optional<Attribution> attribution;
    std::optional<float> before;
    bool deathSeen{},disputed{},commissionTarget{};
    int64_t deathAt{};
};
struct Run final {
    using ResolveActor=EncountersValidation::ResolveActor;
    enum class Work { None, Spawn, Hits, Terminal };
    eternal::host::Host& host;
    eternal::host::LogSink log;
    ResolveActor resolve;
    EncountersValidation::FreezeCommission freezeCommission;
    Settings settings;
    Level* const level;
    const std::string storage;
    const uint64_t runtimeId,ingressGeneration;
    float expectedHp;
    const int64_t startedAt{unixMs()};
    int64_t lastAt{startedAt};
    uint64_t ticket{}, eventNo{}, operatorGeneration{};
    Work work{Work::None};
    Clock::time_point sentAt{},flushedAt{Clock::now()};
    bool registered{},tainted{},replayed{};
    std::atomic_bool closed{};
    std::array<EeNativeHit,EE_NATIVE_MAX_HITS> hits{};
    uint32_t hitCount{};
    std::optional<EeNativeTerminal> terminal;
    // Preserve the payload of the last accepted write independently of
    // subsequent observations. Never reconstruct a batch or a death fact.
    std::array<EeNativeHit,EE_NATIVE_MAX_HITS> sentHits{};
    uint32_t sentHitCount{};
    std::optional<EeNativeTerminal> sentTerminal;
    std::optional<ElVerifiedHostileDefeat> commissionCandidate;
    std::optional<ElEncounterCommissionFact> commissionSnapshot;
    uint64_t commissionGeneration{};
    Observation* ongoing{};
    encounter::CounterStrike<Attribution> counter;
    bool lowHealthMove{};

    Run(eternal::host::Host& h,eternal::host::LogSink sink,ResolveActor lookup,EncountersValidation::FreezeCommission freeze,
        Settings value,Level& current,std::string save,uint64_t identity,uint64_t generation,float initialHp)
        :host(h),log(std::move(sink)),resolve(std::move(lookup)),freezeCommission(std::move(freeze)),settings(std::move(value)),
         level(&current),storage(std::move(save)),runtimeId(identity),ingressGeneration(generation),
         expectedHp(initialHp){}

    // Stable, bounded namespace for facts of this operator-issued, never-reused
    // run. Keys are based on the run UUID, not on ephemeral entity pointers.
    EcId128 key(uint64_t index)const {
        // Preserve run identity with a distinct counter in the low half.
        // Operator round UUIDs must reserve their final 16 bits (all zero).
        return {settings.round.low|index,settings.round.high};
    }
    bool scope() const {
        if(!host.onBoundThread()||closed)return false;
        const auto live=ll::service::getLevel();
        return live && &*live==level && live->getLevelStorage().getFullPath().value==storage;
    }
    bool verifiedSave() const noexcept {
        try {
            return scope()&&fs::equivalent(settings.storage,fs::canonical(fs::u8path(storage)))&&
                   matchesMarker(settings);
        } catch(...) {return false;}
    }
    bool stillHasReadableActor(Mob* mob) const {
        return scope()&&level->fetchEntity(settings.entity,true)==mob &&
               mob->getRuntimeID().rawID==runtimeId;
    }
    bool exact(Actor& mob) const {
        return scope() && &mob.getLevel()==level && mob.getRuntimeID().rawID==runtimeId&&
               level->fetchEntity(settings.entity,false)==&mob&&!mob.isPlayer()&&
               mob.hasCategory(ActorCategory::Monster)&&mob.getTypeName()==settings.entityType;
    }
    Actor* participant(ActorUniqueID id,int dimension) const {
        if(!id.rawID||id==ActorUniqueID::INVALID_ID())return nullptr;
        auto* actor=level->fetchEntity(id,false);
        if(!actor||!actor->isInWorld()||actor->isClientSide()||&actor->getLevel()!=level||
           !actor->getRuntimeID().rawID||static_cast<int>(actor->getDimensionId())!=dimension)return nullptr;
        return actor;
    }
    std::optional<Attribution> prove(ActorUniqueID originId,ActorUniqueID playerId,int dimension,uint32_t kind) {
        auto* actor=participant(playerId,dimension);
        if(!actor||!actor->isPlayer()||actor->isSimulatedPlayer()||!actor->isAlive()||actor->isDead())return {};
        auto& player=static_cast<Player&>(*actor);
        const auto mode=player.getPlayerGameType();
        if(mode!=GameType::Survival&&mode!=GameType::Adventure)return {};
        Actor* origin=actor;
        if(kind==EE_NATIVE_OWNED_PROJECTILE) {
            // Independently corroborate the child damage record with the
            // actual loaded arrow. Never fall back to a nearby player.
            origin=participant(originId,dimension);
            if(!origin||origin==actor||!origin->isType(ActorType::Arrow)||
               origin->getTypeName()!="minecraft:arrow"||origin->getSourceUniqueID()!=playerId)return {};
        } else if(kind!=EE_NATIVE_DIRECT||originId!=playerId)return {};
        const auto session=resolve(player);
        if(!session||zero(session->id)||!session->generation)return {};
        return Attribution{originId,playerId,origin->getRuntimeID().rawID,actor->getRuntimeID().rawID,
                           *session,dimension,kind};
    }
    std::optional<Attribution> attacker(Mob& mob,const ActorDamageSource& source) {
        using Cause=SharedTypes::Legacy::ActorDamageCause;
        if(!mob.hasDimension()||!source.isEntitySource()||source.getDamagingEntityType()!=ActorType::Player||
           source.getDamagingEntityIsCreative()||source.getDamagingEntityIsWorldBuilder())return {};
        const bool child=source.isChildEntitySource();
        const bool direct=!child&&source.mCause==Cause::EntityAttack&&source.getEntityType()==ActorType::Player;
        const bool arrow=child&&source.mCause==Cause::Projectile&&source.getEntityType()==ActorType::Arrow;
        if(!direct&&!arrow)return {};
        return prove(source.getEntityUniqueID(),source.getDamagingEntityUniqueID(),
                     static_cast<int>(mob.getDimensionId()),arrow?EE_NATIVE_OWNED_PROJECTILE:EE_NATIVE_DIRECT);
    }
    int64_t timestamp(){
        const auto now=unixMs();
        if(now>lastAt)lastAt=now;
        return lastAt;
    }
    void observeDeath(Mob& mob,const ActorDamageSource& source) {
        if(!host.onBoundThread()||!registered||terminal||!exact(mob))return;
        if(!ongoing){abort();return;}
        if(ongoing->deathSeen)ongoing->disputed=true;
        ongoing->deathSeen=true;
        ongoing->deathAt=unixMs();
        if(!ongoing->attribution||!ongoing->attribution->matches(attacker(mob,source)))ongoing->disputed=true;
        else ongoing->commissionTarget=ongoing->attribution->kind==EE_NATIVE_DIRECT&&
                                       mob.mTargetId.get()==ongoing->attribution->responsible;
    }
    Observation begin(Mob& mob,const ActorDamageSource& source) {
        return {attacker(mob,source),health(mob),false,
                !exactHealthMaximum(mob,settings.spawnHealth)||!exactShape(mob,settings.spawnShape)};
    }
    void observed(Mob& mob,const Observation& obs,const ActorHurtResult& applied) {
        if(terminal)return;
        const auto after=health(mob);
        if(!after||!obs.before||obs.disputed||*obs.before!=expectedHp||
           !exactHealthMaximum(mob,settings.spawnHealth)||!exactShape(mob,settings.spawnShape)) {
            abort();return;
        }
        expectedHp=*after;
        const double loss=*obs.before-*after;
        // Unknown applied damage invalidates the round, rather than shrinking
        // the denominator and accidentally boosting a verified player's share.
        if(loss<=0) {
            if(obs.deathSeen||mob.isDead()||!mob.isAlive())abort();
            return;
        }
        if(!obs.attribution||!applied||!mob.hasDimension()) {abort();return;}
        const auto& proof=*obs.attribution;
        // Re-fetch by ID after the engine call; a missing arrow, changed
        // owner, recycled actor or reconnected session cannot earn credit.
        if(!proof.matches(prove(proof.origin,proof.responsible,static_cast<int>(mob.getDimensionId()),proof.kind))) {
            abort();return;
        }
        const auto milli=std::floor(loss*1000);
        if(milli<1||milli>static_cast<double>(INT64_MAX/1000)||eventNo>=0xff00u||hitCount>=hits.size()) {
            abort();return;
        }
        auto& hit=hits[hitCount++];
        hit={key(++eventNo+2),proof.session.id,timestamp(),static_cast<int64_t>(milli),proof.kind,0};
        if(obs.deathSeen) {
            if(!mob.isDead()) {abort();return;}
            terminal=EeNativeTerminal{sizeof(EeNativeTerminal),EE_NATIVE_VERSION,settings.round,key(2),hit.event_key,
                timestamp(),EE_NATIVE_KILLED,0};
            // Use the same hostile direct-target threshold as the ordinary
            // Life observer. P9 arrows alone do not opt Life into new criteria.
            if(obs.commissionTarget&&*after==0&&!mob.isAlive()&&obs.deathAt>=startedAt&&obs.deathAt<=hit.observed_at_unix_ms)
                commissionCandidate=ElVerifiedHostileDefeat{sizeof(ElVerifiedHostileDefeat),
                    EL_COMMISSIONS_NATIVE_VERSION,id(settings.marker),proof.session.id,
                    static_cast<uint64_t>(settings.entity.rawID),obs.deathAt};
        } else if(mob.isDead()||!mob.isAlive())abort();
        else if(registered&&!tainted&&settings.counter&&proof.kind==EE_NATIVE_DIRECT&&
                mob.mTargetId.get()==proof.responsible){
            const bool low=settings.lowHealth&&settings.spawnHealth&&
                settings.lowHealth->applies(*after,static_cast<double>(settings.spawnHealth->maximum));
            const auto plan=low?settings.lowHealth->timing:*settings.counter;
            if(counter.arm(proof,Clock::now(),plan))lowHealthMove=low;
        }
    }
    void counterTick(Actor& boss) {
        if(!settings.counter||!counter.target())return;
        const auto pinned=*counter.target();
        const auto now=Clock::now();
        const auto valid=[&]()->Player* {
            if(ongoing||tainted||terminal||!boss.hasDimension()||!boss.isInWorld()||
               static_cast<int>(boss.getDimensionId())!=pinned.dimension||
               boss.mTargetId.get()!=pinned.responsible||
               !pinned.matches(prove(pinned.origin,pinned.responsible,pinned.dimension,EE_NATIVE_DIRECT)))return nullptr;
            auto* actor=participant(pinned.responsible,pinned.dimension);
            if(!actor||!actor->isPlayer()||actor->isInvisible())return nullptr;
            auto& player=static_cast<Player&>(*actor);
            if(!player.isPlayerInitialized()||player.isLoading()||!boss.canAttack(player))return nullptr;
            const auto from=boss.getEyePos(),to=player.getHeadPos();
            const double x=from.x-to.x,y=from.y-to.y,z=from.z-to.z;
            return x*x+y*y+z*z<=9.0&&boss.canSee(to,ShapeType::Collision)?&player:nullptr;
        };
        auto* target=valid();
        const auto step=counter.tick(now,target!=nullptr);
        if(!target||step==encounter::Step::Idle||step==encounter::Step::Cancel)return;
        if(!verifiedSave()){abort();return;}
        if(step==encounter::Step::Warn){
            if(lowHealthMove)target->sendMessage("首领变招，正在蓄力！退至三格外或躲到掩体后！");
            else target->sendMessage("首领正在蓄力反击，退至三格外或躲到掩体后！");
            return;
        }
        // Consume the move before entering the engine. Its normal damage
        // rules decide the outcome. Never write health or fabricate a hit.
        (void)boss.attack(*target,SharedTypes::Legacy::ActorDamageCause::EntityAttack);
    }
    void abort() {
        tainted=true;
        if(closed||!registered||work==Work::Terminal)return;
        if(operatorGeneration&&terminal&&terminal->state==EE_NATIVE_ABORTED)return;
        terminal=EeNativeTerminal{sizeof(EeNativeTerminal),EE_NATIVE_VERSION,settings.round,key(2),{},
                                   timestamp(),EE_NATIVE_ABORTED,0};
        commissionCandidate.reset();commissionSnapshot.reset();commissionGeneration=0;
        hitCount=0;
    }
    bool haltFromConsole(EcId128 round) {
        if(!host.onBoundThread()||closed||!registered||terminal||ongoing||!same(round,settings.round)||
           !verifiedSave())return false;
        auto* mob=level->fetchEntity(settings.entity,false);
        if(!mob||!exact(*mob)||!mob->isInWorld()||!mob->isAlive()||mob->isDead())return false;
        uint64_t generation{};
        if(!operatorService(host,generation))return false;
        operatorGeneration=generation;
        abort(); // Stops observation without touching the entity or level.
        return true;
    }
    bool request(Work type,EcStatus status,uint64_t pending){
        if(status!=EC_PENDING||!pending)return false;
        ticket=pending;work=type;sentAt=Clock::now();replayed=false;return true;
    }
    bool spawn(EeScopedSpawnFn submit,EeHealthSpawnFn submitHealth,EeShapeSpawnFn submitShape) {
        if(!scope())return false;
        const auto save=storageBinding(settings,storage);
        if(!save)return false;
        const auto spawn=selectedRound(settings,*save,startedAt);
        uint64_t pending{};
        EcStatus status=EC_NOT_READY;
        if(settings.spawnHealth) {
            auto* mob=level->fetchEntity(settings.entity,false);
            if(!submitHealth||!mob||!exact(*mob)||!mob->isInWorld()||!mob->isAlive()||mob->isDead()||
               !exactHealthMaximum(*mob,settings.spawnHealth))return false;
            const auto actual=nativeHealth(*mob,true);
            if(!actual||actual->current!=static_cast<float>(settings.spawnHealth->initial)||
               mob->getHealth()!=settings.spawnHealth->initial)return false;
            const EeNativeHealthSpawn verified{spawn,static_cast<int64_t>(actual->current),
                static_cast<int64_t>(actual->maximum),settings.entity.rawID,runtimeId};
            if(settings.spawnShape) {
                if(!submitShape||!exactShape(*mob,settings.spawnShape))return false;
                const auto& dims=*mob->mBuiltInComponents->mAABBShapeComponent->mBBDim;
                const EeNativeShapeSpawn shaped{verified,static_cast<int64_t>(dims.x*16),
                    static_cast<int64_t>(dims.y*16)};
                status=submitShape(&shaped,&pending);
            } else status=submitHealth(&verified,&pending);
        } else if(submit)status=submit(&spawn,&pending);
        return request(Work::Spawn,status,pending);
    }
    EcStatus submitTerminal(const EeNativeApi& api,const EeNativeTerminal& event,uint64_t& pending) {
        if(commissionSnapshot) {
            uint64_t generation{};
            const auto* bridge=commissionService(host,generation);
            if(event.state!=EE_NATIVE_KILLED||!bridge||generation!=commissionGeneration)return EC_NOT_READY;
            const EeNativeCommissionTerminal exact{event,*commissionSnapshot};
            return bridge->finish(&exact,&pending);
        }
        if(!operatorGeneration)return api.finish(&event,&pending);
        // Never substitute an ordinary abort, a different operation or a
        // different provider generation for the explicit console decision.
        uint64_t generation{};
        const auto* operatorApi=operatorService(host,generation);
        if(!operatorApi||generation!=operatorGeneration||event.state!=EE_NATIVE_ABORTED)return EC_NOT_READY;
        const EeNativeOperatorAbort disposition{event,key(1)};
        return operatorApi->abort(&disposition,&pending);
    }
    bool retryReceipt(const EeNativeApi& sameIngress,EcStatus polled) {
        if(replayed||(work!=Work::Hits&&work!=Work::Terminal)||
           (polled!=EC_PENDING&&polled!=EC_NOT_FOUND)||!verifiedSave())return false;
        uint64_t pending{};
        EcStatus status=EC_NOT_READY;
        if(work==Work::Hits&&sentHitCount&&(!terminal||terminal->state!=EE_NATIVE_ABORTED)) {
            const EeNativeHitBatch original{sizeof(EeNativeHitBatch),EE_NATIVE_VERSION,
                settings.round,sentHits.data(),sentHitCount,0};
            status=sameIngress.hits(&original,&pending);
        } else if(work==Work::Terminal&&sentTerminal) {
            status=submitTerminal(sameIngress,*sentTerminal,pending);
        } else return false; // Registration/reservation and engine effects are not replayable here.
        replayed=true;
        if(status!=EC_PENDING||!pending)return false;
        ticket=pending;sentAt=Clock::now();
        return true;
    }
    void tick() {
        if(closed||!host.onBoundThread())return;
        uint64_t generation{};
        const auto* api=service(host,generation);
        if(!api||generation!=ingressGeneration){closed=true;return;}
        if(commissionCandidate) {
            // Capture once at the next bound tick, even while hit receipts
            // are outstanding. A restart only uses a durably committed copy.
            const auto candidate=*commissionCandidate;
            commissionCandidate.reset();
            if(freezeCommission&&verifiedSave()&&commissionService(host,commissionGeneration))
                commissionSnapshot=freezeCommission(*level,candidate);
        }
        if(work!=Work::None) {
            EcStatus result=EC_INTERNAL_ERROR;
            const auto polled=api->poll(ticket,&result);
            if(polled==EC_PENDING&&Clock::now()-sentAt<=workDeadline)return;
            if(retryReceipt(*api,polled))return;
            const auto last=std::exchange(work,Work::None);
            sentHitCount=0;sentTerminal.reset();
            if(polled!=EC_OK||result!=EC_OK) {
                if(last==Work::Spawn||last==Work::Terminal){
                    closed=true;
                    if(last==Work::Terminal)log(EM_LOG_WARNING,"Isolated encounter terminal receipt was not confirmed; inspect the exact round");
                    return;
                }
                if(!verifiedSave()){
                    closed=true;
                    log(EM_LOG_WARNING,"Isolated encounter hit receipt unresolved after save verification failed");
                    return;
                }
                // Accepted work remains ordered before the abort, even if its
                // receipt was lost. Do not construct a kill with a missing batch.
                abort();
            } else if(last==Work::Spawn) {
                registered=true;
                if(tainted)abort();
            } else if(last==Work::Terminal) {
                closed=true;
                if(operatorGeneration)log(EM_LOG_INFO,"Isolated operator halt durably recorded; entity unchanged");
                return;
            }
        }
        if(!registered)return;
        // Once terminal evidence exists, do not apply a flush in an unrelated save.
        if(!scope()){closed=true;return;}
        if(!terminal) {
            auto* actor=level->fetchEntity(settings.entity,false);
            if(!actor||!exact(*actor)||!actor->isAlive()||actor->isDead())abort();
            else {
                const auto hp=health(*actor);
                if(!hp||*hp!=expectedHp||!exactHealthMaximum(*actor,settings.spawnHealth)||
                   !exactShape(*actor,settings.spawnShape))abort();
                else counterTick(*actor);
            }
        }
        uint64_t pending{};
        if(hitCount && (terminal||hitCount>=hits.size()/2||Clock::now()-flushedAt>=flushInterval)) {
            if(!verifiedSave()){closed=true;return;}
            const EeNativeHitBatch batch{sizeof(EeNativeHitBatch),EE_NATIVE_VERSION,settings.round,hits.data(),hitCount,0};
            const auto status=api->hits(&batch,&pending);
            if(request(Work::Hits,status,pending)) {
                std::copy_n(hits.begin(),hitCount,sentHits.begin());
                sentHitCount=std::exchange(hitCount,0);
                flushedAt=Clock::now();
                return;
            }
            abort();
        }
        if(terminal) {
            // No new or replayed terminal write crosses a changed marker.
            if(!verifiedSave()){closed=true;return;}
            const auto status=submitTerminal(*api,*terminal,pending);
            if(request(Work::Terminal,status,pending))sentTerminal=terminal;
            else {
                closed=true;
                log(EM_LOG_WARNING,"Isolated encounter terminal was not accepted by the durable queue");
            }
        }
    }
};
// LL can stop the mod from a thread other than the server thread. Holding
// a shared reference prevents freeing the state while a hook unwinds.
std::atomic<std::shared_ptr<Run>> activeRun{};

LL_TYPE_INSTANCE_HOOK(
    EncounterObservedMobHurt, ll::memory::HookPriority::Normal, Mob, &Mob::$_hurt,
    ActorHurtResult, ActorDamageSource const& source, float damage, HurtParameters const& parameters
) {
    auto run=activeRun.load(std::memory_order_acquire);
    if(!run||run->closed||!run->host.onBoundThread()||run->terminal)return origin(source,damage,parameters);
    std::optional<Observation> observation;
    try {
        if(run->exact(*this)) {
            if(!run->registered)run->tainted=true;
            else if(run->ongoing)run->ongoing->disputed=true;
            else observation=run->begin(*this,source);
        }
    } catch(...) {run->abort();}
    if(!observation)return origin(source,damage,parameters);
    struct Clear {Run& run;~Clear(){run.ongoing=nullptr;}} clear{*run};
    run->ongoing=&*observation;
    auto result=origin(source,damage,parameters);
    try {
        // Re-resolve even removed entities through Level before dereferencing
        // after the engine call. A lost entity means unknown, not loot.
        if(!run->stillHasReadableActor(this))run->abort();
        else run->observed(*this,*observation,result);
    } catch(...) {run->abort();}
    return result;
}
} // namespace

struct EncountersValidation::Impl {
    eternal::host::Host& host;
    eternal::host::LogSink log;
    ResolveActor resolve;
    FreezeCommission freezeCommission;
    CommitCommission commitCommission;
    std::shared_ptr<Run> run;
    std::optional<Settings> spawnSettings,recoverySettings;
    std::optional<Anchor> pendingAnchor;
    Clock::time_point reserveAt{},recoveryAt{};
    uint64_t reserveTicket{},pendingIngressGeneration{},pendingSpawnGeneration{},pendingScopedGeneration{},pendingHealthGeneration{};
    uint64_t pendingShapeGeneration{};
    uint64_t recoveryTicket{},recoveryIngress{},recoveryScope{};
    bool spawnRequested{},recoveryRequested{};
    ll::event::ListenerPtr death,tick;
    bool hooked{};
    Impl(eternal::host::Host& h,eternal::host::LogSink sink,ResolveActor lookup,FreezeCommission freeze,
         CommitCommission commit)
        :host(h),log(std::move(sink)),resolve(std::move(lookup)),freezeCommission(std::move(freeze)),
         commitCommission(std::move(commit)){}
    void stop() noexcept {
        reserveTicket=0;pendingIngressGeneration=pendingSpawnGeneration=pendingScopedGeneration=0;
        pendingHealthGeneration=pendingShapeGeneration=0;
        recoveryTicket=recoveryIngress=recoveryScope=0;recoverySettings.reset();recoveryRequested=false;
        pendingAnchor.reset();spawnSettings.reset();spawnRequested=false;
        if(run) {
            run->closed.store(true,std::memory_order_release);
            auto expected=run;
            (void)activeRun.compare_exchange_strong(expected,{},std::memory_order_acq_rel);
        }
        if(hooked){EncounterObservedMobHurt::unhook();hooked=false;}
        try {
            auto& bus=ll::event::EventBus::getInstance();
            if(death)bus.removeListener<ll::event::MobDieEvent>(death);
            if(tick)bus.removeListener<ll::event::ServerLevelTickEvent>(tick);
        } catch(...) {}
        death.reset();tick.reset();run.reset();
    }
    void arm(Settings settings,Level& level,std::string raw,Actor& entity,uint64_t generation,EeScopedSpawnFn submit,
             EeHealthSpawnFn submitHealth=nullptr,EeShapeSpawnFn submitShape=nullptr) {
        auto& self=*this;
        if(!entity.isInWorld()||!entity.isAlive()||entity.isDead()||entity.isPlayer()||
           &entity.getLevel()!=&level||!entity.hasCategory(ActorCategory::Monster)||
           entity.getTypeName()!=settings.entityType||!entity.getRuntimeID().rawID)
            throw std::runtime_error("Encounter target did not match the approved template");
        const auto initial=health(entity);
        if(!initial||*initial<=0)throw std::runtime_error("Encounter target has no measurable live health");
        self.run=std::make_shared<Run>(self.host,self.log,self.resolve,self.freezeCommission,std::move(settings),level,raw,
                                       entity.getRuntimeID().rawID,generation,*initial);
        const std::weak_ptr<Run> weak=self.run;
        auto& events=ll::event::EventBus::getInstance();
        self.death=events.emplaceListener<ll::event::MobDieEvent>([weak](auto& event) {
            if(const auto state=weak.lock();state&&state->host.onBoundThread()) {
                try {state->observeDeath(event.self(),event.source());}
                catch(...) {state->abort();}
            }
        });
        self.tick=events.emplaceListener<ll::event::ServerLevelTickEvent>([weak](auto&) {
            if(const auto state=weak.lock();state&&state->host.onBoundThread()) {
                try {state->tick();}catch(...) {state->abort();}
            }
        });
        if(!self.death||!self.tick)throw std::runtime_error("Could not attach Encounters validation listeners");
        if(EncounterObservedMobHurt::hook()!=0)throw std::runtime_error("Could not attach Encounters validation damage hook");
        self.hooked=true;
        activeRun.store(self.run,std::memory_order_release);
        if(!self.run->spawn(submit,submitHealth,submitShape))throw std::runtime_error("Could not queue the verified encounter registration");
    }

};
EncountersValidation::EncountersValidation(eternal::host::Host& host,eternal::host::LogSink log,ResolveActor resolve,
                                           FreezeCommission freeze,CommitCommission commit)
    :impl_(std::make_unique<Impl>(host,std::move(log),std::move(resolve),std::move(freeze),std::move(commit))){}
EncountersValidation::~EncountersValidation(){disable();}
void EncountersValidation::disable() noexcept {impl_->stop();}
bool EncountersValidation::enable(const fs::path& root) {
    disable();
    auto& self=*impl_;
    try {
        auto config=readSettings(root);
        if(!config||!self.host.onBoundThread())return true;
        // Low 16 bits define the per-round namespace for immutable event keys.
        if(config->round.low&0xffffu)throw std::runtime_error("Round key suffix must be 0000");
        self.recoverySettings=*config;
        if(config->consoleSpawn) {
            // No metadata lookup, hooks or engine effect until the explicit
            // dedicated-console action rechecks the actual cloned save.
            self.spawnSettings=std::move(config);
            return true;
        }
        auto live=ll::service::getLevel();
        if(!live)return true;
        const auto raw=live->getLevelStorage().getFullPath().value;
        if(raw.empty()||!fs::equivalent(config->storage,fs::canonical(fs::u8path(raw)))||
           !matchesMarker(*config))return true;
        auto* entity=live->fetchEntity(config->entity,false);
        uint64_t generation{},scopeGeneration{};
        const auto* api=service(self.host,generation);
        const auto* scoped=scopedService(self.host,scopeGeneration);
        if(!api||!scoped||!entity)return true;
        self.arm(std::move(*config),*live,raw,*entity,generation,scoped->observe);
        self.log(EM_LOG_INFO,"Isolated existing encounter registration queued");
    } catch(...) {
        self.stop();
        self.log(EM_LOG_WARNING,"Isolated encounter validation was not armed");
    }
    return true;
}
bool EncountersValidation::requestConsoleSpawn() {
    auto& self=*impl_;
    if(!self.host.onBoundThread()||!self.spawnSettings||self.spawnRequested||self.recoveryRequested||self.run)return false;
    auto anchor=anchorInVerifiedSave(*self.spawnSettings);
    uint64_t spawnGeneration{},ingressGeneration{},scopeGeneration{},healthGeneration{},shapeGeneration{};
    const auto* spawn=isolatedService(self.host,spawnGeneration);
    if(!anchor||!spawn||!service(self.host,ingressGeneration)||!scopedService(self.host,scopeGeneration))return false;
    const auto& config=*self.spawnSettings;
    const EeNativeSpawn request{sizeof(EeNativeSpawn),EE_NATIVE_VERSION,config.round,
       {config.round.low|1,config.round.high},view(config.definition),view(config.entityType),config.revision,unixMs(),0};
    uint64_t pending{};
    EcStatus reserved=EC_NOT_READY;
    if(config.spawnHealth) {
        const auto path=storageBinding(config,anchor->storage);
        const auto* health=healthService(self.host,healthGeneration);
        if(!path||!health)return false;
        const EeNativeHealthSpawn condition{{request,id(config.marker),view(*path)},
            config.spawnHealth->initial,config.spawnHealth->maximum,0,0};
        if(config.spawnShape) {
            const auto* shape=shapeService(self.host,shapeGeneration);
            if(!shape)return false;
            const EeNativeShapeSpawn shaped{condition,config.spawnShape->width,config.spawnShape->height};
            reserved=shape->reserve(&shaped,&pending);
        } else reserved=health->reserve(&condition,&pending);
    } else reserved=spawn->reserve(&request,&pending);
    if(reserved!=EC_PENDING||!pending)return false;
    self.pendingAnchor=std::move(anchor);
    self.reserveTicket=pending;self.reserveAt=Clock::now();
    self.pendingIngressGeneration=ingressGeneration;self.pendingSpawnGeneration=spawnGeneration;
    self.pendingScopedGeneration=scopeGeneration;
    self.pendingHealthGeneration=healthGeneration;
    self.pendingShapeGeneration=shapeGeneration;
    self.spawnRequested=true;
    return true;
}
void EncountersValidation::pollConsoleSpawn() noexcept {
    auto& self=*impl_;
    if(!self.host.onBoundThread()||!self.reserveTicket||!self.spawnSettings||!self.pendingAnchor)return;
    try {
        uint64_t ingressGeneration{},spawnGeneration{},scopeGeneration{},healthGeneration{},shapeGeneration{};
        const auto* api=service(self.host,ingressGeneration);
        const auto* lease=isolatedService(self.host,spawnGeneration);
        if(!api||!lease||!scopedService(self.host,scopeGeneration)||scopeGeneration!=self.pendingScopedGeneration||
           ingressGeneration!=self.pendingIngressGeneration||spawnGeneration!=self.pendingSpawnGeneration)
            throw std::runtime_error("Isolated spawn service revoked or changed generation");
        const auto* configured=self.spawnSettings->spawnHealth?healthService(self.host,healthGeneration):nullptr;
        if(self.spawnSettings->spawnHealth&&(!configured||healthGeneration!=self.pendingHealthGeneration))
            throw std::runtime_error("Isolated configured health service unavailable");
        if(self.spawnSettings->spawnShape&&(!shapeService(self.host,shapeGeneration)||
           shapeGeneration!=self.pendingShapeGeneration))
            throw std::runtime_error("Isolated configured shape service unavailable");
        EcStatus result=EC_INTERNAL_ERROR;
        const auto polled=api->poll(self.reserveTicket,&result);
        if(polled==EC_PENDING&&Clock::now()-self.reserveAt<=workDeadline)return;
        // Consume the in-process action before any call that could touch BDS.
        self.reserveTicket=0;
        if(polled!=EC_OK||result!=EC_OK)throw std::runtime_error("No fresh durable spawn reservation");
        auto anchor=anchorInVerifiedSave(*self.spawnSettings);
        if(!anchor||!anchor->matches(*self.pendingAnchor))throw std::runtime_error("Isolated spawn anchor moved or disappeared");
        auto settings=*self.spawnSettings;
        const ActorDefinitionIdentifier type(settings.entityType);
        // Only the approved entity type and the actual, unchanged anchor
        // coordinates. No generated offset, admin/player input or auto retry.
        auto* mob=anchor->level->getSpawner().spawnMob(*anchor->region,type,nullptr,anchor->position,false,false,false);
        if(!mob)throw std::runtime_error("Engine did not confirm the requested entity");
        settings.entity=mob->getOrCreateUniqueID();
        if(!settings.entity.rawID||settings.entity==ActorUniqueID::INVALID_ID()||settings.entity.rawID==self.spawnSettings->entity.rawID||
           anchor->level->fetchEntity(settings.entity,false)!=mob)
            throw std::runtime_error("Engine did not register a distinct live entity");
        const auto rechecked=anchorInVerifiedSave(*self.spawnSettings);
        if(!rechecked||!rechecked->matches(*anchor))throw std::runtime_error("Isolated save changed during engine action");
        // Engine callbacks can invalidate a provider; never reuse its old table.
        const auto* binding=scopedService(self.host,scopeGeneration);
        if(!binding||scopeGeneration!=self.pendingScopedGeneration||
           !isolatedService(self.host,spawnGeneration)||spawnGeneration!=self.pendingSpawnGeneration||!service(self.host,ingressGeneration)||
           ingressGeneration!=self.pendingIngressGeneration)
            throw std::runtime_error("Isolated spawn provider changed during engine action");
        if(settings.spawnHealth) {
            const auto* health=healthService(self.host,healthGeneration);
            if(!health||healthGeneration!=self.pendingHealthGeneration)
                throw std::runtime_error("Isolated health service changed before the native action");
            const auto runtime=mob->getRuntimeID().rawID;
            if(settings.spawnShape&&(!shapeService(self.host,shapeGeneration)||
               shapeGeneration!=self.pendingShapeGeneration||
               !applyApprovedShape(mob,settings,*anchor,self.spawnSettings->entity,runtime)))
                throw std::runtime_error("Isolated original collision shape not confirmed");
            if(!applyApprovedHealth(*anchor->level,mob,settings,runtime))
                throw std::runtime_error("Isolated spawned health not confirmed");
            const auto after=anchorInVerifiedSave(*self.spawnSettings);
            const auto* sameHealth=healthService(self.host,healthGeneration);
            if(!after||!after->matches(*anchor)||!sameHealth||healthGeneration!=self.pendingHealthGeneration||
               !service(self.host,ingressGeneration)||ingressGeneration!=self.pendingIngressGeneration||
               anchor->level->fetchEntity(settings.entity,false)!=mob)
                throw std::runtime_error("Isolated health write lost its original scope");
            const auto* sameShape=settings.spawnShape?shapeService(self.host,shapeGeneration):nullptr;
            if(settings.spawnShape&&(!sameShape||shapeGeneration!=self.pendingShapeGeneration||
               !exactShape(*mob,settings.spawnShape)))throw std::runtime_error("Isolated shape lost before binding");
            self.arm(std::move(settings),*anchor->level,anchor->storage,*mob,ingressGeneration,nullptr,
                     sameHealth->bind,sameShape?sameShape->bind:nullptr);
        } else self.arm(std::move(settings),*anchor->level,anchor->storage,*mob,ingressGeneration,binding->bind_reserved);
        self.log(EM_LOG_INFO,"Isolated engine entity confirmed; encounter registration queued");
    } catch(...) {
        self.stop(); // A committed reservation still prevents replay after restart.
        self.log(EM_LOG_WARNING,"Isolated spawn not fully confirmed; will not retry. Inspect the test save and reservation.");
    }
}
bool EncountersValidation::requestConsoleHalt(std::string_view roundKey) {
    if(!impl_->host.onBoundThread()||!impl_->run)return false;
    return impl_->run->haltFromConsole(id(roundKey));
}
EcStatus EncountersValidation::syncConsoleCommission(std::string_view confirmedRound) {
    auto& self=*impl_;
    if(!self.host.onBoundThread()||!self.recoverySettings||!self.commitCommission||
       confirmedRound.size()!=40||!confirmedRound.ends_with(" confirm"))return EC_INVALID_ARGUMENT;
    const auto& settings=*self.recoverySettings;
    if(!same(settings.round,id(confirmedRound.substr(0,32))))return EC_DENIED;
    auto live=ll::service::getLevel();
    if(!live)return EC_NOT_READY;
    const auto path=storageBinding(settings,live->getLevelStorage().getFullPath().value);
    if(!path)return EC_DENIED;
    auto guard=self.host.guardTrustedDispatch();
    uint64_t generation{};
    const auto* bridge=guard?commissionService(self.host,generation):nullptr;
    if(!bridge)return EC_NOT_READY;
    const EeNativeCommissionLookup lookup{sizeof(lookup),EE_NATIVE_VERSION,settings.round,id(settings.marker),view(*path)};
    ElEncounterCommissionFact original{};
    if(const auto status=bridge->read(&lookup,&original);status!=EC_OK)return status;
    return self.commitCommission(*live,original);
}
EncountersValidation::PayoutResult EncountersValidation::receiveReward(
    Player& player,const EcNativePlayerIdentity& identity,const Session& session,EcNativeBridgeToken nonce,
    std::string_view ref,bool confirm,bool mixedItemPath) noexcept {
    bool locked=false;
    try {
        auto& self=*impl_;
        if(!self.host.onBoundThread()||!self.recoverySettings||!session.generation||zero(session.id)||zero(nonce))
            return {};
        auto guard=self.host.guardTrustedDispatch();
        if(!guard)return {};
        const auto& settings=*self.recoverySettings;
        auto level=ll::service::getLevel();
        if(!level||&player.getLevel()!=&*level)return {};
        const auto path=storageBinding(settings,level->getLevelStorage().getFullPath().value);
        if(!path)return {};
        const auto samePlayerAndSave=[&] {
            const auto current=ll::service::getLevel();
            if(!current||&*current!=&*level||&player.getLevel()!=&*current||
               !player.isInWorld()||!player.isAlive()||player.isSimulatedPlayer())return false;
            const auto live=self.resolve(player);
            return live&&same(live->id,session.id)&&live->generation==session.generation&&
                   storageBinding(settings,current->getLevelStorage().getFullPath().value)==path;
        };
        const auto encounters=[&](uint64_t& generation) {
            return payoutService<EeNativePayoutApi>(self.host,EE_NATIVE_PAYOUT_SERVICE_ID,
                EE_NATIVE_VERSION,EE_NATIVE_MAJOR,EE_NATIVE_MINOR,generation);
        };
        const auto coreLedger=[&](uint64_t& generation) {
            return payoutService<EcAuthorizedRewardLedgerApi>(self.host,EC_AUTHORIZED_REWARD_LEDGER_SERVICE,
                EC_AUTHORIZED_REWARD_LEDGER_VERSION,EC_AUTHORIZED_REWARD_LEDGER_MAJOR,
                EC_AUTHORIZED_REWARD_LEDGER_MINOR,generation);
        };
        uint64_t encountersGeneration{},coreGeneration{};
        const auto* enc=encounters(encountersGeneration);
        if(!enc||!enc->dispatch||!samePlayerAndSave())return {};
        const auto world=id(settings.marker);
        EeNativePayoutRequest own{};
        own.struct_size=sizeof(own);own.struct_version=EE_NATIVE_VERSION;own.action=EE_PAYOUT_INSPECT;
        own.claimant=session.id;own.round_key=settings.round;own.world_instance=world;
        own.claim_ref=id(ref);own.canonical_storage=view(*path);
        EeNativePayout original{sizeof(original),EE_NATIVE_VERSION};
        const auto found=enc->dispatch(&own,&original);
        if(found!=EC_OK)return {};
        locked=original.state!=EE_PAYOUT_UNPOSTED;
        const auto pending=[&]{return PayoutResult{locked?PayoutState::Pending:PayoutState::Unavailable,0,0};};
        const auto header=[&](const EeNativePayout& fact) {
            return fact.struct_size==sizeof(fact)&&fact.struct_version==EE_NATIVE_VERSION&&
                fact.template_revision==settings.revision&&fact.template_key_length&&
                fact.template_key_length<=sizeof(fact.template_key)&&
                std::string_view(fact.template_key,fact.template_key_length)==settings.definition&&
                !zero(fact.plan_key)&&!zero(fact.order_key)&&fact.coin_minor>=0&&fact.reputation>=0&&
                (fact.coin_minor||fact.reputation)&&fact.requires_item<=1&&!fact.reserved;
        };
        if(!header(original)||(original.state!=EE_PAYOUT_UNPOSTED&&original.state!=EE_PAYOUT_LOCKED&&
                              original.state!=EE_PAYOUT_POSTED))return pending();
        if(original.requires_item&&confirm&&!mixedItemPath)return pending();
        const auto exact=[&](const EeNativePayout& fact) {
            return header(fact)&&same(fact.plan_key,original.plan_key)&&same(fact.order_key,original.order_key)&&
                fact.coin_minor==original.coin_minor&&fact.reputation==original.reputation&&fact.requires_item==original.requires_item;
        };
        const auto* core=coreLedger(coreGeneration);
        if(!core||!core->apply)return pending();
        EcAuthorizedRewardRequest request{};
        request.struct_size=sizeof(request);request.struct_version=EC_AUTHORIZED_REWARD_LEDGER_VERSION;
        request.purpose=EC_AUTHORIZED_REWARD_ENCOUNTER;request.action=EC_AUTHORIZED_REWARD_READ;
        request.player=identity;request.session_generation=session.generation;request.player_id=session.id;
        request.world_instance=world;request.origin_id=original.plan_key;request.authorization_id=original.order_key;
        request.scope_id=settings.round;request.definition_key=view(settings.definition);
        request.definition_revision=original.template_revision;request.coin_minor=original.coin_minor;request.reputation=original.reputation;
        const auto unchanged=[&] {
            uint64_t encNow{},coreNow{};
            return samePlayerAndSave()&&encounters(encNow)==enc&&encNow==encountersGeneration&&
                   coreLedger(coreNow)==core&&coreNow==coreGeneration;
        };
        if(!unchanged())return pending();
        EcAuthorizedRewardResult proof{sizeof(proof),EC_AUTHORIZED_REWARD_LEDGER_VERSION};
        auto read=core->apply(nonce,&request,&proof);
        if(read==EC_NOT_FOUND&&original.state==EE_PAYOUT_UNPOSTED&&confirm) {
            // A fresh authorized no-original result is only sufficient before
            // the immutable lock is created. Never SETTLE from an old lock.
            if(!unchanged())return pending();
            own.action=EE_PAYOUT_LOCK;own.expected_order=original.order_key;own.observed_at_unix_ms=unixMs();
            EeNativePayout committedLock{sizeof(committedLock),EE_NATIVE_VERSION};
            locked=true; // An ambiguous local write is not permission to issue a credit.
            if(enc->dispatch(&own,&committedLock)!=EC_OK||!exact(committedLock)||
               committedLock.state!=EE_PAYOUT_LOCKED||committedLock.locked_at_unix_ms!=own.observed_at_unix_ms||
               !unchanged())return pending();
            original.locked_at_unix_ms=committedLock.locked_at_unix_ms;
            request.action=EC_AUTHORIZED_REWARD_SETTLE;
            EcAuthorizedRewardResult applied{sizeof(applied),EC_AUTHORIZED_REWARD_LEDGER_VERSION};
            (void)core->apply(nonce,&request,&applied); // Only authoritative exact READ below may prove success.
            if(!unchanged())return pending();
            request.action=EC_AUTHORIZED_REWARD_READ;
            proof={sizeof(proof),EC_AUTHORIZED_REWARD_LEDGER_VERSION};
            read=core->apply(nonce,&request,&proof);
        }
        if(read==EC_OK&&!locked)return {PayoutState::Pending,0,0}; // No local lock for an apparent external credit.
        if(read!=EC_OK||!locked||!unchanged())return pending();
        if(proof.struct_size!=sizeof(proof)||proof.struct_version!=EC_AUTHORIZED_REWARD_LEDGER_VERSION||
           proof.purpose!=request.purpose||proof.flags!=EC_AUTHORIZED_REWARD_REPLAYED||
           !same(proof.player_id,session.id)||!same(proof.world_instance,world)||
           !same(proof.origin_id,original.plan_key)||!same(proof.authorization_id,original.order_key)||
           !same(proof.scope_id,settings.round)||zero(proof.order_id)||zero(proof.receipt_id)||
           proof.definition_revision!=original.template_revision||proof.coin_minor!=original.coin_minor||
           proof.reputation!=original.reputation||proof.scope_start_ms||proof.scope_end_ms||
           original.locked_at_unix_ms<=0||proof.completed_at_unix_ms<static_cast<uint64_t>(original.locked_at_unix_ms)||
           proof.completed_at_unix_ms>INT64_MAX)return pending();
        own.action=EE_PAYOUT_LINK;own.expected_order=original.order_key;own.core_order=proof.order_id;
        own.core_receipt=proof.receipt_id;own.observed_at_unix_ms=static_cast<int64_t>(proof.completed_at_unix_ms);
        own.coin_minor=proof.coin_minor;own.reputation=proof.reputation;
        EeNativePayout linked{sizeof(linked),EE_NATIVE_VERSION};
        if(enc->dispatch(&own,&linked)!=EC_OK||!exact(linked)||linked.state!=EE_PAYOUT_POSTED||
           !same(linked.core_order,proof.order_id)||!same(linked.core_receipt,proof.receipt_id)||
           linked.posted_at_unix_ms!=own.observed_at_unix_ms)return pending();
        return {PayoutState::Posted,linked.coin_minor,linked.reputation,linked.core_receipt};
    } catch(...) {return {locked?PayoutState::Pending:PayoutState::Unavailable,0,0};}
}
EncountersValidation::ItemResult EncountersValidation::receiveRewardItem(
    Player& player,const EcNativePlayerIdentity& identity,const Session& session,EcNativeBridgeToken nonce,
    std::string_view ref,bool confirm) noexcept {
    bool progress=false,walletVerified=false;
    const auto pending=[&]{return ItemResult{progress?PayoutState::Pending:PayoutState::Unavailable,walletVerified};};
    try {
        auto& self=*impl_;
        if(!self.host.onBoundThread()||!self.recoverySettings||!session.generation||zero(session.id)||zero(nonce))return {};
        auto guard=self.host.guardTrustedDispatch();
        auto level=ll::service::getLevel();
        if(!guard||!level||&player.getLevel()!=&*level)return {};
        const auto& settings=*self.recoverySettings;
        const auto path=storageBinding(settings,level->getLevelStorage().getFullPath().value);
        if(!path)return {};
        const auto lookupEnc=[&](uint64_t& generation) {
            return payoutService<EeNativeItemPayoutApi>(self.host,EE_NATIVE_ITEM_PAYOUT_SERVICE_ID,
                EE_NATIVE_VERSION,EE_NATIVE_MAJOR,EE_NATIVE_MINOR,generation);
        };
        const auto lookupCommerce=[&](uint64_t& generation) {
            return payoutService<EcEncounterItemsApi>(self.host,EC_ENCOUNTER_ITEMS_SERVICE,
                EC_ENCOUNTER_ITEMS_VERSION,EC_ENCOUNTER_ITEMS_MAJOR,EC_ENCOUNTER_ITEMS_MINOR,generation);
        };
        uint64_t encGeneration{},commerceGeneration{};
        const auto* enc=lookupEnc(encGeneration);
        const auto* commerce=lookupCommerce(commerceGeneration);
        if(!enc||!enc->dispatch||!commerce||!commerce->reserve||!commerce->pickup||!commerce->read_saved)return {};
        const auto liveScope=[&] {
            const auto current=ll::service::getLevel();
            if(!current||&*current!=&*level||&player.getLevel()!=&*current||!player.isInWorld()||!player.isAlive()||
               player.isSimulatedPlayer()||!player.isPlayerInitialized()||player.isLoading())return false;
            const auto mode=player.getPlayerGameType();
            if(mode!=GameType::Survival&&mode!=GameType::Adventure)return false;
            const auto live=self.resolve(player);
            uint64_t eg{},cg{};
            return live&&same(live->id,session.id)&&live->generation==session.generation&&
                storageBinding(settings,current->getLevelStorage().getFullPath().value)==path&&
                lookupEnc(eg)==enc&&eg==encGeneration&&lookupCommerce(cg)==commerce&&cg==commerceGeneration;
        };
        if(!liveScope())return {};
        EeNativeItemRequest own{};
        auto& scope=own.scope;
        scope.struct_size=sizeof(scope);scope.struct_version=EE_NATIVE_VERSION;scope.action=EE_ITEM_INSPECT;
        scope.claimant=session.id;scope.round_key=settings.round;scope.world_instance=id(settings.marker);
        scope.claim_ref=id(ref);scope.canonical_storage=view(*path);
        EeNativeItemPayout origin{sizeof(origin),EE_NATIVE_VERSION};
        const auto header=[](const EeNativeItemPayout& s) {
            return s.struct_size==sizeof(s)&&s.struct_version==EE_NATIVE_VERSION&&s.requires_wallet<=1&&
                s.template_key[64]==0&&s.item_key[64]==0&&s.quantity>0&&s.quantity<=64&&
                !zero(s.plan_key)&&!zero(s.order_key)&&!zero(s.approval_key);
        };
        if(enc->dispatch(&own,&origin)!=EC_OK||!header(origin)||
           std::string_view(origin.template_key)!=settings.definition||origin.template_revision!=settings.revision||
           (origin.state!=EE_PAYOUT_UNPOSTED&&origin.state!=EE_PAYOUT_LOCKED&&origin.state!=EE_PAYOUT_POSTED)||
           !eternal::sdk::encounterItemAllowed(origin.item_key,static_cast<uint32_t>(origin.quantity)))return {};
        progress=origin.state!=EE_PAYOUT_UNPOSTED||!zero(origin.core_receipt);
        const auto exact=[&](const EeNativeItemPayout& r) {
            return header(r)&&same(r.plan_key,origin.plan_key)&&same(r.order_key,origin.order_key)&&
                same(r.approval_key,origin.approval_key)&&r.requires_wallet==origin.requires_wallet&&
                r.template_revision==origin.template_revision&&r.quantity==origin.quantity&&
                !std::memcmp(r.item_key,origin.item_key,sizeof(r.item_key))&&
                !std::memcmp(r.template_key,origin.template_key,sizeof(r.template_key));
        };
        EcEncounterItemsRoute route{};
        route.struct_size=sizeof(route);route.struct_version=EC_ENCOUNTER_ITEMS_VERSION;
        route.player_id=session.id;route.world_instance=scope.world_instance;route.round_id=settings.round;
        route.plan_id=origin.plan_key;route.preparation_id=origin.order_key;route.approval_id=origin.approval_key;
        route.template_revision=origin.template_revision;route.original_id=origin.delivery_id;
        route.count=static_cast<uint32_t>(origin.quantity);
        route.flags=origin.requires_wallet?EC_ENCOUNTER_ITEM_REQUIRES_WALLET:0u;
        std::memcpy(route.template_key,origin.template_key,sizeof(route.template_key));
        std::memcpy(route.item_key,origin.item_key,sizeof(route.item_key));
        BossItemWork work{&player,liveScope,std::string(origin.item_key),
            std::string(eternal::sdk::encounterItemPrefix)+std::to_string(route.count),route.count};
        if(confirm&&origin.state==EE_PAYOUT_UNPOSTED) {
            // A full inventory or unknown vanilla stack must not drive a fresh wallet payment.
            if(!prepareBossStack(work)||!liveScope())return pending();
            int64_t delivery{};
            if(commerce->reserve(&route,&delivery)!=EC_OK||delivery<=0||
               (route.original_id&&delivery!=route.original_id)||!liveScope())return pending();
            route.original_id=delivery;
            scope.action=EE_ITEM_BIND;scope.expected_order=origin.order_key;own.delivery_id=delivery;
            EeNativeItemPayout bound{sizeof(bound),EE_NATIVE_VERSION};
            if(enc->dispatch(&own,&bound)!=EC_OK||!exact(bound)||bound.state!=EE_PAYOUT_UNPOSTED||
               bound.delivery_id!=delivery||!liveScope())return pending();
            origin=bound;
        }
        if(route.original_id<=0||origin.delivery_id!=route.original_id)return pending();
        if(origin.requires_wallet) {
            const auto wallet=receiveReward(player,identity,session,nonce,ref,
                confirm&&origin.state==EE_PAYOUT_UNPOSTED,true);
            if(wallet.state!=PayoutState::Posted||zero(wallet.coreReceipt)||!liveScope()) {
                if(wallet.state==PayoutState::Pending)progress=true;
                return pending();
            }
            walletVerified=true;progress=true;route.core_receipt=wallet.coreReceipt;
            auto check=own;
            check.scope.action=EE_ITEM_INSPECT;check.scope.expected_order={};check.delivery_id=0;
            EeNativeItemPayout originalWallet{sizeof(originalWallet),EE_NATIVE_VERSION};
            if(enc->dispatch(&check,&originalWallet)!=EC_OK||!exact(originalWallet)||
               originalWallet.state!=origin.state||originalWallet.delivery_id!=route.original_id||
               !same(originalWallet.core_receipt,route.core_receipt))return pending();
        }
        if(confirm&&origin.state==EE_PAYOUT_UNPOSTED) {
            if(!liveScope()||!originalBossStack(work,view(work.item),view(work.wire)))return pending();
            scope.action=EE_ITEM_LOCK;scope.expected_order=origin.order_key;scope.observed_at_unix_ms=unixMs();
            own.delivery_id=route.original_id;
            EeNativeItemPayout locked{sizeof(locked),EE_NATIVE_VERSION};
            progress=true;
            if(enc->dispatch(&own,&locked)!=EC_OK||!exact(locked)||locked.state!=EE_PAYOUT_LOCKED||
               locked.delivery_id!=route.original_id||locked.locked_at_unix_ms!=scope.observed_at_unix_ms||
               !same(locked.core_receipt,route.core_receipt)||!liveScope())return pending();
            origin=locked;
            route.expected_attempt=0; // Commerce must prove untouched original; no second attempt.
            (void)commerce->pickup(&route,prepareBossParcel,applyBossParcel,&work);
        }
        if(origin.state!=EE_PAYOUT_LOCKED&&origin.state!=EE_PAYOUT_POSTED)return pending();
        if(!liveScope())return pending();
        EcEncounterItemProof proof{sizeof(proof),EC_ENCOUNTER_ITEMS_VERSION};
        if(commerce->read_saved(&route,&proof)!=EC_OK||!liveScope())return pending();
        const auto& saved=proof.route;
        if(proof.struct_size!=sizeof(proof)||proof.struct_version!=EC_ENCOUNTER_ITEMS_VERSION||proof.reserved||
           saved.struct_size!=sizeof(saved)||saved.struct_version!=EC_ENCOUNTER_ITEMS_VERSION||saved.flags!=route.flags||
           !same(saved.player_id,route.player_id)||!same(saved.world_instance,route.world_instance)||
           !same(saved.round_id,route.round_id)||!same(saved.plan_id,route.plan_id)||!same(saved.approval_id,route.approval_id)||
           !same(saved.preparation_id,route.preparation_id)||!same(saved.core_receipt,route.core_receipt)||
           saved.original_id!=route.original_id||saved.expected_attempt!=1||saved.template_revision!=route.template_revision||
           saved.count!=route.count||std::memcmp(saved.template_key,route.template_key,sizeof(saved.template_key))||
           std::memcmp(saved.item_key,route.item_key,sizeof(saved.item_key))||proof.slot>35||origin.locked_at_unix_ms<=0||
           proof.reviewed_at_unix_ms<static_cast<uint64_t>(origin.locked_at_unix_ms)||proof.reviewed_at_unix_ms>INT64_MAX)
            return pending();
        scope.action=EE_ITEM_LINK;scope.expected_order=origin.order_key;
        scope.observed_at_unix_ms=static_cast<int64_t>(proof.reviewed_at_unix_ms);
        own.delivery_id=route.original_id;own.attempt=saved.expected_attempt;own.slot=proof.slot;
        std::memcpy(own.before_hash,proof.before_hash,sizeof(own.before_hash));
        std::memcpy(own.after_hash,proof.after_hash,sizeof(own.after_hash));
        std::memcpy(own.proof_digest,proof.proof_digest,sizeof(own.proof_digest));
        EeNativeItemPayout linked{sizeof(linked),EE_NATIVE_VERSION};
        if(enc->dispatch(&own,&linked)!=EC_OK||!exact(linked)||linked.state!=EE_PAYOUT_POSTED||
           linked.delivery_id!=route.original_id||!same(linked.core_receipt,route.core_receipt))return pending();
        return {PayoutState::Posted,walletVerified};
    } catch(...) {return pending();}
}
bool EncountersValidation::requestConsoleRecovery(std::string_view confirmedRound) {
    auto& self=*impl_;
    if(!self.host.onBoundThread()||!self.recoverySettings||self.reserveTicket||self.recoveryTicket||
       (self.run&&!self.run->closed)||confirmedRound.size()!=40||!confirmedRound.ends_with(" confirm"))return false;
    const auto& settings=*self.recoverySettings;
    if(!same(settings.round,id(confirmedRound.substr(0,32))))return false;
    auto level=ll::service::getLevel();
    if(!level)return false;
    const auto path=storageBinding(settings,level->getLevelStorage().getFullPath().value);
    uint64_t generation{},scope{};
    const auto* scoped=scopedService(self.host,scope);
    if(!path||!scoped||!service(self.host,generation))return false;
    const EeNativeCloseUnmonitored close{selectedRound(settings,*path,unixMs()),
        {settings.round.low|0xffffu,settings.round.high}};
    uint64_t ticket{};
    if(scoped->close_unmonitored(&close,&ticket)!=EC_PENDING||!ticket)return false;
    self.recoveryTicket=ticket;self.recoveryIngress=generation;self.recoveryScope=scope;
    self.recoveryAt=Clock::now();self.recoveryRequested=true;
    return true;
}
void EncountersValidation::pollConsoleRecovery() noexcept {
    auto& self=*impl_;
    if(!self.host.onBoundThread()||!self.recoveryTicket)return;
    try {
        uint64_t generation{},scope{};
        const auto* api=service(self.host,generation);
        if(!api||generation!=self.recoveryIngress||!scopedService(self.host,scope)||scope!=self.recoveryScope)
            throw std::runtime_error("Isolated closure service changed");
        EcStatus result=EC_INTERNAL_ERROR;
        const auto status=api->poll(self.recoveryTicket,&result);
        if(status==EC_PENDING&&Clock::now()-self.recoveryAt<=workDeadline)return;
        self.recoveryTicket=0;
        if(status==EC_OK&&result==EC_OK) {
            self.log(EM_LOG_INFO,"Isolated unmonitored encounter closed; no entity or reward was changed");
            return;
        }
    } catch(...) {self.recoveryTicket=0;}
    try {self.log(EM_LOG_WARNING,"Isolated unmonitored closure not confirmed; inspect the exact round");}
    catch(...) {}
}
namespace {
std::string auditTime(int64_t milliseconds) {
    using namespace std::chrono;
    const sys_time<std::chrono::milliseconds> instant{std::chrono::milliseconds{milliseconds}};
    const auto local=instant+hours{8};
    const auto day=floor<days>(local);
    const year_month_day date{day};
    const hh_mm_ss tod{local-day};
    const auto pad=[](int64_t value,std::size_t size){
        auto text=std::to_string(value);
        if(text.size()<size)text.insert(0,size-text.size(),'0');
        return text;
    };
    return pad(static_cast<int>(date.year()),4)+"-"+pad(static_cast<unsigned>(date.month()),2)+"-"+
           pad(static_cast<unsigned>(date.day()),2)+" "+pad(tod.hours().count(),2)+":"+
           pad(tod.minutes().count(),2)+":"+pad(tod.seconds().count(),2)+"."+pad(tod.subseconds().count(),3);
}
}
std::string EncountersValidation::consoleAudit(std::string_view roundKey) const {
    auto& host=impl_->host;
    if(!host.onBoundThread())return {};
    uint64_t generation{};
    const auto* api=operatorService(host,generation);
    if(!api)return {};
    const auto round=id(roundKey);
    const EeNativeAuditRequest query{sizeof(EeNativeAuditRequest),EE_NATIVE_VERSION,round};
    EeNativeAudit report{sizeof(EeNativeAudit),EE_NATIVE_VERSION,0,0,0,0,0,0,{}};
    const auto status=api->audit(&query,&report);
    if(status==EC_NOT_FOUND)return "未找到该回合的持久记录。不能据此断定引擎没有生成实体。";
    if(status!=EC_OK||report.struct_size!=sizeof(report)||report.struct_version!=EE_NATIVE_VERSION||
       !report.entity_type_length||report.entity_type_length>sizeof(report.entity_type)||report.template_revision<=0)
        return {};
    const char* state=nullptr;
    switch(report.state){
    case EE_AUDIT_RESERVED_UNBOUND:state="已消耗一次性预留，尚无实体绑定记录；引擎结果未知";break;
    case EE_AUDIT_ACTIVE:state="已登记实例，未记录终态；不代表该实体当前在线";break;
    case EE_AUDIT_KILLED:state="已记录核验击杀终态；不代表奖励已发放";break;
    case EE_AUDIT_ABORTED:state="已记录监测中止；不代表实体已消失";break;
    case EE_AUDIT_OPERATOR_ABORTED:state="已持久化控制台停止监测；实体未因本指令修改";break;
    case EE_AUDIT_OPERATOR_CLOSED_UNMONITORED:state="已封存失去监测的原回合；未推断击杀、未修改实体或发奖";break;
    default:return {};
    }
    std::string out="回合 "+std::string(roundKey)+"："+state+" ｜ 模板版本 "+std::to_string(report.template_revision)+
                    " ｜ 实体 "+std::string(report.entity_type,report.entity_type_length);
    // Show exact persisted timestamps, localized to the server policy.
    out+=" ｜ 北京时间";
    if(report.reserved_at_unix_ms)out+=" ｜ 预留 "+auditTime(report.reserved_at_unix_ms);
    if(report.started_at_unix_ms)out+=" ｜ 登记 "+auditTime(report.started_at_unix_ms);
    if(report.ended_at_unix_ms)out+=" ｜ 终态 "+auditTime(report.ended_at_unix_ms);
    uint64_t healthGeneration{};
    if(const auto* configured=healthService(host,healthGeneration)) {
        EeNativeHealthAudit hp{sizeof(hp),EE_NATIVE_VERSION};
        const auto observed=configured->audit(&query,&hp);
        if(observed==EC_OK&&hp.struct_size==sizeof(hp)&&hp.struct_version==EE_NATIVE_VERSION&&
           hp.requested_current>0&&hp.requested_maximum>=hp.requested_current&&
           (!hp.verified_at_unix_ms||hp.verified_at_unix_ms==report.started_at_unix_ms)) {
            out+=hp.verified_at_unix_ms?" ｜ 登记时已核验生命 ":" ｜ 配置计划生命 ";
            out+=std::to_string(hp.requested_current)+"/"+std::to_string(hp.requested_maximum);
            if(hp.verified_at_unix_ms)out+="（引擎读回已持久化，非实时）";
            else out+="（实际值未核验）";
        } else if(observed!=EC_NOT_FOUND)out+=" ｜ 生成生命计划状态暂不可核验";
    }
    uint64_t shapeGeneration{};
    if(const auto* nativeShape=shapeService(host,shapeGeneration)) {
        EeNativeShapeAudit shape{sizeof(shape),EE_NATIVE_VERSION};
        const auto observed=nativeShape->audit(&query,&shape);
        if(observed==EC_OK&&shape.struct_size==sizeof(shape)&&shape.struct_version==EE_NATIVE_VERSION&&
           shape.requested_width>=1&&shape.requested_width<=256&&shape.requested_height>=1&&shape.requested_height<=256&&
           (!shape.verified_at_unix_ms||shape.verified_at_unix_ms==report.started_at_unix_ms)) {
            out+=shape.verified_at_unix_ms?" ｜ 登记时已核验碰撞宽×高 ":" ｜ 配置计划碰撞宽×高 ";
            out+=std::to_string(shape.requested_width)+"/16 × "+std::to_string(shape.requested_height)+"/16 格";
            if(!shape.verified_at_unix_ms)out+="（实际值未核验）";
        } else if(observed!=EC_NOT_FOUND)out+=" ｜ 碰撞尺寸计划状态暂不可核验";
    }
    return out;
}
} // namespace eternal::adapter
