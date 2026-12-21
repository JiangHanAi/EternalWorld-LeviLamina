#include "EternalSDK/Core/Phase2Client.hpp"
#include "EternalSDK/Encounters/native_encounters_abi.h"
#include "domain/Encounters.hpp"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <limits>
#include <iterator>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <thread>
#include <vector>

namespace {
using namespace eternal::sdk;
using namespace eternal::encounters;
using Json=nlohmann::json;
using I=std::int64_t;
constexpr uint64_t caps=EC_MODULE_CAP_PLAYER_READ;
const EmDependency dependencies[]{
    {sizeof(EmDependency),EM_STRUCT_VERSION,view("core"),{0,1,0,0},caps,0,0},
};
const EmModuleDescriptor descriptor{
    sizeof(EmModuleDescriptor),EM_STRUCT_VERSION,view("encounters"),view("EternalEncounters"),{0,1,0,0},
    EM_ABI_MAJOR,EM_ABI_MINOR,EM_HOST_LOGGING|EM_HOST_SERVICES,0,0,dependencies,1,0,{0,0},
};

std::string hex128(EcId128 id) {
    constexpr char digits[]="0123456789abcdef";
    std::string s(32,'0');
    for(int i=0;i<16;++i){s[i]=digits[(id.high>>((15-i)*4))&15];s[i+16]=digits[(id.low>>((15-i)*4))&15];}
    return s;
}
bool zero(EcId128 id) {return !id.high&&!id.low;}
bool validText(EcUtf8View v) {return v.data&&v.length&&v.length<=64&&!v.reserved;}
template<class T> bool valid(const T* input) {
    return input&&input->struct_size==sizeof(T)&&input->struct_version==EE_NATIVE_VERSION;
}
EcStatus ec(Result status) {
    switch(status) {
    case Result::Ok: return EC_OK;
    case Result::Invalid: return EC_INVALID_ARGUMENT;
    case Result::Denied: return EC_DENIED;
    case Result::Conflict: return EC_CONFLICT;
    case Result::NotFound: return EC_NOT_FOUND;
    case Result::Limit: return EC_LIMIT_EXCEEDED;
    default: return EC_STORAGE_FAILURE;
    }
}

class Inbox final {
    using Work=std::function<EcStatus()>;
    std::mutex mutex;
    std::condition_variable wake;
    std::deque<std::pair<uint64_t,Work>> waiting;
    // Single worker completes in ticket order. Keep the latest 512 results.
    std::array<EcStatus,512> done{};
    uint64_t serial{},lastFinished{};
    bool stopping{};
    std::thread thread;

    void run() {
        for (;;) {
            std::pair<uint64_t,Work> job;
            {
                std::unique_lock lock(mutex);
                wake.wait(lock,[&]{return stopping||!waiting.empty();});
                if (waiting.empty()&&stopping) return;
                job=std::move(waiting.front()); waiting.pop_front();
            }
            EcStatus result=EC_INTERNAL_ERROR;
            try {result=job.second();} catch (...) {}
            std::lock_guard lock(mutex);
            done[job.first%done.size()]=result;lastFinished=job.first;
        }
    }
public:
    Inbox():thread([this]{run();}){}
    ~Inbox() {
        {std::lock_guard lock(mutex);stopping=true;}
        wake.notify_one();
        thread.join();
    }
    EcStatus post(Work job,uint64_t* callerTicket) {
        std::lock_guard lock(mutex);
        if (stopping) return EC_NOT_READY;
        if (waiting.size()>=64||serial==UINT64_MAX) return EC_LIMIT_EXCEEDED;
        waiting.emplace_back(serial+1,std::move(job));*callerTicket=++serial;wake.notify_one();
        return EC_PENDING;
    }
    EcStatus poll(uint64_t work,EcStatus* result) {
        std::lock_guard lock(mutex);
        if (!work||work>serial) return EC_NOT_FOUND;
        if (work>lastFinished) return EC_PENDING;
        if (lastFinished-work>=done.size()) return EC_NOT_FOUND;
        *result=done[work%done.size()];return EC_OK;
    }
};

EmHostContext host{};
Phase2Client client;
std::unique_ptr<Encounters> repository;
std::unique_ptr<Inbox> inbox;
bool loaded{},enabled{};
thread_local const char thisThread{};
std::atomic<const void*> nativeOwner{};
EcStatus owner() {
    const auto* reported=nativeOwner.load(std::memory_order_acquire);
    if (!reported)return EC_NOT_READY;
    return reported==&thisThread?EC_OK:EC_WRONG_THREAD;
}

I number(const Json& j,const char* key) {
    const auto& value=j.at(key);
    if (!value.is_number_integer() || (value.is_number_unsigned()&&value.get<uint64_t>()>INT64_MAX))
        throw std::invalid_argument("Boss policy expected a bounded integer");
    return value.get<I>();
}
std::vector<Template> configuration(const std::filesystem::path& file) {
    if (!std::filesystem::exists(file)) return {};
    if (!std::filesystem::is_regular_file(file)||std::filesystem::file_size(file)>131072)
        throw std::invalid_argument("Invalid boss policy file");
    std::ifstream stream(file,std::ios::binary);
    if (!stream) throw std::invalid_argument("Cannot read boss policy");
    // Bounded read remains bounded if the operator changes the file while it is open.
    std::string bytes(131073,'\0');
    stream.read(bytes.data(),static_cast<std::streamsize>(bytes.size()));
    if (stream.bad() || stream.gcount()>=static_cast<std::streamsize>(bytes.size()))
        throw std::invalid_argument("Boss policy file too large");
    bytes.resize(static_cast<size_t>(stream.gcount()));
    const auto document=Json::parse(bytes);
    if (!document.is_object()||document.size()!=2||number(document,"schema")!=1)
        throw std::invalid_argument("Unsupported boss policy version");
    const auto& list=document.at("templates");
    if (!list.is_array()||list.size()>128) throw std::invalid_argument("Invalid boss template list");
    std::vector<Template> out;
    for(const auto& entry:list) {
        if(!entry.is_object()||entry.size()!=10)throw std::invalid_argument("Invalid boss template fields");
        const auto mode=entry.at("mode").get<std::string>();
        const auto& rewards=entry.at("reward");
        if(!rewards.is_object()||rewards.size()!=4||(mode!="final_hit"&&mode!="damage_share"))
            throw std::invalid_argument("Invalid boss reward policy");
        out.push_back({entry.at("key").get<std::string>(),number(entry,"revision"),
            entry.at("entityType").get<std::string>(),mode=="final_hit"?Mode::FinalHit:Mode::DamageShare,
            number(entry,"minDamageMilli"),number(entry,"minSharePermille"),number(entry,"cooldownMs"),
            number(entry,"claimWindowMs"),number(entry,"maxClaims"),
            {number(rewards,"coinMinor"),number(rewards,"reputation"),rewards.at("itemKey").get<std::string>(),
             number(rewards,"itemCount")}});
    }
    return out;
}

enum class SpawnWork { Existing, Reserve, Bind };
template<SpawnWork operation>
EcStatus EC_CALL queueSpawn(const EeNativeSpawn* input,uint64_t* ticket) noexcept {
    if (const auto access=owner();access!=EC_OK)return access;
    if (!ticket||!valid(input)||input->reserved||!validText(input->template_key)||!validText(input->entity_type))
        return EC_INVALID_ARGUMENT;
    *ticket=0;
    try {
        const auto& in=*input;
        return inbox->post([db=repository.get(),round=hex128(in.round_key),entity=hex128(in.spawn_key),
             key=std::string(in.template_key.data,in.template_key.length),
             type=std::string(in.entity_type.data,in.entity_type.length),
             rev=in.template_revision,stamp=in.observed_at_unix_ms]{
             const Spawn fact{round,entity,key,type,rev,stamp};
             if constexpr(operation==SpawnWork::Reserve)return ec(db->reserveIsolatedSpawn(fact));
             else return ec(db->spawn(fact,operation==SpawnWork::Bind));
        },ticket);
    } catch (...) {return EC_INTERNAL_ERROR;}
}
struct OwnedHit {std::string key,player; I stamp,damage; DamageSource source;};
EcStatus EC_CALL queueHits(const EeNativeHitBatch* input,uint64_t* ticket) noexcept {
    if (const auto access=owner();access!=EC_OK)return access;
    if (!ticket||!valid(input)||input->reserved||!input->hits||!input->hit_count||
        input->hit_count>EE_NATIVE_MAX_HITS)return EC_INVALID_ARGUMENT;
    *ticket=0;
    try {
        const auto& in=*input;
        std::vector<OwnedHit> owned;owned.reserve(in.hit_count);
        for(uint32_t i=0;i<in.hit_count;++i) {
            const auto& hit=in.hits[i];
            if (hit.reserved||(hit.source!=EE_NATIVE_DIRECT&&hit.source!=EE_NATIVE_OWNED_PROJECTILE))
                return EC_INVALID_ARGUMENT;
            owned.push_back({hex128(hit.event_key),hex128(hit.player),hit.observed_at_unix_ms,
                hit.damage_milli,static_cast<DamageSource>(hit.source)});
        }
        return inbox->post([db=repository.get(),round=hex128(in.round_key),owned=std::move(owned)]{
            std::vector<Hit> hits;hits.reserve(owned.size());
            for(const auto& hit:owned)hits.push_back({hit.key,hit.player,hit.stamp,hit.damage,hit.source});
            return ec(db->hits(round,hits));
        },ticket);
    } catch (...) {return EC_INTERNAL_ERROR;}
}
EcStatus EC_CALL queueFinish(const EeNativeTerminal* input,uint64_t* ticket) noexcept {
    if (const auto access=owner();access!=EC_OK)return access;
    if (!ticket||!valid(input)||input->reserved||
        (input->state!=EE_NATIVE_KILLED&&input->state!=EE_NATIVE_ABORTED))return EC_INVALID_ARGUMENT;
    *ticket=0;
    try {
        const auto& in=*input;
        return inbox->post([db=repository.get(),round=hex128(in.round_key),event=hex128(in.event_key),
            fatal=zero(in.fatal_hit)?std::string{}:hex128(in.fatal_hit),stamp=in.observed_at_unix_ms,
            state=static_cast<TerminalState>(in.state)]{return ec(db->finish(round,{event,fatal,stamp,state}));},ticket);
    } catch (...) {return EC_INTERNAL_ERROR;}
}
EcStatus EC_CALL poll(uint64_t ticket,EcStatus* result) noexcept {
    if (const auto access=owner();access!=EC_OK)return access;
    if (!result)return EC_INVALID_ARGUMENT;
    try {return inbox->poll(ticket,result);} catch (...) {return EC_INTERNAL_ERROR;}
}
const EeNativeApi native{sizeof(EeNativeApi),EE_NATIVE_VERSION,EE_NATIVE_MAJOR,EE_NATIVE_MINOR,
                         queueSpawn<SpawnWork::Existing>,queueHits,queueFinish,poll};
const EeNativeIsolatedSpawnApi isolatedSpawn{sizeof(EeNativeIsolatedSpawnApi),EE_NATIVE_VERSION,EE_NATIVE_MAJOR,EE_NATIVE_MINOR,
                                            queueSpawn<SpawnWork::Reserve>,queueSpawn<SpawnWork::Bind>};
enum class ScopedWork { Existing, Bind, Close };
template<ScopedWork op>
EcStatus enqueueScoped(const EeNativeScopedRound* input,EcId128 terminalKey,uint64_t* ticket) noexcept {
    if(const auto access=owner();access!=EC_OK)return access;
    if(!ticket||!input||!valid(&input->instance)||input->instance.reserved||
       !validText(input->instance.template_key)||!validText(input->instance.entity_type)||
       zero(input->world_instance)||!input->canonical_storage.data||!input->canonical_storage.length||
       input->canonical_storage.length>4096||input->canonical_storage.reserved||
       (op==ScopedWork::Close&&zero(terminalKey)))return EC_INVALID_ARGUMENT;
    *ticket=0;
    try {
        const auto& round=input->instance;
        return inbox->post([db=repository.get(),rk=hex128(round.round_key),sk=hex128(round.spawn_key),
            key=std::string(round.template_key.data,round.template_key.length),
            type=std::string(round.entity_type.data,round.entity_type.length),
            revision=round.template_revision,stamp=round.observed_at_unix_ms,
            world=hex128(input->world_instance),storage=std::string(input->canonical_storage.data,input->canonical_storage.length),
            terminal=hex128(terminalKey)]{
            const SaveBinding scope{world,storage};
            const Spawn original{rk,sk,key,type,revision,stamp};
            if constexpr(op==ScopedWork::Close)return ec(db->closeUnmonitored(original,scope,terminal));
            else return ec(db->spawn(original,op==ScopedWork::Bind,&scope));
        },ticket);
    } catch(...) {return EC_INTERNAL_ERROR;}
}
template<ScopedWork op>
EcStatus EC_CALL queueScopedSpawn(const EeNativeScopedRound* input,uint64_t* ticket) noexcept {
    return enqueueScoped<op>(input,{},ticket);
}
EcStatus EC_CALL queueUnmonitoredClosure(const EeNativeCloseUnmonitored* input,uint64_t* ticket) noexcept {
    return input?enqueueScoped<ScopedWork::Close>(&input->selection,input->terminal_key,ticket):EC_INVALID_ARGUMENT;
}
const EeNativeScopedRoundApi scopedRound{sizeof(EeNativeScopedRoundApi),EE_NATIVE_VERSION,EE_NATIVE_MAJOR,EE_NATIVE_MINOR,
    queueScopedSpawn<ScopedWork::Existing>,queueScopedSpawn<ScopedWork::Bind>,queueUnmonitoredClosure};
template<bool binding>
EcStatus enqueueHealthSpawn(const EeNativeHealthSpawn* input,std::optional<SpawnShapePlan> shape,
                            uint64_t* ticket) noexcept {
    if(const auto access=owner();access!=EC_OK)return access;
    if(!input||!ticket||!valid(&input->scoped.instance)||input->scoped.instance.reserved||
       !validText(input->scoped.instance.template_key)||!validText(input->scoped.instance.entity_type)||
       zero(input->scoped.world_instance)||!input->scoped.canonical_storage.data||
       !input->scoped.canonical_storage.length||input->scoped.canonical_storage.length>4096||
       input->scoped.canonical_storage.reserved||input->current_hp<=0||input->maximum_hp<input->current_hp||
       input->maximum_hp>16777216||
       (shape&&(shape->widthSixteenths<1||shape->widthSixteenths>256||
                shape->heightSixteenths<1||shape->heightSixteenths>256))||
       (binding?(!input->actor_unique_id||!input->actor_runtime_id):(input->actor_unique_id||input->actor_runtime_id)))
        return EC_INVALID_ARGUMENT;
    *ticket=0;
    try {
        const auto& s=input->scoped;
        const auto& round=s.instance;
        return inbox->post([db=repository.get(),rk=hex128(round.round_key),sk=hex128(round.spawn_key),
            key=std::string(round.template_key.data,round.template_key.length),
            type=std::string(round.entity_type.data,round.entity_type.length),
            revision=round.template_revision,stamp=round.observed_at_unix_ms,world=hex128(s.world_instance),
            path=std::string(s.canonical_storage.data,s.canonical_storage.length),
            hp=SpawnHealthPlan{input->current_hp,input->maximum_hp},entity=input->actor_unique_id,shape,
            runtime=hex128({input->actor_runtime_id,0}).substr(16)] {
            const SaveBinding scope{world,path};
            const Spawn original{rk,sk,key,type,revision,stamp};
            if constexpr(binding) {
                const SpawnHealthProof proof{hp,entity,runtime};
                return ec(db->spawn(original,true,&scope,&proof,shape?&*shape:nullptr));
            } else return ec(db->reserveIsolatedSpawn(original,&scope,&hp,shape?&*shape:nullptr));
        },ticket);
    } catch(...) {return EC_INTERNAL_ERROR;}
}
template<bool binding>
EcStatus EC_CALL queueHealthSpawn(const EeNativeHealthSpawn* input,uint64_t* ticket) noexcept {
    return enqueueHealthSpawn<binding>(input,std::nullopt,ticket);
}
template<bool binding>
EcStatus EC_CALL queueShapeSpawn(const EeNativeShapeSpawn* input,uint64_t* ticket) noexcept {
    if(!input)return EC_INVALID_ARGUMENT;
    return enqueueHealthSpawn<binding>(&input->health,SpawnShapePlan{input->width_sixteenths,input->height_sixteenths},ticket);
}
EcStatus EC_CALL readHealthAudit(const EeNativeAuditRequest* request,EeNativeHealthAudit* out) noexcept {
    if(const auto access=owner();access!=EC_OK)return access;
    if(!valid(request)||!valid(out)||zero(request->round_key))return EC_INVALID_ARGUMENT;
    try {
        const auto result=repository->auditSpawnHealth(hex128(request->round_key));
        if(result.status!=Result::Ok)return ec(result.status);
        *out={sizeof(*out),EE_NATIVE_VERSION,result.requested.initial,result.requested.maximum,result.verifiedAt};
        return EC_OK;
    } catch(...) {return EC_INTERNAL_ERROR;}
}
const EeNativeSpawnHealthApi spawnHealthApi{sizeof(EeNativeSpawnHealthApi),EE_NATIVE_VERSION,EE_NATIVE_MAJOR,
    EE_NATIVE_MINOR,queueHealthSpawn<false>,queueHealthSpawn<true>,readHealthAudit};
EcStatus EC_CALL readShapeAudit(const EeNativeAuditRequest* request,EeNativeShapeAudit* out) noexcept {
    if(const auto access=owner();access!=EC_OK)return access;
    if(!valid(request)||!valid(out)||zero(request->round_key))return EC_INVALID_ARGUMENT;
    try {
        const auto result=repository->auditSpawnShape(hex128(request->round_key));
        if(result.status!=Result::Ok)return ec(result.status);
        *out={sizeof(*out),EE_NATIVE_VERSION,result.requested.widthSixteenths,result.requested.heightSixteenths,
            result.verifiedAt};
        return EC_OK;
    } catch(...) {return EC_INTERNAL_ERROR;}
}
const EeNativeSpawnShapeApi spawnShapeApi{sizeof(EeNativeSpawnShapeApi),EE_NATIVE_VERSION,EE_NATIVE_MAJOR,
    EE_NATIVE_MINOR,queueShapeSpawn<false>,queueShapeSpawn<true>,readShapeAudit};
EcId128 parseId(std::string_view text) {
    if(text.size()!=32)throw std::invalid_argument("Invalid stored commission ID");
    EcId128 value{};
    for(const auto part:{text.substr(0,16),text.substr(16)}) {
        auto& out=part.data()==text.data()?value.high:value.low;
        const auto parsed=std::from_chars(part.data(),part.data()+part.size(),out,16);
        if(parsed.ec!=std::errc{}||parsed.ptr!=part.data()+part.size())throw std::invalid_argument("Invalid commission ID");
    }
    if(zero(value))throw std::invalid_argument("Empty commission ID");
    return value;
}
Json pinFacts(const ElEncounterCommissionFact& fact) {
    if(!fact.pin_count||fact.pin_count>EL_MAX_ENCOUNTER_COMMISSION_PINS||fact.reserved)
        throw std::invalid_argument("Invalid commission pins");
    Json pins=Json::array();
    for(uint32_t i=0;i<fact.pin_count;++i) {
        const auto& pin=fact.pins[i];
        if(pin.key_length<=11||pin.key_length>sizeof(pin.key)||pin.period<1||pin.period>3||
           pin.version<=0||pin.target<=0||pin.target>1000000||pin.starts_at_unix_ms<=0||
           pin.starts_at_unix_ms>fact.defeat.observed_at_unix_ms||
           pin.ends_at_unix_ms<=fact.defeat.observed_at_unix_ms)throw std::invalid_argument("Invalid commission pin");
        const std::string_view key(pin.key,pin.key_length);
        if(!key.starts_with("commission-")||key.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_-")!=key.npos||
           std::any_of(fact.pins,fact.pins+i,[&](const auto& earlier){
               return std::string_view(earlier.key,earlier.key_length)==key;
           }))throw std::invalid_argument("Invalid or duplicated commission key");
        pins.push_back(Json::array({std::string(key),pin.period,pin.version,pin.target,
                                   pin.starts_at_unix_ms,pin.ends_at_unix_ms}));
    }
    return pins;
}
EcStatus EC_CALL queueCommissionFinish(const EeNativeCommissionTerminal* input,uint64_t* ticket) noexcept {
    if(const auto access=owner();access!=EC_OK)return access;
    if(!input||!ticket||!valid(&input->event)||input->event.reserved||input->event.state!=EE_NATIVE_KILLED||
       zero(input->event.fatal_hit)||input->fact.defeat.struct_size!=sizeof(ElVerifiedHostileDefeat)||
       input->fact.defeat.struct_version!=EL_COMMISSIONS_NATIVE_VERSION||
       zero(input->fact.defeat.player_id)||zero(input->fact.defeat.world_instance)||!input->fact.defeat.victim_id||
       input->fact.defeat.observed_at_unix_ms<=0||
       input->fact.defeat.observed_at_unix_ms>input->event.observed_at_unix_ms)return EC_INVALID_ARGUMENT;
    *ticket=0;
    try {
        const auto& event=input->event;
        const auto& kill=input->fact.defeat;
        CommissionHandoff handoff{hex128(kill.world_instance),hex128({kill.victim_id,0}).substr(16),hex128(kill.player_id),
            pinFacts(input->fact).dump(),kill.observed_at_unix_ms};
        return inbox->post([db=repository.get(),round=hex128(event.round_key),key=hex128(event.event_key),
                            fatal=hex128(event.fatal_hit),at=event.observed_at_unix_ms,handoff=std::move(handoff)]{
            return ec(db->finish(round,{key,fatal,at,TerminalState::Killed},{},&handoff));
        },ticket);
    } catch(const std::invalid_argument&) {return EC_INVALID_ARGUMENT;}
    catch(...) {return EC_INTERNAL_ERROR;}
}
EcStatus EC_CALL readCommissionProof(const EeNativeCommissionLookup* input,ElEncounterCommissionFact* result) noexcept {
    if(const auto access=owner();access!=EC_OK)return access;
    if(!valid(input)||!result||zero(input->world_instance)||!input->canonical_storage.data||
       !input->canonical_storage.length||input->canonical_storage.length>4096||input->canonical_storage.reserved)
        return EC_INVALID_ARGUMENT;
    try {
        CommissionHandoff stored;
        const auto world=hex128(input->world_instance);
        const auto read=repository->readCommissionHandoff(hex128(input->round_key),
            {world,{input->canonical_storage.data,input->canonical_storage.length}},stored);
        if(read!=Result::Ok)return ec(read);
        const auto pins=Json::parse(stored.pins);
        if(!pins.is_array()||pins.empty()||pins.size()>EL_MAX_ENCOUNTER_COMMISSION_PINS)return EC_STORAGE_FAILURE;
        ElEncounterCommissionFact snapshot{};
        const auto victim=parseId("0000000000000000"+stored.victim);
        snapshot.defeat={sizeof(ElVerifiedHostileDefeat),EL_COMMISSIONS_NATIVE_VERSION,input->world_instance,
                         parseId(stored.killer),victim.low,stored.defeatedAt};
        for(const auto& pin:pins) {
            if(!pin.is_array()||pin.size()!=6)return EC_STORAGE_FAILURE;
            auto& dst=snapshot.pins[snapshot.pin_count++];
            const auto key=pin.at(0).get<std::string>();
            if(key.empty()||key.size()>sizeof(dst.key))return EC_STORAGE_FAILURE;
            for(std::size_t i=1;i<pin.size();++i)
                if(!pin.at(i).is_number_integer()||(pin.at(i).is_number_unsigned()&&pin.at(i).get<uint64_t>()>INT64_MAX))
                    return EC_STORAGE_FAILURE;
            const auto period=pin.at(1).get<I>();
            if(period<1||period>3)return EC_STORAGE_FAILURE;
            dst.key_length=static_cast<uint32_t>(key.size());dst.period=static_cast<uint32_t>(period);
            dst.version=pin.at(2).get<I>();dst.target=pin.at(3).get<I>();
            dst.starts_at_unix_ms=pin.at(4).get<I>();dst.ends_at_unix_ms=pin.at(5).get<I>();
            std::memcpy(dst.key,key.data(),key.size());
        }
        if(pinFacts(snapshot)!=pins)return EC_STORAGE_FAILURE;
        *result=snapshot;
        return EC_OK;
    } catch(...) {return EC_STORAGE_FAILURE;}
}
const EeNativeCommissionApi commissionProof{sizeof(EeNativeCommissionApi),EE_NATIVE_VERSION,EE_NATIVE_MAJOR,EE_NATIVE_MINOR,
    queueCommissionFinish,readCommissionProof};
static_assert(static_cast<uint32_t>(PreparationState::Unposted)==EE_PAYOUT_UNPOSTED &&
              static_cast<uint32_t>(PreparationState::Locked)==EE_PAYOUT_LOCKED &&
              static_cast<uint32_t>(PreparationState::Posted)==EE_PAYOUT_POSTED);
EcStatus EC_CALL payoutDispatch(const EeNativePayoutRequest* input,EeNativePayout* output) noexcept {
    if(const auto access=owner();access!=EC_OK)return access;
    if(!valid(input)||!valid(output)||input->reserved||zero(input->claimant)||zero(input->round_key)||
       zero(input->world_instance)||zero(input->claim_ref)||!input->canonical_storage.data||
       !input->canonical_storage.length||input->canonical_storage.length>4096||input->canonical_storage.reserved)
        return EC_INVALID_ARGUMENT;
    if(input->action<EE_PAYOUT_INSPECT||input->action>EE_PAYOUT_LINK||
       (input->action==EE_PAYOUT_INSPECT&&(!zero(input->expected_order)||input->observed_at_unix_ms))||
       (input->action!=EE_PAYOUT_INSPECT&&(zero(input->expected_order)||input->observed_at_unix_ms<=0))||
       (input->action!=EE_PAYOUT_LINK&&(!zero(input->core_order)||!zero(input->core_receipt)||input->coin_minor||
        input->reputation))||
       (input->action==EE_PAYOUT_LINK&&(zero(input->core_order)||zero(input->core_receipt)||input->coin_minor<0||
        input->reputation<0||(!input->coin_minor&&!input->reputation))))return EC_INVALID_ARGUMENT;
    try {
        const auto player=hex128(input->claimant),ref=hex128(input->claim_ref),round=hex128(input->round_key);
        const auto world=hex128(input->world_instance);
        const RewardDispatchSelection selection{player,ref,round,
            {world,{input->canonical_storage.data,input->canonical_storage.length}}};
        RewardDispatch fact;
        if(input->action==EE_PAYOUT_INSPECT)fact=repository->inspectDispatch(selection);
        else if(input->action==EE_PAYOUT_LOCK)
            fact=repository->lockDispatch(selection,hex128(input->expected_order),input->observed_at_unix_ms);
        else fact=repository->linkDispatch(selection,hex128(input->expected_order),
            {hex128(input->core_order),hex128(input->core_receipt),input->observed_at_unix_ms,input->coin_minor,input->reputation});
        if(fact.status!=Result::Ok)return ec(fact.status);
        if(fact.templateKey.empty()||fact.templateKey.size()>sizeof(output->template_key))return EC_STORAGE_FAILURE;
        *output={sizeof(*output),EE_NATIVE_VERSION,static_cast<uint32_t>(fact.state),
            static_cast<uint32_t>(fact.templateKey.size()),parseId(fact.planKey),parseId(fact.orderKey),{},{},
            fact.revision,fact.coinMinor,fact.reputation,fact.lockedAt,fact.receipt.postedAt,{}};
        output->requires_item=fact.requiresItem?1u:0u;
        if(fact.state==PreparationState::Posted) {
            output->core_order=parseId(fact.receipt.orderKey);
            output->core_receipt=parseId(fact.receipt.receiptKey);
        }
        std::memcpy(output->template_key,fact.templateKey.data(),fact.templateKey.size());
        return EC_OK;
    } catch(...) {return EC_STORAGE_FAILURE;}
}
const EeNativePayoutApi payoutApi{sizeof(EeNativePayoutApi),EE_NATIVE_VERSION,EE_NATIVE_MAJOR,EE_NATIVE_MINOR,payoutDispatch};
EcStatus EC_CALL itemDispatch(const EeNativeItemRequest* input,EeNativeItemPayout* output) noexcept {
    if(const auto access=owner();access!=EC_OK)return access;
    if(!input||!valid(&input->scope)||!valid(output)||input->reserved)return EC_INVALID_ARGUMENT;
    const auto& s=input->scope;
    if(s.reserved||zero(s.claimant)||zero(s.round_key)||zero(s.world_instance)||zero(s.claim_ref)||
       !s.canonical_storage.data||!s.canonical_storage.length||s.canonical_storage.length>4096||
       s.canonical_storage.reserved||s.coin_minor||s.reputation||!zero(s.core_order)||!zero(s.core_receipt)||
       s.action<EE_ITEM_INSPECT||s.action>EE_ITEM_LINK||
       (s.action==EE_ITEM_INSPECT?input->delivery_id!=0||!zero(s.expected_order):input->delivery_id<=0||zero(s.expected_order))||
       (s.action==EE_ITEM_LOCK||s.action==EE_ITEM_LINK?s.observed_at_unix_ms<=0:s.observed_at_unix_ms!=0)||
       (s.action==EE_ITEM_LINK?(input->attempt!=1||input->slot>35):(input->attempt||input->slot)))return EC_INVALID_ARGUMENT;
    try {
        const auto player=hex128(s.claimant),ref=hex128(s.claim_ref),round=hex128(s.round_key),world=hex128(s.world_instance);
        const RewardDispatchSelection selection{player,ref,round,{world,{s.canonical_storage.data,s.canonical_storage.length}}};
        RewardItemProof proof;
        if(s.action==EE_ITEM_LINK)proof={input->attempt,input->slot,s.observed_at_unix_ms,
            {input->before_hash,sizeof(input->before_hash)},{input->after_hash,sizeof(input->after_hash)},
            {input->proof_digest,sizeof(input->proof_digest)}};
        const auto out=repository->itemDispatch(selection,hex128(s.expected_order),input->delivery_id,
            s.action==EE_ITEM_LOCK?s.observed_at_unix_ms:0,s.action==EE_ITEM_LINK?&proof:nullptr);
        if(out.status!=Result::Ok)return ec(out.status);
        if(out.templateKey.empty()||out.templateKey.size()>=sizeof(output->template_key)||
           out.itemKey.empty()||out.itemKey.size()>=sizeof(output->item_key))return EC_STORAGE_FAILURE;
        *output={sizeof(*output),EE_NATIVE_VERSION,static_cast<uint32_t>(out.state),out.requiresWallet?1u:0u,
            parseId(out.planKey),parseId(out.orderKey),parseId(out.approvalKey),{},
            out.revision,out.quantity,out.deliveryId,out.lockedAt,{},{}};
        if(!out.coreReceipt.empty())output->core_receipt=parseId(out.coreReceipt);
        std::memcpy(output->template_key,out.templateKey.data(),out.templateKey.size());
        std::memcpy(output->item_key,out.itemKey.data(),out.itemKey.size());
        return EC_OK;
    } catch(...) {return EC_STORAGE_FAILURE;}
}
const EeNativeItemPayoutApi itemPayoutApi{sizeof(EeNativeItemPayoutApi),EE_NATIVE_VERSION,EE_NATIVE_MAJOR,EE_NATIVE_MINOR,itemDispatch};

static_assert(static_cast<uint32_t>(AuditState::ReservedUnbound)==EE_AUDIT_RESERVED_UNBOUND &&
              static_cast<uint32_t>(AuditState::Active)==EE_AUDIT_ACTIVE &&
              static_cast<uint32_t>(AuditState::Killed)==EE_AUDIT_KILLED &&
              static_cast<uint32_t>(AuditState::Aborted)==EE_AUDIT_ABORTED &&
              static_cast<uint32_t>(AuditState::OperatorAborted)==EE_AUDIT_OPERATOR_ABORTED &&
              static_cast<uint32_t>(AuditState::OperatorClosedUnmonitored)==EE_AUDIT_OPERATOR_CLOSED_UNMONITORED);
EcStatus EC_CALL readOperatorAudit(const EeNativeAuditRequest* request,EeNativeAudit* output) noexcept {
    if(const auto access=owner();access!=EC_OK)return access;
    if(!valid(request)||!valid(output)||zero(request->round_key))return EC_INVALID_ARGUMENT;
    *output={sizeof(EeNativeAudit),EE_NATIVE_VERSION,0,0,0,0,0,0,{}};
    try {
        const auto audit=repository->audit(hex128(request->round_key));
        if(audit.status!=Result::Ok)return ec(audit.status);
        if(audit.entityType.empty()||audit.entityType.size()>sizeof(output->entity_type))return EC_STORAGE_FAILURE;
        output->state=static_cast<uint32_t>(audit.state);
        output->entity_type_length=static_cast<uint32_t>(audit.entityType.size());
        std::memcpy(output->entity_type,audit.entityType.data(),audit.entityType.size());
        output->reserved_at_unix_ms=audit.reservedAt;output->started_at_unix_ms=audit.startedAt;
        output->ended_at_unix_ms=audit.endedAt;output->template_revision=audit.revision;
        return EC_OK;
    } catch(...) {return EC_INTERNAL_ERROR;}
}
EcStatus EC_CALL queueOperatorAbort(const EeNativeOperatorAbort* request,uint64_t* ticket) noexcept {
    if(const auto access=owner();access!=EC_OK)return access;
    if(!ticket||!request||!valid(&request->event)||zero(request->expected_spawn_key)||
       request->event.reserved||request->event.state!=EE_NATIVE_ABORTED||!zero(request->event.fatal_hit))
        return EC_INVALID_ARGUMENT;
    *ticket=0;
    try {
        const auto& event=request->event;
        return inbox->post([db=repository.get(),round=hex128(event.round_key),key=hex128(event.event_key),
                            spawn=hex128(request->expected_spawn_key),at=event.observed_at_unix_ms]{
            return ec(db->finish(round,{key,{},at,TerminalState::Aborted},spawn));
        },ticket);
    } catch(...) {return EC_INTERNAL_ERROR;}
}
const EeNativeOperatorApi operatorApi{sizeof(EeNativeOperatorApi),EE_NATIVE_VERSION,EE_NATIVE_MAJOR,
                                       EE_NATIVE_MINOR,readOperatorAudit,queueOperatorAbort};

std::string pad(I n,unsigned width) {
    auto value=std::to_string(n);
    if(value.size()<width)value.insert(0,width-value.size(),'0');
    return value;
}
std::string registeredAt(I unixMs) {
    using namespace std::chrono;
    const sys_seconds instant{seconds{unixMs/1000}+hours{8}};
    const auto day=floor<days>(instant);
    const year_month_day date{day};
    const hh_mm_ss tod{instant-day};
    return std::to_string(static_cast<int>(date.year()))+"-"+pad(static_cast<unsigned>(date.month()),2)+
        "-"+pad(static_cast<unsigned>(date.day()),2)+" "+pad(tod.hours().count(),2)+":"+
        pad(tod.minutes().count(),2)+":"+pad(tod.seconds().count(),2);
}
std::string pendingDescription(const PendingRewards& pending) {
    if(!pending.total)return "首领奖励记录：暂无本人已核验的资格。";
    std::string reply="首领奖励记录 · 本人 "+std::to_string(pending.total)+
        " 笔资格核验通过（北京时间）。";
    for(const auto& row:pending.latest) {
        reply+=" ｜ "+registeredAt(row.queuedAt)+"："+(row.mode==Mode::FinalHit?"末击资格":"伤害贡献资格")+
            "（本人已核验伤害 "+std::to_string(row.damageMilli/1000)+"."+pad(row.damageMilli%1000,3)+
            "，模板版本 "+std::to_string(row.templateRevision)+"）；";
        const auto hasWallet=row.coinMinor||row.reputation;
        const auto hasItems=row.itemCount>0;
        if((hasWallet||hasItems)&&(!hasWallet||row.preparation==PreparationState::Posted)&&
           (!hasItems||row.itemPreparation==PreparationState::Posted))
            reply+="本单全部必要回执已核验；";
        if(row.itemPreparation==PreparationState::Posted)reply+="原物品包裹已核验存盘；";
        else if(row.itemPreparation==PreparationState::Locked)reply+="原物品派发待存盘核验；";
        else if(row.itemPreparation==PreparationState::Unposted)reply+="原物品准备单待交付；";
        else if(row.itemPreparation==PreparationState::Voided)reply+="原物品准备单已撤销；";
        if(row.preparation==PreparationState::Posted)reply+="Core 原账已核验；";
        else if(row.preparation==PreparationState::Locked)reply+="原单已锁定，Core 结果待核验；";
        else if(row.preparation==PreparationState::Voided)reply+="运营批准已撤销，准备单失效，未发放；";
        else if(row.preparation==PreparationState::Unposted)reply+="已保存结算准备单，未入账；";
        else if(row.decision==RewardDecision::Approved&&row.itemPreparation!=PreparationState::Posted)
            reply+="已记录运营批准；";
        else if(row.decision==RewardDecision::Revoked)reply+="运营批准已撤销，未发放；";
        else if(row.confirmedAt)reply+="已确认申请，待运营审阅（"+registeredAt(row.confirmedAt)+"）；";
        else reply+="可确认申请；";
        reply+="记录号 "+row.claimRef+"；计划：";
        std::string amounts;
        const auto append=[&](std::string text){if(!amounts.empty())amounts+="、";amounts+=text;};
        if(row.coinMinor)append("银两 "+std::to_string(row.coinMinor/100)+"."+pad(row.coinMinor%100,2)+" 两");
        if(row.reputation)append("声望 "+std::to_string(row.reputation));
        if(row.itemCount)append("物资 "+std::to_string(row.itemCount)+" 件");
        reply+=amounts;
    }
    if(pending.total>static_cast<I>(pending.latest.size()))
        reply+=" ｜ 仅显示最近 "+std::to_string(pending.latest.size())+" 笔。";
    reply+=" ｜ 如要确认，使用 /ecore native invoke encounters request-reward <记录号> confirm。";
    return reply;
}
EcStatus pendingReply(EcUtf8Buffer& reply,std::string_view text,EcStatus result) {
    if(!reply.data||reply.capacity<text.size()+1)return EC_BUFFER_TOO_SMALL;
    std::memcpy(reply.data,text.data(),text.size());reply.data[text.size()]=0;
    reply.required=static_cast<uint32_t>(text.size()+1);
    return result;
}
EcStatus selfIdentity(const EcPhase2Invocation& input,EcPhase2InvocationGrant& grant) {
    if(input.struct_size!=sizeof(input)||input.struct_version!=EC_PHASE2_STRUCT_VERSION)
        return EC_ABI_MISMATCH;
    EcPhase2InvocationAuthorization ask{};
    ask.invocation=input.invocation;ask.target=input.subject;ask.operation=EC_P2_OP_IDENTITY_READ;
    if(const auto permission=client.authorize(ask,grant);permission!=EC_OK)return permission;
    if(zero(grant.subject)||grant.subject.low!=input.subject.low||grant.subject.high!=input.subject.high)
        return EC_DENIED;
    return EC_OK;
}
EcStatus ownerIdentity(const EcPhase2Invocation& input,EcPhase2IdentitySnapshot& snapshot) {
    EcPhase2InvocationGrant grant{};
    if(const auto status=selfIdentity(input,grant);status!=EC_OK)return status;
    EcPhase2QueryRequest query{};
    query.meta.capability=grant.capability;
    query.target=grant.subject;
    std::array<char,EC_PHASE2_MAX_NAME_UTF8_BYTES+1> discarded{};
    EcUtf8Buffer display{discarded.data(),static_cast<uint32_t>(discarded.size()),0};
    if(const auto status=client.identity(query,snapshot,display);status!=EC_OK)return status;
    constexpr uint32_t flags=EC_P2_IDENTITY_OWNER|EC_P2_IDENTITY_ONLINE;
    if(snapshot.struct_size!=sizeof(snapshot)||snapshot.struct_version!=EC_PHASE2_STRUCT_VERSION||
       snapshot.reserved0||snapshot.reserved1||(snapshot.flags&flags)!=flags||
       snapshot.player_id.low!=grant.subject.low||snapshot.player_id.high!=grant.subject.high||
       !snapshot.session_generation||snapshot.session_generation!=input.session_generation||
       !snapshot.identity_revision||snapshot.identity_revision!=input.identity_revision||
       !snapshot.role_revision||snapshot.role_revision>INT64_MAX||snapshot.role_revision!=input.permission_revision)
        return EC_DENIED;
    return EC_OK;
}
bool opaqueId(std::string_view value) {
    return value.size()==32&&value.find_first_not_of("0123456789abcdef")==value.npos&&
           value!="00000000000000000000000000000000";
}
I currentWall() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
}
std::string reviewDescription(const RewardReview& review) {
    std::string reply="首领奖励计划 "+review.planKey+" ｜ "+review.templateKey+
        " / 版本 "+std::to_string(review.revision)+" ｜ 银两 "+
        std::to_string(review.reward.coinMinor/100)+"."+pad(review.reward.coinMinor%100,2)+
        " 两；声望 "+std::to_string(review.reward.reputation)+"；";
    if(review.reward.itemCount)reply+=review.reward.itemKey+" × "+std::to_string(review.reward.itemCount)+"；";
    else reply+="无物品；";
    if(review.decision==RewardDecision::Approved)reply+="运营批准已记录";
    else if(review.decision==RewardDecision::Revoked)reply+="运营批准已撤销，已存在的准备单一并永久失效";
    else reply+="待运营决定";
    if(review.decidedAt)reply+="（"+registeredAt(review.decidedAt)+" 北京时间）";
    reply+="。运营决定不是付款回执；入账状态以 Core 原单核验为准。";
    return reply;
}
EcStatus EM_CALL onReviewReward(void*,const EcPhase2Invocation* input,EcUtf8Buffer* reply) noexcept {
    try {
        if(!input||!reply||!enabled||!repository)return EC_NOT_READY;
        EcPhase2IdentitySnapshot owner{};
        if(const auto status=ownerIdentity(*input,owner);status!=EC_OK)
            return pendingReply(*reply,"仅当前经 Core 核验的服主可审阅。",status);
        if(!input->arguments.data||input->arguments.length!=32)
            return pendingReply(*reply,"使用 review-reward <玩家主动提供的申请记录号>。",EC_INVALID_ARGUMENT);
        const std::string_view ref(input->arguments.data,input->arguments.length);
        if(!opaqueId(ref))return pendingReply(*reply,"申请记录号无效。",EC_INVALID_ARGUMENT);
        const auto result=repository->reviewReward(hex128(owner.player_id),ref,currentWall());
        if(result.status!=Result::Ok)return pendingReply(*reply,"未找到可审阅的已确认申请，或记录暂不可核验。",ec(result.status));
        return pendingReply(*reply,reviewDescription(result),EC_OK);
    } catch(...) {return EC_INTERNAL_ERROR;}
}
EcStatus EM_CALL onDecideReward(void*,const EcPhase2Invocation* input,EcUtf8Buffer* reply) noexcept {
    try {
        if(!input||!reply||!enabled||!repository)return EC_NOT_READY;
        EcPhase2IdentitySnapshot owner{};
        if(const auto status=ownerIdentity(*input,owner);status!=EC_OK)
            return pendingReply(*reply,"仅当前经 Core 核验的服主可记录决定。",status);
        if(!input->arguments.data||(input->arguments.length!=40&&input->arguments.length!=39))
            return pendingReply(*reply,"使用 reward-decision <审阅计划号> approve|revoke。",EC_INVALID_ARGUMENT);
        const std::string_view args(input->arguments.data,input->arguments.length),plan=args.substr(0,32);
        const auto action=args.substr(32);
        if(!opaqueId(plan)||(action!=" approve"&&action!=" revoke")||zero(input->request_id))
            return pendingReply(*reply,"审阅计划号或决定无效。",EC_INVALID_ARGUMENT);
        const auto decision=action==" approve"?RewardDecision::Approved:RewardDecision::Revoked;
        const auto result=repository->decideReward(hex128(owner.player_id),plan,hex128(input->request_id),decision,
                                                   static_cast<I>(owner.role_revision),currentWall());
        if(result.status!=Result::Ok)return pendingReply(*reply,"决定未记录；请重新审阅原计划和当前状态。",ec(result.status));
        return pendingReply(*reply,reviewDescription(result),EC_OK);
    } catch(...) {return EC_INTERNAL_ERROR;}
}
EcStatus EM_CALL onPending(void*,const EcPhase2Invocation* input,EcUtf8Buffer* reply) noexcept {
    try {
        if(!input||!reply||!enabled||!repository)return EC_NOT_READY;
        EcPhase2InvocationGrant grant{};
        if(const auto status=selfIdentity(*input,grant);status!=EC_OK)return status;
        if(input->arguments.length)
            return pendingReply(*reply,"只可查询本人首领奖励，不接受玩家参数。",EC_INVALID_ARGUMENT);
        const auto result=repository->pending(hex128(grant.subject));
        if(result.status!=Result::Ok)
            return pendingReply(*reply,"首领奖励记录暂不可核验。",ec(result.status));
        return pendingReply(*reply,pendingDescription(result),EC_OK);
    } catch(...) {return EC_INTERNAL_ERROR;}
}
EcStatus EM_CALL onRequestReward(void*,const EcPhase2Invocation* input,EcUtf8Buffer* reply) noexcept {
    try {
        if(!input||!reply||!enabled||!repository)return EC_NOT_READY;
        EcPhase2InvocationGrant grant{};
        if(const auto status=selfIdentity(*input,grant);status!=EC_OK)return status;
        constexpr std::string_view confirmation=" confirm";
        if(!input->arguments.data||input->arguments.length!=32+confirmation.size())
            return pendingReply(*reply,"请使用 request-reward <本人记录号> confirm 明确确认申请。",EC_INVALID_ARGUMENT);
        const std::string_view args(input->arguments.data,input->arguments.length),ref=args.substr(0,32);
        if(args.substr(32)!=confirmation||ref.find_first_not_of("0123456789abcdef")!=ref.npos||zero(input->request_id))
            return pendingReply(*reply,"未识别本人记录号及确认指令。",EC_INVALID_ARGUMENT);
        const auto outcome=repository->confirmReward(hex128(grant.subject),ref,hex128(input->request_id),currentWall());
        if(outcome.status==Result::NotFound)
            return pendingReply(*reply,"未找到这笔本人可申请的首领奖励。",EC_NOT_FOUND);
        if(outcome.status!=Result::Ok)
            return pendingReply(*reply,"首领奖励申请确认未保存。",ec(outcome.status));
        const auto text=std::string(outcome.replayed?"已确认过此申请：":"已确认申请：")+
            registeredAt(outcome.confirmedAt)+"（北京时间）。这条确认指令不会发奖；用 pending-rewards 查询原单。";
        return pendingReply(*reply,text,EC_OK);
    } catch(...) {return EC_INTERNAL_ERROR;}
}
EcStatus EM_CALL onPrepareReward(void*,const EcPhase2Invocation* input,EcUtf8Buffer* reply) noexcept {
    try {
        if(!input||!reply||!enabled||!repository)return EC_NOT_READY;
        EcPhase2InvocationGrant grant{};
        if(const auto status=selfIdentity(*input,grant);status!=EC_OK)return status;
        constexpr std::string_view confirmation=" confirm";
        if(!input->arguments.data||input->arguments.length!=32+confirmation.size())
            return pendingReply(*reply,"使用 prepare-settlement <本人记录号> confirm。此命令只保存准备单，不发放。",EC_INVALID_ARGUMENT);
        const std::string_view args(input->arguments.data,input->arguments.length),ref=args.substr(0,32);
        if(args.substr(32)!=confirmation||!opaqueId(ref)||zero(input->request_id))
            return pendingReply(*reply,"未识别本人记录号或确认指令。",EC_INVALID_ARGUMENT);
        const auto result=repository->prepareReward(hex128(grant.subject),ref,hex128(input->request_id),currentWall());
        if(result.status==Result::NotFound)
            return pendingReply(*reply,"未找到这笔本人的首领申请。",EC_NOT_FOUND);
        if(result.status==Result::Denied)
            return pendingReply(*reply,"仅本人的已批准、绑定原隔离存档且满足原物品单栈边界的原单可以准备。",EC_DENIED);
        if(result.status!=Result::Ok)
            return pendingReply(*reply,"未能保存或核验原准备单；没有资产变动。",ec(result.status));
        if(result.state==PreparationState::Voided)
            return pendingReply(*reply,"原准备单已随运营批准撤销而永久失效，未入账。",EC_OK);
        if(result.state==PreparationState::Posted)
            return pendingReply(*reply,"原准备单已核验；各腿状态请查看 pending-rewards，不会重复发放。",EC_OK);
        if(result.state==PreparationState::Locked)
            return pendingReply(*reply,"原准备单正在核验，勿重发。银两/声望用 encounter-payout recover；含物品用 encounter-item recover。",EC_OK);
        if(result.state!=PreparationState::Unposted)return EC_STORAGE_FAILURE;
        return pendingReply(*reply,"本人的结算准备单 "+result.orderKey+"（"+registeredAt(result.preparedAt)+
            " 北京时间）。未入账，不是支付回执或资产许可。",EC_OK);
    } catch(...) {return EC_INTERNAL_ERROR;}
}
struct RewardRoute {std::string_view name;EcPhase2CommandCallback callback;};
constexpr RewardRoute rewardRoutes[]{
    {"pending-rewards",onPending},
    {"request-reward",onRequestReward},
    {"review-reward",onReviewReward},
    {"reward-decision",onDecideReward},
    {"prepare-settlement",onPrepareReward},
};
void removeRoutes(std::size_t count) noexcept {
    while(count) {
        EcPhase2RouteRemovalRequest removal{};
        const auto name=rewardRoutes[--count].name;
        removal.route_id={name.data(),static_cast<uint32_t>(name.size()),0};
        (void)client.unregisterRoute(removal);
    }
}
} // namespace

extern "C" EM_EXPORT const EmModuleDescriptor* EM_CALL EternalModule_GetDescriptor() noexcept {return &descriptor;}
extern "C" EM_EXPORT EmStatus EM_CALL EternalModule_Load(const EmHostContext* value) noexcept {
    if (loaded)return EM_CONFLICT;
    if (!value||!accepts(*value)||!value->instance||!value->query_service||!value->publish_service||!value->log)
        return EM_ABI_MISMATCH;
    if ((value->capabilities&descriptor.required_host_capabilities)!=descriptor.required_host_capabilities)
        return EM_UNSUPPORTED;
    host=*value;loaded=true;return EM_OK;
}
extern "C" EM_EXPORT EmStatus EM_CALL EternalModule_Enable() noexcept {
    if (!loaded)return EM_NOT_READY;
    if (enabled)return EM_CONFLICT;
    std::size_t registered{};
    try {
        const auto discovered=Phase2Client::discover(host,caps,client);
        if (discovered!=EM_OK)return discovered;
        const auto config=std::filesystem::u8path(text(host.config_directory));
        const auto data=std::filesystem::u8path(text(host.data_directory));
        const auto policies=configuration(config/"bosses.json");
        std::filesystem::create_directories(data);
        const auto path=(data/"encounters.sqlite3").u8string();
        repository=std::make_unique<Encounters>(std::string(reinterpret_cast<const char*>(path.data()),path.size()),policies);
        inbox=std::make_unique<Inbox>();
        for(const auto& spec:rewardRoutes) {
            EcPhase2CommandRouteRequest route{};
            route.route_id={spec.name.data(),static_cast<uint32_t>(spec.name.size()),0};
            route.operation_mask=UINT64_C(1)<<(EC_P2_OP_IDENTITY_READ-1);
            route.callback=spec.callback;
            if(client.registerRoute(route)!=EC_OK) {
                removeRoutes(registered);inbox.reset();repository.reset();client.reset();return EM_UNSUPPORTED;
            }
            ++registered;
        }
        const EmServiceOffer offer{sizeof(EmServiceOffer),EM_STRUCT_VERSION,view(EE_NATIVE_SERVICE_ID),
                                    EE_NATIVE_MAJOR,EE_NATIVE_MINOR,0,&native,sizeof(native),0};
        if (const auto status=host.publish_service(host.instance,&offer);status!=EM_OK) {
            removeRoutes(registered);inbox.reset();repository.reset();client.reset();return status;
        }
        const EmServiceOffer spawnOffer{sizeof(EmServiceOffer),EM_STRUCT_VERSION,view(EE_NATIVE_ISOLATED_SPAWN_SERVICE_ID),
            EE_NATIVE_MAJOR,EE_NATIVE_MINOR,0,&isolatedSpawn,sizeof(isolatedSpawn),0};
        if(const auto status=host.publish_service(host.instance,&spawnOffer);status!=EM_OK) {
            removeRoutes(registered);inbox.reset();repository.reset();client.reset();return status;
        }
        const EmServiceOffer operatorOffer{sizeof(EmServiceOffer),EM_STRUCT_VERSION,view(EE_NATIVE_OPERATOR_SERVICE_ID),
            EE_NATIVE_MAJOR,EE_NATIVE_MINOR,0,&operatorApi,sizeof(operatorApi),0};
        if(const auto status=host.publish_service(host.instance,&operatorOffer);status!=EM_OK) {
            removeRoutes(registered);inbox.reset();repository.reset();client.reset();return status;
        }
        const EmServiceOffer scopedOffer{sizeof(EmServiceOffer),EM_STRUCT_VERSION,view(EE_NATIVE_SCOPED_ROUND_SERVICE_ID),
            EE_NATIVE_MAJOR,EE_NATIVE_MINOR,0,&scopedRound,sizeof(scopedRound),0};
        if(const auto status=host.publish_service(host.instance,&scopedOffer);status!=EM_OK) {
            removeRoutes(registered);inbox.reset();repository.reset();client.reset();return status;
        }
        const EmServiceOffer healthOffer{sizeof(EmServiceOffer),EM_STRUCT_VERSION,view(EE_NATIVE_SPAWN_HEALTH_SERVICE_ID),
            EE_NATIVE_MAJOR,EE_NATIVE_MINOR,0,&spawnHealthApi,sizeof(spawnHealthApi),0};
        if(const auto status=host.publish_service(host.instance,&healthOffer);status!=EM_OK) {
            removeRoutes(registered);inbox.reset();repository.reset();client.reset();return status;
        }
        const EmServiceOffer shapeOffer{sizeof(EmServiceOffer),EM_STRUCT_VERSION,view(EE_NATIVE_SPAWN_SHAPE_SERVICE_ID),
            EE_NATIVE_MAJOR,EE_NATIVE_MINOR,0,&spawnShapeApi,sizeof(spawnShapeApi),0};
        if(const auto status=host.publish_service(host.instance,&shapeOffer);status!=EM_OK) {
            removeRoutes(registered);inbox.reset();repository.reset();client.reset();return status;
        }
        const EmServiceOffer commissionOffer{sizeof(EmServiceOffer),EM_STRUCT_VERSION,view(EE_NATIVE_COMMISSION_SERVICE_ID),
            EE_NATIVE_MAJOR,EE_NATIVE_MINOR,0,&commissionProof,sizeof(commissionProof),0};
        if(const auto status=host.publish_service(host.instance,&commissionOffer);status!=EM_OK) {
            removeRoutes(registered);inbox.reset();repository.reset();client.reset();return status;
        }
        const EmServiceOffer payoutOffer{sizeof(EmServiceOffer),EM_STRUCT_VERSION,view(EE_NATIVE_PAYOUT_SERVICE_ID),
            EE_NATIVE_MAJOR,EE_NATIVE_MINOR,0,&payoutApi,sizeof(payoutApi),0};
        if(const auto status=host.publish_service(host.instance,&payoutOffer);status!=EM_OK) {
            removeRoutes(registered);inbox.reset();repository.reset();client.reset();return status;
        }
        const EmServiceOffer itemPayoutOffer{sizeof(EmServiceOffer),EM_STRUCT_VERSION,view(EE_NATIVE_ITEM_PAYOUT_SERVICE_ID),
            EE_NATIVE_MAJOR,EE_NATIVE_MINOR,0,&itemPayoutApi,sizeof(itemPayoutApi),0};
        if(const auto status=host.publish_service(host.instance,&itemPayoutOffer);status!=EM_OK) {
            removeRoutes(registered);inbox.reset();repository.reset();client.reset();return status;
        }
        enabled=true;nativeOwner.store(&thisThread,std::memory_order_release);
        host.log(host.instance,EM_LOG_INFO,view("Encounters ready; reward settlement requires private Core policy and exact receipt"));
        return EM_OK;
    } catch (...) {
        removeRoutes(registered);
        inbox.reset();repository.reset();client.reset();return EM_INTERNAL_ERROR;
    }
}
extern "C" EM_EXPORT EmStatus EM_CALL EternalModule_Disable() noexcept {
    nativeOwner.store(nullptr,std::memory_order_release);
    if (enabled)removeRoutes(std::size(rewardRoutes));
    enabled=false;inbox.reset();repository.reset();client.reset();return EM_OK;
}
extern "C" EM_EXPORT EmStatus EM_CALL EternalModule_Unload() noexcept {
    if(enabled)return EM_CONFLICT;
    loaded=false;host={};return EM_OK;
}
