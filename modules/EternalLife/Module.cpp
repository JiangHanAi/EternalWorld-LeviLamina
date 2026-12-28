#include "EternalSDK/Life/native_streak_package_close_abi.h"
#include "EternalSDK/Core/Phase2Client.hpp"
#include "EternalSDK/Life/native_life_abi.h"
#include "EternalSDK/Core/native_first_join_abi.h"
#include "EternalSDK/Life/native_checkin_ledger_abi.h"
#include "EternalSDK/Life/native_checkin_xp_abi.h"
#include "EternalSDK/Life/native_orb_xp_abi.h"
#include "EternalSDK/Life/native_makeup_reservation_abi.h"
#include "EternalSDK/Life/native_makeup_original_abi.h"
#include "EternalSDK/Life/native_makeup_draw_abi.h"
#include "EternalSDK/Life/native_makeup_start_abi.h"
#include "EternalSDK/Life/native_makeup_xp_abi.h"
#include "EternalSDK/Life/native_makeup_close_abi.h"
#include "EternalSDK/Life/makeup_date.hpp"
#include "EternalSDK/Life/native_commission_xp_abi.h"
#include "EternalSDK/Life/native_checkin_material_abi.h"
#include "EternalSDK/Life/native_checkin_finalize_abi.h"
#include "EternalSDK/Life/native_starter_items_abi.h"
#include "EternalSDK/Life/native_handbook_original_abi.h"
#include "EternalSDK/Core/native_life_starter_silver_abi.h"
#include "EternalSDK/Life/native_friend_presence_abi.h"
#include "EternalSDK/Life/native_hud_abi.h"
#include "EternalSDK/Life/native_default_title_abi.h"
#include "EternalSDK/Life/native_paid_title_equipment_abi.h"
#include "EternalSDK/Life/paid_titles.hpp"
#include "EternalSDK/Life/world_invite_policy_abi.h"
#include "EternalSDK/Life/native_commission_abi.h"
#include "EternalSDK/Life/native_streak15_close_abi.h"
#include "EternalSDK/Life/native_streak_package_abi.h"
#include "EternalSDK/Life/native_streak_package_xp_abi.h"
#include "EternalSDK/Life/native_commission_reward_abi.h"
#include "EternalSDK/Life/native_commission_finalize_abi.h"
#include "EternalSDK/Content/commission_rewards_abi.h"
#include "EternalSDK/Content/commissions_abi.h"
#include "domain/Life.hpp"
#include "domain/StarterHandbook.hpp"
#include <atomic>
#include <algorithm>
#include <array>
#include <charconv>
#include <limits>
#include <iterator>
#include <utility>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <memory>
#include <optional>
#include <random>
#include <string>
#include <vector>

namespace {
using namespace eternal::sdk;
using namespace eternal::life;
constexpr uint64_t caps=EC_MODULE_CAP_PLAYER_READ|EC_MODULE_CAP_REPUTATION;
constexpr uint64_t op(uint32_t code){return UINT64_C(1)<<(code-1);}
const EmDependency dependencies[]{
    {sizeof(EmDependency),EM_STRUCT_VERSION,view("core"),{0,1,0,0},caps,0,0},
    {sizeof(EmDependency),EM_STRUCT_VERSION,view("content"),{0,1,0,0},0,EM_DEPENDENCY_OPTIONAL,0},
};
const EmModuleDescriptor descriptor{
    sizeof(EmModuleDescriptor),EM_STRUCT_VERSION,view("life"),view("EternalLife"),{0,1,0,0},
    EM_ABI_MAJOR,EM_ABI_MINOR,EM_HOST_LOGGING|EM_HOST_SERVICES,0,0,dependencies,
    static_cast<std::uint32_t>(std::size(dependencies)),0,{0,0},
};
EmHostContext host{};
Phase2Client client;
std::unique_ptr<Life> life;
bool loaded{}, enabled{};
thread_local const unsigned char thisThread{};
std::atomic<const void*> nativeOwner{};
EcId128 commissionWorld{};
EcId128 orbXpWorld{};
std::vector<VerifiedCommissionKill> pendingDefeats; // Only the bound Host thread touches this.
std::vector<VerifiedMatureWheat> pendingWheat;
std::vector<VerifiedNaturalIron> pendingNaturalIron;
std::vector<VerifiedWalkBatch> pendingWalk;
std::vector<std::int64_t> pendingWalkRemaining;
bool walkNeedsRetry{};

std::string playerKey(EcPlayerId id) {
    constexpr char hex[]="0123456789abcdef";
    std::string value(32,'0');
    for (int i=0;i<16;++i) {
        value[i]=hex[(id.high>>((15-i)*4))&15];
        value[i+16]=hex[(id.low>>((15-i)*4))&15];
    }
    return value;
}
std::int64_t wall() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch()).count();
}
EcStatus replyText(EcUtf8Buffer* output,std::string_view message,EcStatus status=EC_OK) {
    const auto bytes=static_cast<uint32_t>(message.size()+1);
    if (!output->data || output->capacity<bytes) return EC_BUFFER_TOO_SMALL;
    std::memcpy(output->data,message.data(),message.size());
    output->data[message.size()]=0; output->required=bytes;
    return status;
}
EcStatus ec(Status status) {
    switch (status) {
    case Status::Ok: return EC_OK;
    case Status::Invalid: return EC_INVALID_ARGUMENT;
    case Status::Conflict: return EC_CONFLICT;
    default: return EC_STORAGE_FAILURE;
    }
}
EcStatus EC_CALL onAuthenticatedJoin(const ElNativeJoin* input) noexcept {
    const auto* owner=nativeOwner.load(std::memory_order_acquire);
    if (!owner) return EC_NOT_READY;
    if (owner!=&thisThread) return EC_WRONG_THREAD;
    if (!input || input->struct_size!=sizeof(*input) || input->struct_version!=EL_NATIVE_VERSION ||
        input->reserved || input->created>1 || (!input->player_id.low && !input->player_id.high))
        return EC_INVALID_ARGUMENT;
    try {
        return ec(life->recordVerifiedJoin(playerKey(input->player_id),input->created==1,wall()));
    } catch (...) {return EC_INTERNAL_ERROR;}
}
EcStatus EC_CALL hudCheckin(EcPlayerId id,ElHudCheckin* out) noexcept {
    const auto* owner=nativeOwner.load(std::memory_order_acquire);
    if (!owner) return EC_NOT_READY;
    if (owner!=&thisThread) return EC_WRONG_THREAD;
    if ((!id.low && !id.high) || !out || out->struct_size!=sizeof(*out) ||
        out->struct_version!=EL_HUD_NATIVE_VERSION || out->reserved) return EC_INVALID_ARGUMENT;
    try {
        const auto now=wall();
        CheckinState state{};
        if (const auto read=life->todayCheckin(playerKey(id),now,state);read!=Status::Ok)
            return ec(read);
        std::uint32_t code{};
        switch (state) {
        case CheckinState::Unrequested: code=EL_HUD_UNREQUESTED; break;
        case CheckinState::AwaitingSettlement: code=EL_HUD_AWAITING_SETTLEMENT; break;
        case CheckinState::Settled: code=EL_HUD_SETTLED; break;
        default: return EC_INTERNAL_ERROR;
        }
        *out={sizeof(*out),EL_HUD_NATIVE_VERSION,shanghaiCycle(now).day,code,0};
        return EC_OK;
    } catch (...) { return EC_INTERNAL_ERROR; }
}
const ElHudNative hudApi{sizeof(ElHudNative),EL_HUD_NATIVE_VERSION,EL_HUD_NATIVE_MAJOR,
                         EL_HUD_NATIVE_MINOR,hudCheckin};
EcStatus EC_CALL freeDefaultTitle(EcPlayerId viewer,ElDefaultTitle* out) noexcept {
    const auto* owner=nativeOwner.load(std::memory_order_acquire);
    if (!owner) return EC_NOT_READY;
    if (owner!=&thisThread) return EC_WRONG_THREAD;
    if ((!viewer.low && !viewer.high) || !out || out->struct_size!=sizeof(*out) ||
        out->struct_version!=EL_DEFAULT_TITLE_VERSION) return EC_INVALID_ARGUMENT;
    // Authority is the Life catalog's unconditional permanent rank, not
    // reputation thresholds, guesses about equipment, or an owned asset row.
    const auto catalog=titles();
    if (catalog.empty()) return EC_NOT_FOUND;
    const auto& base=catalog.front();
    if (base.name!="初入江湖" || base.reputation!=0 || base.costMinor!=0 ||
        base.name.size()>=sizeof(out->name)) return EC_NOT_FOUND;
    *out={sizeof(*out),EL_DEFAULT_TITLE_VERSION};
    std::memcpy(out->name,base.name.data(),base.name.size());
    return EC_OK;
}
EcStatus EC_CALL equipOriginalPaidTitle(const EcPaidTitleOriginal* proof) noexcept {
    const auto* owner=nativeOwner.load(std::memory_order_acquire);
    if(!owner)return EC_NOT_READY;
    if(owner!=&thisThread)return EC_WRONG_THREAD;
    try {
        if(!proof||proof->struct_size!=sizeof(*proof)||proof->struct_version!=EC_PAID_TITLE_VERSION||
           proof->flags!=EC_PAID_TITLE_ORIGINAL||(!proof->order_id.low&&!proof->order_id.high)||
           proof->committed_at_unix_ms<259200000||proof->committed_at_unix_ms>wall())
            return EC_INVALID_ARGUMENT;
        const auto* rank=paid_titles::find(proof->rank);
        if(!rank||rank->coinMinor!=proof->coin_minor||rank->reputation!=proof->reputation_required)
            return EC_CONFLICT;
        return ec(life->equipPaidTitle(playerKey(proof->player_id),proof->rank,
            playerKey(proof->world_instance),playerKey(proof->receipt_id)));
    }catch(...){return EC_INTERNAL_ERROR;}
}
const ElPaidTitleEquipmentApi paidTitleEquipmentApi{sizeof(ElPaidTitleEquipmentApi),
    EL_PAID_TITLE_EQUIPMENT_VERSION,EL_PAID_TITLE_EQUIPMENT_MAJOR,EL_PAID_TITLE_EQUIPMENT_MINOR,
    equipOriginalPaidTitle};
const ElDefaultTitleApi defaultTitleApi{sizeof(ElDefaultTitleApi),EL_DEFAULT_TITLE_VERSION,
    EL_DEFAULT_TITLE_MAJOR,EL_DEFAULT_TITLE_MINOR,freeDefaultTitle};
const ElNativeApi native{sizeof(ElNativeApi),EL_NATIVE_VERSION,EL_NATIVE_MAJOR,EL_NATIVE_MINOR,onAuthenticatedJoin};
EcStatus EC_CALL applyFirstJoin(const EcFirstJoinFact* fact) noexcept {
    const auto* owner=nativeOwner.load(std::memory_order_acquire);
    if(!owner)return EC_NOT_READY;
    if(owner!=&thisThread)return EC_WRONG_THREAD;
    if(!fact||fact->struct_size!=sizeof(*fact)||fact->struct_version!=EC_FIRST_JOIN_VERSION||
       fact->reserved||!fact->session_generation||(!fact->player_id.low&&!fact->player_id.high))
        return EC_INVALID_ARGUMENT;
    try {
        if(fact->first_seen_unix_ms>wall())return EC_CONFLICT;
        return ec(life->recordVerifiedJoin(playerKey(fact->player_id),true,fact->first_seen_unix_ms));
    }catch(...){return EC_INTERNAL_ERROR;}
}
const ElFirstJoinApi firstJoinApi{sizeof(firstJoinApi),EC_FIRST_JOIN_VERSION,
    EC_FIRST_JOIN_MAJOR,EC_FIRST_JOIN_MINOR,applyFirstJoin};
EcStatus checkinLedgerThread() {
    const auto* owner=nativeOwner.load(std::memory_order_acquire);
    return !owner?EC_NOT_READY:owner!=&thisThread?EC_WRONG_THREAD:EC_OK;
}
EcStatus EC_CALL checkHandbookOriginal(const ElHandbookOriginalQuery* request) noexcept {
    if(const auto status=checkinLedgerThread();status!=EC_OK)return status;
    if(!request||request->struct_size!=sizeof(*request)||request->struct_version!=EL_HANDBOOK_ORIGINAL_VERSION||
       request->edition!=1||request->reserved||(!request->player_id.low&&!request->player_id.high)||
       (!request->starter_claim_id.low&&!request->starter_claim_id.high))return EC_INVALID_ARGUMENT;
    try{
        const auto at=wall();
        const auto player=playerKey(request->player_id);
        const auto original=life->starterStatus(player,at);
        if(original.status!=Status::Ok)return ec(original.status);
        if(original.state!=StarterState::AwaitingSettlement||!original.handbookLinked||
           original.receipt!=playerKey(request->starter_claim_id))return EC_DENIED;
        const auto entitlement=life->starterHandbook(player,at); // Rechecks the eligible v1 account original.
        if(entitlement.status!=Status::Ok)return ec(entitlement.status);
        return entitlement.edition==1?EC_OK:EC_DENIED;
    }catch(...){return EC_STORAGE_FAILURE;}
}
const ElHandbookOriginalApi handbookOriginalApi{sizeof(handbookOriginalApi),EL_HANDBOOK_ORIGINAL_VERSION,
    EL_HANDBOOK_ORIGINAL_MAJOR,EL_HANDBOOK_ORIGINAL_MINOR,checkHandbookOriginal};
EcStatus EC_CALL bindStarterItem(const ElStarterItemRequest* request,int64_t* original) noexcept {
    if (const auto status=checkinLedgerThread();status!=EC_OK) return status;
    if (!request||!original||request->struct_size!=sizeof(*request)||request->struct_version!=EL_STARTER_ITEMS_VERSION||
        request->plan_version!=1||request->expected_attempt<0) return EC_INVALID_ARGUMENT;
    try {
        const auto row=life->bindStarterItem(playerKey(request->player_id),playerKey(request->claim_id),
            playerKey(request->world_instance),request->line,request->delivery_id,wall());
        if (row.status!=Status::Ok) return ec(row.status);
        *original=row.deliveryId;
        return EC_OK;
    } catch (...) {return EC_INTERNAL_ERROR;}
}
const ElStarterItemsApi starterItemsApi{sizeof(starterItemsApi),EL_STARTER_ITEMS_VERSION,
    EL_STARTER_ITEMS_MAJOR,EL_STARTER_ITEMS_MINOR,bindStarterItem};
EcStatus EC_CALL verifyStarterSilver(const EcStarterSilverQuery* query,const EcStarterSilverResult* proof,
                                      uint32_t* linked) noexcept {
    if(const auto status=checkinLedgerThread();status!=EC_OK)return status;
    if(!query||!linked||query->struct_size!=sizeof(*query)||query->struct_version!=EC_STARTER_SILVER_VERSION||
       query->reserved||query->plan_version!=1||query->action<EL_STARTER_SILVER_INSPECT||
       query->action>EL_STARTER_SILVER_LINK||bool(proof)!=(query->action==EL_STARTER_SILVER_LINK))
        return EC_INVALID_ARGUMENT;
    const auto same=[](EcId128 a,EcId128 b){return a.high==b.high&&a.low==b.low;};
    if(proof&&(proof->struct_size!=sizeof(*proof)||proof->struct_version!=EC_STARTER_SILVER_VERSION||
              proof->reserved||proof->plan_version!=1||proof->coin_minor!=30000||
              (proof->flags&~EC_P2_SUBMISSION_REPLAYED)||!same(proof->player_id,query->player_id)||
              !same(proof->world_instance,query->world_instance)||!same(proof->claim_id,query->claim_id)||
              proof->completed_at_unix_ms>static_cast<std::uint64_t>(std::numeric_limits<int64_t>::max())))
        return EC_INVALID_ARGUMENT;
    try {
        const auto access=query->action==EL_STARTER_SILVER_LINK?StarterSilverAccess::Link:
                          query->action==EL_STARTER_SILVER_BIND?StarterSilverAccess::Bind:
                          query->action==EL_STARTER_SILVER_FIND_BOUND?StarterSilverAccess::FindBound:
                          StarterSilverAccess::Inspect;
        const auto result=life->starterSilverRoute(playerKey(query->player_id),playerKey(query->claim_id),
            playerKey(query->world_instance),access,wall(),proof?playerKey(proof->receipt_id):std::string{},
            proof?static_cast<int64_t>(proof->completed_at_unix_ms):0);
        if(result.status!=Status::Ok)return ec(result.status);
        if(!result.eligible)return EC_NOT_FOUND;
        *linked=result.linked?1u:0u;
        return EC_OK;
    }catch(...){return EC_INTERNAL_ERROR;}
}
const ElStarterSilverApi starterSilverApi{sizeof(starterSilverApi),EC_STARTER_SILVER_VERSION,
    EC_STARTER_SILVER_MAJOR,EC_STARTER_SILVER_MINOR,verifyStarterSilver};
bool validClosureQuery(const ElCheckinFinalizeQuery* q) {
    return q&&q->struct_size==sizeof(*q)&&q->struct_version==EL_CHECKIN_FINALIZE_VERSION&&!q->reserved;
}
bool sameClosureId(EcId128 a,EcId128 b){return a.low==b.low&&a.high==b.high;}
EcStatus closureStatus(const OrdinaryClosurePlan& plan) {
    if(plan.status!=Status::Ok)return ec(plan.status);
    if(plan.unsupported)return EC_UNSUPPORTED;
    return plan.ready?EC_OK:EC_PENDING;
}
EcStatus EC_CALL previewCheckinClosure(const ElCheckinFinalizeQuery* q,ElCheckinFinalizePlan* out) noexcept {
    if(const auto status=checkinLedgerThread();status!=EC_OK)return status;
    if(!validClosureQuery(q)||!out||out->struct_size!=sizeof(*out)||out->struct_version!=EL_CHECKIN_FINALIZE_VERSION)
        return EC_INVALID_ARGUMENT;
    try {
        const auto row=life->ordinaryClosurePlan(playerKey(q->player_id),playerKey(q->claim_id),
                                                 playerKey(q->world_instance),wall());
        if(const auto status=closureStatus(row);status!=EC_OK)return status;
        if(row.coreReceipt.size()!=32)return EC_STORAGE_FAILURE;
        EcId128 id{};
        const char* text=row.coreReceipt.data();
        const auto high=std::from_chars(text,text+16,id.high,16),low=std::from_chars(text+16,text+32,id.low,16);
        if(high.ec!=std::errc{}||low.ec!=std::errc{}||high.ptr!=text+16||low.ptr!=text+32||(!id.high&&!id.low))
            return EC_STORAGE_FAILURE;
        *out={sizeof(*out),EL_CHECKIN_FINALIZE_VERSION,q->player_id,q->world_instance,q->claim_id,id,
              row.day,row.coreCommittedAt,row.materialId,row.recordedAt,row.itemCode,row.count};
        return EC_OK;
    }catch(...){return EC_INTERNAL_ERROR;}
}
EcStatus EC_CALL commitCheckinClosure(const ElCheckinFinalizeQuery* q,EcId128 coreReceipt,
                                    const EcCheckinMaterialProof* receipt,int64_t* day) noexcept {
    if(const auto status=checkinLedgerThread();status!=EC_OK)return status;
    if(!validClosureQuery(q)||!day||(!coreReceipt.high&&!coreReceipt.low))return EC_INVALID_ARGUMENT;
    try {
        CheckinSavedMaterial saved{};
        if(receipt){
            const auto& r=receipt->route;
            if(receipt->struct_size!=sizeof(*receipt)||receipt->struct_version!=EC_CHECKIN_MATERIAL_PROOF_VERSION||
               receipt->reserved||r.struct_size!=sizeof(r)||r.struct_version!=EL_CHECKIN_MATERIAL_VERSION||
               r.original_id<=0||r.expected_attempt<=0||r.day<0||!sameClosureId(r.player_id,q->player_id)||
               !sameClosureId(r.world_instance,q->world_instance)||!sameClosureId(r.claim_id,q->claim_id)||
               !sameClosureId(r.core_receipt,coreReceipt)||
               receipt->reviewed_at_unix_ms>static_cast<uint64_t>(std::numeric_limits<int64_t>::max()))
                return EC_INVALID_ARGUMENT;
            // Catch caller/route changes before finalization; Life then rechecks these proofs
            // inside its own transaction before committing a single exact service day.
            const auto plan=life->ordinaryClosurePlan(playerKey(q->player_id),playerKey(q->claim_id),playerKey(q->world_instance),wall());
            if(const auto status=closureStatus(plan);status!=EC_OK)return status;
            if(r.day!=plan.day||r.original_id!=plan.materialId||r.item_code!=plan.itemCode||r.count!=plan.count)
                return EC_CONFLICT;
            saved={r.original_id,r.expected_attempt,static_cast<int64_t>(receipt->reviewed_at_unix_ms),
                   r.item_code,r.count,receipt->slot,std::string(receipt->before_hash,64),
                   std::string(receipt->after_hash,64),std::string(receipt->proof_digest,64)};
        }
        const auto outcome=life->finalizeOrdinaryCheckin(playerKey(q->player_id),playerKey(q->claim_id),
            playerKey(q->world_instance),playerKey(coreReceipt),receipt?&saved:nullptr,wall());
        if(const auto status=closureStatus(outcome);status!=EC_OK)return status;
        *day=outcome.day;
        return EC_OK;
    }catch(...){return EC_INTERNAL_ERROR;}
}
const ElCheckinFinalizeApi checkinFinalizeApi{sizeof(checkinFinalizeApi),EL_CHECKIN_FINALIZE_VERSION,
    EL_CHECKIN_FINALIZE_MAJOR,EL_CHECKIN_FINALIZE_MINOR,previewCheckinClosure,commitCheckinClosure};
EcStatus EC_CALL bindCheckinMaterial(ElCheckinMaterial* request) noexcept {
    if(const auto status=checkinLedgerThread();status!=EC_OK)return status;
    if(!request||request->struct_size!=sizeof(*request)||request->struct_version!=EL_CHECKIN_MATERIAL_VERSION||
       request->original_id<0||request->expected_attempt<0)return EC_INVALID_ARGUMENT;
    try {
        const auto row=life->checkinMaterialRoute(playerKey(request->player_id),playerKey(request->claim_id),
            playerKey(request->world_instance),wall(),request->original_id,request->day,
            request->original_id?playerKey(request->core_receipt):std::string{},request->item_code,request->count);
        if(row.status!=Status::Ok)return ec(row.status);
        if(!row.code)return EC_UNSUPPORTED;
        if(row.coreReceipt.size()!=32)return EC_STORAGE_FAILURE;
        EcId128 id{};
        const auto* text=row.coreReceipt.data();
        const auto high=std::from_chars(text,text+16,id.high,16), low=std::from_chars(text+16,text+32,id.low,16);
        if(high.ec!=std::errc{}||low.ec!=std::errc{}||high.ptr!=text+16||low.ptr!=text+32||(!id.high&&!id.low))
            return EC_STORAGE_FAILURE;
        request->core_receipt=id;request->day=row.day;request->original_id=row.originalId;
        request->item_code=row.code;request->count=row.count;
        return EC_OK;
    }catch(...){return EC_INTERNAL_ERROR;}
}
const ElCheckinMaterialApi checkinMaterialApi{sizeof(checkinMaterialApi),EL_CHECKIN_MATERIAL_VERSION,
    EL_CHECKIN_MATERIAL_MAJOR,EL_CHECKIN_MATERIAL_MINOR,bindCheckinMaterial};
bool validCommissionXpScope(const ElCommissionXpScope* scope) {
    return scope&&scope->struct_size==sizeof(*scope)&&scope->struct_version==EL_COMMISSION_XP_VERSION&&!scope->reserved;
}
std::optional<EcId128> commissionXpId(std::string_view value) {
    if(value.empty())return EcId128{};
    if(value.size()!=32||value.find_first_not_of("0123456789abcdef")!=value.npos)return {};
    EcId128 id{};
    const auto* text=value.data();
    const auto high=std::from_chars(text,text+16,id.high,16),low=std::from_chars(text+16,text+32,id.low,16);
    if(high.ec!=std::errc{}||low.ec!=std::errc{}||(!id.high&&!id.low))return {};
    return id;
}
EcStatus EC_CALL previewCommissionXp(const ElCommissionXpScope* scope,ElCommissionXpPlan* out) noexcept {
    if(const auto status=checkinLedgerThread();status!=EC_OK)return status;
    if(!validCommissionXpScope(scope)||!out||out->struct_size!=sizeof(*out)||out->struct_version!=EL_COMMISSION_XP_VERSION)
        return EC_INVALID_ARGUMENT;
    try {
        const auto row=life->commissionXpPlan(playerKey(scope->player_id),playerKey(scope->claim_id),
                                              playerKey(scope->world_instance),wall());
        if(row.status!=Status::Ok)return ec(row.status);
        if(!row.found)return EC_NOT_FOUND;
        if(row.xp<1||row.xp>1000000)return EC_UNSUPPORTED;
        const auto order=commissionXpId(row.orderId),receipt=commissionXpId(row.coreReceipt);
        if(!order||!receipt)return EC_STORAGE_FAILURE;
        if(row.definitionKey.empty()||row.definitionKey.size()>=sizeof(out->definition_key))return EC_CONFLICT;
        *out={sizeof(*out),EL_COMMISSION_XP_VERSION,*scope,*order,*receipt,row.version,
              row.coinMinor,row.reputation,row.xp,row.startsAt,row.endsAt,row.period,0,{}};
        std::memcpy(out->definition_key,row.definitionKey.data(),row.definitionKey.size());
        return EC_OK;
    }catch(...){return EC_INTERNAL_ERROR;}
}
EcStatus EC_CALL stageCommissionXp(const ElCommissionXpPlan* plan,int64_t before,ElCommissionXpStage* out) noexcept {
    if(const auto status=checkinLedgerThread();status!=EC_OK)return status;
    if(!plan||plan->struct_size!=sizeof(*plan)||plan->struct_version!=EL_COMMISSION_XP_VERSION||
       !validCommissionXpScope(&plan->scope)||plan->reserved||!out||out->struct_size!=sizeof(*out)||
       out->struct_version!=EL_COMMISSION_XP_VERSION)return EC_INVALID_ARGUMENT;
    try {
        const auto identity=playerKey(plan->scope.player_id),claim=playerKey(plan->scope.claim_id),
                   save=playerKey(plan->scope.world_instance);
        const auto resolved=life->commissionXpPlan(identity,claim,save,wall());
        if(resolved.status!=Status::Ok)return ec(resolved.status);
        const auto end=std::find(std::begin(plan->definition_key),std::end(plan->definition_key),'\0');
        if(!resolved.found||end==std::end(plan->definition_key)||
           std::string_view(plan->definition_key,static_cast<std::size_t>(end-plan->definition_key))!=resolved.definitionKey||
           plan->period!=resolved.period||plan->version!=resolved.version||plan->coin_minor!=resolved.coinMinor||
           plan->reputation!=resolved.reputation||plan->xp!=resolved.xp||plan->starts_at!=resolved.startsAt||
           plan->ends_at!=resolved.endsAt)return EC_CONFLICT;
        const auto key=[](EcId128 id){return id.high||id.low?playerKey(id):std::string{};};
        const auto attempt=life->beginCommissionXp(identity,claim,save,key(plan->core_order),key(plan->core_receipt),
                                                    plan->version,plan->xp,before,wall());
        if(attempt.status!=Status::Ok)return ec(attempt.status);
        const auto id=commissionXpId(attempt.attempt);
        if(!id||(!id->low&&!id->high))return EC_STORAGE_FAILURE;
        *out={sizeof(*out),EL_COMMISSION_XP_VERSION,*id,attempt.created?1u:0u,attempt.verified?1u:0u,0};
        return EC_OK;
    }catch(...){return EC_INTERNAL_ERROR;}
}
EcStatus EC_CALL issueCommissionXp(const ElCommissionXpPlan* plan,EcId128 attempt,
    const EcCommissionXpPermitResult* permit,ElCommissionXpLiveApply apply,void* context) noexcept {
    if(const auto status=checkinLedgerThread();status!=EC_OK)return status;
    if(!plan||plan->struct_size!=sizeof(*plan)||plan->struct_version!=EL_COMMISSION_XP_VERSION||
       !validCommissionXpScope(&plan->scope)||plan->reserved||!permit||permit->struct_size!=sizeof(*permit)||
       permit->struct_version!=EC_COMMISSION_XP_PERMIT_VERSION||permit->flags!=EC_COMMISSION_XP_PERMIT_NEW||
       permit->reserved||!apply||!context||(!attempt.low&&!attempt.high)||(!permit->permit_id.low&&!permit->permit_id.high)||
       !sameClosureId(permit->player_id,plan->scope.player_id)||!sameClosureId(permit->world_instance,plan->scope.world_instance)||
       !sameClosureId(permit->origin_id,plan->scope.claim_id)||!sameClosureId(permit->authorization_id,plan->scope.claim_id)||
       !sameClosureId(permit->currency_receipt,plan->core_receipt)||permit->definition_revision!=plan->version||
       permit->scope_start_ms!=plan->starts_at||permit->scope_end_ms!=plan->ends_at||permit->xp_amount!=plan->xp||
       permit->coin_minor!=plan->coin_minor||permit->reputation!=plan->reputation||
       permit->issued_at_unix_ms>static_cast<uint64_t>(std::numeric_limits<int64_t>::max())||
       permit->expires_at_unix_ms>static_cast<uint64_t>(std::numeric_limits<int64_t>::max()))
        return EC_INVALID_ARGUMENT;
    try {
        const auto key=[](EcId128 id){return id.high||id.low?playerKey(id):std::string{};};
        const auto attemptKey=playerKey(attempt);
        const auto status=life->pinCommissionXpPermit(attemptKey,playerKey(plan->scope.claim_id),playerKey(plan->scope.player_id),
            playerKey(plan->scope.world_instance),key(plan->core_order),key(plan->core_receipt),playerKey(permit->permit_id),
            plan->version,permit->before_xp,plan->xp,static_cast<int64_t>(permit->issued_at_unix_ms),
            static_cast<int64_t>(permit->expires_at_unix_ms),wall());
        if(status!=Status::Ok)return ec(status);
        // Life intent AND the independent Core permit were both durable before this only engine call.
        const auto observed=apply(context,plan->ends_at,permit->before_xp,plan->xp);
        if(observed==permit->before_xp+plan->xp)(void)life->observeCommissionXp(attemptKey,observed,wall());
        return EC_PENDING;
    }catch(...){return EC_INTERNAL_ERROR;}
}
const ElCommissionXpApi commissionXpApi{sizeof(commissionXpApi),EL_COMMISSION_XP_VERSION,
    EL_COMMISSION_XP_MAJOR,EL_COMMISSION_XP_MINOR,previewCommissionXp,stageCommissionXp,issueCommissionXp};
EcStatus EC_CALL bindOrbXpWorld(EcId128 world) noexcept {
    if(const auto status=checkinLedgerThread();status!=EC_OK)return status;
    if(!world.low&&!world.high)return EC_INVALID_ARGUMENT;
    if((orbXpWorld.low||orbXpWorld.high)&&!sameClosureId(orbXpWorld,world))return EC_CONFLICT;
    orbXpWorld=world;
    return EC_OK;
}
EcStatus EC_CALL submitOrbXp(EcId128 world,const ElVerifiedOrbXp* rows,uint32_t count,uint32_t* conflicts) noexcept {
    if(const auto status=checkinLedgerThread();status!=EC_OK)return status;
    if(!rows||!count||count>256||!conflicts||!sameClosureId(orbXpWorld,world)||(!world.low&&!world.high))
        return EC_INVALID_ARGUMENT;
    try {
        std::vector<VerifiedOrbXp> facts;
        facts.reserve(count);
        constexpr char hex[]="0123456789abcdef";
        for(uint32_t i=0;i<count;++i) {
            const auto& f=rows[i];
            if(f.struct_size!=sizeof(f)||f.struct_version!=EL_ORB_XP_VERSION)return EC_INVALID_ARGUMENT;
            std::string orb(16,'0');
            for(unsigned digit=0;digit<16;++digit)orb[digit]=hex[(f.orb_id>>((15-digit)*4))&15];
            facts.push_back({playerKey(f.player_id),std::move(orb),f.points,f.observed_at_unix_ms});
        }
        const auto result=life->applyOrbXp(playerKey(world),facts,wall());
        if(result.status==Status::Ok)*conflicts=static_cast<uint32_t>(result.conflicting);
        return ec(result.status);
    }catch(...){return EC_INTERNAL_ERROR;}
}
const ElOrbXpApi orbXpApi{sizeof(orbXpApi),EL_ORB_XP_VERSION,EL_ORB_XP_MAJOR,EL_ORB_XP_MINOR,bindOrbXpWorld,submitOrbXp};
EcStatus EC_CALL reserveHistoricalMakeup(const ElHistoricalMakeupRequest* request,
                                                 ElHistoricalMakeupResult* output) noexcept {
    if(const auto status=checkinLedgerThread();status!=EC_OK)return status;
    if(!request||!output||request->struct_size!=sizeof(*request)||request->struct_version!=EL_MAKEUP_RESERVATION_VERSION||
       output->struct_size!=sizeof(*output)||output->struct_version!=EL_MAKEUP_RESERVATION_VERSION)
        return EC_INVALID_ARGUMENT;
    try{
        const auto& r=request->approval;
        if(r.struct_size!=sizeof(r)||r.struct_version!=EL_MAKEUP_RESERVATION_VERSION||
           !sameClosureId(r.world_instance,request->world_instance))return EC_INVALID_ARGUMENT;
        const MakeupReservationAuthority proof{r.review_id,r.approved_at,r.first_day,r.end_day,
            r.fee_minor,r.expected_upper_numerator,std::string(r.scope_digest,64),std::string(r.system_snapshot,64),
            std::string(r.assessment_hash,64)};
        const auto row=life->reserveHistoricalMakeup(playerKey(request->player_id),playerKey(request->world_instance),
            request->missed_day,r.execution_day,proof,wall());
        if(row.status!=Status::Ok)return ec(row.status);
        const auto id=commissionXpId(row.id);
        if(!id||(!id->low&&!id->high))return EC_STORAGE_FAILURE;
        *output={sizeof(*output),EL_MAKEUP_RESERVATION_VERSION,*id,row.missedDay,row.executionDay,
            row.calendarMonth,row.reservedAt,row.created?1u:0u,0};
        return EC_OK;
    }catch(...){return EC_INTERNAL_ERROR;}
}
const ElMakeupReservationApi historicalMakeupApi{sizeof(historicalMakeupApi),EL_MAKEUP_RESERVATION_VERSION,
    EL_MAKEUP_RESERVATION_MAJOR,EL_MAKEUP_RESERVATION_MINOR,reserveHistoricalMakeup};
EcStatus EC_CALL readHistoricalMakeupOriginal(EcPlayerId player,EcId128 world,int64_t missed,
                                                ElHistoricalMakeupOriginal* output) noexcept {
    if(const auto status=checkinLedgerThread();status!=EC_OK)return status;
    if(!output||output->struct_size!=sizeof(*output)||output->struct_version!=EL_MAKEUP_ORIGINAL_VERSION)
        return EC_INVALID_ARGUMENT;
    try{
        const auto original=life->historicalMakeupOriginal(playerKey(player),playerKey(world),missed);
        const auto& row=original.reservation;
        if(row.status!=Status::Ok)return ec(row.status);
        if(row.id.empty())return EC_NOT_FOUND;
        const auto id=commissionXpId(row.id);
        const auto& a=original.authority;
        if(!id||(!id->low&&!id->high)||a.scopeDigest.size()!=64||a.systemSnapshot.size()!=64||a.assessmentHash.size()!=64)
            return EC_STORAGE_FAILURE;
        *output={sizeof(*output),EL_MAKEUP_ORIGINAL_VERSION,player,world,*id,row.missedDay,row.reservedAt,1u,
            original.ordinaryConflict?1u:0u,{sizeof(EcMakeupReservationApproval),EL_MAKEUP_RESERVATION_VERSION,world,
                a.reviewId,a.approvedAt,row.executionDay,a.firstDay,a.endDay,a.feeMinor,a.expectedUpperNumerator,{},{},{}}};
        std::copy(a.scopeDigest.begin(),a.scopeDigest.end(),output->original_approval.scope_digest);
        std::copy(a.systemSnapshot.begin(),a.systemSnapshot.end(),output->original_approval.system_snapshot);
        std::copy(a.assessmentHash.begin(),a.assessmentHash.end(),output->original_approval.assessment_hash);
        return EC_OK;
    }catch(...){return EC_INTERNAL_ERROR;}
}
const ElMakeupOriginalApi historicalMakeupOriginalApi{sizeof(historicalMakeupOriginalApi),EL_MAKEUP_ORIGINAL_VERSION,
    EL_MAKEUP_ORIGINAL_MAJOR,EL_MAKEUP_ORIGINAL_MINOR,readHistoricalMakeupOriginal};
EcStatus EC_CALL applyHistoricalMakeupDraw(const ElHistoricalMakeupDrawRequest* input,
                                           ElHistoricalMakeupDrawResult* output) noexcept {
    if(const auto status=checkinLedgerThread();status!=EC_OK)return status;
    if(!input||!output||input->struct_size!=sizeof(*input)||input->struct_version!=EL_MAKEUP_DRAW_VERSION||
       input->reserved||input->action>EL_MAKEUP_DRAW_FREEZE||
       output->struct_size!=sizeof(*output)||output->struct_version!=EL_MAKEUP_DRAW_VERSION)
        return EC_INVALID_ARGUMENT;
    try {
        const auto& f=input->fee;
        if(f.struct_size!=sizeof(f)||f.struct_version!=EC_MAKEUP_FEE_VERSION||f.reserved||
           f.flags!=EC_MAKEUP_FEE_ORIGINAL||f.coin_after<0)return EC_INVALID_ARGUMENT;
        const auto world=playerKey(f.world_instance),reservation=playerKey(f.reservation_id),
            order=playerKey(f.order_id),receipt=playerKey(f.receipt_id);
        const auto draw=life->historicalMakeupDraw(playerKey(f.player_id),
            {world,reservation,order,receipt,f.missed_day,f.charged_day,f.fee_minor,f.committed_at_unix_ms},
            wall(),input->action==EL_MAKEUP_DRAW_FREEZE);
        if(draw.status!=Status::Ok)return ec(draw.status);
        if(!draw.found)return EC_NOT_FOUND;
        ElHistoricalMakeupDrawResult result{sizeof(result),EL_MAKEUP_DRAW_VERSION};
        if(draw.item.size()>=sizeof(result.item_key)||draw.itemCount<0||draw.itemCount>16)
            return EC_STORAGE_FAILURE;
        result.flags=draw.created?EL_MAKEUP_DRAW_CREATED:0u;result.plan_version=1;result.player_id=f.player_id;
        result.world_instance=f.world_instance;result.reservation_id=f.reservation_id;
        result.fee_order_id=f.order_id;result.fee_receipt_id=f.receipt_id;result.missed_day=f.missed_day;
        result.charged_day=f.charged_day;result.fee_committed_at_unix_ms=f.committed_at_unix_ms;
        result.frozen_at_unix_ms=draw.frozenAt;result.base_coin_minor=draw.baseCoinMinor;
        result.xp=draw.xp;result.reputation=draw.reputation;result.extra_coin_minor=draw.extraCoinMinor;
        result.item_count=static_cast<std::uint32_t>(draw.itemCount);
        std::copy(draw.item.begin(),draw.item.end(),result.item_key);
        *output=result;
        return EC_OK;
    }catch(...){return EC_STORAGE_FAILURE;}
}
const ElMakeupDrawApi historicalMakeupDrawApi{sizeof(historicalMakeupDrawApi),EL_MAKEUP_DRAW_VERSION,
    EL_MAKEUP_DRAW_MAJOR,EL_MAKEUP_DRAW_MINOR,applyHistoricalMakeupDraw};
EcStatus EC_CALL applyHistoricalMakeupStart(const ElHistoricalMakeupStartRequest* input,
                                            ElHistoricalMakeupStartResult* out) noexcept {
    if(const auto status=checkinLedgerThread();status!=EC_OK)return status;
    if(!input||!out||input->struct_size!=sizeof(*input)||input->struct_version!=EL_MAKEUP_START_VERSION||
       input->reserved||input->action>EL_MAKEUP_START_STAGE||out->struct_size!=sizeof(*out)||
       out->struct_version!=EL_MAKEUP_START_VERSION)return EC_INVALID_ARGUMENT;
    try {
        const auto& o=input->original;
        const auto& ready=input->readiness;
        const bool stage=input->action==EL_MAKEUP_START_STAGE;
        if(o.struct_size!=sizeof(o)||o.struct_version!=EL_MAKEUP_ORIGINAL_VERSION||o.plan_version!=1||
           o.ordinary_conflict>1||(stage&&o.ordinary_conflict))return EC_CONFLICT;
        if(stage&&(ready.struct_size!=sizeof(ready)||ready.struct_version!=EC_MAKEUP_FEE_VERSION||
           ready.flags!=EC_MAKEUP_FEE_READY||ready.reserved||ready.committed_at_unix_ms||ready.coin_after||
           ready.order_id.low||ready.order_id.high||ready.receipt_id.low||ready.receipt_id.high||
           !sameClosureId(ready.player_id,o.player_id)||!sameClosureId(ready.world_instance,o.world_instance)||
           !sameClosureId(ready.reservation_id,o.reservation_id)||ready.missed_day!=o.missed_day||
           ready.fee_minor!=EC_MAKEUP_FEE_MINOR_UNITS))return EC_CONFLICT;
        const auto row=life->historicalMakeupStart(playerKey(o.player_id),playerKey(o.world_instance),
            playerKey(o.reservation_id),o.missed_day,stage?ready.charged_day:0,wall(),stage);
        if(row.status!=Status::Ok)return ec(row.status);
        if(row.existingDraw)return EC_PENDING;
        if(row.id.empty())return EC_NOT_FOUND;
        const auto id=commissionXpId(row.id);
        if(!id||(!id->high&&!id->low))return EC_STORAGE_FAILURE;
        *out={sizeof(*out),EL_MAKEUP_START_VERSION,row.fresh?EL_MAKEUP_START_FRESH:0u,0,
            o.player_id,o.world_instance,o.reservation_id,*id,o.missed_day,row.day,EC_MAKEUP_FEE_MINOR_UNITS,row.stagedAt};
        return EC_OK;
    }catch(...){return EC_STORAGE_FAILURE;}
}
const ElMakeupStartApi historicalMakeupStartApi{sizeof(historicalMakeupStartApi),EL_MAKEUP_START_VERSION,
    EL_MAKEUP_START_MAJOR,EL_MAKEUP_START_MINOR,applyHistoricalMakeupStart};
struct MakeupXpKeys {
    std::string player,world,reservation,order,receipt;
    explicit MakeupXpKeys(const ElHistoricalMakeupDrawResult& draw):
        player(playerKey(draw.player_id)),world(playerKey(draw.world_instance)),
        reservation(playerKey(draw.reservation_id)),order(playerKey(draw.fee_order_id)),receipt(playerKey(draw.fee_receipt_id)){}
    HistoricalMakeupXpScope scope(const ElHistoricalMakeupDrawResult& draw) const {
        return {player,world,reservation,order,receipt,draw.missed_day,draw.frozen_at_unix_ms,draw.xp};
    }
};
bool validHistoricalXpDraw(const ElHistoricalMakeupDrawResult& d) {
    return d.struct_size==sizeof(d)&&d.struct_version==EL_MAKEUP_DRAW_VERSION&&!d.flags&&!d.reserved&&d.plan_version==1;
}
EcStatus EC_CALL lookupHistoricalMakeupXp(const ElHistoricalMakeupXpRequest* input,
                                          ElHistoricalMakeupXpResult* out) noexcept {
    if(const auto status=checkinLedgerThread();status!=EC_OK)return status;
    if(!input||!out||input->struct_size!=sizeof(*input)||input->struct_version!=EL_MAKEUP_XP_VERSION||
       input->reserved||input->action>EL_MAKEUP_XP_STAGE||!validHistoricalXpDraw(input->draw)||
       out->struct_size!=sizeof(*out)||out->struct_version!=EL_MAKEUP_XP_VERSION)
        return EC_INVALID_ARGUMENT;
    try {
        const MakeupXpKeys keys(input->draw);
        const auto row=life->historicalMakeupXp(keys.scope(input->draw),input->before_xp,wall(),
                                                input->action==EL_MAKEUP_XP_STAGE);
        if(row.status!=Status::Ok)return ec(row.status);
        if(row.attempt.empty())return EC_NOT_FOUND;
        const auto id=commissionXpId(row.attempt);
        if(!id||(!id->high&&!id->low))return EC_STORAGE_FAILURE;
        *out={sizeof(*out),EL_MAKEUP_XP_VERSION,row.created?1u:0u,row.reviewedAt?1u:0u,*id,
            row.before,row.xp,row.stagedAt,row.liveAt,row.reviewedAt};
        return EC_OK;
    }catch(...){return EC_STORAGE_FAILURE;}
}
EcStatus EC_CALL issueHistoricalMakeupXp(const ElHistoricalMakeupDrawResult* draw,
        const EcMakeupXpPermitResult* permit,ElHistoricalMakeupXpApply apply,void* context) noexcept {
    if(const auto status=checkinLedgerThread();status!=EC_OK)return status;
    if(!draw||!permit||!apply||!context||!validHistoricalXpDraw(*draw)||
       permit->struct_size!=sizeof(*permit)||permit->struct_version!=EC_MAKEUP_XP_PERMIT_VERSION||
       permit->flags!=EC_MAKEUP_XP_PERMIT_FRESH||permit->reserved||permit->xp!=draw->xp||
       permit->missed_day!=draw->missed_day||!sameClosureId(permit->player_id,draw->player_id)||
       !sameClosureId(permit->world_instance,draw->world_instance)||
       !sameClosureId(permit->reservation_id,draw->reservation_id)||
       !sameClosureId(permit->fee_receipt_id,draw->fee_receipt_id))return EC_INVALID_ARGUMENT;
    try {
        const MakeupXpKeys keys(*draw);
        const auto attempt=playerKey(permit->attempt_id);
        const auto pinned=life->pinHistoricalMakeupXp(keys.scope(*draw),attempt,playerKey(permit->permit_id),
            permit->before_xp,permit->staged_at_unix_ms,permit->issued_at_unix_ms,permit->expires_at_unix_ms,wall());
        if(pinned!=Status::Ok)return ec(pinned);
        const auto at=wall();
        if(at<permit->issued_at_unix_ms||at>=permit->expires_at_unix_ms)return EC_PENDING;
        // A durable pin already blocks any second call, even on unknown outcome.
        const auto after=apply(context,permit->before_xp,permit->xp);
        if(after==permit->before_xp+permit->xp)(void)life->observeHistoricalMakeupXp(attempt,after,wall());
        return EC_PENDING;
    }catch(...){return EC_STORAGE_FAILURE;}
}
const ElMakeupXpApi historicalMakeupXpApi{sizeof(historicalMakeupXpApi),EL_MAKEUP_XP_VERSION,EL_MAKEUP_XP_MAJOR,
    EL_MAKEUP_XP_MINOR,lookupHistoricalMakeupXp,issueHistoricalMakeupXp};
EcStatus EC_CALL applyHistoricalMakeupClose(const ElHistoricalMakeupCloseRequest* input,
                                             ElHistoricalMakeupCloseResult* out) noexcept {
    if (const auto status=checkinLedgerThread();status!=EC_OK)return status;
    if (!input||!out||input->struct_size!=sizeof(*input)||input->struct_version!=EL_MAKEUP_CLOSE_VERSION||
        input->reserved||input->action>EL_MAKEUP_CLOSE_APPLY||out->struct_size!=sizeof(*out)||
        out->struct_version!=EL_MAKEUP_CLOSE_VERSION)return EC_INVALID_ARGUMENT;
    try {
        const auto& d=input->draw;
        const auto& w=input->wallet;
        const auto& x=input->xp;
        const auto& m=input->material;
        if(!validHistoricalXpDraw(d)||w.struct_size!=sizeof(w)||w.struct_version!=EC_MAKEUP_WALLET_VERSION||
           w.flags!=EC_MAKEUP_WALLET_ORIGINAL||w.reserved||
           !sameClosureId(d.player_id,w.player_id)||!sameClosureId(d.world_instance,w.world_instance)||
           !sameClosureId(d.reservation_id,w.reservation_id)||!sameClosureId(d.fee_order_id,w.fee_order_id)||
           !sameClosureId(d.fee_receipt_id,w.fee_receipt_id)||d.missed_day!=w.missed_day||
           d.charged_day!=w.charged_day||d.fee_committed_at_unix_ms!=w.fee_committed_at_unix_ms||
           d.base_coin_minor<8000||d.base_coin_minor>16000||d.extra_coin_minor<0||d.extra_coin_minor>10000||
           d.frozen_at_unix_ms!=w.source_frozen_at_unix_ms||
           d.base_coin_minor+d.extra_coin_minor!=w.coin_minor||d.reputation!=w.reputation||
           x.struct_size!=sizeof(x)||x.struct_version!=EL_MAKEUP_XP_VERSION||x.created||x.verified!=1||
           x.xp!=d.xp||x.reviewed_at_unix_ms<=x.exact_live_at_unix_ms||x.exact_live_at_unix_ms<x.staged_at_unix_ms||
           m.struct_size!=sizeof(m)||m.struct_version!=EC_MAKEUP_MATERIAL_VERSION)return EC_CONFLICT;
        const auto none=[](const auto& bytes){return std::all_of(std::begin(bytes),std::end(bytes),
            [](char c){return c=='\0';});};
        const auto hex64=[](const auto& bytes){return std::all_of(std::begin(bytes),std::end(bytes),
            [](char c){return (c>='0'&&c<='9')||(c>='a'&&c<='f');})&&
            std::any_of(std::begin(bytes),std::end(bytes),[](char c){return c!='0';});};
        if(!hex64(m.proof_digest))return EC_CONFLICT;
        if(d.item_count==0) {
            if(d.item_key[0]||!none(d.item_key)||m.flags!=EC_MAKEUP_MATERIAL_EMPTY||m.original_id||
               m.attempt||m.slot||m.reviewed_at_ms||m.admission_id.low||m.admission_id.high||
               !none(m.before_hash)||!none(m.after_hash))return EC_CONFLICT;
        } else if(!d.item_key[0]||m.flags!=EC_MAKEUP_MATERIAL_SAVED||m.original_id<=0||m.attempt!=1||
                  m.slot>35||m.reviewed_at_ms<=0||(!m.admission_id.low&&!m.admission_id.high)||
                  !hex64(m.before_hash)||!hex64(m.after_hash)||
                  std::equal(std::begin(m.before_hash),std::end(m.before_hash),std::begin(m.after_hash)))
            return EC_CONFLICT;
        const auto player=playerKey(d.player_id),world=playerKey(d.world_instance),
            reservation=playerKey(d.reservation_id),fee=playerKey(d.fee_receipt_id),
            wallet=playerKey(w.receipt_id),attempt=playerKey(x.attempt_id),
            admission=m.original_id?playerKey(m.admission_id):std::string{};
        const auto row=life->historicalMakeupClose(player,
            {world,reservation,fee,wallet,attempt,admission,{m.proof_digest,sizeof(m.proof_digest)},
             d.missed_day,w.committed_at_unix_ms,w.coin_minor,w.reputation,x.reviewed_at_unix_ms,x.xp,
             m.original_id,m.reviewed_at_ms},wall(),input->action==EL_MAKEUP_CLOSE_APPLY);
        if(row.status!=Status::Ok)return ec(row.status);
        *out={sizeof(*out),EL_MAKEUP_CLOSE_VERSION,row.found?1u:0u,row.created?1u:0u,
            d.reservation_id,d.missed_day,row.closedAt};
        return EC_OK;
    }catch(...){return EC_STORAGE_FAILURE;}
}
const ElMakeupCloseApi historicalMakeupCloseApi{sizeof(historicalMakeupCloseApi),EL_MAKEUP_CLOSE_VERSION,
    EL_MAKEUP_CLOSE_MAJOR,EL_MAKEUP_CLOSE_MINOR,applyHistoricalMakeupClose};
EcStatus EC_CALL linkHistoricalMakeupMaterial(const EcMakeupMaterialRoute* q,
                                                ElMakeupMaterialLink* out) noexcept {
    if(const auto s=checkinLedgerThread();s!=EC_OK)return s;
    if(!q||!out||out->struct_size!=sizeof(*out)||out->struct_version!=EC_MAKEUP_MATERIAL_VERSION||
       out->reserved||q->mode>EL_MAKEUP_MATERIAL_ADMIT||q->expected_attempt||q->admitted_at_ms)
        return EC_INVALID_ARGUMENT;
    try {
        const auto original=eternal::sdk::makeupMaterialOriginal(*q);
        if(!original||((q->mode==EL_MAKEUP_MATERIAL_ADMIT)!=eternal::sdk::makeupId(q->admission_id)))
            return EC_INVALID_ARGUMENT;
        const auto link=life->historicalMakeupMaterial(*original,q->original_id,
            eternal::sdk::makeupId(q->admission_id)?playerKey(q->admission_id):std::string{},wall(),q->mode);
        if(link.status!=Status::Ok)return ec(link.status);
        if(link.missing)return EC_NOT_FOUND;
        EcId128 admission{};
        if(!link.admission.empty()) {
            const auto parsed=commissionXpId(link.admission);
            if(!parsed)return EC_STORAGE_FAILURE;
            admission=*parsed;
        }
        *out={sizeof(*out),EC_MAKEUP_MATERIAL_VERSION,link.fresh?EL_MAKEUP_MATERIAL_FRESH_ADMISSION:0u,
              0,link.parcel,link.time,admission};
        return EC_OK;
    }catch(...){return EC_STORAGE_FAILURE;}
}
const ElMakeupMaterialLinkApi historicalMakeupMaterialLinkApi{sizeof(historicalMakeupMaterialLinkApi),
    EC_MAKEUP_MATERIAL_VERSION,EC_MAKEUP_MATERIAL_MAJOR,EC_MAKEUP_MATERIAL_MINOR,linkHistoricalMakeupMaterial};

EcStatus EC_CALL issueCheckinXp(const ElCheckinXpRequest* request,ElCheckinXpLiveApply apply,void* context) noexcept {
    if(const auto status=checkinLedgerThread();status!=EC_OK)return status;
    if(!request||request->struct_size!=sizeof(*request)||request->struct_version!=EL_CHECKIN_XP_VERSION||
       request->reserved||!apply||!context)return EC_INVALID_ARGUMENT;
    try {
        const auto attempt=life->beginCheckinXp(playerKey(request->player_id),playerKey(request->claim_id),
            playerKey(request->world_instance),request->before_xp,wall());
        if(attempt.status!=Status::Ok)return ec(attempt.status);
        if(attempt.verified)return EC_OK;
        if(!attempt.created)return EC_PENDING;
        // A durable intent already exists. A cancelled engine call or any crash
        // cannot authorize a retry, and a matching live result still isn't durable.
        const auto after=apply(context,attempt.day,attempt.before,attempt.amount);
        if(after==attempt.before+attempt.amount)(void)life->observeCheckinXp(attempt.attempt,after,wall());
        return EC_PENDING;
    }catch(...){return EC_INTERNAL_ERROR;}
}
const ElCheckinXpApi checkinXpApi{sizeof(checkinXpApi),EL_CHECKIN_XP_VERSION,EL_CHECKIN_XP_MAJOR,
    EL_CHECKIN_XP_MINOR,issueCheckinXp};
EcStatus EC_CALL lookupCheckinLedger(const ElNativeCheckinLedgerQuery* request,
                                      ElNativeCheckinLedgerPlan* out) noexcept {
    if (const auto status=checkinLedgerThread();status!=EC_OK) return status;
    if (!request||!out||request->struct_size!=sizeof(*request)||request->struct_version!=EL_NATIVE_CHECKIN_LEDGER_VERSION||
        out->struct_size!=sizeof(*out)||out->struct_version!=EL_NATIVE_CHECKIN_LEDGER_VERSION||request->reserved||
        request->action<EL_NATIVE_CHECKIN_LEDGER_FIND_BOUND||request->action>EL_NATIVE_CHECKIN_LEDGER_PREVIEW_TODAY)
        return EC_INVALID_ARGUMENT;
    try {
        const auto access=request->action==EL_NATIVE_CHECKIN_LEDGER_BIND_TODAY?CheckinLedgerAccess::BindToday:
                          request->action==EL_NATIVE_CHECKIN_LEDGER_PREVIEW_TODAY?CheckinLedgerAccess::PreviewToday:
                          CheckinLedgerAccess::FindBound;
        const auto plan=life->prepareCheckinLedger(playerKey(request->player_id),playerKey(request->claim_id),
            playerKey(request->world_instance),wall(),access);
        if (plan.status!=Status::Ok) return ec(plan.status);
        if (!plan.found) return EC_NOT_FOUND;
        *out={sizeof(*out),EL_NATIVE_CHECKIN_LEDGER_VERSION,request->world_instance,request->player_id,
              request->claim_id,plan.day,plan.baseCoinMinor,plan.extraCoinMinor,plan.reputation,1,0};
        return EC_OK;
    } catch (...) {return EC_INTERNAL_ERROR;}
}
EcStatus EC_CALL linkCheckinLedger(const ElNativeCheckinLedgerProof* proof) noexcept {
    if (const auto status=checkinLedgerThread();status!=EC_OK) return status;
    if (!proof||proof->struct_size!=sizeof(*proof)||proof->struct_version!=EL_NATIVE_CHECKIN_LEDGER_VERSION||
        proof->plan.struct_size!=sizeof(proof->plan)||proof->plan.struct_version!=EL_NATIVE_CHECKIN_LEDGER_VERSION||
        proof->plan.plan_version!=1||proof->plan.reserved||
        proof->completed_at_unix_ms>static_cast<uint64_t>(std::numeric_limits<int64_t>::max()))
        return EC_INVALID_ARGUMENT;
    try {
        const auto& p=proof->plan;
        const CheckinLedgerPlan plan{Status::Ok,true,p.service_day,p.base_coin_minor,p.extra_coin_minor,p.reputation};
        return ec(life->recordCheckinLedger(playerKey(p.player_id),playerKey(p.claim_id),playerKey(p.world_instance),
            plan,playerKey(proof->core_receipt),static_cast<int64_t>(proof->completed_at_unix_ms)));
    } catch (...) {return EC_INTERNAL_ERROR;}
}
const ElNativeCheckinLedgerApi checkinLedgerApi{sizeof(checkinLedgerApi),EL_NATIVE_CHECKIN_LEDGER_VERSION,
    EL_NATIVE_CHECKIN_LEDGER_MAJOR,EL_NATIVE_CHECKIN_LEDGER_MINOR,lookupCheckinLedger,linkCheckinLedger};
EcStatus EC_CALL allowWorldInvitation(const ElWorldInvitePair* pair) noexcept {
    const auto* owner=nativeOwner.load(std::memory_order_acquire);
    if (!owner) return EC_NOT_READY;
    if (owner!=&thisThread) return EC_WRONG_THREAD;
    if (!pair || pair->struct_size!=sizeof(*pair) ||
        pair->struct_version!=EL_WORLD_INVITE_POLICY_STRUCT_VERSION) return EC_INVALID_ARGUMENT;
    try {
        const auto result=life->travelInvitationPolicy(playerKey(pair->first),playerKey(pair->second));
        // Deliberately no difference between pair rejection and other
        // unavailability when reporting to the inter-module consumer.
        return result==FriendStatus::Ok ? EC_OK : EC_DENIED;
    } catch (...) { return EC_DENIED; }
}
const ElWorldInvitePolicy worldInvitePolicy{sizeof(worldInvitePolicy),EL_WORLD_INVITE_POLICY_STRUCT_VERSION,
    EL_WORLD_INVITE_POLICY_MAJOR,EL_WORLD_INVITE_POLICY_MINOR,allowWorldInvitation};
EcStatus authorizeSelf(const EcPhase2Invocation& invocation,uint32_t operation,EcPhase2InvocationGrant& grant) {
    EcPhase2InvocationAuthorization request{};
    request.invocation=invocation.invocation; request.target=invocation.subject; request.operation=operation;
    request.asset=operation==EC_P2_OP_ASSET_READ?EC_P2_ASSET_REPUTATION:EC_P2_ASSET_NONE;
    const auto status=client.authorize(request,grant);
    if (status!=EC_OK) return status;
    return (grant.subject.low==invocation.subject.low && grant.subject.high==invocation.subject.high)?EC_OK:EC_DENIED;
}
const EternalCommissionsApi* publishedCommissions() {
    const EmServiceRequest request{sizeof(EmServiceRequest),EM_STRUCT_VERSION,view(ETERNAL_COMMISSIONS_SERVICE_ID),
        ETERNAL_COMMISSIONS_API_MAJOR,ETERNAL_COMMISSIONS_API_MINOR,0,0};
    EmServiceReference result{sizeof(EmServiceReference),EM_STRUCT_VERSION};
    if (host.query_service(host.instance,&request,&result)!=EM_OK || !result.table ||
        result.table_size<sizeof(EternalCommissionsApi) || result.api_major!=ETERNAL_COMMISSIONS_API_MAJOR)
        return nullptr;
    const auto* api=static_cast<const EternalCommissionsApi*>(result.table);
    if (api->struct_size<sizeof(*api)||api->struct_size>result.table_size||
        api->struct_version!=EM_STRUCT_VERSION||api->api_major!=ETERNAL_COMMISSIONS_API_MAJOR||
        !api->read_active||!api->list_active||!api->read_released) return nullptr;
    return api;
}
template<std::size_t N>
std::string_view bounded(const char (&text)[N]) {
    const auto end=std::find(text,text+N,'\0');
    return end==text+N?std::string_view{}:std::string_view(text,static_cast<std::size_t>(end-text));
}
EcStatus persistDefeats() {
    if (pendingDefeats.empty()) return EC_OK;
    if (!life) return EC_NOT_READY;
    const auto result=ec(life->applyCommissionKills(pendingDefeats));
    if (result==EC_OK) pendingDefeats.clear();
    return result;
}
EcStatus persistWheat() {
    if (pendingWheat.empty()) return EC_OK;
    if (!life) return EC_NOT_READY;
    const auto result=ec(life->applyMatureWheat(pendingWheat));
    if (result==EC_OK) pendingWheat.clear();
    return result;
}
EcStatus persistNaturalIron() {
    if (pendingNaturalIron.empty()) return EC_OK;
    if (!life) return EC_NOT_READY;
    const auto result=ec(life->applyNaturalIron(pendingNaturalIron));
    if (result==EC_OK) pendingNaturalIron.clear();
    return result;
}
EcStatus persistWalking() {
    if (pendingWalk.empty()) return EC_OK;
    if (!life) return EC_NOT_READY;
    // Seal the exact original contents before persistence so a retry cannot
    // amplify or alter an ambiguously committed ID.
    walkNeedsRetry=true;
    const auto status=ec(life->applyWalking(pendingWalk));
    if (status==EC_OK) {
        pendingWalk.clear();
        pendingWalkRemaining.clear();
        walkNeedsRetry=false;
    }
    return status;
}
bool verifiedCommissionEvent(std::uint32_t event) {
    return event==ETERNAL_COMMISSION_HOSTILE_MOB_DEFEATED || event==ETERNAL_COMMISSION_MATURE_CROP_HARVESTED ||
           event==ETERNAL_COMMISSION_OVERWORLD_DISTANCE_TRAVELLED || event==ETERNAL_COMMISSION_NATURAL_IRON_ORE_MINED;
}
EcStatus EC_CALL flushDefeats() noexcept {
    const auto* owner=nativeOwner.load(std::memory_order_acquire);
    if (!owner) return EC_NOT_READY;
    if (owner!=&thisThread) return EC_WRONG_THREAD;
    try {return persistDefeats();} catch (...) {return EC_INTERNAL_ERROR;}
}
EcStatus EC_CALL bindCommissionWorld(EcId128 world) noexcept {
    const auto* owner=nativeOwner.load(std::memory_order_acquire);
    if (!owner) return EC_NOT_READY;
    if (owner!=&thisThread) return EC_WRONG_THREAD;
    if (!world.low&&!world.high) return EC_INVALID_ARGUMENT;
    if ((commissionWorld.low||commissionWorld.high) &&
        (commissionWorld.low!=world.low||commissionWorld.high!=world.high)) return EC_DENIED;
    commissionWorld=world;
    return EC_OK;
}
const EternalCommissionRewardsApi* publishedCommissionRewards() {
    const EmServiceRequest request{sizeof(request),EM_STRUCT_VERSION,view(ETERNAL_COMMISSION_REWARDS_SERVICE_ID),
        ETERNAL_COMMISSION_REWARDS_API_MAJOR,ETERNAL_COMMISSION_REWARDS_API_MINOR,0,0};
    EmServiceReference ref{sizeof(ref),EM_STRUCT_VERSION};
    if (host.query_service(host.instance,&request,&ref)!=EM_OK || !ref.table || !ref.generation ||
        ref.table_size<sizeof(EternalCommissionRewardsApi) || ref.api_major!=ETERNAL_COMMISSION_REWARDS_API_MAJOR)
        return nullptr;
    const auto* api=static_cast<const EternalCommissionRewardsApi*>(ref.table);
    return api->struct_size>=sizeof(*api) && api->struct_size<=ref.table_size && api->struct_version==EM_STRUCT_VERSION &&
        api->api_major==ETERNAL_COMMISSION_REWARDS_API_MAJOR && api->read_released_terms?api:nullptr;
}
bool commissionName(std::string_view key) {
    return key.size()>11 && key.size()<ETERNAL_CONTENT_KEY_CAP && key.starts_with("commission-") &&
        key.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789-_")==key.npos;
}
std::optional<CommissionAward> readCommissionAward(const EternalCommissionRewardsApi& api,
        std::string_view key,std::uint64_t version) {
    EwCommissionRewardTerms terms{};
    if (api.read_released_terms(view(key),version,&terms)!=EM_OK || terms.version!=version ||
        bounded(terms.key)!=key || terms.coin_minor>ETERNAL_COMMISSION_REWARD_MAX_COIN_MINOR ||
        terms.reputation>ETERNAL_COMMISSION_REWARD_MAX_REPUTATION || terms.xp>ETERNAL_COMMISSION_REWARD_MAX_XP ||
        (!terms.coin_minor&&!terms.reputation&&!terms.xp)) return {};
    for (const auto reserved:terms.reserved) if (reserved) return {};
    return CommissionAward{static_cast<int64_t>(terms.coin_minor),static_cast<int64_t>(terms.reputation),
                           static_cast<int64_t>(terms.xp)};
}
struct CurrentAllClear {
    EcStatus status{EC_NOT_READY};
    CommissionAllClear eligibility;
};
// The caller supplies only a daily/weekly selector and an already verified own
// identity. Select from current Content, never from a user list or archived rows.
CurrentAllClear currentCommissionAllClear(std::string_view player,Period period) {
    if((!commissionWorld.high&&!commissionWorld.low)||!life)return {EC_NOT_READY};
    const auto* catalog=publishedCommissions();
    const auto* rewards=publishedCommissionRewards();
    if(!catalog||!rewards)return {EC_NOT_READY};
    if(period!=Period::Daily&&period!=Period::Weekly)return {EC_INVALID_ARGUMENT};
    const auto before=wall();
    const auto cycle=shanghaiCycle(before);
    if(cycle.day<0)return {EC_NOT_READY};
    const auto start=(period==Period::Daily?cycle.day:cycle.week)*msPerDay-14400000;
    const auto end=start+(period==Period::Daily?1:7)*msPerDay;
    if(start<=0)return {EC_NOT_READY};
    std::array<EwCommissionDefinition,4> current{};
    std::uint32_t count=0;
    const auto raw=static_cast<std::uint32_t>(period);
    if(catalog->list_active(raw,{},current.data(),static_cast<std::uint32_t>(current.size()),&count)!=EM_OK)
        return {EC_NOT_READY};
    if(count<3)return {EC_NOT_FOUND};
    if(count!=3)return {EC_CONFLICT}; // Never choose three out of four.
    std::array<ActiveCommissionAuthority,3> pins{};
    constexpr auto max=static_cast<std::uint64_t>(INT64_MAX);
    for(std::size_t i=0;i<pins.size();++i) {
        const auto& row=current[i];
        const auto key=bounded(row.content.key);
        if(!commissionName(key)||(i&&pins[i-1].pin.key>=key)||row.period!=raw||
           !verifiedCommissionEvent(row.event_kind)||!row.content.version||row.content.version>max||
           !row.content.published_at_unix_ms||row.content.published_at_unix_ms>static_cast<std::uint64_t>(before)||
           !row.goal||row.goal>1000000||row.starts_at_unix_ms!=static_cast<std::uint64_t>(start)||
           row.ends_at_unix_ms!=static_cast<std::uint64_t>(end)||
           std::any_of(std::begin(row.content.reserved),std::end(row.content.reserved),[](auto x){return x!=0;}))
            return {EC_CONFLICT};
        const auto exact=[&](const EwCommissionDefinition& item) {
            return bounded(item.content.key)==key&&item.content.version==row.content.version&&
                item.content.published_at_unix_ms==row.content.published_at_unix_ms&&
                item.period==row.period&&item.event_kind==row.event_kind&&item.goal==row.goal&&
                item.starts_at_unix_ms==row.starts_at_unix_ms&&item.ends_at_unix_ms==row.ends_at_unix_ms&&
                std::none_of(std::begin(item.content.reserved),std::end(item.content.reserved),[](auto x){return x!=0;});
        };
        EwCommissionDefinition active{},released{};
        if(catalog->read_active(view(key),&active)!=EM_OK||
           catalog->read_released(view(key),row.content.version,&released)!=EM_OK||
           !exact(active)||!exact(released))return {EC_CONFLICT};
        const auto award=readCommissionAward(*rewards,key,row.content.version);
        if(!award)return {EC_NOT_READY};
        pins[i]={{std::string(key),static_cast<std::int64_t>(row.content.version),
                   static_cast<std::int64_t>(row.goal),start,end,period},
                 *award,static_cast<std::int64_t>(row.content.published_at_unix_ms),row.event_kind};
    }
    const auto after=wall();
    if(after<before||after>=end)return {EC_EXPIRED};
    auto eligibility=life->recordCommissionAllClear(playerKey(commissionWorld),player,period,pins,after,wall);
    return {ec(eligibility.status),std::move(eligibility)};
}

EcStatus EC_CALL resolveCommissionReward(const ElCommissionRewardQuery* query,ElCommissionRewardPlan* out) noexcept {
    if (const auto status=checkinLedgerThread();status!=EC_OK) return status;
    if (!query || !out || query->struct_size!=sizeof(*query) || query->struct_version!=EL_COMMISSION_REWARD_VERSION ||
        out->struct_size!=sizeof(*out) || out->struct_version!=EL_COMMISSION_REWARD_VERSION || query->reserved ||
        (!query->player_id.high&&!query->player_id.low) || (!commissionWorld.high&&!commissionWorld.low) ||
        !sameClosureId(query->world_instance,commissionWorld) || query->definition_key.reserved)
        return EC_INVALID_ARGUMENT;
    try {
        const auto player=playerKey(query->player_id),world=playerKey(commissionWorld);
        CommissionRewardClaim result;
        if (query->action==EL_COMMISSION_REWARD_READ) {
            if (query->definition_key.length || query->definition_revision || (!query->claim_id.high&&!query->claim_id.low))
                return EC_INVALID_ARGUMENT;
            result=life->commissionRewardClaim(world,player,playerKey(query->claim_id));
        } else if (query->action==EL_COMMISSION_REWARD_PREPARE) {
            if (!query->definition_key.data || query->definition_key.length>=ETERNAL_CONTENT_KEY_CAP ||
                query->definition_revision<=0 || query->claim_id.high || query->claim_id.low) return EC_INVALID_ARGUMENT;
            const std::string_view key(query->definition_key.data,query->definition_key.length);
            if (!commissionName(key)) return EC_INVALID_ARGUMENT;
            const auto* catalog=publishedCommissions();
            const auto* terms=publishedCommissionRewards();
            if (!catalog || !terms) return EC_NOT_READY;
            const auto now=wall();
            const auto version=static_cast<std::uint64_t>(query->definition_revision);
            EwCommissionDefinition active{},pinned{};
            if (catalog->read_active(view(key),&active)!=EM_OK ||
                catalog->read_released(view(key),version,&pinned)!=EM_OK ||
                bounded(active.content.key)!=key || bounded(pinned.content.key)!=key || pinned.content.version!=version ||
                !verifiedCommissionEvent(pinned.event_kind) || active.event_kind!=pinned.event_kind ||
                active.period!=pinned.period || active.goal!=pinned.goal || active.starts_at_unix_ms!=pinned.starts_at_unix_ms ||
                active.ends_at_unix_ms!=pinned.ends_at_unix_ms || now<0 ||
                active.starts_at_unix_ms>static_cast<std::uint64_t>(now) ||
                active.ends_at_unix_ms<=static_cast<std::uint64_t>(now) ||
                active.ends_at_unix_ms>static_cast<std::uint64_t>(INT64_MAX) || !active.goal || active.goal>1000000 ||
                active.period<ETERNAL_COMMISSION_DAILY || active.period>ETERNAL_COMMISSION_EVENT) return EC_NOT_FOUND;
            const bool wheat=pinned.event_kind==ETERNAL_COMMISSION_MATURE_CROP_HARVESTED;
            const bool walking=pinned.event_kind==ETERNAL_COMMISSION_OVERWORLD_DISTANCE_TRAVELLED;
            const bool iron=pinned.event_kind==ETERNAL_COMMISSION_NATURAL_IRON_ORE_MINED;
            if (const auto saved=iron?persistNaturalIron():walking?persistWalking():wheat?persistWheat():persistDefeats();
                saved!=EC_OK) return saved;
            const auto reward=readCommissionAward(*terms,key,version);
            const auto live=active.content.version==version?reward:readCommissionAward(*terms,key,active.content.version);
            if (!reward || !live || *reward!=*live) return EC_NOT_FOUND;
            result=life->prepareCommissionReward(world,player,{std::string(key),query->definition_revision,
                static_cast<int64_t>(pinned.goal),static_cast<int64_t>(pinned.starts_at_unix_ms),
                static_cast<int64_t>(pinned.ends_at_unix_ms),static_cast<Period>(pinned.period)},*reward,now,
                iron?CommissionProof::NaturalIron:walking?CommissionProof::OverworldWalking:
                wheat?CommissionProof::MatureWheat:CommissionProof::HostileDefeat);
        } else return EC_INVALID_ARGUMENT;
        if (result.status!=Status::Ok) return ec(result.status);
        if (result.claimId.empty()) return EC_NOT_FOUND;
        if (result.claimId.size()!=32 || !commissionName(result.pin.key)) return EC_STORAGE_FAILURE;
        EcId128 claim{};
        const auto* start=result.claimId.data();
        const auto high=std::from_chars(start,start+16,claim.high,16),low=std::from_chars(start+16,start+32,claim.low,16);
        if (high.ec!=std::errc{} || low.ec!=std::errc{} || high.ptr!=start+16 || low.ptr!=start+32 ||
            (!claim.low&&!claim.high)) return EC_STORAGE_FAILURE;
        ElCommissionRewardPlan plan{sizeof(plan),EL_COMMISSION_REWARD_VERSION,query->player_id,commissionWorld,claim};
        std::memcpy(plan.definition_key,result.pin.key.data(),result.pin.key.size());
        plan.definition_revision=result.pin.version;plan.scope_start_ms=result.pin.startsAt;plan.scope_end_ms=result.pin.endsAt;
        plan.target=result.pin.target;plan.coin_minor=result.award.coinMinor;plan.reputation=result.award.reputation;
        plan.xp=result.award.xp;plan.prepared_at_unix_ms=result.preparedAt;
        *out=plan;
        return EC_OK;
    } catch (...) {return EC_INTERNAL_ERROR;}
}
EcStatus EC_CALL linkCommissionCore(const EcAuthorizedRewardResult* proof) noexcept {
    if (const auto status=checkinLedgerThread();status!=EC_OK) return status;
    if (!proof || proof->struct_size!=sizeof(*proof) || proof->struct_version!=EC_AUTHORIZED_REWARD_LEDGER_VERSION ||
        proof->purpose!=EC_AUTHORIZED_REWARD_COMMISSION || (proof->flags&~EC_AUTHORIZED_REWARD_REPLAYED) ||
        !sameClosureId(proof->world_instance,commissionWorld) || !sameClosureId(proof->origin_id,proof->authorization_id) ||
        proof->completed_at_unix_ms>static_cast<std::uint64_t>(INT64_MAX)) return EC_INVALID_ARGUMENT;
    try {
        return ec(life->linkCommissionReward(playerKey(commissionWorld),playerKey(proof->player_id),
            {playerKey(proof->authorization_id),playerKey(proof->scope_id),playerKey(proof->order_id),
             playerKey(proof->receipt_id),proof->definition_revision,proof->scope_start_ms,proof->scope_end_ms,
             proof->coin_minor,proof->reputation,static_cast<int64_t>(proof->completed_at_unix_ms)},wall()));
    } catch (...) {return EC_INTERNAL_ERROR;}
}
constexpr ElCommissionRewardApi commissionRewardApi{sizeof(ElCommissionRewardApi),EL_COMMISSION_REWARD_VERSION,
    EL_COMMISSION_REWARD_MAJOR,EL_COMMISSION_REWARD_MINOR,resolveCommissionReward,linkCommissionCore};
EcStatus EC_CALL closeCommissionReward(const ElCommissionFinalizeQuery* query,
        const EcAuthorizedRewardResult* wallet,ElCommissionFinalization* out) noexcept {
    if (const auto status=checkinLedgerThread();status!=EC_OK) return status;
    if (!query||!out||query->struct_size!=sizeof(*query)||query->struct_version!=EL_COMMISSION_FINALIZE_VERSION||
        out->struct_size!=sizeof(*out)||out->struct_version!=EL_COMMISSION_FINALIZE_VERSION||
        (!commissionWorld.high&&!commissionWorld.low)||!sameClosureId(query->world_instance,commissionWorld)||
        (!query->player_id.high&&!query->player_id.low)||(!query->claim_id.high&&!query->claim_id.low))
        return EC_INVALID_ARGUMENT;
    if (wallet&&(wallet->struct_size!=sizeof(*wallet)||wallet->struct_version!=EC_AUTHORIZED_REWARD_LEDGER_VERSION||
        wallet->purpose!=EC_AUTHORIZED_REWARD_COMMISSION||wallet->flags!=EC_AUTHORIZED_REWARD_REPLAYED||
        !sameClosureId(wallet->world_instance,commissionWorld)||!sameClosureId(wallet->player_id,query->player_id)||
        !sameClosureId(wallet->origin_id,query->claim_id)||!sameClosureId(wallet->authorization_id,query->claim_id)||
        wallet->completed_at_unix_ms>static_cast<uint64_t>(INT64_MAX))) return EC_INVALID_ARGUMENT;
    try {
        const auto claim=playerKey(query->claim_id);
        std::optional<CommissionCoreOriginal> proof;
        if (wallet) proof=CommissionCoreOriginal{claim,playerKey(wallet->scope_id),playerKey(wallet->order_id),
            playerKey(wallet->receipt_id),wallet->definition_revision,wallet->scope_start_ms,wallet->scope_end_ms,
            wallet->coin_minor,wallet->reputation,static_cast<int64_t>(wallet->completed_at_unix_ms)};
        const auto result=life->finalizeCommissionReward(playerKey(commissionWorld),playerKey(query->player_id),
            claim,proof?&*proof:nullptr,wall());
        if (result.status!=Status::Ok) return ec(result.status);
        if (!result.found) return EC_NOT_FOUND;
        if (!result.finalized) return EC_PENDING;
        if (result.closeId.size()!=32) return EC_STORAGE_FAILURE;
        EcId128 id{};
        const char* value=result.closeId.data();
        const auto hi=std::from_chars(value,value+16,id.high,16),lo=std::from_chars(value+16,value+32,id.low,16);
        if (hi.ec!=std::errc{}||lo.ec!=std::errc{}||hi.ptr!=value+16||lo.ptr!=value+32||
            (!id.high&&!id.low)) return EC_STORAGE_FAILURE;
        *out={sizeof(*out),EL_COMMISSION_FINALIZE_VERSION,query->player_id,commissionWorld,query->claim_id,id,
              result.finalizedAt,result.award.coinMinor,result.award.reputation,result.award.xp};
        // An all-clear latch cannot block or alter this original finalization.
        // A current self check can recover an interrupted eligibility write.
        try {
            const auto leg=life->commissionRewardClaim(playerKey(commissionWorld),playerKey(query->player_id),claim);
            const auto now=wall();
            if(leg.status==Status::Ok&&!leg.claimId.empty()&&leg.pin.startsAt<=now&&now<leg.pin.endsAt&&
               (leg.pin.period==Period::Daily||leg.pin.period==Period::Weekly))
                (void)currentCommissionAllClear(playerKey(query->player_id),leg.pin.period);
        }catch(...){}
        return EC_OK;
    } catch (...) {return EC_INTERNAL_ERROR;}
}
constexpr ElCommissionFinalizeApi commissionFinalizeApi{sizeof(ElCommissionFinalizeApi),
    EL_COMMISSION_FINALIZE_VERSION,EL_COMMISSION_FINALIZE_MAJOR,EL_COMMISSION_FINALIZE_MINOR,closeCommissionReward};

EcStatus collectCommissionPins(std::vector<CommissionPin>& pins,std::int64_t observedAt,
        std::uint32_t event,bool allowEqualPublication) {
    const auto* definitions=publishedCommissions();
    if (!definitions) return EC_NOT_READY;
    constexpr auto maxValue=static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max());
    for (std::uint32_t period=ETERNAL_COMMISSION_DAILY;period<=ETERNAL_COMMISSION_EVENT;++period) {
        std::array<EwCommissionDefinition,ETERNAL_CONTENT_MAX_PAGE> rows{};
        const auto maximum=period==ETERNAL_COMMISSION_EVENT?ETERNAL_CONTENT_MAX_PAGE:3u;
        std::uint32_t count{};
        if (definitions->list_active(period,{},rows.data(),maximum,&count)!=EM_OK ||
            count>maximum) return EC_STORAGE_FAILURE;
        if (count==maximum) {
            const auto last=bounded(rows[count-1].content.key);
            if (last.empty()) return EC_STORAGE_FAILURE;
            EwCommissionDefinition overflow{};
            std::uint32_t extra{};
            if (definitions->list_active(period,view(last),&overflow,1,&extra)!=EM_OK)
                return EC_STORAGE_FAILURE;
            if (extra) return EC_LIMIT_EXCEEDED;
        }
        for (std::uint32_t i=0;i<count;++i) {
            const auto& item=rows[i];
            if (item.event_kind!=event) continue;
            if (item.period!=period || item.content.version>maxValue || item.goal>maxValue ||
                item.starts_at_unix_ms>maxValue || item.ends_at_unix_ms>maxValue) return EC_ABI_MISMATCH;
            CommissionPin pin{std::string(bounded(item.content.key)),
                static_cast<std::int64_t>(item.content.version),static_cast<std::int64_t>(item.goal),
                static_cast<std::int64_t>(item.starts_at_unix_ms),static_cast<std::int64_t>(item.ends_at_unix_ms),
                static_cast<Period>(item.period)};
            const auto observed=static_cast<std::uint64_t>(observedAt),published=item.content.published_at_unix_ms;
            if (validCommissionPin(pin,observedAt)&&(published<observed||(allowEqualPublication&&published==observed)))
                pins.push_back(std::move(pin));
        }
    }
    return EC_OK;
}
EcStatus collectCommissionPins(VerifiedCommissionKill& fact,bool allowEqualPublication) {
    return collectCommissionPins(fact.definitions,fact.observedAt,ETERNAL_COMMISSION_HOSTILE_MOB_DEFEATED,
                                 allowEqualPublication);
}
EcStatus EC_CALL observeMatureWheat(const ElVerifiedMatureWheat* input) noexcept {
    if (const auto status=checkinLedgerThread();status!=EC_OK) return status;
    constexpr auto border=30000000;
    if (!input || input->struct_size!=sizeof(*input) || input->struct_version!=EL_COMMISSIONS_NATIVE_VERSION ||
        input->reserved || (!input->world_instance.high&&!input->world_instance.low) ||
        (!input->player_id.high&&!input->player_id.low) || input->observed_at_unix_ms<3*msPerDay ||
        input->x < -border || input->x>border || input->z < -border || input->z>border ||
        input->y < -2048 || input->y>2047) return EC_INVALID_ARGUMENT;
    if (!sameClosureId(input->world_instance,commissionWorld)) return EC_DENIED;
    try {
        const auto now=wall();
        if (input->observed_at_unix_ms>now || now-input->observed_at_unix_ms>2000) return EC_EXPIRED;
        VerifiedMatureWheat fact{playerKey(input->world_instance),playerKey(input->player_id),input->observed_at_unix_ms,
                                input->x,input->y,input->z,{}};
        if (const auto status=collectCommissionPins(fact.definitions,fact.observedAt,
                ETERNAL_COMMISSION_MATURE_CROP_HARVESTED,true);status!=EC_OK) return status;
        if (fact.definitions.empty()) return EC_OK;
        if (pendingWheat.size()>=128) if (const auto status=persistWheat();status!=EC_OK) return status;
        pendingWheat.push_back(std::move(fact));
        return EC_OK;
    } catch (...) {return EC_INTERNAL_ERROR;}
}
EcStatus EC_CALL flushMatureWheat() noexcept {
    if (const auto status=checkinLedgerThread();status!=EC_OK) return status;
    try {return persistWheat();} catch (...) {return EC_INTERNAL_ERROR;}
}
constexpr ElMatureWheatApi wheatIngress{sizeof(ElMatureWheatApi),EL_COMMISSIONS_NATIVE_VERSION,
    EL_COMMISSIONS_NATIVE_MAJOR, EL_COMMISSIONS_NATIVE_MINOR,observeMatureWheat,flushMatureWheat};
EcStatus EC_CALL applyStreakBundleLifecycle(const ElStreakPackageLifecycleRequest* q,
                                             ElStreakPackageLifecycleResult* out) noexcept {
    if (const auto ready=checkinLedgerThread();ready!=EC_OK)return ready;
    if (!q||!out||q->struct_size!=sizeof(*q)||q->struct_version!=EL_STREAK_PACKAGE_CLOSE_VERSION||q->reserved||
        out->struct_size!=sizeof(*out)||out->struct_version!=EL_STREAK_PACKAGE_CLOSE_VERSION||
        q->action>EL_STREAK_PACKAGE_LIFECYCLE_CLOSE)return EC_INVALID_ARGUMENT;
    try {
        using namespace eternal::sdk;
        const auto now=wall();
        const auto& o=q->original;
        if(!streakMaterialOriginalValid(o,now)||(o.tier!=3&&o.tier!=7))return EC_DENIED;
        const auto player=streakMaterialKey(o.player_id),world=streakMaterialKey(o.world_instance),
            origin=streakMaterialKey(o.origin_id);
        const auto ticket=streakMaterialId(q->ticket)?streakMaterialKey(q->ticket):std::string{};
        std::string epoch;
        if(q->action==EL_STREAK_PACKAGE_LIFECYCLE_START){
            if(!q->core_epoch||!q->session_generation||
               q->session_generation>static_cast<std::uint64_t>(INT64_MAX))return EC_INVALID_ARGUMENT;
            constexpr char digits[]="0123456789abcdef";
            epoch.assign(16,'0');
            for(unsigned i=0;i<16;++i)epoch[i]=digits[(q->core_epoch>>((15-i)*4))&15];
        }
        StreakBundleLifecycleInput input{};
        input.player=player;input.world=world;input.origin=origin;input.ticket=ticket;input.epoch=epoch;
        input.month=o.calendar_month;input.triggerDay=o.trigger_day;input.earnedAt=o.earned_at_unix_ms;
        input.tier=o.tier;input.originKind=o.origin_kind;input.action=q->action;
        input.generation=static_cast<std::int64_t>(q->session_generation);input.beforeXp=q->before_xp;
        if(q->action!=EL_STREAK_PACKAGE_LIFECYCLE_READ)
            input.policyDigest={q->policy_digest,sizeof(q->policy_digest)};
        std::string walletOrder,walletReceipt,attempt,permit;
        if(q->action==EL_STREAK_PACKAGE_LIFECYCLE_CLOSE) {
            const auto& w=q->wallet;const auto& x=q->xp;const auto& m=q->material;
            if(w.struct_size!=sizeof(w)||w.struct_version!=EC_STREAK_PACKAGE_VERSION||w.reserved||
               w.flags!=EC_STREAK_PACKAGE_ORIGINAL||!sameStreakMaterialOriginal(w.original,o)||
               w.coin_minor!=ec_streak_package_coin(o.tier,o.origin_kind)||
               w.reputation!=ec_streak_package_reputation(o.tier)||
               !streakMaterialId(w.order_id)||!streakMaterialId(w.receipt_id)||
               x.struct_size!=sizeof(x)||x.struct_version!=EC_STREAK_PACKAGE_VERSION||
               x.flags!=EL_STREAK_PACKAGE_XP_VERIFIED||x.reserved||!streakMaterialId(x.stage.attempt_id)||
               !streakMaterialId(x.permit_id)||x.reviewed_at_unix_ms<=x.observed_at_unix_ms||
               m.struct_size!=sizeof(m)||m.struct_version!=EC_STREAK_PACKAGE_VERSION||!m.stack_count||
               m.stack_count>EC_STREAK_MATERIAL_MAX_STACKS||m.saved_count!=m.stack_count||
               !streakMaterialSame(m.order_id,q->ticket)||
               !std::equal(std::begin(m.original_policy_digest),std::end(m.original_policy_digest),
                           std::begin(q->policy_digest))||m.prepared_at_unix_ms<w.committed_at_unix_ms)
                return EC_CONFLICT;
            walletOrder=streakMaterialKey(w.order_id);walletReceipt=streakMaterialKey(w.receipt_id);
            attempt=streakMaterialKey(x.stage.attempt_id);permit=streakMaterialKey(x.permit_id);
            input.walletOrder=walletOrder;input.walletReceipt=walletReceipt;input.xpAttempt=attempt;input.xpPermit=permit;
            input.walletAt=w.committed_at_unix_ms;input.xpReviewedAt=x.reviewed_at_unix_ms;
            input.materialDigest={m.saved_proof_digest,sizeof(m.saved_proof_digest)};
        }
        const auto proof=life->streakBundleLifecycle(input,now);
        if(proof.status!=Status::Ok)return ec(proof.status);
        ElStreakPackageLifecycleResult result{sizeof(result),EL_STREAK_PACKAGE_CLOSE_VERSION};
        result.created=proof.created?1u:0u;
        if(!proof.ticket.empty()){
            const auto value=commissionXpId(proof.ticket);
            if(!value||!streakMaterialId(*value)||proof.policyDigest.size()!=sizeof(result.policy_digest))
                return EC_STORAGE_FAILURE;
            result.started=1;result.ticket=*value;result.started_at_unix_ms=proof.startedAt;
            std::copy(proof.policyDigest.begin(),proof.policyDigest.end(),result.policy_digest);
        }
        if(!proof.completion.empty()){
            const auto value=commissionXpId(proof.completion);
            if(!value||!streakMaterialId(*value))return EC_STORAGE_FAILURE;
            result.completion=*value;result.closed_at_unix_ms=proof.closedAt;
        }
        *out=result;return EC_OK;
    }catch(...){return EC_STORAGE_FAILURE;}
}
const ElStreakPackageLifecycleApi streakBundleLifecycleApi{sizeof(streakBundleLifecycleApi),
    EL_STREAK_PACKAGE_CLOSE_VERSION,EL_STREAK_PACKAGE_CLOSE_MAJOR,EL_STREAK_PACKAGE_CLOSE_MINOR,
    applyStreakBundleLifecycle};
EcStatus EC_CALL readStreakMaterialOriginal(const ElStreakMaterialQuery* q,
                                                ElStreakMaterialOriginal* out) noexcept {
    using namespace eternal::sdk;
    if(const auto status=checkinLedgerThread();status!=EC_OK)return status;
    if(!q||!out||q->struct_size!=sizeof(*q)||q->struct_version!=EC_STREAK_MATERIAL_POLICY_VERSION||
       out->struct_size!=sizeof(*out)||out->struct_version!=EC_STREAK_MATERIAL_POLICY_VERSION||
       q->reserved||!streakMaterialId(q->player_id)||!streakMaterialId(q->world_instance)||
       !streakMaterialKind(q->tier)||!streakMaterialValidMonth(q->calendar_month))return EC_INVALID_ARGUMENT;
    try {
        const auto time=wall();
        if(streakMaterialMonth(time)!=q->calendar_month)return EC_EXPIRED;
        const auto original=life->streakMaterialOriginal(playerKey(q->player_id),playerKey(q->world_instance),
                                                        q->calendar_month,q->tier,time);
        if(original.status!=Status::Ok)return ec(original.status);
        if(original.origin.empty())return EC_NOT_FOUND;
        const auto id=commissionXpId(original.origin);
        if(!id||!streakMaterialId(*id))return EC_STORAGE_FAILURE;
        const ElStreakMaterialOriginal result{sizeof(result),EC_STREAK_MATERIAL_POLICY_VERSION,q->tier,
            static_cast<std::uint32_t>(original.makeup?EL_STREAK_MATERIAL_MAKEUP:EL_STREAK_MATERIAL_ORDINARY),
            q->player_id,q->world_instance,*id,q->calendar_month,original.triggerDay,original.earnedAt,
            streakMaterialKind(q->tier),0};
        if(!streakMaterialOriginalValid(result,time))return EC_STORAGE_FAILURE;
        *out=result;return EC_OK;
    }catch(...){return EC_STORAGE_FAILURE;}
}
const ElStreakMaterialOriginalApi streakMaterialOriginalApi{sizeof(streakMaterialOriginalApi),
    EC_STREAK_MATERIAL_POLICY_VERSION,EC_STREAK_MATERIAL_POLICY_MAJOR,EC_STREAK_MATERIAL_POLICY_MINOR,
    readStreakMaterialOriginal};

EcStatus EC_CALL findStreakPackage(const ElStreakMaterialOriginal* original,EcStreakPackageRequest* out) noexcept {
    if(const auto status=checkinLedgerThread();status!=EC_OK)return status;
    if(!original||!out||out->struct_size!=sizeof(*out)||out->struct_version!=EC_STREAK_PACKAGE_VERSION)
        return EC_INVALID_ARGUMENT;
    try {
        std::string order,digest;
        const auto status=life->streakPackage(*original,{},{},wall(),order,digest);
        if(status!=Status::Ok)return ec(status);
        if(order.empty())return EC_NOT_FOUND;
        const auto id=commissionXpId(order);
        if(!id||!eternal::sdk::streakMaterialId(*id)||digest.size()!=64)return EC_STORAGE_FAILURE;
        EcStreakPackageRequest result{sizeof(result),EC_STREAK_PACKAGE_VERSION,*original,*id,{}};
        std::copy(digest.begin(),digest.end(),result.original_policy_digest);
        *out=result;return EC_OK;
    }catch(...){return EC_STORAGE_FAILURE;}
}
EcStatus EC_CALL admitNewStreakPackage(const EcStreakPackageRequest* q) noexcept {
    if(const auto status=checkinLedgerThread();status!=EC_OK)return status;
    if(!q||q->struct_size!=sizeof(*q)||q->struct_version!=EC_STREAK_PACKAGE_VERSION||
       !eternal::sdk::streakMaterialId(q->order_id))return EC_INVALID_ARGUMENT;
    try {
        std::string order,digest;
        return ec(life->streakPackage(q->original,playerKey(q->order_id),
            {q->original_policy_digest,64},wall(),order,digest));
    }catch(...){return EC_STORAGE_FAILURE;}
}
const ElStreakPackageApi streakPackageApi{sizeof(streakPackageApi),EC_STREAK_PACKAGE_VERSION,
    EC_STREAK_PACKAGE_MAJOR,EC_STREAK_PACKAGE_MINOR,findStreakPackage,admitNewStreakPackage};

EcStatus EC_CALL readStreak15(const ElStreak15Query* input,ElStreak15Original* out) noexcept {
    if (const auto status=checkinLedgerThread();status!=EC_OK) return status;
    if (!input||!out||input->struct_size!=sizeof(*input)||out->struct_size!=sizeof(*out)||
        input->struct_version!=EC_STREAK15_VERSION||out->struct_version!=EC_STREAK15_VERSION||
        (!input->player_id.high&&!input->player_id.low)||(!input->world_instance.high&&!input->world_instance.low))
        return EC_INVALID_ARGUMENT;
    try {
        const auto row=life->streak15Original(playerKey(input->player_id),playerKey(input->world_instance),
                                              input->calendar_month,wall());
        if (row.status!=Status::Ok) return ec(row.status);
        if (row.origin.empty()) return EC_NOT_FOUND;
        EcId128 id{};
        const char* head=row.origin.data();
        const auto hi=std::from_chars(head,head+16,id.high,16),lo=std::from_chars(head+16,head+32,id.low,16);
        if (hi.ec!=std::errc{}||lo.ec!=std::errc{}||hi.ptr!=head+16||lo.ptr!=head+32||(!id.high&&!id.low))
            return EC_STORAGE_FAILURE;
        *out={sizeof(*out),EC_STREAK15_VERSION,static_cast<std::uint32_t>(row.madeByMakeup?EL_STREAK15_MAKEUP:EL_STREAK15_ORDINARY),
              EC_STREAK15_TIER,input->player_id,input->world_instance,id,row.calendarMonth,row.triggerDay,row.earnedAt,
              row.coinMinor,row.reputation,row.xp};
        return EC_OK;
    } catch (...) {return EC_INTERNAL_ERROR;}
}
constexpr ElStreak15OriginalApi streak15OriginalApi{sizeof(ElStreak15OriginalApi),EC_STREAK15_VERSION,
    EC_STREAK15_MAJOR,EC_STREAK15_MINOR,readStreak15};
std::optional<Streak15XpSource> streak15XpSource(const EcStreak15WalletResult* wallet) {
    if(!wallet||wallet->struct_size!=sizeof(*wallet)||wallet->struct_version!=EC_STREAK15_VERSION||
       wallet->flags!=EC_STREAK15_ORIGINAL||wallet->reserved)return {};
    const auto& o=wallet->original;
    const bool makeup=o.origin_kind==EL_STREAK15_MAKEUP;
    const auto zero=[](EcId128 id){return !id.high&&!id.low;};
    if(o.struct_size!=sizeof(o)||o.struct_version!=EC_STREAK15_VERSION||o.tier!=EC_STREAK15_TIER||
       (!makeup&&o.origin_kind!=EL_STREAK15_ORDINARY)||zero(o.player_id)||zero(o.world_instance)||zero(o.origin_id)||
       zero(wallet->order_id)||zero(wallet->receipt_id)||sameClosureId(wallet->order_id,wallet->receipt_id)||
       o.coin_minor!=(makeup?0:EC_STREAK15_STANDARD_COIN)||o.xp!=EC_STREAK15_XP||o.reputation!=EC_STREAK15_REPUTATION||
       wallet->coin_after<o.coin_minor||wallet->reputation_after<o.reputation)return {};
    return Streak15XpSource{playerKey(o.player_id),playerKey(o.world_instance),playerKey(o.origin_id),
        playerKey(wallet->order_id),playerKey(wallet->receipt_id),o.calendar_month,o.trigger_day,o.earned_at_unix_ms,
        wallet->committed_at_unix_ms,makeup};
}
bool streak15XpReadId(std::string_view raw,EcId128& out) {
    if(raw.size()!=32)return false;
    const auto* head=raw.data();
    const auto hi=std::from_chars(head,head+16,out.high,16),lo=std::from_chars(head+16,head+32,out.low,16);
    return hi.ec==std::errc{}&&lo.ec==std::errc{}&&hi.ptr==head+16&&lo.ptr==head+32&&(out.high||out.low);
}
std::string streak15XpEpochKey(std::uint64_t value) {return playerKey({value,0}).substr(16);}
std::optional<Streak15XpLease> streak15XpLease(const EcStreak15WalletResult& wallet,const EcStreak15XpPermit* p) {
    if(!p||p->struct_size!=sizeof(*p)||p->struct_version!=EC_STREAK15_VERSION||
       p->flags!=EC_STREAK15_XP_FRESH||p->reserved||p->xp!=EC_STREAK15_XP||
       p->calendar_month!=wallet.original.calendar_month||!sameClosureId(p->player_id,wallet.original.player_id)||
       !sameClosureId(p->world_instance,wallet.original.world_instance)||!sameClosureId(p->origin_id,wallet.original.origin_id)||
       !sameClosureId(p->wallet_order,wallet.order_id)||!sameClosureId(p->wallet_receipt,wallet.receipt_id)||
       p->stage.struct_size!=sizeof(p->stage)||p->stage.struct_version!=EC_STREAK15_VERSION||
       p->stage.reserved0||p->stage.reserved1||!p->stage.core_epoch||!p->stage.session_generation||
       p->stage.session_generation>static_cast<std::uint64_t>(INT64_MAX))return {};
    return Streak15XpLease{playerKey(p->permit_id),playerKey(p->stage.attempt_id),streak15XpEpochKey(p->stage.core_epoch),
        static_cast<std::int64_t>(p->stage.session_generation),p->stage.before_xp,p->stage.staged_at_unix_ms,
        p->issued_at_unix_ms,p->expires_at_unix_ms};
}
template<typename Row>
EcStatus writeStreakXpProgress(const Row& row,ElStreak15XpProgress* out) {
    if(row.status!=Status::Ok)return ec(row.status);
    if(row.lease.attempt.empty())return EC_NOT_FOUND;
    ElStreak15XpProgress proof{sizeof(proof),EC_STREAK15_VERSION};
    if(row.created)proof.flags|=EL_STREAK15_XP_CREATED;
    if(row.reviewedAt)proof.flags|=EL_STREAK15_XP_VERIFIED;
    proof.stage.struct_size=sizeof(proof.stage);proof.stage.struct_version=EC_STREAK15_VERSION;
    if(!streak15XpReadId(row.lease.attempt,proof.stage.attempt_id))return EC_STORAGE_FAILURE;
    const auto* raw=row.lease.epoch.data();
    if(row.lease.epoch.size()!=16||std::from_chars(raw,raw+16,proof.stage.core_epoch,16).ptr!=raw+16||
       !proof.stage.core_epoch||row.lease.generation<=0)return EC_STORAGE_FAILURE;
    proof.stage.session_generation=static_cast<std::uint64_t>(row.lease.generation);
    proof.stage.before_xp=row.lease.before;proof.stage.staged_at_unix_ms=row.lease.stagedAt;
    if(!row.lease.permit.empty()&&!streak15XpReadId(row.lease.permit,proof.permit_id))return EC_STORAGE_FAILURE;
    proof.observed_at_unix_ms=row.observedAt;proof.reviewed_at_unix_ms=row.reviewedAt;*out=proof;
    return EC_OK;
}
EcStatus EC_CALL stageStreak15Xp(const ElStreak15XpRequest* input,ElStreak15XpProgress* out) noexcept {
    if(const auto status=checkinLedgerThread();status!=EC_OK)return status;
    if(!input||!out||input->struct_size!=sizeof(*input)||out->struct_size!=sizeof(*out)||
       input->struct_version!=EC_STREAK15_VERSION||out->struct_version!=EC_STREAK15_VERSION||input->reserved||
       (input->action!=EL_STREAK15_XP_READ&&input->action!=EL_STREAK15_XP_STAGE)||!input->core_epoch||
       !input->session_generation||input->session_generation>static_cast<std::uint64_t>(INT64_MAX))
        return EC_INVALID_ARGUMENT;
    try {
        const auto original=streak15XpSource(&input->wallet);
        if(!original)return EC_CONFLICT;
        const auto row=life->streak15Xp(*original,streak15XpEpochKey(input->core_epoch),
            static_cast<std::int64_t>(input->session_generation),input->before_xp,wall(),
            input->action==EL_STREAK15_XP_STAGE);
        return writeStreakXpProgress(row,out);
    } catch(...) {return EC_INTERNAL_ERROR;}
}
EcStatus EC_CALL pinStreak15Xp(const EcStreak15WalletResult* wallet,const EcStreak15XpPermit* permit) noexcept {
    if(const auto status=checkinLedgerThread();status!=EC_OK)return status;
    try {
        const auto s=streak15XpSource(wallet);
        if(!s)return EC_CONFLICT;
        const auto lease=streak15XpLease(*wallet,permit);
        if(!lease)return EC_CONFLICT;
        return ec(life->pinStreak15Xp(*s,*lease,wall()));
    } catch(...) {return EC_INTERNAL_ERROR;}
}
EcStatus EC_CALL observeStreak15Xp(const EcStreak15WalletResult* wallet,const EcStreak15XpPermit* permit,
                                  std::int64_t after) noexcept {
    if(const auto status=checkinLedgerThread();status!=EC_OK)return status;
    try {
        const auto s=streak15XpSource(wallet);
        if(!s)return EC_CONFLICT;
        const auto lease=streak15XpLease(*wallet,permit);
        if(!lease)return EC_CONFLICT;
        return ec(life->observeStreak15Xp(*s,*lease,after,wall()));
    } catch(...) {return EC_INTERNAL_ERROR;}
}
constexpr ElStreak15XpApi streak15XpApi{sizeof(ElStreak15XpApi),EC_STREAK15_VERSION,
    EC_STREAK15_MAJOR,EC_STREAK15_MINOR,stageStreak15Xp,pinStreak15Xp,observeStreak15Xp};
std::optional<StreakPackageXpSource> streakPackageXpSource(const EcStreakPackageWalletResult* wallet) {
    if(!wallet||wallet->struct_size!=sizeof(*wallet)||wallet->struct_version!=EC_STREAK_PACKAGE_VERSION||
       wallet->flags!=EC_STREAK_PACKAGE_ORIGINAL||wallet->reserved)return {};
    const auto& o=wallet->original;
    if(!eternal::sdk::streakMaterialOriginalValid(o,o.earned_at_unix_ms)||
       !eternal::sdk::streakMaterialId(wallet->order_id)||!eternal::sdk::streakMaterialId(wallet->receipt_id)||
       sameClosureId(wallet->order_id,wallet->receipt_id)||
       wallet->coin_minor!=ec_streak_package_coin(o.tier,o.origin_kind)||
       wallet->reputation!=ec_streak_package_reputation(o.tier)||
       wallet->coin_after<wallet->coin_minor||wallet->reputation_after<wallet->reputation)return {};
    return StreakPackageXpSource{playerKey(o.player_id),playerKey(o.world_instance),playerKey(o.origin_id),
        playerKey(wallet->order_id),playerKey(wallet->receipt_id),o.calendar_month,o.trigger_day,o.earned_at_unix_ms,
        wallet->committed_at_unix_ms,o.tier,o.origin_kind==EL_STREAK_MATERIAL_MAKEUP};
}
std::optional<Streak15XpLease> streakPackageXpLease(const EcStreakPackageWalletResult& wallet,
                                                    const EcStreakPackageXpPermit* p) {
    if(!p||p->struct_size!=sizeof(*p)||p->struct_version!=EC_STREAK_PACKAGE_VERSION||
       p->flags!=EC_STREAK_PACKAGE_XP_FRESH||p->tier!=wallet.original.tier||p->xp!=ec_streak_package_xp(p->tier)||
       p->calendar_month!=wallet.original.calendar_month||!sameClosureId(p->player_id,wallet.original.player_id)||
       !sameClosureId(p->world_instance,wallet.original.world_instance)||!sameClosureId(p->origin_id,wallet.original.origin_id)||
       !sameClosureId(p->wallet_order,wallet.order_id)||!sameClosureId(p->wallet_receipt,wallet.receipt_id)||
       p->stage.struct_size!=sizeof(p->stage)||p->stage.struct_version!=EC_STREAK_PACKAGE_VERSION||
       p->stage.reserved0||p->stage.reserved1||!p->stage.core_epoch||!p->stage.session_generation||
       p->stage.session_generation>static_cast<std::uint64_t>(INT64_MAX))return {};
    return Streak15XpLease{playerKey(p->permit_id),playerKey(p->stage.attempt_id),streak15XpEpochKey(p->stage.core_epoch),
        static_cast<std::int64_t>(p->stage.session_generation),p->stage.before_xp,p->stage.staged_at_unix_ms,
        p->issued_at_unix_ms,p->expires_at_unix_ms};
}
EcStatus EC_CALL stageStreakPackageXp(const ElStreakPackageXpRequest* input,ElStreakPackageXpProgress* out) noexcept {
    if(const auto status=checkinLedgerThread();status!=EC_OK)return status;
    if(!input||!out||input->struct_size!=sizeof(*input)||out->struct_size!=sizeof(*out)||
       input->struct_version!=EC_STREAK_PACKAGE_VERSION||out->struct_version!=EC_STREAK_PACKAGE_VERSION||input->reserved||
       (input->action!=EL_STREAK_PACKAGE_XP_READ&&input->action!=EL_STREAK_PACKAGE_XP_STAGE)||!input->core_epoch||
       !input->session_generation||input->session_generation>static_cast<std::uint64_t>(INT64_MAX))
        return EC_INVALID_ARGUMENT;
    try {
        const auto original=streakPackageXpSource(&input->wallet);
        if(!original)return EC_CONFLICT;
        const auto row=life->streakPackageXp(*original,streak15XpEpochKey(input->core_epoch),
            static_cast<std::int64_t>(input->session_generation),input->before_xp,wall(),
            input->action==EL_STREAK_PACKAGE_XP_STAGE);
        return writeStreakXpProgress(row,out);
    } catch(...) {return EC_INTERNAL_ERROR;}
}
EcStatus EC_CALL pinStreakPackageXp(const EcStreakPackageWalletResult* wallet,const EcStreakPackageXpPermit* permit) noexcept {
    if(const auto status=checkinLedgerThread();status!=EC_OK)return status;
    try {
        const auto s=streakPackageXpSource(wallet);
        if(!s)return EC_CONFLICT;
        const auto lease=streakPackageXpLease(*wallet,permit);
        return lease?ec(life->pinStreakPackageXp(*s,*lease,wall())):EC_CONFLICT;
    } catch(...) {return EC_INTERNAL_ERROR;}
}
EcStatus EC_CALL observeStreakPackageXp(const EcStreakPackageWalletResult* wallet,const EcStreakPackageXpPermit* permit,
                                       std::int64_t after) noexcept {
    if(const auto status=checkinLedgerThread();status!=EC_OK)return status;
    try {
        const auto s=streakPackageXpSource(wallet);
        if(!s)return EC_CONFLICT;
        const auto lease=streakPackageXpLease(*wallet,permit);
        return lease?ec(life->observeStreakPackageXp(*s,*lease,after,wall())):EC_CONFLICT;
    } catch(...) {return EC_INTERNAL_ERROR;}
}
EcStatus EC_CALL readyStreakPackageXp(const ElStreakMaterialOriginal* o,std::int64_t before) noexcept {
    if(const auto status=checkinLedgerThread();status!=EC_OK)return status;
    try {
        const auto now=static_cast<std::int64_t>(wall());
        if(!o||!eternal::sdk::streakMaterialOriginalValid(*o,now))return EC_CONFLICT;
        return ec(life->streakPackageXpReady(playerKey(o->player_id),playerKey(o->world_instance),playerKey(o->origin_id),
            o->calendar_month,o->trigger_day,o->earned_at_unix_ms,o->tier,o->origin_kind==EL_STREAK_MATERIAL_MAKEUP,
            before,now));
    } catch(...) {return EC_INTERNAL_ERROR;}
}
constexpr ElStreakPackageXpApi streakPackageXpApi{sizeof(ElStreakPackageXpApi),EC_STREAK_PACKAGE_VERSION,
    EC_STREAK_PACKAGE_MAJOR,EC_STREAK_PACKAGE_MINOR,stageStreakPackageXp,pinStreakPackageXp,observeStreakPackageXp,
    readyStreakPackageXp};
EcStatus EC_CALL applyStreak15Lifecycle(const ElStreak15LifecycleRequest* input,ElStreak15LifecycleResult* out) noexcept {
    if(const auto status=checkinLedgerThread();status!=EC_OK)return status;
    if(!input||!out||input->struct_size!=sizeof(*input)||out->struct_size!=sizeof(*out)||
       input->struct_version!=EC_STREAK15_VERSION||out->struct_version!=EC_STREAK15_VERSION||
       input->reserved||input->action>EL_STREAK15_CLOSE)return EC_INVALID_ARGUMENT;
    try {
        const auto& o=input->original;
        const bool makeup=o.origin_kind==EL_STREAK15_MAKEUP;
        const auto present=[](EcId128 v){return v.high||v.low;};
        if(o.struct_size!=sizeof(o)||o.struct_version!=EC_STREAK15_VERSION||o.tier!=EC_STREAK15_TIER||
           (!makeup&&o.origin_kind!=EL_STREAK15_ORDINARY)||!present(o.player_id)||!present(o.world_instance)||
           !present(o.origin_id)||o.coin_minor!=(makeup?0:EC_STREAK15_STANDARD_COIN)||
           o.reputation!=EC_STREAK15_REPUTATION||o.xp!=EC_STREAK15_XP)return EC_CONFLICT;
        Streak15LifecycleInput q{};
        q.source={playerKey(o.player_id),playerKey(o.world_instance),playerKey(o.origin_id),{},{},
            o.calendar_month,o.trigger_day,o.earned_at_unix_ms,0,makeup};
        const auto action=static_cast<Streak15LifecycleAction>(input->action);
        if(action==Streak15LifecycleAction::Start) {
            if(!input->core_epoch||!input->session_generation||input->session_generation>static_cast<uint64_t>(INT64_MAX)||
               !present(input->confirmation_ticket))return EC_INVALID_ARGUMENT;
            q.ticket=playerKey(input->confirmation_ticket);q.epoch=streak15XpEpochKey(input->core_epoch);
            q.generation=static_cast<int64_t>(input->session_generation);q.before=input->before_xp;
        } else if(input->core_epoch||input->session_generation||input->before_xp||present(input->confirmation_ticket))
            return EC_INVALID_ARGUMENT;
        if(action==Streak15LifecycleAction::Verify||action==Streak15LifecycleAction::Close) {
            const auto wallet=streak15XpSource(&input->wallet);
            if(!wallet||wallet->player!=q.source.player||wallet->world!=q.source.world||wallet->origin!=q.source.origin||
               wallet->month!=q.source.month||wallet->day!=q.source.day||wallet->earnedAt!=q.source.earnedAt||
               wallet->makeup!=q.source.makeup)return EC_CONFLICT;
            const auto& x=input->xp;const auto& stage=x.stage;
            if(x.struct_size!=sizeof(x)||x.struct_version!=EC_STREAK15_VERSION||x.flags!=EL_STREAK15_XP_VERIFIED||
               x.reserved||!present(x.permit_id)||!present(stage.attempt_id)||x.observed_at_unix_ms<=0||
               x.reviewed_at_unix_ms<=x.observed_at_unix_ms||stage.struct_size!=sizeof(stage)||
               stage.struct_version!=EC_STREAK15_VERSION||stage.reserved0||stage.reserved1||!stage.core_epoch||
               !stage.session_generation||stage.session_generation>static_cast<uint64_t>(INT64_MAX))
                return EC_CONFLICT;
            q.source=*wallet;
            q.lease={playerKey(x.permit_id),playerKey(stage.attempt_id),streak15XpEpochKey(stage.core_epoch),
                static_cast<int64_t>(stage.session_generation),stage.before_xp,stage.staged_at_unix_ms};
            q.observedAt=x.observed_at_unix_ms;q.reviewedAt=x.reviewed_at_unix_ms;
        } else if(input->wallet.struct_size||input->xp.struct_size)return EC_INVALID_ARGUMENT;
        const auto result=life->streak15Lifecycle(q,wall(),action);
        if(result.status!=Status::Ok)return ec(result.status);
        ElStreak15LifecycleResult row{sizeof(row),EC_STREAK15_VERSION};
        row.player_id=o.player_id;row.world_instance=o.world_instance;row.origin_id=o.origin_id;
        row.calendar_month=o.calendar_month;row.started_at_unix_ms=result.startedAt;row.closed_at_unix_ms=result.closedAt;
        if(result.startedAt) {
            if(!streak15XpReadId(result.ticket,row.confirmation_ticket))return EC_STORAGE_FAILURE;
            row.flags|=EL_STREAK15_STARTED;
            if(result.startCreated)row.flags|=EL_STREAK15_NEW_START;
        }
        if(result.closedAt) {
            if(!streak15XpReadId(result.completion,row.completion_id))return EC_STORAGE_FAILURE;
            row.flags|=EL_STREAK15_CLOSED;
            if(result.closeCreated)row.flags|=EL_STREAK15_NEW_CLOSE;
        }
        *out=row;return EC_OK;
    }catch(...){return EC_INTERNAL_ERROR;}
}
constexpr ElStreak15LifecycleApi streak15LifecycleApi{sizeof(ElStreak15LifecycleApi),EC_STREAK15_VERSION,
    EC_STREAK15_MAJOR,EC_STREAK15_MINOR,applyStreak15Lifecycle};
EcStatus EC_CALL observeNaturalIron(const ElVerifiedNaturalIron* input) noexcept {
    if (const auto status=checkinLedgerThread();status!=EC_OK) return status;
    constexpr int border=30000000;
    if (!input||input->struct_size!=sizeof(*input)||input->struct_version!=EL_COMMISSIONS_NATIVE_VERSION||
        input->ore_kind<1||input->ore_kind>2||(!input->player_id.high&&!input->player_id.low)||
        (!input->world_instance.high&&!input->world_instance.low)||input->observed_at_unix_ms<3*msPerDay||
        input->x < -border||input->x>border||input->z < -border||input->z>border||input->y < -2048||input->y>2047)
        return EC_INVALID_ARGUMENT;
    if (!sameClosureId(input->world_instance,commissionWorld)) return EC_DENIED;
    try {
        const auto now=wall();
        if (input->observed_at_unix_ms>now||now-input->observed_at_unix_ms>2000) return EC_EXPIRED;
        VerifiedNaturalIron fact{playerKey(input->world_instance),playerKey(input->player_id),
            input->observed_at_unix_ms,input->x,input->y,input->z,input->ore_kind,{}};
        if (const auto status=collectCommissionPins(fact.definitions,fact.observedAt,
                ETERNAL_COMMISSION_NATURAL_IRON_ORE_MINED,false);status!=EC_OK) return status;
        if (fact.definitions.empty()) return EC_OK;
        if (pendingNaturalIron.size()>=128) if (const auto status=persistNaturalIron();status!=EC_OK) return status;
        pendingNaturalIron.push_back(std::move(fact));
        return EC_OK;
    } catch (...) {return EC_INTERNAL_ERROR;}
}
EcStatus EC_CALL flushNaturalIron() noexcept {
    if (const auto status=checkinLedgerThread();status!=EC_OK) return status;
    try {return persistNaturalIron();} catch (...) {return EC_INTERNAL_ERROR;}
}
constexpr ElNaturalIronApi naturalIronIngress{sizeof(ElNaturalIronApi),EL_COMMISSIONS_NATIVE_VERSION,
    EL_COMMISSIONS_NATIVE_MAJOR,EL_COMMISSIONS_NATIVE_MINOR,observeNaturalIron,flushNaturalIron};
EcStatus submitWalkingSlice(const ElVerifiedWalkSlice* input,std::span<const CommissionPin> pins,std::int64_t now) {
    if (walkNeedsRetry||pendingWalk.size()>230||
        std::any_of(pendingWalk.begin(),pendingWalk.end(),[&](const auto& f) {
            return now-f.firstAt>=89000||f.milliblocks>890000;
        })) if (const auto status=persistWalking();status!=EC_OK) return status;
    const auto player=playerKey(input->player_id),world=playerKey(input->world_instance);
    bool completed=false;
    for (const auto& pin:pins) {
        if (!validCommissionPin(pin,input->last_at_unix_ms)||!validCommissionPin(pin,now)) continue;
        auto found=std::find_if(pendingWalk.begin(),pendingWalk.end(),[&](const auto& f) {
            return f.player==player&&f.world==world&&f.pin.key==pin.key&&f.pin.period==pin.period&&
                   f.pin.startsAt==pin.startsAt&&f.pin.endsAt==pin.endsAt&&f.pin.version==pin.version&&
                   f.pin.target==pin.target;
        });
        if (found==pendingWalk.end()) {
            const auto remaining=life->commissionWalkRemaining(world,player,pin);
            if (remaining.status==Status::Conflict) continue;
            if (remaining.status!=Status::Ok) return ec(remaining.status);
            if (!remaining.milliblocks) continue;
            std::random_device entropy;
            const auto word=[&](){return (static_cast<std::uint64_t>(entropy())<<32)|entropy();};
            const EcId128 id{word(),word()};
            if (!id.high&&!id.low) return EC_INTERNAL_ERROR;
            pendingWalk.reserve(pendingWalk.size()+1);
            pendingWalkRemaining.reserve(pendingWalkRemaining.size()+1);
            pendingWalk.push_back({playerKey(id),world,player,pin,input->first_at_unix_ms,input->last_at_unix_ms,
                                   input->milliblocks});
            pendingWalkRemaining.push_back(remaining.milliblocks);
            completed|=input->milliblocks>=remaining.milliblocks;
        } else {
            if (input->first_at_unix_ms<=found->lastAt) continue; // No overlap or reverse clocks.
            const auto index=static_cast<std::size_t>(found-pendingWalk.begin());
            found->lastAt=input->last_at_unix_ms;
            found->milliblocks+=input->milliblocks;
            completed|=found->milliblocks>=pendingWalkRemaining[index];
        }
    }
    return completed?persistWalking():EC_OK;
}
// One fresh publication snapshot for the whole game-thread drain, no catalog
// query per step or stale cache across withdrawal/version changes.
EcStatus EC_CALL observeWalking(const ElVerifiedWalkSlice* slices,std::uint32_t count) noexcept {
    if (const auto status=checkinLedgerThread();status!=EC_OK) return status;
    if (!slices||!count||count>EL_WALK_MAX_SLICES) return EC_INVALID_ARGUMENT;
    try {
        const auto now=wall();
        std::int64_t cutoff=now;
        for (std::uint32_t i=0;i<count;++i) {
            const auto& input=slices[i];
            if (input.struct_size!=sizeof(input)||input.struct_version!=EL_COMMISSIONS_NATIVE_VERSION||
                (!input.world_instance.high&&!input.world_instance.low)||(!input.player_id.high&&!input.player_id.low)||
                input.first_at_unix_ms<3*msPerDay||input.last_at_unix_ms<input.first_at_unix_ms||
                input.last_at_unix_ms-input.first_at_unix_ms>1000||!input.steps||
                input.steps>EL_WALK_MAX_SLICE_STEPS||!input.milliblocks||
                input.milliblocks>input.steps*EL_WALK_MAX_STEP_MM) return EC_INVALID_ARGUMENT;
            if (!sameClosureId(input.world_instance,commissionWorld)) return EC_DENIED;
            if (input.last_at_unix_ms<=now&&now-input.last_at_unix_ms<=2000)
                cutoff=std::min(cutoff,input.first_at_unix_ms);
            for (std::uint32_t j=0;j<i;++j)
                if (sameClosureId(input.player_id,slices[j].player_id)) return EC_CONFLICT;
        }
        std::vector<CommissionPin> pins;
        if (const auto status=collectCommissionPins(pins,cutoff,ETERNAL_COMMISSION_OVERWORLD_DISTANCE_TRAVELLED,
                false);status!=EC_OK) return status;
        if (pins.empty()) return EC_OK;
        for (std::uint32_t i=0;i<count;++i) {
            if (slices[i].last_at_unix_ms>now||now-slices[i].last_at_unix_ms>2000) continue;
            if (const auto status=submitWalkingSlice(&slices[i],pins,now);status!=EC_OK) return status;
        }
        return EC_OK;
    } catch (...) {return EC_INTERNAL_ERROR;}
}
EcStatus EC_CALL flushWalking() noexcept {
    if (const auto status=checkinLedgerThread();status!=EC_OK) return status;
    try {return persistWalking();} catch (...) {return EC_INTERNAL_ERROR;}
}
constexpr ElWalkingApi walkingIngress{sizeof(ElWalkingApi),EL_COMMISSIONS_NATIVE_VERSION,
    EL_COMMISSIONS_NATIVE_MAJOR,EL_COMMISSIONS_NATIVE_MINOR,observeWalking,flushWalking};
std::string commissionFactKey(const ElVerifiedHostileDefeat& kill) {
    return playerKey(kill.world_instance)+playerKey({kill.victim_id,0}).substr(16);
}
EcStatus encounterScope(const ElVerifiedHostileDefeat* input) {
    const auto* owner=nativeOwner.load(std::memory_order_acquire);
    if(!owner)return EC_NOT_READY;
    if(owner!=&thisThread)return EC_WRONG_THREAD;
    if(!input||input->struct_size!=sizeof(*input)||input->struct_version!=EL_COMMISSIONS_NATIVE_VERSION||
       (!input->world_instance.low&&!input->world_instance.high)||!input->victim_id||
       (!input->player_id.low&&!input->player_id.high)||input->observed_at_unix_ms<=0)return EC_INVALID_ARGUMENT;
    if(commissionWorld.low!=input->world_instance.low||commissionWorld.high!=input->world_instance.high)return EC_DENIED;
    return EC_OK;
}
EcStatus EC_CALL freezeEncounterDefeat(const ElVerifiedHostileDefeat* input,ElEncounterCommissionFact* out) noexcept {
    try {
        if(const auto access=encounterScope(input);access!=EC_OK)return access;
        if(!out)return EC_INVALID_ARGUMENT;
        const auto now=wall();
        if(input->observed_at_unix_ms>now||now-input->observed_at_unix_ms>10000)return EC_EXPIRED;
        VerifiedCommissionKill facts{{},{},input->observed_at_unix_ms,{}};
        if(const auto collected=collectCommissionPins(facts,false);collected!=EC_OK)return collected;
        if(facts.definitions.empty())return EC_NOT_FOUND;
        if(facts.definitions.size()>EL_MAX_ENCOUNTER_COMMISSION_PINS)return EC_LIMIT_EXCEEDED;
        *out={};out->defeat=*input;
        for(const auto& pin:facts.definitions) {
            auto& target=out->pins[out->pin_count++];
            if(pin.key.empty()||pin.key.size()>sizeof(target.key))return EC_ABI_MISMATCH;
            target.key_length=static_cast<uint32_t>(pin.key.size());target.period=static_cast<uint32_t>(pin.period);
            target.version=pin.version;target.target=pin.target;target.starts_at_unix_ms=pin.startsAt;
            target.ends_at_unix_ms=pin.endsAt;
            std::memcpy(target.key,pin.key.data(),pin.key.size());
        }
        return EC_OK;
    } catch(...) {return EC_INTERNAL_ERROR;}
}
EcStatus EC_CALL commitEncounterDefeat(const ElEncounterCommissionFact* input) noexcept {
    try {
        if(!input||input->reserved||!input->pin_count||input->pin_count>EL_MAX_ENCOUNTER_COMMISSION_PINS)
            return EC_INVALID_ARGUMENT;
        if(const auto access=encounterScope(&input->defeat);access!=EC_OK)return access;
        const auto& kill=input->defeat;
        if(kill.observed_at_unix_ms>wall())return EC_EXPIRED;
        VerifiedCommissionKill fact{commissionFactKey(kill),
            playerKey(kill.player_id),kill.observed_at_unix_ms,{}};
        for(uint32_t i=0;i<input->pin_count;++i) {
            const auto& pin=input->pins[i];
            if(!pin.key_length||pin.key_length>sizeof(pin.key))return EC_INVALID_ARGUMENT;
            CommissionPin owned{std::string(pin.key,pin.key_length),pin.version,pin.target,pin.starts_at_unix_ms,
                pin.ends_at_unix_ms,static_cast<Period>(pin.period)};
            if(!validCommissionPin(owned,fact.observedAt))return EC_INVALID_ARGUMENT;
            fact.definitions.push_back(std::move(owned));
        }
        // Give already accepted ordinary observations priority. The exact same
        // persisted fact key then settles the handoff or only deduplicates it.
        if(const auto flushed=persistDefeats();flushed!=EC_OK)return flushed;
        return life?ec(life->applyCommissionKills(std::span<const VerifiedCommissionKill>{&fact,1})):EC_NOT_READY;
    } catch(...) {return EC_INTERNAL_ERROR;}
}
const ElEncounterCommissionApi encounterCommission{sizeof(ElEncounterCommissionApi),EL_COMMISSIONS_NATIVE_VERSION,
    EL_COMMISSIONS_NATIVE_MAJOR,EL_COMMISSIONS_NATIVE_MINOR,freezeEncounterDefeat,commitEncounterDefeat};

EcStatus EC_CALL observeDefeat(const ElVerifiedHostileDefeat* input) noexcept {
    const auto* owner=nativeOwner.load(std::memory_order_acquire);
    if (!owner) return EC_NOT_READY;
    if (owner!=&thisThread) return EC_WRONG_THREAD;
    if (!input || input->struct_size!=sizeof(*input) ||
        input->struct_version!=EL_COMMISSIONS_NATIVE_VERSION ||
        (!input->world_instance.low&&!input->world_instance.high) || !input->victim_id ||
        (!input->player_id.low&&!input->player_id.high))
        return EC_INVALID_ARGUMENT;
    if (commissionWorld.low!=input->world_instance.low||commissionWorld.high!=input->world_instance.high)
        return EC_DENIED;
    try {
        const auto now=wall();
        if (input->observed_at_unix_ms<=0 || input->observed_at_unix_ms>now ||
            now-input->observed_at_unix_ms>10000) return EC_EXPIRED;
        const auto key=commissionFactKey(*input);
        if (std::any_of(pendingDefeats.begin(),pendingDefeats.end(),[&](const auto& row){
            return row.factKey==key;
        })) return EC_OK;
        VerifiedCommissionKill fact{key,playerKey(input->player_id),input->observed_at_unix_ms,{}};
        if (const auto collected=collectCommissionPins(fact,true);collected!=EC_OK) return collected;
        if (fact.definitions.empty()) return EC_OK;
        if (pendingDefeats.size()>=256) {
            const auto persisted=persistDefeats();
            if (persisted!=EC_OK) return persisted;
        }
        pendingDefeats.push_back(std::move(fact));
        return EC_OK;
    } catch (...) {return EC_INTERNAL_ERROR;}
}
const ElCommissionIngress progressIngress{sizeof(ElCommissionIngress),EL_COMMISSIONS_NATIVE_VERSION,
    EL_COMMISSIONS_NATIVE_MAJOR,EL_COMMISSIONS_NATIVE_MINOR,bindCommissionWorld,observeDefeat,flushDefeats};

std::string_view checkinLabel(CheckinState state) {
    if (state==CheckinState::Unrequested) return "今日尚未登记签到";
    if (state==CheckinState::Settled) return "今日已签到";
    return "今日签到已登记，奖励尚未结算";
}


std::string checkinDate(std::int64_t cycleDay) {
    using namespace std::chrono;
    const year_month_day date{sys_days{days{cycleDay}}};
    const auto two=[](unsigned value){return (value<10?"0":"")+std::to_string(value);};
    return std::to_string(static_cast<int>(date.year()))+"-"+two(static_cast<unsigned>(date.month()))+
           "-"+two(static_cast<unsigned>(date.day()));
}
std::string starterLabel(const StarterClaim& row) {
    switch (row.state) {
    case StarterState::Unverified:return "当前没有已核验的新手行囊资格。";
    case StarterState::GuideRequired:return "已核验资格；请先阅读并确认入门引导。";
    case StarterState::Ready:return "已核验资格；尚未登记行囊申请。";
    case StarterState::AwaitingSettlement:
        return "新手行囊申请已登记 ｜ 私密回执 "+row.receipt+" ｜ 申请回执不等于到账。"+
               (row.silverLinked?"300 两隔离账本已核验。":"银两尚无已关联原单。")+
               "普通物品逐件核验。"+
               (row.handbookLinked?"已开通绑定电子手册。":"尚未开通绑定电子手册。")+
               "原生背包手册未发行。";
    }
    return "新手行囊状态暂不可用。";
}
EcStatus friendStatus(FriendStatus status) {
    switch(status) {
    case FriendStatus::Ok:return EC_OK;
    case FriendStatus::Invalid:return EC_INVALID_ARGUMENT;
    case FriendStatus::Unavailable:return EC_DENIED;
    case FriendStatus::Conflict:return EC_CONFLICT;
    case FriendStatus::Limit:return EC_LIMIT_EXCEEDED;
    default:return EC_STORAGE_FAILURE;
    }
}
EcStatus EC_CALL maySharePresence(EcPlayerId subject) noexcept {
    const auto* owner=nativeOwner.load(std::memory_order_acquire);
    if (!owner) return EC_NOT_READY;
    if (owner!=&thisThread) return EC_WRONG_THREAD;
    if (!subject.low && !subject.high) return EC_INVALID_ARGUMENT;
    try {return friendStatus(life->presenceReady(playerKey(subject)));}
    catch (...) {return EC_INTERNAL_ERROR;}
}
EcStatus EC_CALL matchPresence(EcPlayerId subject,EcPlayerId receiver,std::uint64_t* relationship) noexcept {
    const auto* owner=nativeOwner.load(std::memory_order_acquire);
    if (!owner) return EC_NOT_READY;
    if (owner!=&thisThread) return EC_WRONG_THREAD;
    if (!relationship) return EC_INVALID_ARGUMENT;
    *relationship=0;
    if ((!subject.low&&!subject.high)||(!receiver.low&&!receiver.high)) return EC_INVALID_ARGUMENT;
    try {
        const auto matched=life->presenceMatch(playerKey(subject),playerKey(receiver));
        if (matched.status!=FriendStatus::Ok) return friendStatus(matched.status);
        if (matched.id<=0) return EC_STORAGE_FAILURE;
        *relationship=static_cast<std::uint64_t>(matched.id);
        return EC_OK;
    } catch (...) {return EC_INTERNAL_ERROR;}
}
const ElFriendPresenceNative friendPresenceApi{
    sizeof(ElFriendPresenceNative),EL_FRIEND_PRESENCE_NATIVE_VERSION,EL_FRIEND_PRESENCE_NATIVE_MAJOR,
    EL_FRIEND_PRESENCE_NATIVE_MINOR,maySharePresence,matchPresence
};
struct FriendVerb {std::string_view name;FriendAction action;};
constexpr FriendVerb socialVerbs[]{
    {"code",FriendAction::Code},{"rotate",FriendAction::Rotate},{"request",FriendAction::Request},
    {"accept",FriendAction::Accept},{"reject",FriendAction::Reject},{"withdraw",FriendAction::Withdraw},
    {"unfriend",FriendAction::Remove},{"block",FriendAction::Block},{"unblock",FriendAction::Unblock},
    {"hide",FriendAction::Hide},{"presence",FriendAction::Presence},
};
std::string_view friendToken(std::string_view& rest) {
    const auto space=rest.find(' ');
    const auto result=rest.substr(0,space);
    rest=space==rest.npos?std::string_view{}:rest.substr(space+1);
    return result;
}
const std::vector<std::int64_t>* friendSection(const FriendPage& page,std::string_view section) {
    if (section=="incoming") return &page.incoming;
    if (section=="outgoing") return &page.outgoing;
    if (section=="connected") return &page.connected;
    if (section=="blocked") return &page.blocked;
    return nullptr;
}
EcStatus friendPanel(std::string_view player,std::string_view args,EcUtf8Buffer* output) {
    if (args.size()>80) return EC_INVALID_ARGUMENT;
    const auto view=friendToken(args);
    const auto page=life->friends(player);
    if (page.status!=FriendStatus::Ok) return friendStatus(page.status);
    if (view=="home" && args.empty()) {
        return replyText(output,std::string("{\"v\":1,\"view\":\"home\",\"hidden\":")+
            (page.hidden?"true":"false")+",\"presence\":"+(page.presenceEnabled?"true":"false")+
            ",\"incoming\":"+std::to_string(page.incoming.size())+
            ",\"outgoing\":"+std::to_string(page.outgoing.size())+
            ",\"connected\":"+std::to_string(page.connected.size())+
            ",\"blocked\":"+std::to_string(page.blocked.size())+"}");
    }
    if (view!="list" && view!="detail") return EC_INVALID_ARGUMENT;
    const auto section=friendToken(args);
    const auto* rows=friendSection(page,section);
    const auto cursorText=friendToken(args);
    if (!rows || !args.empty() || cursorText.empty() || cursorText.size()>19 ||
        cursorText.find_first_not_of("0123456789")!=cursorText.npos) return EC_INVALID_ARGUMENT;
    std::int64_t cursor{};
    const auto parsed=std::from_chars(cursorText.data(),cursorText.data()+cursorText.size(),cursor);
    if (parsed.ec!=std::errc{} || parsed.ptr!=cursorText.data()+cursorText.size()) return EC_INVALID_ARGUMENT;
    // Both indexes preserve ASC IDs. Only a current entry in the caller's own
    // section may render a detail. Mutations re-check permissions and state.
    if (view=="detail") {
        if (!cursor || !std::binary_search(rows->begin(),rows->end(),cursor)) return EC_NOT_FOUND;
        return replyText(output,"{\"v\":1,\"view\":\"detail\",\"section\":\""+std::string(section)+
                         "\",\"id\":"+std::to_string(cursor)+"}");
    }
    constexpr std::size_t pageSize=8;
    auto position=cursor?std::lower_bound(rows->begin(),rows->end(),cursor):rows->end();
    std::string ids;
    std::int64_t last{};
    for (std::size_t count=0;count<pageSize && position!=rows->begin();++count) {
        if (!ids.empty()) ids+=',';
        last=*--position;
        ids+=std::to_string(last);
    }
    return replyText(output,"{\"v\":1,\"view\":\"list\",\"section\":\""+std::string(section)+
                     "\",\"next\":"+std::to_string(position!=rows->begin()?last:0)+",\"ids\":["+ids+"]}");
}
EcStatus friendRoute(const EcPhase2Invocation& in,std::string_view player,std::int64_t now,EcUtf8Buffer* output) {
    const auto args=in.arguments.length?std::string_view(in.arguments.data,in.arguments.length):std::string_view{};
    if(args.empty()) {
        const auto page=life->friends(player);
        if(page.status!=FriendStatus::Ok)return replyText(output,"暂无法打开知己名录",friendStatus(page.status));
        std::string text="知己名录 · 隐世模式"+std::string(page.hidden?"已开启":"未开启");
        const auto append=[&](std::string_view label,const auto& rows) {
            text+=" ｜ ";text+=label;text+="：";
            if(rows.empty()){text+="暂无";return;}
            for(std::size_t i=0;i<rows.size();++i) {
                if(i)text+="、";
                text+=" #"+std::to_string(rows[i]);
            }
        };
        append("知己",page.connected);append("收到的结交书帖",page.incoming);
        append("发出的结交书帖",page.outgoing);append("避世名单",page.blocked);
        text+=page.presenceEnabled?" ｜ 已同意知己上线互相提醒。":" ｜ 未同意知己上线互相提醒。";
        text+=" ｜ 使用 friends code 获取自己的知己码；编号操作不加 #。";
        return replyText(output,text);
    }
    const auto split=args.find(' ');
    const auto verb=args.substr(0,split);
    const auto operand=split==args.npos?std::string_view{}:args.substr(split+1);
    if (verb=="panel") return friendPanel(player,operand,output);
    if (verb=="discover") {
        if(!operand.starts_with("player:"))return replyText(output,"该知己操作当前不可用。",EC_DENIED);
        const auto eligible=life->friendDiscoveryAllowed(player,operand.substr(7));
        return replyText(output,eligible==FriendStatus::Ok?"可递交书帖。":"该知己操作当前不可用。",
                         friendStatus(eligible));
    }
    for(const auto& command:socialVerbs) {
        if(command.name!=verb)continue;
        unsigned capacity=friendCapacity(0);
        if(command.action==FriendAction::Request||command.action==FriendAction::Accept) {
            // Never query the other party's reputation. The proposer reserved an
            // eligible slot in their own fresh, authenticated request.
            EcPhase2InvocationGrant grant{};
            const auto permission=authorizeSelf(in,EC_P2_OP_ASSET_READ,grant);
            if(permission!=EC_OK && permission!=EC_UNSUPPORTED)
                return replyText(output,"暂无法验证本人的知己资格",permission);
            if(permission==EC_OK) {
                EcPhase2AssetRequest request{};
                request.meta.capability=grant.capability;request.target=in.subject;request.asset=EC_P2_ASSET_REPUTATION;
                EcPhase2AssetSnapshot snapshot{};
                const auto read=client.asset(request,snapshot);
                if(read!=EC_OK&&read!=EC_UNSUPPORTED)
                    return replyText(output,"暂无法验证本人的知己资格",read);
                if(read==EC_OK) {
                    if(snapshot.minor_units<0||snapshot.player_id.low!=in.subject.low||snapshot.player_id.high!=in.subject.high||
                       snapshot.asset!=EC_P2_ASSET_REPUTATION)return EC_STORAGE_FAILURE;
                    capacity=friendCapacity(snapshot.minor_units);
                }
            }
        }
        const auto result=life->friendsAct(player,playerKey(in.request_id),command.action,operand,capacity,now);
        if(result.status!=FriendStatus::Ok) {
            const char* msg="知己操作未保存";
            switch(result.status) {
                case FriendStatus::Invalid: msg="参数不正确；请使用对应知己码或编号。";break;
                case FriendStatus::Unavailable: msg="该知己操作当前不可用。";break;
                case FriendStatus::Conflict: msg="已有待处理书帖或已有关系，请先查看知己名录。";break;
                case FriendStatus::Limit: msg="名额、收件箱或近一小时书帖数已达上限。";break;
                default:break;
            }
            return replyText(output,msg,friendStatus(result.status));
        }
        switch(command.action) {
        case FriendAction::Code: case FriendAction::Rotate:
            return replyText(output,"你的知己码："+result.code+"；仅分享给想结交的侠士。");
        case FriendAction::Request:return replyText(output,"结交书帖 #"+std::to_string(result.id)+" 已登记，请在知己名录查看当前状态。");
        case FriendAction::Accept:return replyText(output,"知己名录操作已保存，书帖 #"+std::to_string(result.id)+"。");
        case FriendAction::Reject:return replyText(output,"谢绝书帖操作已保存。");
        case FriendAction::Withdraw:return replyText(output,"撤回书帖操作已保存。");
        case FriendAction::Remove:return replyText(output,"割袍断义操作已保存；未改动宅地权限。");
        case FriendAction::Block:return replyText(output,"避世名单操作已保存，条目 #"+std::to_string(result.id)+"。");
        case FriendAction::Unblock:return replyText(output,"避世名单解除操作已保存；不会恢复旧关系。");
        case FriendAction::Hide:
            return replyText(output,operand=="on"?"隐世偏好已开启；暂停收发知己上线提醒。":
                                                 "隐世偏好已关闭；仍须双方主动开启提醒。");
        case FriendAction::Presence:
            return replyText(output,operand=="on"?"已同意双向提醒；仅限同样同意、非隐世且未屏蔽的在线知己。":
                                                 "已关闭双向提醒，不再发送或接收知己上线提示。");
        }
    }
    return replyText(output,"知己操作：code、rotate、request、accept、reject、withdraw、unfriend、block、unblock、hide、presence。",EC_INVALID_ARGUMENT);
}

enum class Action { Profile, PanelStatus, CheckinPanel, Welcome, StarterView, ClaimStarter, StarterHandbook, Checkin, CheckinReceipts, CheckinPlan, Makeup, Progress, CommissionRewardStatus, Titles, Friends };
template<Action action>
EcStatus EM_CALL run(void*,const EcPhase2Invocation* input,EcUtf8Buffer* output) noexcept {
    try {
        if (!input || !output || !enabled || !life) return EC_NOT_READY;
        if (input->struct_size!=sizeof(*input) || input->struct_version!=EC_PHASE2_STRUCT_VERSION ||
            input->arguments.reserved || (input->arguments.length && !input->arguments.data))
            return EC_INVALID_ARGUMENT;
        if constexpr(action!=Action::Makeup && action!=Action::Friends && action!=Action::Checkin &&
                     action!=Action::StarterView && action!=Action::ClaimStarter && action!=Action::CheckinPlan && action!=Action::CheckinReceipts &&
                     action!=Action::StarterHandbook && action!=Action::Titles && action!=Action::Progress && action!=Action::CommissionRewardStatus)
            if (input->arguments.length) return EC_INVALID_ARGUMENT;
        EcPhase2InvocationGrant self{};
        auto status=authorizeSelf(*input,EC_P2_OP_IDENTITY_READ,self);
        if (status!=EC_OK) return status;
        const auto player=playerKey(self.subject);
        const auto now=wall();

        if constexpr(action==Action::Friends) {
            return friendRoute(*input,player,now,output);
        } else if constexpr(action==Action::PanelStatus) {
            const auto day=shanghaiCycle(now).day;
            const auto row=life->summary(player,now);
            if (day<0 || row.status!=Status::Ok) return EC_NOT_READY;
            const auto state=row.checkin==CheckinState::Unrequested?0:
                row.checkin==CheckinState::AwaitingSettlement?1:2;
            // Compact stable DTO for the authenticated player's own Bedrock form.
            return replyText(output,"{\"v\":1,\"day\":"+std::to_string(day)+
                ",\"checkin\":"+std::to_string(state)+",\"welcomed\":"+
                (row.welcomeAcknowledged?"true":"false")+",\"starter_pending\":"+
                (row.starter.state==StarterState::Unverified?"false":"true")+"}");
        } else if constexpr(action==Action::CheckinPanel) {
            const auto day=shanghaiCycle(now).day;
            const auto row=life->summary(player,now,true);
            if (day<=0 || row.status!=Status::Ok) return EC_NOT_READY;
            const auto state=row.checkin==CheckinState::Unrequested?0:
                row.checkin==CheckinState::AwaitingSettlement?1:2;
            // Only this self route reads the indexed current pending claim.
            // Streak is Life's settled service-day sequence, never a UI guess.
            return replyText(output,"{\"v\":1,\"day\":"+std::to_string(day)+
                ",\"state\":"+std::to_string(state)+",\"streak\":"+std::to_string(row.streak)+
                ",\"receipt\":\""+row.pendingTodayReceipt+"\"}");
        } else if constexpr(action==Action::Welcome) {
            // Acknowledge onboarding, never infer authenticated first-seen or starter eligibility.
            status=ec(life->acknowledgeWelcome(player,now));
            return replyText(output,status==EC_OK?"欢迎来到永恒世界。江湖引导已确认；未发放新手行囊。":"暂无法保存江湖引导记录",status);
        } else if constexpr(action==Action::StarterView || action==Action::ClaimStarter) {
            const auto args=input->arguments.length?
                std::string_view(input->arguments.data,input->arguments.length):std::string_view{};
            if constexpr(action==Action::StarterView) {
                if (!args.empty() && args!="panel") return EC_INVALID_ARGUMENT;
                const auto result=life->starterStatus(player,now);
                if (result.status!=Status::Ok)
                    return replyText(output,"新手行囊暂不可用；请稍后查询。",ec(result.status));
                if (args=="panel") {
                    return replyText(output,"{\"v\":1,\"state\":"+std::to_string(static_cast<int>(result.state))+
                        ",\"receipt\":\""+result.receipt+"\"}");
                }
                return replyText(output,starterLabel(result));
            } else {
                if (args!="confirm")
                    return replyText(output,"先用 starter-status 查看；申请请明确输入 starter-claim confirm。",EC_INVALID_ARGUMENT);
                const auto result=life->requestStarterClaim(player,now);
                if (result.status!=Status::Ok)
                    return replyText(output,"暂未确认此次登记；请查询本人的申请回执。",ec(result.status));
                return replyText(output,starterLabel(result),
                    result.state==StarterState::AwaitingSettlement?EC_OK:EC_CONFLICT);
            }
        } else if constexpr(action==Action::StarterHandbook) {
            const auto args=input->arguments.length?
                std::string_view(input->arguments.data,input->arguments.length):std::string_view{};
            if(args=="attach") {
                const auto result=life->attachExistingStarterHandbook(player,now);
                return replyText(output,result==Status::Ok?
                    "本人绑定电子手册已开通。可从江湖档案打开；未创建新行囊申请或背包物品。":
                    "未能关联电子手册；须有本人已登记且可核验的行囊申请。",ec(result));
            }
            const bool chapter=args.size()==1&&args[0]>='1'&&args[0]<='3';
            if(!args.empty()&&args!="state"&&!chapter)return EC_INVALID_ARGUMENT;
            const auto book=life->starterHandbook(player,now);
            if(book.status!=Status::Ok)return ec(book.status);
            if(args=="state")return replyText(output,book.edition==1?"owned:v1":
                book.eligibleToAttach?"attach:v1":"locked:v1");
            if(book.edition!=1)return replyText(output,book.eligibleToAttach?
                "已有原申请，使用 starter-handbook attach 绑定本人电子手册。":
                "尚无本人绑定电子手册。请先从江湖档案登记符合资格的行囊申请。",EC_DENIED);
            if(!chapter)return replyText(output,"账号绑定电子手册（第 1 版） ｜ "
                "1 个人回执 ｜ 2 核对交付 ｜ 3 规矩与帮助。");
            const auto& page=starterHandbookV1[static_cast<std::size_t>(args[0]-'1')];
            return replyText(output,std::string(page.title)+" ｜ "+std::string(page.text));
        } else if constexpr(action==Action::Checkin) {
            // The existing direct command can omit a day. The native UI always
            // pins its confirmation to the date it displayed, checked against
            // the SAME time value used by the database transaction.
            if (input->arguments.length) {
                const auto args=std::string_view(input->arguments.data,input->arguments.length);
                if (args.size()>19 || args.front()<'1' || args.front()>'9') return EC_INVALID_ARGUMENT;
                std::int64_t day{};
                const auto result=std::from_chars(args.data(),args.data()+args.size(),day);
                if (result.ec!=std::errc{} || result.ptr!=args.data()+args.size() || day<=0)
                    return EC_INVALID_ARGUMENT;
                if (shanghaiCycle(now).day!=day)
                    return replyText(output,"签到周期已切换；请返回并重新确认。未登记新的签到。",EC_CONFLICT);
            }
            const auto result=life->requestCheckin(player,now);
            status=ec(result.status);
            if (status==EC_CONFLICT)
                return replyText(output,"本周期的签到计划未通过核验；未登记新的申请或变更奖励。",status);
            if (status!=EC_OK) return replyText(output,"签到暂不可用。",status);
            if (result.state!=CheckinState::AwaitingSettlement) return replyText(output,checkinLabel(result.state));
            if (result.receipt.empty()) return EC_STORAGE_FAILURE;
            return replyText(output,checkinDate(shanghaiCycle(now).day)+" 签到申请已登记 ｜ 私密回执 "+
                             result.receipt+" ｜ 奖励尚未结算。");
        } else if constexpr(action==Action::CheckinReceipts) {
            const bool panel=input->arguments.length==5 && std::string_view(input->arguments.data,5)=="panel";
            if(input->arguments.length&&!panel)return EC_INVALID_ARGUMENT;
            const auto page=life->recentCheckinReceipts(player,now);
            status=ec(page.status);
            if (status!=EC_OK) return replyText(output,"签到回执暂不可用。",status);
            if(panel) {
                std::string result="v1";
                for(const auto& row:page.rows)result+="|"+checkinDate(row.day)+(row.settled?":1:":":0:")+row.receipt;
                return replyText(output,result);
            }
            if (page.rows.empty()) return replyText(output,"暂无签到登记回执。");
            std::string text="近期签到登记回执（不是到账凭证）。用 check-in-plan <本人回执> 查询冻结计划。";
            for (const auto& row:page.rows)
                text+=" ｜ "+checkinDate(row.day)+" · "+(row.settled?"原签到已标记结算":"奖励待结算")+" · "+row.receipt;
            return replyText(output,text);
        } else if constexpr(action==Action::CheckinPlan) {
            if (input->arguments.length!=32) return EC_INVALID_ARGUMENT;
            const auto plan=life->checkinProofPlan(player,{input->arguments.data,input->arguments.length});
            if (plan.status!=Status::Ok)
                return replyText(output,"此回执的计划暂不可核对。",ec(plan.status));
            if (!plan.found)
                return replyText(output,"没有找到本人的这张签到回执。",EC_NOT_FOUND);
            if (!plan.prepared)
                return replyText(output,plan.recordedSettled?"原签到已标记结算；未保存可核对的分项计划。":
                                                          "本回执暂没有完整的分项计划；未确认发放。");
            const auto remainder=plan.coinMinor%100;
            auto amount=std::to_string(plan.coinMinor/100);
            if (remainder) {
                amount+='.';
                if (remainder<10) amount+='0';
                amount+=std::to_string(remainder);
            }
            std::string text=checkinDate(plan.day)+" 签到冻结计划（不是到账凭证）";
            text+=plan.recordedSettled?" ｜ 原签到已标记结算；本页不核验到账。":" ｜ 待结算；本页不会执行发放。";
            text+=" ｜ 账本计划："+amount+" 两与 "+std::to_string(plan.reputation)+" 声望（同一项）";
            text+=" ｜ 原版经验计划："+std::to_string(plan.xp);
            if (!plan.item.empty()) {
                if (plan.item=="healing_potion") text+=" ｜ 金疮药 ×1（普通饮用治疗药水，领取需隔离引擎核验）";
                else if (plan.item=="night_vision_potion") text+=" ｜ 夜行药 ×1（普通饮用夜视药水，领取需隔离引擎核验）";
                else text+=" ｜ 物品计划："+plan.item+" ×"+std::to_string(plan.itemCount);
            } else text+=" ｜ 本次盘缠已计入银两计划，无独立物品。";
            return replyText(output,text);
        } else if constexpr(action==Action::Makeup) {
            if (input->arguments.length!=1 || input->arguments.data[0]<'1' || input->arguments.data[0]>'7')
                return replyText(output,"请输入 1 到 7，查看对应往日前的补签资格。",EC_INVALID_ARGUMENT);
            const auto days=static_cast<unsigned>(input->arguments.data[0]-'0');
            status=ec(life->canRequestMakeup(player,days,now));
            if (status==EC_CONFLICT) return replyText(output,"该日已有签到或补签预留，不可重复登记。",status);
            return replyText(output,status==EC_OK?"该日尚未签到；补签结算尚未开放，未扣除 150 两。":"补签资格暂不可用",status);
        } else if constexpr(action==Action::Progress) {
            const auto args=input->arguments.length?
                std::string_view(input->arguments.data,input->arguments.length):std::string_view{};
            if(!args.empty()) {
                if(args!="all-clear daily"&&args!="all-clear weekly")
                    return replyText(output,"用法：progress all-clear daily|weekly",EC_INVALID_ARGUMENT);
                const auto period=args=="all-clear daily"?Period::Daily:Period::Weekly;
                const auto checked=currentCommissionAllClear(player,period);
                if(checked.status==EC_NOT_FOUND)
                    return replyText(output,"本周期尚未有恰好三项当前已发布的悬赏，未登记全清资格。",EC_NOT_FOUND);
                if(checked.status!=EC_OK)
                    return replyText(output,"当前三项悬赏或原结案未能与已发布版本吻合，未新登记全清资格。",checked.status);
                if(checked.eligibility.entitlementId.empty())
                    return replyText(output,"本周期原始奖励已完整核验结案 "+
                        std::to_string(checked.eligibility.proven)+"/3；未发放全清奖励。",EC_OK);
                return replyText(output,"本周期三项原始奖励均已核验结案，已登记全清资格 "+
                    checked.eligibility.entitlementId+"。独立全清奖未授权，未发放任何额外奖励。",EC_OK);
            }
            const auto* published=publishedCommissions();
            if (!published) return replyText(output,"悬赏内容尚未启用。",EC_NOT_READY);
            if (!commissionWorld.low&&!commissionWorld.high)
                return replyText(output,"当前存档未开启悬赏来源验证。",EC_NOT_READY);
            const auto result=life->currentTasks(playerKey(commissionWorld),player,now);
            status=ec(result.status);
            if (status!=EC_OK) return replyText(output,"江湖悬赏进度暂不可用",status);
            std::string text;
            for (const auto& task:result.tasks) {
                EwCommissionDefinition active{}, pinned{};
                const auto key=view(task.definitionKey);
                if (published->read_active(key,&active)!=EM_OK ||
                    !verifiedCommissionEvent(active.event_kind) ||
                    active.starts_at_unix_ms!=static_cast<std::uint64_t>(task.startsAt) ||
                    active.ends_at_unix_ms!=static_cast<std::uint64_t>(task.endsAt) ||
                    active.goal!=static_cast<std::uint64_t>(task.target) ||
                    published->read_released(key,static_cast<std::uint64_t>(task.revision),&pinned)!=EM_OK ||
                    pinned.event_kind!=active.event_kind || pinned.goal!=active.goal ||
                    pinned.starts_at_unix_ms!=active.starts_at_unix_ms || pinned.ends_at_unix_ms!=active.ends_at_unix_ms)
                    continue;
                if (!text.empty()) text+=" ｜ ";
                text+=bounded(pinned.content.title);
                text+=" ("+task.definitionKey+") v"+std::to_string(task.revision)+" "+std::to_string(task.done)+"/"+
                       std::to_string(task.target);
            }
            if (text.empty()) return replyText(output,"当前周期尚无经核验的悬赏进度。");
            return replyText(output,"江湖悬赏 · "+text+" ｜ 不发放奖励。");
        } else if constexpr(action==Action::CommissionRewardStatus) {
            const auto args=input->arguments.length?std::string_view(input->arguments.data,input->arguments.length):std::string_view{};
            if(!args.empty()&&args!="panel")return EC_INVALID_ARGUMENT;
            if (!commissionWorld.low&&!commissionWorld.high)
                return replyText(output,"当前尚未核验悬赏存档，不能查看奖励原单。",EC_NOT_READY);
            const auto history=life->recentCommissionRewards(playerKey(commissionWorld),player,now);
            if(history.status!=Status::Ok)return replyText(output,"本人原单暂不可核验。",ec(history.status));
            if(args=="panel"){
                std::string result="v1";
                for(const auto& row:history.rows){
                    result+="|"+row.key+","+std::to_string(row.version)+","+checkinDate(shanghaiCycle(row.startsAt).day)+
                        ","+row.claimId+","+(row.finalized?"1":"0")+","+std::to_string(row.award.coinMinor)+
                        ","+std::to_string(row.award.reputation)+","+std::to_string(row.award.xp);
                }
                return replyText(output,result);
            }
            if(history.rows.empty())return replyText(output,"尚无本人已准备的悬赏奖励原单；这不代表没有可完成的悬赏。");
            std::string result="本存档最近 8 笔本人原单。这里只读，不补发奖励。";
            const auto leg=[](RewardProofState p) {
                switch(p){
                case RewardProofState::NotRequired:return "原单不含";
                case RewardProofState::Verified:return "已登记原凭证";
                default:return "待核验";
                }
            };
            for(const auto& row:history.rows) {
                result+=" ｜ "+row.key+" v"+std::to_string(row.version)+" · "+
                    checkinDate(shanghaiCycle(row.startsAt).day)+"批次 · "+(row.finalized?"整单已结算":"整单未结算")+
                    " ｜ 银两／声望："+leg(row.wallet)+"；经验存档："+leg(row.experience)+"。";
            }
            return replyText(output,result);
        } else if constexpr(action==Action::Titles) {
            auto args=input->arguments.length?
                std::string_view(input->arguments.data,input->arguments.length):std::string_view{};
            if(args=="active") {
                const auto paid=life->equippedPaidTitle(player);
                if(paid.status!=Status::Ok)return ec(paid.status);
                if(paid.rank)return replyText(output,"p"+std::to_string(paid.rank)+":"+paid.original);
                honorary::Title active{};
                const auto result=life->equippedTitle(player,active);
                return result==Status::Ok?replyText(output,std::to_string(static_cast<unsigned>(active))):ec(result);
            }
            if(args=="wardrobe") {
                const auto row=life->titleWardrobe(player,now);
                if(row.status!=Status::Ok)return ec(row.status);
                return replyText(output,"{\"v\":2,\"active\":"+std::to_string(static_cast<unsigned>(row.active))+
                    ",\"unlocked\":"+std::to_string(row.unlocked)+",\"paid\":"+std::to_string(row.paidRank)+"}");
            }
            if(args.starts_with("equip ")) {
                args.remove_prefix(6);
                for(const auto id:honorary::allTitles) {
                    if(args!=honorary::key(id))continue;
                    const auto result=life->equipTitle(player,id,now);
                    if(result==Status::Ok)return replyText(output,"已佩戴 ["+std::string(honorary::name(id))+"]。");
                    if(result==Status::Conflict)return replyText(output,"尚未达到此称号的完整结算条件；未更换称号。",EC_CONFLICT);
                    return ec(result);
                }
                return EC_INVALID_ARGUMENT;
            }
            if(!args.empty())return EC_INVALID_ARGUMENT;
            status=authorizeSelf(*input,EC_P2_OP_ASSET_READ,self);
            EcPhase2AssetSnapshot reputation{};
            if (status==EC_OK) {
                EcPhase2AssetRequest request{};
                request.meta.capability=self.capability; request.target=self.subject;
                request.asset=EC_P2_ASSET_REPUTATION;
                status=client.asset(request,reputation);
            }
            if (status!=EC_OK && status!=EC_UNSUPPORTED)
                return replyText(output,"称号阁暂不可用",status);
            std::string text="称号阁 · 声望只用于判断资格，不扣除。";
            if (status==EC_OK && reputation.minor_units>=0)
                text+=" 当前声望 "+std::to_string(reputation.minor_units)+"；知己容量上限 "+
                    std::to_string(friendCapacity(reputation.minor_units))+" 人。";
            else text+=" 声望资格暂不可核验。";
            for (const auto& title:titles())
                text+=" ｜ "+std::string(title.name)+"：声望 "+std::to_string(title.reputation)+"，"+
                    (title.costMinor?std::to_string(title.costMinor/100)+" 两":"免费");
            return replyText(output,text);
        } else {
            const auto row=life->summary(player,now);
            status=ec(row.status);
            if (status!=EC_OK) return replyText(output,"江湖档案暂不可用",status);
            std::string text=row.welcomeAcknowledged?"江湖档案":"初入江湖：欢迎来到永恒世界";
            text+=" ｜ 累计已记录经验 "+std::to_string(row.xpEarned)+" ｜ "+std::string(checkinLabel(row.checkin))+
                " ｜ 已结算签到 "+std::to_string(row.lifetimeCheckins)+" 日，连续 "+std::to_string(row.streak)+" 日";
            const auto milestones=life->streakMilestones(player,now);
            if (milestones.status==Status::Ok&&!milestones.pending.empty()) {
                text+=" ｜ 本月已记录连签资格（未完成整体发放）：";
                for (const auto& item:milestones.pending)
                    text+=" "+std::to_string(item.threshold)+" 日"+
                        (item.madeByMakeup?"（补签触发，无里程碑银两）":"");
            } else if (milestones.status!=Status::Ok) text+=" ｜ 本月连签资格暂无法核验";
            if (row.starter.state==StarterState::AwaitingSettlement)
                text+=" ｜ 新手行囊已登记，整包尚未结算；可在新手行囊页查看本人回执。";
            else if (row.starter.state!=StarterState::Unverified) text+=" ｜ "+starterLabel(row.starter);
            return replyText(output,text);
        }
    } catch (...) {return EC_INTERNAL_ERROR;}
}

std::string checkinXpSummary(const NativeCheckinXp& row) {
    if(row.attempt.empty())return "尚无可核对的本人原版经验交接记录。";
    return checkinDate(row.day)+" ｜ 尝试 "+row.attempt+" ｜ "+
        (row.verified?"已记录独立存盘复核":row.exactLiveAt?"已看见预期在线经验；待独立存盘复核":
                                                     "交接结果不确定，禁止重复领取")+
        " ｜ 只涉及原版经验，不表示整笔签到已结算。";
}
EcStatus EM_CALL checkinXpStatusRoute(void*,const EcPhase2Invocation* input,EcUtf8Buffer* output) noexcept {
    try {
        if(!enabled||!life||!input||!output)return EC_NOT_READY;
        if(input->struct_size!=sizeof(*input)||input->struct_version!=EC_PHASE2_STRUCT_VERSION||
           input->arguments.reserved||!input->arguments.data||input->arguments.length!=32)return EC_INVALID_ARGUMENT;
        EcPhase2InvocationGrant self{};
        const auto allowed=authorizeSelf(*input,EC_P2_OP_IDENTITY_READ,self);
        if(allowed!=EC_OK)return allowed;
        const auto result=life->checkinXpStatus(playerKey(self.subject),{input->arguments.data,input->arguments.length});
        return replyText(output,checkinXpSummary(result),ec(result.status));
    }catch(...){return EC_INTERNAL_ERROR;}
}
template<bool Commission=false,bool Historical=false>
EcStatus EM_CALL checkinXpOwnerRoute(void*,const EcPhase2Invocation* input,EcUtf8Buffer* output) noexcept {
    try {
        if(!enabled||!life||!input||!output)return EC_NOT_READY;
        if(input->struct_size!=sizeof(*input)||input->struct_version!=EC_PHASE2_STRUCT_VERSION||
           input->arguments.reserved||!input->arguments.data||!input->arguments.length||
           input->arguments.length>(Historical?190u:(!Commission?205u:180u)))
            return EC_INVALID_ARGUMENT;
        EcPhase2InvocationGrant grant{};
        auto status=authorizeSelf(*input,EC_P2_OP_ROLE_READ,grant);
        if(status!=EC_OK)return status;
        EcPhase2QueryRequest request{};
        request.meta.capability=grant.capability;request.target=grant.subject;
        EcPhase2RoleSnapshot roles{};
        status=client.roles(request,roles);
        if(status!=EC_OK)return status;
        if(roles.struct_size!=sizeof(roles)||roles.struct_version!=EC_PHASE2_STRUCT_VERSION||
           roles.reserved0||roles.reserved1||!roles.role_revision||
           roles.player_id.low!=grant.subject.low||roles.player_id.high!=grant.subject.high||
           !(roles.role_mask&EC_P2_ROLE_OWNER))return EC_DENIED;
        const std::string_view args(input->arguments.data,input->arguments.length);
        if constexpr(!Commission&&!Historical) {
            constexpr std::string_view fixed="streak15 ",package="streak-package ";
            const bool packageCase=args.starts_with(package);
            if(packageCase||args.starts_with(fixed)) {
                const auto selected=args.substr(packageCase?package.size():fixed.size());
                if(selected.size()==32) {
                    const auto describe=[&](const auto& row,std::int64_t tier,std::int64_t xp)->EcStatus {
                        if(row.status!=Status::Ok)return ec(row.status);
                        if(row.lease.attempt.empty())return EC_NOT_FOUND;
                        return replyText(output,std::to_string(tier)+" 日里程碑经验原单 "+row.lease.attempt+
                            " ｜ 北京自然月 "+std::to_string(row.source.month)+" ｜ 隔离存档 "+row.source.world+
                            " ｜ 写前 "+std::to_string(row.lease.before)+" ｜ 预期写后 "+
                            std::to_string(row.lease.before+xp)+" ｜ 在线观测毫秒 "+
                            std::to_string(row.observedAt)+(row.reviewedAt?" ｜ 真实重载证据已复核。":
                                " ｜ 尚未确认存盘，禁止重发。"));
                    };
                    if(packageCase){
                        const auto row=life->streakPackageXpReviewTarget(selected,wall());
                        return describe(row,row.source.tier,ec_streak_package_xp(row.source.tier));
                    }
                    return describe(life->streak15XpReviewTarget(selected,wall()),EC_STREAK15_TIER,EC_STREAK15_XP);
                }
                constexpr std::string_view verb="saved-reload ";
                if(!selected.starts_with(verb)||selected.size()<=verb.size()+163)return EC_INVALID_ARGUMENT;
                const auto fields=selected.substr(verb.size());
                if(fields[32]!=' '||fields[97]!=' '||fields[162]!=' '||fields[163]<'1'||fields[163]>'9')
                    return EC_INVALID_ARGUMENT;
                const auto amount=fields.substr(163);
                std::int64_t saved{};
                const auto parsed=std::from_chars(amount.data(),amount.data()+amount.size(),saved);
                if(parsed.ec!=std::errc{}||parsed.ptr!=amount.data()+amount.size())return EC_INVALID_ARGUMENT;
                const auto attempt=fields.substr(0,32),trace=fields.substr(33,64),reload=fields.substr(98,64);
                const auto owner=playerKey(grant.subject);
                status=ec(packageCase?life->reviewStreakPackageXp(attempt,owner,trace,reload,saved,wall()):
                    life->reviewStreak15Xp(attempt,owner,trace,reload,saved,wall()));
                return replyText(output,status==EC_OK?"已记录本次原版经验的独立存档复核；不代表整包发放。":
                    "拒绝复核：原资格、短租约、在线记录、重载值或独立摘要不符。",status);
            }
        }
        if constexpr(Historical) {
            if(args.size()==32) {
                const auto row=life->historicalMakeupXpReviewTarget(args);
                if(row.status!=Status::Ok)return ec(row.status);
                if(row.attempt.empty())return EC_NOT_FOUND;
                return replyText(output,"补签经验原单 "+row.attempt+" ｜ 原日 "+checkinDate(row.day)+
                    " ｜ 隔离存档 "+row.world+" ｜ 写前经验 "+std::to_string(row.before)+
                    " ｜ 预期写后 "+std::to_string(row.before+row.xp)+" ｜ 在线观察毫秒 "+std::to_string(row.liveAt)+
                    (row.reviewedAt?" ｜ 已记录独立存盘复核。":" ｜ 需核对操作轨迹、退出后独立重载及总经验。"));
            }
            constexpr std::string_view prefix="saved-reload ";
            if(!args.starts_with(prefix)||args.size()<=prefix.size()+163)return EC_INVALID_ARGUMENT;
            const auto fields=args.substr(prefix.size());
            if(fields[32]!=' '||fields[97]!=' '||fields[162]!=' '||fields[163]<'1'||fields[163]>'9')
                return EC_INVALID_ARGUMENT;
            const auto amount=fields.substr(163);
            std::int64_t saved{};
            const auto parsed=std::from_chars(amount.data(),amount.data()+amount.size(),saved);
            if(parsed.ec!=std::errc{}||parsed.ptr!=amount.data()+amount.size())return EC_INVALID_ARGUMENT;
            status=ec(life->reviewHistoricalMakeupXp(fields.substr(0,32),playerKey(grant.subject),
                fields.substr(33,64),fields.substr(98,64),saved,wall()));
            return replyText(output,status==EC_OK?"已记录补签经验的独立存盘复核。未结算整笔补签。":
                "拒绝复核；原单、重载经验或证据不符。",status);
        }
        if(args.size()==32&&Commission) {
            const auto row=life->commissionXpReviewTarget(args);
            if(row.status!=Status::Ok)return ec(row.status);
            if(row.attempt.empty())return EC_NOT_FOUND;
            const auto detail="悬赏经验原单 "+row.attempt+" ｜ 隔离存档 "+row.world+
                " ｜ 冻结版本 "+std::to_string(row.version)+" ｜ 起始毫秒 "+std::to_string(row.startedAt)+
                " ｜ 写前经验 "+std::to_string(row.before)+" ｜ 预期写后 "+std::to_string(row.before+row.amount)+
                " ｜ 在线观测毫秒 "+std::to_string(row.exactLiveAt)+
                (row.verified?" ｜ 独立存盘已复核。":" ｜ 需要该次专属操作轨迹与退出后独立重载。");
            return replyText(output,detail);
        }
        if(args.size()==32) {
            const auto row=life->checkinXpReviewTarget(args);
            if(row.status!=Status::Ok)return ec(row.status);
            if(row.attempt.empty())return EC_NOT_FOUND;
            const auto detail=checkinXpSummary(row)+" ｜ 隔离存档 "+row.world+
                " ｜ 起始毫秒 "+std::to_string(row.startedAt)+" ｜ 写前经验 "+std::to_string(row.before)+
                " ｜ 预期写后 "+std::to_string(row.before+row.amount)+" ｜ 在线观测毫秒 "+
                std::to_string(row.exactLiveAt)+"。仅当有该次专属操作轨迹与退出后重载存盘链时复核。";
            return replyText(output,detail);
        }
        constexpr std::string_view prefix="saved-reload ";
        if(!args.starts_with(prefix)||args.size()!=prefix.size()+32+1+64+1+64)return EC_INVALID_ARGUMENT;
        const auto fields=args.substr(prefix.size());
        if(fields[32]!=' '||fields[97]!=' ')return EC_INVALID_ARGUMENT;
        status=ec(Commission?
            life->reviewCommissionXp(fields.substr(0,32),playerKey(grant.subject),fields.substr(33,64),fields.substr(98,64),wall()):
            life->reviewCheckinXp(fields.substr(0,32),playerKey(grant.subject),fields.substr(33,64),fields.substr(98,64),wall()));
        return replyText(output,status==EC_OK?(Commission?"悬赏经验独立存盘复核已记录；未结算整笔悬赏。":
                                                            "原版经验独立存盘复核已记录；未标记整笔签到结算。"):
                                                "拒绝复核；无可证明的精确原单或证据冲突。",status);
    }catch(...){return EC_INTERNAL_ERROR;}
}
EcStatus EM_CALL historicalMakeupRoute(void*,const EcPhase2Invocation* input,EcUtf8Buffer* output) noexcept {
    try{
        if(!enabled||!life||!input||!output)return EC_NOT_READY;
        if(input->struct_size!=sizeof(*input)||input->struct_version!=EC_PHASE2_STRUCT_VERSION||
           !input->arguments.data||input->arguments.length!=10||input->arguments.reserved)return EC_INVALID_ARGUMENT;
        EcPhase2InvocationGrant self{};
        const auto access=authorizeSelf(*input,EC_P2_OP_IDENTITY_READ,self);
        if(access!=EC_OK)return access;
        const auto day=eternal::sdk::makeupDate({input->arguments.data,input->arguments.length});
        if(!day)return EC_INVALID_ARGUMENT;
        const auto row=life->historicalMakeup(playerKey(self.subject),*day);
        if(row.status!=Status::Ok)return ec(row.status);
        if(row.id.empty())return replyText(output,"未找到本人该原日的补签预留。");
        return replyText(output,checkinDate(row.missedDay)+" 补签预留 ｜ 私密原单 "+row.id+
            " ｜ 仅预留，未扣除 150 两、未开奖、未计入签到或连签。");
    }catch(...){return EC_INTERNAL_ERROR;}
}
struct Route { const char* name; uint64_t operations; EcPhase2CommandCallback callback; };
constexpr auto identity=op(EC_P2_OP_IDENTITY_READ);
constexpr Route routes[]{
    {"profile",identity,run<Action::Profile>}, {"panel-status",identity,run<Action::PanelStatus>},
    {"check-in-panel",identity,run<Action::CheckinPanel>},
    {"welcome",identity,run<Action::Welcome>}, {"starter-status",identity,run<Action::StarterView>},
    {"starter-claim",identity,run<Action::ClaimStarter>},
    {"starter-handbook",identity,run<Action::StarterHandbook>},
    {"check-in",identity,run<Action::Checkin>}, {"check-in-receipts",identity,run<Action::CheckinReceipts>},
    {"check-in-plan",identity,run<Action::CheckinPlan>},
    {"check-in-xp-status",identity,checkinXpStatusRoute},
    {"check-in-xp-audit",op(EC_P2_OP_ROLE_READ),checkinXpOwnerRoute<false>},
    {"bounty-xp-audit",op(EC_P2_OP_ROLE_READ),checkinXpOwnerRoute<true>},
    {"makeup-window",identity,run<Action::Makeup>},
    {"makeup-original",identity,historicalMakeupRoute},
    {"makeup-xp-audit",op(EC_P2_OP_ROLE_READ),checkinXpOwnerRoute<false,true>},
    {"progress",identity,run<Action::Progress>}, {"commission-reward-status",identity,run<Action::CommissionRewardStatus>},
    {"titles",identity|op(EC_P2_OP_ASSET_READ),run<Action::Titles>},
    {"friends",identity|op(EC_P2_OP_ASSET_READ),run<Action::Friends>},
};
void removeRoutes(size_t count) noexcept {
    while (count) {
        const std::string_view name(routes[--count].name);
        EcPhase2RouteRemovalRequest request{};
        request.route_id={name.data(),static_cast<uint32_t>(name.size()),0};
        // Host may already have revoked the complete binding before this callback.
        (void)client.unregisterRoute(request);
    }
}
} // namespace

extern "C" EM_EXPORT const EmModuleDescriptor* EM_CALL EternalModule_GetDescriptor() noexcept {return &descriptor;}
extern "C" EM_EXPORT EmStatus EM_CALL EternalModule_Load(const EmHostContext* value) noexcept {
    if (loaded) return EM_CONFLICT;
    if (!value || !accepts(*value) || !value->instance || !value->query_service || !value->publish_service || !value->log)
        return EM_ABI_MISMATCH;
    if ((value->capabilities & descriptor.required_host_capabilities)!=descriptor.required_host_capabilities)
        return EM_UNSUPPORTED;
    host=*value; loaded=true; return EM_OK;
}
extern "C" EM_EXPORT EmStatus EM_CALL EternalModule_Enable() noexcept {
    if (!loaded) return EM_NOT_READY;
    if (enabled) return EM_CONFLICT;
    size_t registered{};
    try {
        const auto discovered=Phase2Client::discover(host,caps,client);
        if (discovered!=EM_OK) return discovered;
        const auto directory=std::filesystem::u8path(text(host.data_directory));
        std::filesystem::create_directories(directory);
        const auto path=(directory/"life.sqlite3").u8string();
        life=std::make_unique<Life>(std::string(reinterpret_cast<const char*>(path.data()),path.size()));
        for (const auto& route:routes) {
            const std::string_view name(route.name);
            EcPhase2CommandRouteRequest request{};
            request.route_id={name.data(),static_cast<uint32_t>(name.size()),0};
            request.operation_mask=route.operations;request.callback=route.callback;
            if (const auto status=client.registerRoute(request);status!=EC_OK) {
                removeRoutes(registered);life.reset();client.reset();
                return status==EC_DENIED?EM_UNSUPPORTED:EM_INTERNAL_ERROR;
            }
            ++registered;
        }
        const EmServiceOffer hudOffer{sizeof(EmServiceOffer),EM_STRUCT_VERSION,view(EL_HUD_NATIVE_SERVICE),
            EL_HUD_NATIVE_MAJOR,EL_HUD_NATIVE_MINOR,0,&hudApi,sizeof(hudApi),0};
        if (const auto status=host.publish_service(host.instance,&hudOffer);status!=EM_OK) {
            removeRoutes(registered); life.reset(); client.reset(); return status;
        }
        const EmServiceOffer paidTitleEquipmentOffer{sizeof(EmServiceOffer),EM_STRUCT_VERSION,
            view(EL_PAID_TITLE_EQUIPMENT_SERVICE),EL_PAID_TITLE_EQUIPMENT_MAJOR,EL_PAID_TITLE_EQUIPMENT_MINOR,0,
            &paidTitleEquipmentApi,sizeof(paidTitleEquipmentApi),0};
        if(const auto status=host.publish_service(host.instance,&paidTitleEquipmentOffer);status!=EM_OK) {
            removeRoutes(registered);life.reset();client.reset();return status;
        }
        const EmServiceOffer defaultTitleOffer{sizeof(EmServiceOffer),EM_STRUCT_VERSION,
            view(EL_DEFAULT_TITLE_SERVICE),EL_DEFAULT_TITLE_MAJOR,EL_DEFAULT_TITLE_MINOR,0,
            &defaultTitleApi,sizeof(defaultTitleApi),0};
        if (const auto status=host.publish_service(host.instance,&defaultTitleOffer);status!=EM_OK) {
            removeRoutes(registered); life.reset(); client.reset(); return status;
        }
        const EmServiceOffer progressOffer{sizeof(EmServiceOffer),EM_STRUCT_VERSION,
            view(EL_COMMISSIONS_NATIVE_SERVICE),EL_COMMISSIONS_NATIVE_MAJOR,EL_COMMISSIONS_NATIVE_MINOR,
            0,&progressIngress,sizeof(progressIngress),0};
        if (const auto status=host.publish_service(host.instance,&progressOffer);status!=EM_OK) {
            removeRoutes(registered); life.reset(); client.reset(); return status;
        }
        const EmServiceOffer ironOffer{sizeof(EmServiceOffer),EM_STRUCT_VERSION,view(EL_NATURAL_IRON_SERVICE),
            EL_COMMISSIONS_NATIVE_MAJOR,EL_COMMISSIONS_NATIVE_MINOR,0,&naturalIronIngress,sizeof(naturalIronIngress),0};
        if (const auto status=host.publish_service(host.instance,&ironOffer);status!=EM_OK) {
            removeRoutes(registered); life.reset(); client.reset(); return status;
        }
        const EmServiceOffer streakMaterialOffer{sizeof(EmServiceOffer),EM_STRUCT_VERSION,
            view(EL_STREAK_MATERIAL_ORIGINAL_SERVICE),EC_STREAK_MATERIAL_POLICY_MAJOR,EC_STREAK_MATERIAL_POLICY_MINOR,0,
            &streakMaterialOriginalApi,sizeof(streakMaterialOriginalApi),0};
        if(const auto x=host.publish_service(host.instance,&streakMaterialOffer);x!=EM_OK) {
            removeRoutes(registered);life.reset();client.reset();return x;
        }
        const EmServiceOffer streakBundleLifecycleOffer{sizeof(EmServiceOffer),EM_STRUCT_VERSION,
            view(EL_STREAK_PACKAGE_CLOSE_SERVICE),EL_STREAK_PACKAGE_CLOSE_MAJOR,EL_STREAK_PACKAGE_CLOSE_MINOR,0,
            &streakBundleLifecycleApi,sizeof(streakBundleLifecycleApi),0};
        if (const auto result=host.publish_service(host.instance,&streakBundleLifecycleOffer);result!=EM_OK) {
            removeRoutes(registered);life.reset();client.reset();return result;
        }
        const EmServiceOffer streakPackageOffer{sizeof(EmServiceOffer),EM_STRUCT_VERSION,view(EL_STREAK_PACKAGE_SERVICE),
            EC_STREAK_PACKAGE_MAJOR,EC_STREAK_PACKAGE_MINOR,0,&streakPackageApi,sizeof(streakPackageApi),0};
        if(const auto x=host.publish_service(host.instance,&streakPackageOffer);x!=EM_OK) {
            removeRoutes(registered);life.reset();client.reset();return x;
        }
        const EmServiceOffer streak15Offer{sizeof(EmServiceOffer),EM_STRUCT_VERSION,view(EL_STREAK15_ORIGINAL_SERVICE),
            EC_STREAK15_MAJOR,EC_STREAK15_MINOR,0,&streak15OriginalApi,sizeof(streak15OriginalApi),0};
        if (const auto status=host.publish_service(host.instance,&streak15Offer);status!=EM_OK) {
            removeRoutes(registered);life.reset();client.reset();return status;
        }
        const EmServiceOffer streak15CloseOffer{sizeof(EmServiceOffer),EM_STRUCT_VERSION,view(EL_STREAK15_CLOSE_SERVICE),
            EC_STREAK15_MAJOR,EC_STREAK15_MINOR,0,&streak15LifecycleApi,sizeof(streak15LifecycleApi),0};
        if (const auto status=host.publish_service(host.instance,&streak15CloseOffer);status!=EM_OK) {
            removeRoutes(registered);life.reset();client.reset();return status;
        }
        const EmServiceOffer streak15XpOffer{sizeof(EmServiceOffer),EM_STRUCT_VERSION,view(EL_STREAK15_XP_SERVICE),
            EC_STREAK15_MAJOR,EC_STREAK15_MINOR,0,&streak15XpApi,sizeof(streak15XpApi),0};
        if (const auto status=host.publish_service(host.instance,&streak15XpOffer);status!=EM_OK) {
            removeRoutes(registered);life.reset();client.reset();return status;
        }
        const EmServiceOffer streakPackageXpOffer{sizeof(EmServiceOffer),EM_STRUCT_VERSION,
            view(EL_STREAK_PACKAGE_XP_SERVICE),EC_STREAK_PACKAGE_MAJOR,EC_STREAK_PACKAGE_MINOR,0,
            &streakPackageXpApi,sizeof(streakPackageXpApi),0};
        if (const auto status=host.publish_service(host.instance,&streakPackageXpOffer);status!=EM_OK) {
            removeRoutes(registered);life.reset();client.reset();return status;
        }
        const EmServiceOffer walkingOffer{sizeof(EmServiceOffer),EM_STRUCT_VERSION,view(EL_WALKING_SERVICE),
            EL_COMMISSIONS_NATIVE_MAJOR,EL_COMMISSIONS_NATIVE_MINOR,0,&walkingIngress,sizeof(walkingIngress),0};
        if (const auto status=host.publish_service(host.instance,&walkingOffer);status!=EM_OK) {
            removeRoutes(registered); life.reset(); client.reset(); return status;
        }
        const EmServiceOffer wheatOffer{sizeof(EmServiceOffer),EM_STRUCT_VERSION,view(EL_MATURE_WHEAT_SERVICE),
            EL_COMMISSIONS_NATIVE_MAJOR,EL_COMMISSIONS_NATIVE_MINOR,0,&wheatIngress,sizeof(wheatIngress),0};
        if (const auto status=host.publish_service(host.instance,&wheatOffer);status!=EM_OK) {
            removeRoutes(registered); life.reset(); client.reset(); return status;
        }
        const EmServiceOffer commissionRewardOffer{sizeof(EmServiceOffer),EM_STRUCT_VERSION,
            view(EL_COMMISSION_REWARD_SERVICE),EL_COMMISSION_REWARD_MAJOR,EL_COMMISSION_REWARD_MINOR,
            0,&commissionRewardApi,sizeof(commissionRewardApi),0};
        if (const auto status=host.publish_service(host.instance,&commissionRewardOffer);status!=EM_OK) {
            removeRoutes(registered); life.reset(); client.reset(); return status;
        }
        const EmServiceOffer commissionFinalizeOffer{sizeof(EmServiceOffer),EM_STRUCT_VERSION,
            view(EL_COMMISSION_FINALIZE_SERVICE),EL_COMMISSION_FINALIZE_MAJOR,EL_COMMISSION_FINALIZE_MINOR,
            0,&commissionFinalizeApi,sizeof(commissionFinalizeApi),0};
        if (const auto status=host.publish_service(host.instance,&commissionFinalizeOffer);status!=EM_OK) {
            removeRoutes(registered); life.reset(); client.reset(); return status;
        }
        const EmServiceOffer encounterOffer{sizeof(EmServiceOffer),EM_STRUCT_VERSION,
            view(EL_ENCOUNTER_COMMISSION_SERVICE),EL_COMMISSIONS_NATIVE_MAJOR,EL_COMMISSIONS_NATIVE_MINOR,
            0,&encounterCommission,sizeof(encounterCommission),0};
        if (const auto status=host.publish_service(host.instance,&encounterOffer);status!=EM_OK) {
            removeRoutes(registered); life.reset(); client.reset(); return status;
        }
        const EmServiceOffer offer{sizeof(EmServiceOffer),EM_STRUCT_VERSION,view(EL_NATIVE_SERVICE_ID),
            EL_NATIVE_MAJOR,EL_NATIVE_MINOR,0,&native,sizeof(native),0};
        if (const auto status=host.publish_service(host.instance,&offer);status!=EM_OK) {
            removeRoutes(registered); life.reset(); client.reset(); return status;
        }
        const EmServiceOffer firstJoinOffer{sizeof(EmServiceOffer),EM_STRUCT_VERSION,view(EL_FIRST_JOIN_SERVICE),
            EC_FIRST_JOIN_MAJOR,EC_FIRST_JOIN_MINOR,0,&firstJoinApi,sizeof(firstJoinApi),0};
        if(const auto status=host.publish_service(host.instance,&firstJoinOffer);status!=EM_OK) {
            removeRoutes(registered);life.reset();client.reset();return status;
        }
        const EmServiceOffer invitePolicy{sizeof(EmServiceOffer),EM_STRUCT_VERSION,
            view(EL_WORLD_INVITE_POLICY_SERVICE),EL_WORLD_INVITE_POLICY_MAJOR,EL_WORLD_INVITE_POLICY_MINOR,0,
            &worldInvitePolicy,sizeof(worldInvitePolicy),0};
        if (const auto status=host.publish_service(host.instance,&invitePolicy);status!=EM_OK) {
            removeRoutes(registered); life.reset(); client.reset(); return status;
        }
        const EmServiceOffer presencePolicy{sizeof(EmServiceOffer),EM_STRUCT_VERSION,view(EL_FRIEND_PRESENCE_NATIVE_SERVICE),
            EL_FRIEND_PRESENCE_NATIVE_MAJOR,EL_FRIEND_PRESENCE_NATIVE_MINOR,0,&friendPresenceApi,sizeof(friendPresenceApi),0};
        if (const auto status=host.publish_service(host.instance,&presencePolicy);status!=EM_OK) {
            removeRoutes(registered); life.reset(); client.reset(); return status;
        }
        const EmServiceOffer handbookOriginalOffer{sizeof(EmServiceOffer),EM_STRUCT_VERSION,view(EL_HANDBOOK_ORIGINAL_SERVICE),
            EL_HANDBOOK_ORIGINAL_MAJOR,EL_HANDBOOK_ORIGINAL_MINOR,0,&handbookOriginalApi,sizeof(handbookOriginalApi),0};
        if(const auto status=host.publish_service(host.instance,&handbookOriginalOffer);status!=EM_OK){
            removeRoutes(registered);life.reset();client.reset();return status;
        }
        const EmServiceOffer starterOffer{sizeof(EmServiceOffer),EM_STRUCT_VERSION,view(EL_STARTER_ITEMS_SERVICE),
            EL_STARTER_ITEMS_MAJOR,EL_STARTER_ITEMS_MINOR,0,&starterItemsApi,sizeof(starterItemsApi),0};
        if (const auto status=host.publish_service(host.instance,&starterOffer);status!=EM_OK) {
            removeRoutes(registered); life.reset(); client.reset(); return status;
        }
        const EmServiceOffer finalizeOffer{sizeof(EmServiceOffer),EM_STRUCT_VERSION,view(EL_CHECKIN_FINALIZE_SERVICE),
            EL_CHECKIN_FINALIZE_MAJOR,EL_CHECKIN_FINALIZE_MINOR,0,&checkinFinalizeApi,sizeof(checkinFinalizeApi),0};
        if(const auto status=host.publish_service(host.instance,&finalizeOffer);status!=EM_OK) {
            removeRoutes(registered);life.reset();client.reset();return status;
        }
        const EmServiceOffer materialOffer{sizeof(EmServiceOffer),EM_STRUCT_VERSION,view(EL_CHECKIN_MATERIAL_SERVICE),
            EL_CHECKIN_MATERIAL_MAJOR,EL_CHECKIN_MATERIAL_MINOR,0,&checkinMaterialApi,sizeof(checkinMaterialApi),0};
        if(const auto status=host.publish_service(host.instance,&materialOffer);status!=EM_OK) {
            removeRoutes(registered);life.reset();client.reset();return status;
        }
        const EmServiceOffer commissionXpOffer{sizeof(EmServiceOffer),EM_STRUCT_VERSION,view(EL_COMMISSION_XP_SERVICE),
            EL_COMMISSION_XP_MAJOR,EL_COMMISSION_XP_MINOR,0,&commissionXpApi,sizeof(commissionXpApi),0};
        if(const auto status=host.publish_service(host.instance,&commissionXpOffer);status!=EM_OK) {
            removeRoutes(registered);life.reset();client.reset();return status;
        }
        const EmServiceOffer makeupReservationOffer{sizeof(EmServiceOffer),EM_STRUCT_VERSION,
            view(EL_MAKEUP_RESERVATION_SERVICE),EL_MAKEUP_RESERVATION_MAJOR,EL_MAKEUP_RESERVATION_MINOR,0,
            &historicalMakeupApi,sizeof(historicalMakeupApi),0};
        if(const auto status=host.publish_service(host.instance,&makeupReservationOffer);status!=EM_OK) {
            removeRoutes(registered);life.reset();client.reset();return status;
        }
        const EmServiceOffer makeupOriginalOffer{sizeof(EmServiceOffer),EM_STRUCT_VERSION,
            view(EL_MAKEUP_ORIGINAL_SERVICE),EL_MAKEUP_ORIGINAL_MAJOR,EL_MAKEUP_ORIGINAL_MINOR,0,
            &historicalMakeupOriginalApi,sizeof(historicalMakeupOriginalApi),0};
        if(const auto status=host.publish_service(host.instance,&makeupOriginalOffer);status!=EM_OK) {
            removeRoutes(registered);life.reset();client.reset();return status;
        }
        const EmServiceOffer makeupMaterialsOffer{sizeof(EmServiceOffer),EM_STRUCT_VERSION,
            view(EL_MAKEUP_MATERIAL_LINK_SERVICE),EC_MAKEUP_MATERIAL_MAJOR,EC_MAKEUP_MATERIAL_MINOR,0,
            &historicalMakeupMaterialLinkApi,sizeof(historicalMakeupMaterialLinkApi),0};
        if(const auto status=host.publish_service(host.instance,&makeupMaterialsOffer);status!=EM_OK) {
            removeRoutes(registered);life.reset();client.reset();return status;
        }
        const EmServiceOffer makeupDrawOffer{sizeof(EmServiceOffer),EM_STRUCT_VERSION,
            view(EL_MAKEUP_DRAW_SERVICE),EL_MAKEUP_DRAW_MAJOR,EL_MAKEUP_DRAW_MINOR,0,
            &historicalMakeupDrawApi,sizeof(historicalMakeupDrawApi),0};
        if(const auto status=host.publish_service(host.instance,&makeupDrawOffer);status!=EM_OK) {
            removeRoutes(registered);life.reset();client.reset();return status;
        }
        const EmServiceOffer makeupStartOffer{sizeof(EmServiceOffer),EM_STRUCT_VERSION,
            view(EL_MAKEUP_START_SERVICE),EL_MAKEUP_START_MAJOR,EL_MAKEUP_START_MINOR,0,
            &historicalMakeupStartApi,sizeof(historicalMakeupStartApi),0};
        if(const auto status=host.publish_service(host.instance,&makeupStartOffer);status!=EM_OK) {
            removeRoutes(registered);life.reset();client.reset();return status;
        }
        const EmServiceOffer makeupXpOffer{sizeof(EmServiceOffer),EM_STRUCT_VERSION,
            view(EL_MAKEUP_XP_SERVICE),EL_MAKEUP_XP_MAJOR,EL_MAKEUP_XP_MINOR,0,
            &historicalMakeupXpApi,sizeof(historicalMakeupXpApi),0};
        if(const auto status=host.publish_service(host.instance,&makeupXpOffer);status!=EM_OK) {
            removeRoutes(registered);life.reset();client.reset();return status;
        }
        const EmServiceOffer makeupCloseOffer{sizeof(EmServiceOffer),EM_STRUCT_VERSION,
            view(EL_MAKEUP_CLOSE_SERVICE),EL_MAKEUP_CLOSE_MAJOR,EL_MAKEUP_CLOSE_MINOR,0,
            &historicalMakeupCloseApi,sizeof(historicalMakeupCloseApi),0};
        if(const auto status=host.publish_service(host.instance,&makeupCloseOffer);status!=EM_OK) {
            removeRoutes(registered);life.reset();client.reset();return status;
        }
        const EmServiceOffer orbXpOffer{sizeof(EmServiceOffer),EM_STRUCT_VERSION,view(EL_ORB_XP_SERVICE),
            EL_ORB_XP_MAJOR,EL_ORB_XP_MINOR,0,&orbXpApi,sizeof(orbXpApi),0};
        if(const auto status=host.publish_service(host.instance,&orbXpOffer);status!=EM_OK) {
            removeRoutes(registered);life.reset();client.reset();return status;
        }
        const EmServiceOffer xpOffer{sizeof(EmServiceOffer),EM_STRUCT_VERSION,view(EL_CHECKIN_XP_SERVICE),
            EL_CHECKIN_XP_MAJOR,EL_CHECKIN_XP_MINOR,0,&checkinXpApi,sizeof(checkinXpApi),0};
        if(const auto status=host.publish_service(host.instance,&xpOffer);status!=EM_OK) {
            removeRoutes(registered);life.reset();client.reset();return status;
        }
        const EmServiceOffer silverOffer{sizeof(EmServiceOffer),EM_STRUCT_VERSION,view(EL_STARTER_SILVER_SERVICE),
            EC_STARTER_SILVER_MAJOR,EC_STARTER_SILVER_MINOR,0,&starterSilverApi,sizeof(starterSilverApi),0};
        if (const auto status=host.publish_service(host.instance,&silverOffer);status!=EM_OK) {
            removeRoutes(registered);life.reset();client.reset();return status;
        }
        const EmServiceOffer checkinLedgerOffer{sizeof(EmServiceOffer),EM_STRUCT_VERSION,view(EL_NATIVE_CHECKIN_LEDGER_SERVICE),
            EL_NATIVE_CHECKIN_LEDGER_MAJOR,EL_NATIVE_CHECKIN_LEDGER_MINOR,0,&checkinLedgerApi,sizeof(checkinLedgerApi),0};
        if (const auto status=host.publish_service(host.instance,&checkinLedgerOffer);status!=EM_OK) {
            removeRoutes(registered); life.reset(); client.reset(); return status;
        }
        enabled=true;
        nativeOwner.store(&thisThread,std::memory_order_release);
        host.log(host.instance,EM_LOG_INFO,view("Life enabled; private progression only"));
        return EM_OK;
    } catch (...) {
        removeRoutes(registered); life.reset(); client.reset(); return EM_INTERNAL_ERROR;
    }
}
extern "C" EM_EXPORT EmStatus EM_CALL EternalModule_Disable() noexcept {
    if (enabled) removeRoutes(std::size(routes));
    nativeOwner.store(nullptr,std::memory_order_release);
    orbXpWorld={};
    if (enabled && life) {
        try {
            if (persistDefeats()!=EC_OK) host.log(host.instance,EM_LOG_WARNING,view("Life defeat batch not saved"));
        } catch (...) { host.log(host.instance,EM_LOG_WARNING,view("Life defeat batch not saved")); }
    }
    if (enabled && life) {
        try {
            if (persistWheat()!=EC_OK) host.log(host.instance,EM_LOG_WARNING,view("Life wheat batch not saved"));
        } catch (...) { host.log(host.instance,EM_LOG_WARNING,view("Life wheat batch not saved")); }
    }
    if (enabled && life) {
        try {
            if (persistWalking()!=EC_OK) host.log(host.instance,EM_LOG_WARNING,view("Life walking batch not saved"));
        } catch (...) { host.log(host.instance,EM_LOG_WARNING,view("Life walking batch not saved")); }
    }
    if (enabled && life) {
        try {
            if (persistNaturalIron()!=EC_OK) host.log(host.instance,EM_LOG_WARNING,view("Life natural iron batch not saved"));
        } catch (...) { host.log(host.instance,EM_LOG_WARNING,view("Life natural iron batch not saved")); }
    }
    pendingNaturalIron.clear();
    pendingWalk.clear();
    pendingWalkRemaining.clear();
    walkNeedsRetry=false;
    pendingDefeats.clear();
    pendingWheat.clear();
    commissionWorld={};
    enabled=false; life.reset(); client.reset(); return EM_OK;
}
extern "C" EM_EXPORT EmStatus EM_CALL EternalModule_Unload() noexcept {
    if (enabled) return EM_CONFLICT;
    loaded=false; host={}; return EM_OK;
}
