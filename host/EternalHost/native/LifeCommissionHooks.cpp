#include "LifeCommissionHooks.hpp"
#include "EternalSDK/Content/commissions_abi.h"
#include "ll/api/event/EventBus.h"
#include "ll/api/event/entity/MobDieEvent.h"
#include "ll/api/service/Bedrock.h"
#include "mc/deps/core/file/PathBuffer.h"
#include "mc/world/actor/Mob.h"
#include "mc/world/actor/player/Player.h"
#include "mc/world/level/Level.h"
#include "mc/world/level/dimension/DimensionType.h"
#include "mc/world/level/storage/LevelStorage.h"
#include <nlohmann/json.hpp>
#include <array>
#include <atomic>
#include <charconv>
#include <chrono>
#include <fstream>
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
} // namespace

struct LifeCommissionHooks::Impl {
    eternal::host::Host& host;
    eternal::host::LogSink log;
    LiveActor liveActor;
    ll::event::ListenerPtr deaths;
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
            damage.mCause.get()!=SharedTypes::Legacy::ActorDamageCause::EntityAttack ||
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
        if (!api) { candidates.clear(); return; }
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
        if (now-lastFlush>=std::chrono::minutes(1)) {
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
            try {impl_->log(EM_LOG_INFO,"Life commission observer active for one isolated save");}
            catch (...) {}
        } else impl_->warning("Life hostile defeat observer unavailable");
    } catch (...) {impl_->warning("Life hostile defeat observer unavailable");}
}
void LifeCommissionHooks::onTick(Level& level) noexcept {
    if (!impl_->active.load(std::memory_order_acquire) || !impl_->host.onBoundThread()) return;
    try {
        if (impl_->candidates.empty() && Steady::now()-impl_->lastFlush<std::chrono::minutes(1)) return;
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
void LifeCommissionHooks::flush() noexcept {
    if (!impl_->active.load(std::memory_order_acquire) || !impl_->host.onBoundThread()) return;
    try {
        auto dispatch=impl_->host.guardTrustedDispatch();
        if (!dispatch) return;
        if (const auto* api=ingress(impl_->host);api && api->flush()!=EC_OK)
            impl_->warning("Life verified defeats not saved; batch retained");
    } catch (...) {impl_->warning("Life verified defeat flush interrupted");}
}
void LifeCommissionHooks::disable() noexcept {
    flush();
    // LL can start Disable before the game thread exits. Do not touch its
    // queue or remove a listener concurrently. The weak callback becomes inert.
    impl_->active.store(false,std::memory_order_release);
}
} // namespace eternal::adapter
