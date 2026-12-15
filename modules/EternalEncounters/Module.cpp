#include "EternalSDK/Core/Phase2Client.hpp"
#include "EternalSDK/Encounters/native_encounters_abi.h"
#include "domain/Encounters.hpp"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <limits>
#include <memory>
#include <mutex>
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

static_assert(static_cast<uint32_t>(AuditState::ReservedUnbound)==EE_AUDIT_RESERVED_UNBOUND &&
              static_cast<uint32_t>(AuditState::Active)==EE_AUDIT_ACTIVE &&
              static_cast<uint32_t>(AuditState::Killed)==EE_AUDIT_KILLED &&
              static_cast<uint32_t>(AuditState::Aborted)==EE_AUDIT_ABORTED &&
              static_cast<uint32_t>(AuditState::OperatorAborted)==EE_AUDIT_OPERATOR_ABORTED);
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
    if(!pending.total)return "首领奖励记录：暂无本人待授权记录。";
    std::string reply="首领奖励记录 · 本人 "+std::to_string(pending.total)+
        " 笔待授权（北京时间，均未发放）。";
    for(const auto& row:pending.latest) {
        reply+=" ｜ "+registeredAt(row.queuedAt)+"："+(row.mode==Mode::FinalHit?"末击资格":"伤害贡献资格")+
            "（本人已核验伤害 "+std::to_string(row.damageMilli/1000)+"."+pad(row.damageMilli%1000,3)+
            "，模板版本 "+std::to_string(row.templateRevision)+"）；待授权：";
        std::string amounts;
        const auto append=[&](std::string text){if(!amounts.empty())amounts+="、";amounts+=text;};
        if(row.coinMinor)append("银两 "+std::to_string(row.coinMinor/100)+"."+pad(row.coinMinor%100,2)+" 两");
        if(row.reputation)append("声望 "+std::to_string(row.reputation));
        if(row.itemCount)append("物资 "+std::to_string(row.itemCount)+" 件");
        reply+=amounts;
    }
    if(pending.total>static_cast<I>(pending.latest.size()))
        reply+=" ｜ 仅显示最近 "+std::to_string(pending.latest.size())+" 笔。";
    return reply;
}
EcStatus pendingReply(EcUtf8Buffer& reply,std::string_view text,EcStatus result) {
    if(!reply.data||reply.capacity<text.size()+1)return EC_BUFFER_TOO_SMALL;
    std::memcpy(reply.data,text.data(),text.size());reply.data[text.size()]=0;
    reply.required=static_cast<uint32_t>(text.size()+1);
    return result;
}
EcStatus EM_CALL onPending(void*,const EcPhase2Invocation* input,EcUtf8Buffer* reply) noexcept {
    try {
        if (!input||!reply||!enabled||!repository)return EC_NOT_READY;
        if(input->struct_size!=sizeof(*input)||input->struct_version!=EC_PHASE2_STRUCT_VERSION)
            return EC_ABI_MISMATCH;
        if(input->arguments.length)
            return pendingReply(*reply,"只可查询本人首领奖励，不接受玩家参数。",EC_INVALID_ARGUMENT);
        EcPhase2InvocationAuthorization ask{};
        ask.invocation=input->invocation;ask.target=input->subject;ask.operation=EC_P2_OP_IDENTITY_READ;
        EcPhase2InvocationGrant grant{};
        if (const auto permission=client.authorize(ask,grant);permission!=EC_OK)return permission;
        if (grant.subject.low!=input->subject.low||grant.subject.high!=input->subject.high)return EC_DENIED;
        const auto result=repository->pending(hex128(grant.subject));
        if(result.status!=Result::Ok)
            return pendingReply(*reply,"首领奖励记录暂不可核验。",ec(result.status));
        return pendingReply(*reply,pendingDescription(result),EC_OK);
    } catch (...) {return EC_INTERNAL_ERROR;}
}
void removeRoute() noexcept {
    EcPhase2RouteRemovalRequest removal{};
    removal.route_id={"pending-rewards",15,0};
    (void)client.unregisterRoute(removal);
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
    bool routeRegistered=false;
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
        EcPhase2CommandRouteRequest route{};
        route.route_id={"pending-rewards",15,0};route.operation_mask=UINT64_C(1)<<(EC_P2_OP_IDENTITY_READ-1);
        route.callback=onPending;
        const auto registered=client.registerRoute(route);
        if (registered!=EC_OK){inbox.reset();repository.reset();client.reset();return EM_UNSUPPORTED;}
        routeRegistered=true;
        const EmServiceOffer offer{sizeof(EmServiceOffer),EM_STRUCT_VERSION,view(EE_NATIVE_SERVICE_ID),
                                    EE_NATIVE_MAJOR,EE_NATIVE_MINOR,0,&native,sizeof(native),0};
        if (const auto status=host.publish_service(host.instance,&offer);status!=EM_OK) {
            removeRoute();inbox.reset();repository.reset();client.reset();return status;
        }
        const EmServiceOffer spawnOffer{sizeof(EmServiceOffer),EM_STRUCT_VERSION,view(EE_NATIVE_ISOLATED_SPAWN_SERVICE_ID),
            EE_NATIVE_MAJOR,EE_NATIVE_MINOR,0,&isolatedSpawn,sizeof(isolatedSpawn),0};
        if(const auto status=host.publish_service(host.instance,&spawnOffer);status!=EM_OK) {
            removeRoute();inbox.reset();repository.reset();client.reset();return status;
        }
        const EmServiceOffer operatorOffer{sizeof(EmServiceOffer),EM_STRUCT_VERSION,view(EE_NATIVE_OPERATOR_SERVICE_ID),
            EE_NATIVE_MAJOR,EE_NATIVE_MINOR,0,&operatorApi,sizeof(operatorApi),0};
        if(const auto status=host.publish_service(host.instance,&operatorOffer);status!=EM_OK) {
            removeRoute();inbox.reset();repository.reset();client.reset();return status;
        }
        enabled=true;nativeOwner.store(&thisThread,std::memory_order_release);
        host.log(host.instance,EM_LOG_INFO,view("Encounters ready; rewards require future authorization"));
        return EM_OK;
    } catch (...) {
        if (routeRegistered)removeRoute();
        inbox.reset();repository.reset();client.reset();return EM_INTERNAL_ERROR;
    }
}
extern "C" EM_EXPORT EmStatus EM_CALL EternalModule_Disable() noexcept {
    nativeOwner.store(nullptr,std::memory_order_release);
    if (enabled)removeRoute();
    enabled=false;inbox.reset();repository.reset();client.reset();return EM_OK;
}
extern "C" EM_EXPORT EmStatus EM_CALL EternalModule_Unload() noexcept {
    if(enabled)return EM_CONFLICT;
    loaded=false;host={};return EM_OK;
}
