#include "EternalSDK/Core/Phase2Client.hpp"
#include "EternalSDK/Life/world_invite_policy_abi.h"
#include "EternalSDK/World/native_land_expansion_journal_abi.h"
#include "domain/World.hpp"
#include "domain/RemainsLedger.hpp"
#include <atomic>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <iterator>
#include <memory>

namespace {
using namespace eternal::sdk;
using namespace eternal::world;

constexpr std::uint64_t caps=EC_MODULE_CAP_PLAYER_READ;
const EmDependency dependencies[]{
    {sizeof(EmDependency),EM_STRUCT_VERSION,view("core"),{0,1,0,0},caps,0,0},
    {sizeof(EmDependency),EM_STRUCT_VERSION,view("life"),{0,1,0,0},0,EM_DEPENDENCY_OPTIONAL,0}
};
const EmModuleDescriptor descriptor{
    sizeof(EmModuleDescriptor),EM_STRUCT_VERSION,view("world"),view("JiangHuWorldWorld"),{0,1,0,0},
    EM_ABI_MAJOR,EM_ABI_MINOR,EM_HOST_SERVICES,0,0,dependencies,2,0,{0,0}
};
EmHostContext host{};
Phase2Client core;
std::unique_ptr<World> world;
std::unique_ptr<RemainsLedger> remains;
bool loaded{};
thread_local unsigned char threadCookie;
std::atomic<unsigned char*> activeThread{nullptr};
Time wall() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
}
Time steady() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}
EcStatus gate() noexcept {
    auto* thread=activeThread.load(std::memory_order_acquire);
    if (!thread) return EC_NOT_READY;
    return thread==&threadCookie ? EC_OK : EC_WRONG_THREAD;
}
template<class Input, class Callback>
EcStatus native(const Input* input,Callback callback) noexcept {
    if (const auto status=gate();status!=EC_OK) return status;
    if (!input || input->struct_size!=sizeof(*input) || input->struct_version!=EW_NATIVE_STRUCT_VERSION)
        return EC_ABI_MISMATCH;
    try { return callback(*input); } catch (...) { return EC_STORAGE_FAILURE; }
}
EcStatus EC_CALL observe(const EwObservation* value) noexcept {
    return native(value,[](const EwObservation& e) { return world->observe(e); });
}
EcStatus EC_CALL checkPolicy(const EwPolicyQuery* value) noexcept {
    return native(value,[](const EwPolicyQuery& q) { return world->policy(q); });
}
bool mayInvite(EcPlayerId first,EcPlayerId second) noexcept {
    // Do not cache either this table or its decision across invites, stages,
    // module reloads, or between a policy read and another event dispatch.
    const EmServiceRequest request{sizeof(EmServiceRequest),EM_STRUCT_VERSION,
        view(EL_WORLD_INVITE_POLICY_SERVICE),EL_WORLD_INVITE_POLICY_MAJOR,EL_WORLD_INVITE_POLICY_MINOR,0,0};
    EmServiceReference found{sizeof(EmServiceReference),EM_STRUCT_VERSION};
    if (host.query_service(host.instance,&request,&found)!=EM_OK ||
        !found.table || found.table_size<sizeof(ElWorldInvitePolicy)) return false;
    const auto* api=static_cast<const ElWorldInvitePolicy*>(found.table);
    if (api->struct_size<sizeof(*api) || api->struct_size>found.table_size ||
        api->struct_version!=EL_WORLD_INVITE_POLICY_STRUCT_VERSION ||
        api->api_major!=EL_WORLD_INVITE_POLICY_MAJOR || !api->allowed) return false;
    const ElWorldInvitePair pair{sizeof(pair),EL_WORLD_INVITE_POLICY_STRUCT_VERSION,first,second};
    return api->allowed(&pair)==EC_OK;
}

EcStatus EC_CALL travel(const EwTravelAction* value) noexcept {
    return native(value,[](const EwTravelAction& a) { return world->travel(a,steady(),mayInvite); });
}
const EwNativeApi service{
    sizeof(EwNativeApi),EW_NATIVE_STRUCT_VERSION,EW_NATIVE_MAJOR,EW_NATIVE_AUTOMATION_MINOR,observe,checkPolicy,travel
};

template<bool ordinary>
EcStatus EC_CALL inspectHome(const EwPrivateHomeQuery* request,EwPrivateHomeLocation* out) noexcept {
    if (const auto active=gate();active!=EC_OK) return active;
    if (!request || !out || request->struct_size!=sizeof(*request) ||
        request->struct_version!=EW_HOME_INSPECTION_VERSION || request->reserved ||
        out->struct_size!=sizeof(*out) || out->struct_version!=EW_HOME_INSPECTION_VERSION || out->reserved)
        return EC_ABI_MISMATCH;
    try {
        EwPrivateHomeLocation safe{sizeof(safe),EW_HOME_INSPECTION_VERSION,{},0};
        const auto result=world->resolvePrivateHome(*request,safe.candidate,ordinary);
        if (result==EC_OK) *out=safe;
        return result;
    } catch (...) {return EC_STORAGE_FAILURE;}
}
EcStatus EC_CALL inspectPrimaryHome(const EwPrimaryHomeQuery* request,EwPrimaryHomeLocation* out) noexcept {
    if (const auto active=gate();active!=EC_OK) return active;
    if (!request || !out || request->struct_size!=sizeof(*request) ||
        request->struct_version!=EW_HOME_INSPECTION_VERSION || request->reserved ||
        out->struct_size!=sizeof(*out) || out->struct_version!=EW_HOME_INSPECTION_VERSION || out->reserved)
        return EC_ABI_MISMATCH;
    try {
        EwPrimaryHomeLocation safe{sizeof(safe),EW_HOME_INSPECTION_VERSION,{}, {},0,0};
        const auto result=world->resolvePrimaryHome(*request,safe);
        if (result==EC_OK) *out=safe;
        return result;
    } catch (...) {return EC_STORAGE_FAILURE;}
}
EcStatus EC_CALL listPublicHomes(const EwPublicHomeQuery* request,EwPublicHomeList* out) noexcept {
    if (const auto active=gate();active!=EC_OK) return active;
    if (!request || !out || request->struct_size!=sizeof(*request) ||
        request->struct_version!=EW_HOME_INSPECTION_VERSION || request->reserved ||
        out->struct_size!=sizeof(*out) || out->struct_version!=EW_HOME_INSPECTION_VERSION ||
        out->count || out->reserved) return EC_ABI_MISMATCH;
    try {
        EwPublicHomeList safe{sizeof(safe),EW_HOME_INSPECTION_VERSION,0,0,{}};
        const auto result=world->listPublicHomes(*request,safe);
        if (result==EC_OK) *out=safe;
        return result;
    } catch (...) {return EC_STORAGE_FAILURE;}
}
const EwHomeInspectionApiV13 homeInspection{
    {{{sizeof(homeInspection),EW_HOME_INSPECTION_VERSION,EW_HOME_INSPECTION_MAJOR,
       EW_HOME_INSPECTION_ORDINARY_MINOR,inspectHome<false>},inspectPrimaryHome},listPublicHomes},
    inspectHome<true>
};

EcStatus EC_CALL resolveDeathReturn(const EwDeathReturnQuery* in,EwDeathReturnCandidate* out) noexcept {
    if (const auto active=gate();active!=EC_OK) return active;
    if (!in || !out || in->struct_size!=sizeof(*in) || in->struct_version!=EW_DEATH_RETURN_VERSION ||
        in->reserved || out->struct_size!=sizeof(*out) || out->struct_version!=EW_DEATH_RETURN_VERSION ||
        out->reserved) return EC_ABI_MISMATCH;
    try {
        EwDeathReturnCandidate result{};
        result.struct_size=sizeof(result);
        result.struct_version=EW_DEATH_RETURN_VERSION;
        const auto status=world->resolveDeathReturn(*in,result,wall());
        if (status==EC_OK) *out=result;
        return status;
    } catch (...) {return EC_STORAGE_FAILURE;}
}
const EwDeathReturnApi deathReturn{sizeof(deathReturn),EW_DEATH_RETURN_VERSION,
    EW_DEATH_RETURN_MAJOR,EW_DEATH_RETURN_MINOR,resolveDeathReturn};

EcStatus EC_CALL inspectExpansion(const EwLandExpansionQuery* in,EwLandExpansionCandidate* out) noexcept {
    if (const auto status=gate();status!=EC_OK) return status;
    if (!out || out->struct_size!=sizeof(*out) || out->struct_version!=EW_LAND_EXPANSION_VERSION ||
        out->reserved || !in || in->struct_size!=sizeof(*in) || in->struct_version!=EW_LAND_EXPANSION_VERSION)
        return EC_ABI_MISMATCH;
    try {return world->inspectLandExpansion(*in,*out);}
    catch (...) {return EC_STORAGE_FAILURE;}
}
const EwLandExpansionApi expansion{sizeof(expansion),EW_LAND_EXPANSION_VERSION,
    EW_LAND_EXPANSION_MAJOR,EW_LAND_EXPANSION_MINOR,inspectExpansion};

bool expansionEqual(EcId128 a,EcId128 b) noexcept {return a.low==b.low&&a.high==b.high;}
bool expansionId(EcId128 id) noexcept {return id.low||id.high;}
EcStatus EC_CALL worldExpansionOriginal(const EwExpansionWorldRequest* q,EwExpansionWorldProof* out) noexcept {
    if (const auto thread=gate();thread!=EC_OK)return thread;
    if (!q||q->struct_size!=sizeof(*q)||q->struct_version!=EW_EXPANSION_JOURNAL_VERSION||q->reserved||
        !out||out->struct_size!=sizeof(*out)||out->struct_version!=EW_EXPANSION_JOURNAL_VERSION||out->reserved||
        !expansionId(q->owner)||!expansionId(q->save)||q->action<EW_EXPANSION_INSPECT||q->action>EW_EXPANSION_SETTLE)
        return EC_INVALID_ARGUMENT;
    try {
        const bool live=q->action==EW_EXPANSION_INSPECT||q->action==EW_EXPANSION_RESERVE||q->action==EW_EXPANSION_APPLY;
        if (live&&(q->live.struct_size!=sizeof(q->live)||q->live.struct_version!=EW_LAND_EXPANSION_VERSION||
            !expansionEqual(q->live.actor,q->owner)||!expansionEqual(q->live.at.world_instance,q->save)))
            return EC_INVALID_ARGUMENT;
        if (!expansionId(q->order)&&q->action!=EW_EXPANSION_READ&&q->action!=EW_EXPANSION_INSPECT)
            return EC_INVALID_ARGUMENT;
        EwExpansionWorldProof answer{sizeof(answer),EW_EXPANSION_JOURNAL_VERSION};
        LandExpansionOriginal row{};
        if(q->action==EW_EXPANSION_INSPECT) {
            if(expansionId(q->order)) {
                const auto known=world->readLandExpansion(q->owner,q->save,q->order,row);
                if(known!=EC_OK)return known;
            }
            const auto status=world->inspectLandExpansionRevision(q->live,expansionId(q->order)?&row:nullptr,
                answer.original.geometry,answer.original.base_revision);
            if(status!=EC_OK)return status;
            answer.original.order=q->order;
        } else {
            if(q->action==EW_EXPANSION_READ) {
                const auto status=world->readLandExpansion(q->owner,q->save,q->order,row);
                if(status!=EC_OK)return status;
            } else {
                if(!expansionEqual(q->expected.order,q->order)||
                   !expansionEqual(q->expected.geometry.owner,q->owner)||
                   !expansionEqual(q->expected.geometry.world_instance,q->save)||
                   !expansionId(q->expected.base_revision))return EC_DENIED;
                const LandExpansionOriginal exact{q->expected.geometry,q->order,q->expected.base_revision,q->hold,q->attempt};
                EcStatus status=EC_UNSUPPORTED;
                switch(q->action) {
                case EW_EXPANSION_RESERVE:
                    status=world->reserveLandExpansion(q->live,exact.geometry,exact.baseRevision,q->order,wall(),row);break;
                case EW_EXPANSION_ARM:status=world->armLandExpansion(exact,q->hold,q->attempt,wall(),row);break;
                case EW_EXPANSION_APPLY:status=world->applyLandExpansion(q->live,exact,wall(),row);break;
                case EW_EXPANSION_CANCEL:status=world->cancelLandExpansion(exact,q->terminal_proof,wall(),row);break;
                case EW_EXPANSION_SETTLE:status=world->settleLandExpansion(exact,q->terminal_proof,wall(),row);break;
                default:break;
                }
                if(status!=EC_OK)return status;
            }
            answer.state=static_cast<uint32_t>(row.state);
            answer.original={row.geometry,row.order,row.baseRevision};
            answer.hold=row.walletHold;answer.attempt=row.walletAttempt;
            answer.cancel_proof=row.cancelProof;answer.capture_proof=row.captureProof;
            if(row.state==LandExpansionState::Applied)answer.actual_world_revision=row.order;
        }
        *out=answer;return EC_OK;
    } catch(...) {return EC_STORAGE_FAILURE;}
}
const EwExpansionWorldApi durableExpansion{sizeof(durableExpansion),EW_EXPANSION_JOURNAL_VERSION,
    EW_EXPANSION_JOURNAL_MAJOR,EW_EXPANSION_JOURNAL_MINOR,worldExpansionOriginal};

enum class Route { Land, Homes, Deaths, Duel };
template<Route action>
EcStatus EC_CALL invoke(void*,const EcPhase2Invocation* input,EcUtf8Buffer* reply) noexcept {
    try {
        if (const auto status=gate();status!=EC_OK) return status;
        if (!input || !reply || !reply->data || reply->capacity<2048 ||
            input->struct_size!=sizeof(*input) || input->struct_version!=EC_PHASE2_STRUCT_VERSION ||
            input->reserved0 || input->reserved1 || input->arguments.reserved ||
            input->arguments.length>256 || (input->arguments.length && !input->arguments.data))
            return EC_INVALID_ARGUMENT;
        EcPhase2InvocationAuthorization authorization{};
        authorization.invocation=input->invocation;
        authorization.target=input->subject;
        authorization.operation=EC_P2_OP_IDENTITY_READ;
        EcPhase2InvocationGrant proof{};
        if (const auto status=core.authorize(authorization,proof);status!=EC_OK) return status;
        if (proof.subject.high!=input->subject.high || proof.subject.low!=input->subject.low ||
            proof.caller_generation!=input->module_generation) return EC_DENIED;
        const std::string_view args(input->arguments.data ? input->arguments.data : "",input->arguments.length);
        Result result{};
        if constexpr(action==Route::Land) result=world->land(proof.subject,input->request_id,args,wall());
        if constexpr(action==Route::Homes) result=world->homes(proof.subject,args);
        if constexpr(action==Route::Duel) result=world->duel(proof.subject,args);
        if constexpr(action==Route::Deaths) {
            if (!args.empty()) return EC_INVALID_ARGUMENT;
            result=world->deaths(proof.subject);
        }
        reply->required=static_cast<uint32_t>(result.text.size()+1);
        if (reply->required>reply->capacity) return EC_BUFFER_TOO_SMALL;
        std::memcpy(reply->data,result.text.c_str(),reply->required);
        return result.code;
    } catch (...) { return EC_STORAGE_FAILURE; }
}
struct Binding { std::string_view id; EcPhase2CommandCallback run; };
constexpr Binding routes[]{
    {"land",invoke<Route::Land>},{"homes",invoke<Route::Homes>},
    {"deaths",invoke<Route::Deaths>},{"duel",invoke<Route::Duel>}
};
EcUtf8View routeId(std::string_view id) { return {id.data(),static_cast<uint32_t>(id.size()),0}; }
RemainsLedger& ledger() {
    if(!remains)remains=std::make_unique<RemainsLedger>(
        std::filesystem::u8path(text(host.data_directory))/"remains.sqlite3");
    return *remains;
}
EcStatus EC_CALL keepRemains(EcId128 save,const EwRemainsOriginal* rows,uint32_t count) noexcept {
    if(auto status=gate();status!=EC_OK)return status;
    try{return ledger().keep(save,rows,count,wall());}catch(...){return EC_STORAGE_FAILURE;}
}
EcStatus EC_CALL loadRemains(EcId128 save,EwRemainsOriginal* rows,uint32_t capacity,uint32_t* used) noexcept {
    if(used)*used=0;
    if(auto status=gate();status!=EC_OK)return status;
    try{return ledger().load(save,rows,capacity,used,wall());}catch(...){return EC_STORAGE_FAILURE;}
}
const EwRemainsApi remainsApi{sizeof(EwRemainsApi),EW_REMAINS_VERSION,EW_REMAINS_MAJOR,EW_REMAINS_MINOR,
                              keepRemains,loadRemains};
void release(std::size_t count) noexcept {
    activeThread.store(nullptr,std::memory_order_release);
    while (count) {
        EcPhase2RouteRemovalRequest request{};
        request.route_id=routeId(routes[--count].id);
        // Host can revoke the binding first during shutdown.
        (void)core.unregisterRoute(request);
    }
    remains.reset();
    world.reset();
    core.reset();
}
} // namespace

extern "C" EM_EXPORT const EmModuleDescriptor* EM_CALL EternalModule_GetDescriptor() noexcept {
    return &descriptor;
}
extern "C" EM_EXPORT EmStatus EM_CALL EternalModule_Load(const EmHostContext* context) noexcept {
    if (loaded) return EM_CONFLICT;
    if (!context || !accepts(*context) || !context->instance || !context->query_service ||
        !context->publish_service || !context->data_directory.data || !context->data_directory.length)
        return EM_ABI_MISMATCH;
    if (!(context->capabilities&EM_HOST_SERVICES)) return EM_UNSUPPORTED;
    host=*context; loaded=true;
    return EM_OK;
}
extern "C" EM_EXPORT EmStatus EM_CALL EternalModule_Enable() noexcept {
    if (!loaded) return EM_NOT_READY;
    if (world) return EM_CONFLICT;
    std::size_t count{};
    try {
        if (const auto status=Phase2Client::discover(host,caps,core);status!=EM_OK) return status;
        const auto directory=std::filesystem::u8path(text(host.data_directory));
        std::filesystem::create_directories(directory);
        const auto path=(directory/"world.sqlite3").u8string();
        world=std::make_unique<World>(std::string(reinterpret_cast<const char*>(path.data()),path.size()),wall());
        for (const auto& binding:routes) {
            EcPhase2CommandRouteRequest request{};
            request.route_id=routeId(binding.id);
            request.operation_mask=UINT64_C(1)<<(EC_P2_OP_IDENTITY_READ-1);
            request.callback=binding.run;
            if (const auto status=core.registerRoute(request);status!=EC_OK) {
                release(count);
                return status==EC_DENIED ? EM_UNSUPPORTED : EM_INTERNAL_ERROR;
            }
            ++count;
        }
        const EmServiceOffer offer{sizeof(EmServiceOffer),EM_STRUCT_VERSION,view(EW_NATIVE_SERVICE),
            EW_NATIVE_MAJOR,EW_NATIVE_AUTOMATION_MINOR,0,&service,sizeof(service),0};
        if (const auto status=host.publish_service(host.instance,&offer);status!=EM_OK) {
            release(count); return status;
        }
        const EmServiceOffer inspectionOffer{sizeof(EmServiceOffer),EM_STRUCT_VERSION,
            view(EW_HOME_INSPECTION_SERVICE),EW_HOME_INSPECTION_MAJOR,EW_HOME_INSPECTION_ORDINARY_MINOR,
            0,&homeInspection,sizeof(homeInspection),0};
        if (const auto status=host.publish_service(host.instance,&inspectionOffer);status!=EM_OK) {
            release(count); return status;
        }
        const EmServiceOffer expandOffer{sizeof(EmServiceOffer),EM_STRUCT_VERSION,view(EW_LAND_EXPANSION_SERVICE),
            EW_LAND_EXPANSION_MAJOR,EW_LAND_EXPANSION_MINOR,0,&expansion,sizeof(expansion),0};
        if (const auto status=host.publish_service(host.instance,&expandOffer);status!=EM_OK) {
            release(count); return status;
        }
        const EmServiceOffer landJournalOffer{sizeof(EmServiceOffer),EM_STRUCT_VERSION,view(EW_EXPANSION_JOURNAL_SERVICE),
            EW_EXPANSION_JOURNAL_MAJOR,EW_EXPANSION_JOURNAL_MINOR,0,&durableExpansion,sizeof(durableExpansion),0};
        if (const auto status=host.publish_service(host.instance,&landJournalOffer);status!=EM_OK) {
            release(count); return status;
        }
        const EmServiceOffer deathReturnOffer{sizeof(EmServiceOffer),EM_STRUCT_VERSION,
            view(EW_DEATH_RETURN_SERVICE),EW_DEATH_RETURN_MAJOR,EW_DEATH_RETURN_MINOR,
            0,&deathReturn,sizeof(deathReturn),0};
        if (const auto status=host.publish_service(host.instance,&deathReturnOffer);status!=EM_OK) {
            release(count); return status;
        }
        const EmServiceOffer remainsOffer{sizeof(EmServiceOffer),EM_STRUCT_VERSION,view(EW_REMAINS_SERVICE),
            EW_REMAINS_MAJOR,EW_REMAINS_MINOR,0,&remainsApi,sizeof(remainsApi),0};
        if (const auto status=host.publish_service(host.instance,&remainsOffer);status!=EM_OK) {
            release(count); return status;
        }
        activeThread.store(&threadCookie,std::memory_order_release);
        return EM_OK;
    } catch (...) {
        release(count);
        return EM_INTERNAL_ERROR;
    }
}
extern "C" EM_EXPORT EmStatus EM_CALL EternalModule_Disable() noexcept {
    release(world ? std::size(routes) : 0);
    return EM_OK;
}
extern "C" EM_EXPORT EmStatus EM_CALL EternalModule_Unload() noexcept {
    if (world) return EM_CONFLICT;
    loaded=false; host={};
    return EM_OK;
}
