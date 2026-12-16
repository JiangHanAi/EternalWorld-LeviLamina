#include "LifeLedgerBridge.hpp"
#include "EternalSDK/Core/native_life_checkin_ledger_abi.h"
#include "EternalSDK/Core/native_life_starter_silver_abi.h"
#include "EternalSDK/Life/native_checkin_ledger_abi.h"
#include "EternalSDK/Life/native_starter_items_abi.h"
#include "EternalSDK/Life/native_checkin_material_abi.h"
#include "EternalSDK/Life/native_checkin_finalize_abi.h"
#include "EternalSDK/Life/checkin_material.hpp"
#include "ll/api/service/Bedrock.h"
#include "mc/deps/core/file/PathBuffer.h"
#include "mc/world/level/Level.h"
#include "mc/world/level/storage/LevelStorage.h"
#include <nlohmann/json.hpp>
#include <array>
#include <charconv>
#include <chrono>
#include <fstream>
#include <optional>
#include <stdexcept>

namespace eternal::adapter::life_ledger {
namespace {
namespace fs=std::filesystem;
bool same(EcId128 a,EcId128 b) {return a.low==b.low&&a.high==b.high;}
bool present(EcId128 a) {return a.low||a.high;}
std::optional<EcId128> key(std::string_view raw) {
    if (raw.size()!=32||raw.find_first_not_of("0123456789abcdef")!=raw.npos) return {};
    EcId128 out{};
    const auto* ptr=raw.data();
    if (std::from_chars(ptr,ptr+16,out.high,16).ec!=std::errc{}||
        std::from_chars(ptr+16,ptr+32,out.low,16).ec!=std::errc{}||!present(out)) return {};
    return out;
}
std::uint64_t wall() {
    const auto now=std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    return now>0?static_cast<std::uint64_t>(now):0;
}
constexpr std::int64_t cycle(std::uint64_t ms) {
    return ms>=259200000&&ms<=253402271999999ULL?
        static_cast<std::int64_t>((ms+14400000)/86400000):-1;
}
std::string readPrivate(const fs::path& path) {
    if (fs::symlink_status(path).type()!=fs::file_type::regular)
        throw std::runtime_error("Expected regular Life ledger configuration");
    std::array<char,4097> buffer{};
    std::ifstream file(path,std::ios::binary);
    if (!file) throw std::runtime_error("Unreadable Life ledger configuration");
    file.read(buffer.data(),static_cast<std::streamsize>(buffer.size()));
    const auto used=file.gcount();
    if (file.bad()||!file.eof()||used<1||used>=static_cast<std::streamsize>(buffer.size()))
        throw std::runtime_error("Invalid Life ledger configuration");
    return {buffer.data(),static_cast<std::size_t>(used)};
}
enum class LedgerScope { Checkin, StarterItems, StarterSilver, CheckinXp, CheckinMaterial };
std::optional<EcId128> isolatedWorld(const fs::path& mod,Level& callerLevel,
                                    LedgerScope scope=LedgerScope::Checkin) {
    const auto live=ll::service::getLevel();
    if (!live||&*live!=&callerLevel) return {};
    std::array<bool,3> seen{};
    bool malformed{};
    const auto configName=scope==LedgerScope::CheckinMaterial?"checkin-items.json":
                          scope==LedgerScope::CheckinXp?"checkin-xp.json":
                          scope==LedgerScope::StarterItems?"starter-items.json":
                          scope==LedgerScope::StarterSilver?"starter-silver.json":"checkin-ledger.json";
    const auto config=nlohmann::json::parse(readPrivate(mod/"config"/"life"/configName),
        [&](int,nlohmann::json::parse_event_t event,nlohmann::json& token) {
            if (event==nlohmann::json::parse_event_t::key) {
                const auto& name=token.get_ref<const std::string&>();
                const auto field=name=="mode"?0u:name=="storage_path"?1u:name=="world_instance_id"?2u:3u;
                if (field>=seen.size()||seen[field]) malformed=true;
                else seen[field]=true;
            }
            return true;
        });
    if (malformed||!config.is_object()||config.size()!=3||config.at("mode")!="isolated-test") return {};
    const auto marker=config.at("world_instance_id").get<std::string>();
    const auto id=key(marker);
    const auto storagePath=config.at("storage_path").get<std::string>();
    if (!id||storagePath.empty()||storagePath.size()>1024||storagePath.find('\0')!=std::string::npos) return {};
    const auto configured=fs::path(std::u8string(storagePath.begin(),storagePath.end()));
    if (!configured.is_absolute()) return {};
    const auto raw=callerLevel.getLevelStorage().getFullPath().value;
    if (raw.empty()) return {};
    const auto actual=fs::canonical(fs::u8path(raw));
    if (!fs::equivalent(configured,actual)) return {};
    const auto markerName=scope==LedgerScope::CheckinMaterial?".eternalworld-checkin-items-id":
                          scope==LedgerScope::CheckinXp?".eternalworld-checkin-xp-id":
                          scope==LedgerScope::StarterItems?".eternalworld-starter-items-id":
                          scope==LedgerScope::StarterSilver?".eternalworld-starter-silver-id":".eternalworld-life-ledger-id";
    auto observed=readPrivate(actual/markerName);
    if (!observed.empty()&&observed.back()=='\n') {
        observed.pop_back();
        if (!observed.empty()&&observed.back()=='\r') observed.pop_back();
    }
    return observed==marker?id:std::nullopt;
}
template<class T>
const T* service(eternal::host::Host& host,std::string_view name,std::uint32_t version,
                 std::uint32_t major,std::uint32_t minor) {
    const EmServiceRequest request{sizeof(request),EM_STRUCT_VERSION,
        {name.data(),static_cast<std::uint32_t>(name.size()),0},major,minor,0,0};
    EmServiceReference ref{sizeof(ref),EM_STRUCT_VERSION};
    if (host.queryService(request,ref)!=EM_OK||!ref.table||ref.table_size<sizeof(T)||
        ref.api_major!=major||ref.api_minor<minor) return nullptr;
    const auto* api=static_cast<const T*>(ref.table);
    return api->struct_size>=sizeof(T)&&api->struct_size<=ref.table_size&&api->struct_version==version&&
           api->api_major==major&&api->api_minor>=minor?api:nullptr;
}
}
EcStatus pickupStarterItem(eternal::host::Host& host,const fs::path& mod,Level& level,EcPlayerId player,
                           std::string_view receipt,std::uint32_t line,std::int64_t attempt,
                           EcCommercePrepareClaim prepare,EcCommerceApplyStack applyStack,void* context) noexcept {
    try {
        const auto claim=key(receipt);
        if(!host.onBoundThread()||!present(player)||!claim||line<1||line>4||attempt<0||
           !prepare||!applyStack||!context)return EC_INVALID_ARGUMENT;
        const auto* life=service<ElStarterItemsApi>(host,EL_STARTER_ITEMS_SERVICE,
            EL_STARTER_ITEMS_VERSION,EL_STARTER_ITEMS_MAJOR,EL_STARTER_ITEMS_MINOR);
        const auto* commerce=service<EcStarterItemsApi>(host,EC_STARTER_ITEMS_SERVICE,
            EL_STARTER_ITEMS_VERSION,EL_STARTER_ITEMS_MAJOR,EL_STARTER_ITEMS_MINOR);
        if(!life||!life->bind||!commerce||!commerce->reserve||!commerce->pickup)return EC_DENIED;
        const auto world=isolatedWorld(mod,level,LedgerScope::StarterItems);
        if(!world)return EC_DENIED;
        ElStarterItemRequest request{sizeof(request),EL_STARTER_ITEMS_VERSION,*world,player,*claim,line,1,0,attempt};
        std::int64_t linked{},reserved{};
        const auto found=life->bind(&request,&linked);
        if(found!=EC_OK)return found;
        if(linked<0)return EC_CONFLICT;
        request.delivery_id=linked;
        const auto result=commerce->reserve(&request,&reserved);
        if(result!=EC_OK)return result;
        if(reserved<=0||(linked&&linked!=reserved))return EC_CONFLICT;
        // Crashes before this durable link leave only an inert, recoverable Commerce reservation.
        request.delivery_id=reserved;
        if(life->bind(&request,&linked)!=EC_OK||linked!=reserved)return EC_CONFLICT;
        const auto current=isolatedWorld(mod,level,LedgerScope::StarterItems);
        if(!current||!same(*current,*world))return EC_DENIED;
        return commerce->pickup(&request,prepare,applyStack,context);
    } catch (...) {return EC_DENIED;}
}
EcStatus finalizeCheckin(eternal::host::Host& host,const fs::path& mod,Level& level,const EcNativeIngressApi& ingress,
                         const EcNativePlayerIdentity& identity,EcPlayerId player,std::uint64_t generation,
                         std::string_view receipt,std::int64_t& day) noexcept {
    try {
        const auto claim=key(receipt);
        if(!host.onBoundThread()||!claim||!generation||!present(player))return EC_INVALID_ARGUMENT;
        const auto* life=service<ElCheckinFinalizeApi>(host,EL_CHECKIN_FINALIZE_SERVICE,
            EL_CHECKIN_FINALIZE_VERSION,EL_CHECKIN_FINALIZE_MAJOR,EL_CHECKIN_FINALIZE_MINOR);
        if(!life||!life->preview||!life->commit)return EC_DENIED;
        const auto world=isolatedWorld(mod,level);
        if(!world)return EC_DENIED;
        // The existing read-only receipt route compares all Core ledger legs; a missing original
        // never creates a payout, even if Life has old local projections.
        switch(apply(host,mod,level,ingress,identity,player,generation,"recover "+std::string(receipt))){
        case Outcome::Linked:break;
        case Outcome::Disabled:return EC_DENIED;
        case Outcome::NoMatch:return EC_NOT_FOUND;
        case Outcome::OriginalNeedsLink:case Outcome::Unconfirmed:return EC_PENDING;
        default:return EC_CONFLICT;
        }
        const ElCheckinFinalizeQuery query{sizeof(query),EL_CHECKIN_FINALIZE_VERSION,player,*world,*claim,0};
        ElCheckinFinalizePlan plan{sizeof(plan),EL_CHECKIN_FINALIZE_VERSION};
        const auto found=life->preview(&query,&plan);
        if(found!=EC_OK)return found;
        if(plan.struct_size!=sizeof(plan)||plan.struct_version!=EL_CHECKIN_FINALIZE_VERSION||
           !same(plan.player_id,player)||!same(plan.world_instance,*world)||!same(plan.claim_id,*claim)||
           !present(plan.core_receipt)||plan.day<0||plan.core_committed_at<=0||
           static_cast<uint64_t>(plan.core_committed_at)>wall()||plan.material_id<0||
           cycle(static_cast<uint64_t>(plan.core_committed_at))!=plan.day||
           (plan.material_id>0?!eternal::sdk::checkinMaterial(plan.item_code,plan.count):bool(plan.item_code||plan.count)))
            return EC_CONFLICT;
        EcCheckinMaterialProof material{sizeof(material),EC_CHECKIN_MATERIAL_PROOF_VERSION};
        if(plan.material_id>0){
            const auto inventory=isolatedWorld(mod,level,LedgerScope::CheckinMaterial);
            if(!inventory||!same(*inventory,*world))return EC_DENIED;
            const auto* commerce=service<EcCheckinMaterialProofApi>(host,EC_CHECKIN_MATERIAL_PROOF_SERVICE,
                EC_CHECKIN_MATERIAL_PROOF_VERSION,EC_CHECKIN_MATERIAL_PROOF_MAJOR,EC_CHECKIN_MATERIAL_PROOF_MINOR);
            if(!commerce||!commerce->read)return EC_PENDING;
            const ElCheckinMaterial selection{sizeof(selection),EL_CHECKIN_MATERIAL_VERSION,player,*world,*claim,
                plan.core_receipt,plan.day,plan.material_id,0,plan.item_code,plan.count};
            const auto saved=commerce->read(&selection,&material);
            if(saved!=EC_OK)return saved==EC_NOT_FOUND?EC_PENDING:saved;
            const auto& actual=material.route;
            if(material.struct_size!=sizeof(material)||material.struct_version!=EC_CHECKIN_MATERIAL_PROOF_VERSION||
               material.reserved||material.slot>=36||material.reviewed_at_unix_ms<static_cast<uint64_t>(plan.core_committed_at)||
               material.reviewed_at_unix_ms>wall()||actual.struct_size!=sizeof(actual)||
               actual.struct_version!=EL_CHECKIN_MATERIAL_VERSION||actual.day!=plan.day||
               actual.original_id!=plan.material_id||actual.expected_attempt<=0||actual.item_code!=plan.item_code||
               actual.count!=plan.count||!same(actual.player_id,player)||!same(actual.world_instance,*world)||
               !same(actual.claim_id,*claim)||!same(actual.core_receipt,plan.core_receipt))return EC_CONFLICT;
            const auto currentInventory=isolatedWorld(mod,level,LedgerScope::CheckinMaterial);
            if(!currentInventory||!same(*currentInventory,*world))return EC_DENIED;
        }
        const auto current=isolatedWorld(mod,level);
        if(!current||!same(*current,*world))return EC_DENIED;
        std::int64_t closed{-1};
        const auto result=life->commit(&query,plan.core_receipt,plan.material_id>0?&material:nullptr,&closed);
        if(result!=EC_OK)return result;
        if(closed!=plan.day)return EC_CONFLICT;
        day=closed;
        return EC_OK;
    }catch(...){return EC_DENIED;}
}
EcStatus claimCheckinMaterial(eternal::host::Host& host,const fs::path& mod,Level& level,const EcNativeIngressApi& ingress,
    const EcNativePlayerIdentity& identity,EcPlayerId player,std::uint64_t generation,std::string_view receipt,
    std::int64_t attempt,EcCommercePrepareClaim prepare,EcCommerceApplyStack applyStack,void* context,
    std::int64_t& day,std::int64_t& original) noexcept {
    try {
        const auto claim=key(receipt);
        if(!host.onBoundThread()||!present(player)||!generation||!claim||attempt<0||
           !prepare||!applyStack||!context)return EC_INVALID_ARGUMENT;
        const auto* life=service<ElCheckinMaterialApi>(host,EL_CHECKIN_MATERIAL_SERVICE,
            EL_CHECKIN_MATERIAL_VERSION,EL_CHECKIN_MATERIAL_MAJOR,EL_CHECKIN_MATERIAL_MINOR);
        const auto* commerce=service<EcCheckinMaterialApi>(host,EC_CHECKIN_MATERIAL_SERVICE,
            EL_CHECKIN_MATERIAL_VERSION,EL_CHECKIN_MATERIAL_MAJOR,EL_CHECKIN_MATERIAL_MINOR);
        if(!life||!life->bind||!commerce||!commerce->reserve||!commerce->pickup)return EC_DENIED;
        const auto world=isolatedWorld(mod,level,LedgerScope::CheckinMaterial);
        const auto ledgerWorld=isolatedWorld(mod,level);
        if(!world||!ledgerWorld||!same(*world,*ledgerWorld))return EC_DENIED;
        // Only use the actual combined Core original. The recover path cannot issue currency.
        if(apply(host,mod,level,ingress,identity,player,generation,"recover "+std::string(receipt))!=Outcome::Linked)
            return EC_CONFLICT;
        ElCheckinMaterial request{sizeof(request),EL_CHECKIN_MATERIAL_VERSION,player,*world,*claim,{},-1,0,attempt,0,0};
        const auto valid=[&](const ElCheckinMaterial& r) {
            return r.struct_size==sizeof(r)&&r.struct_version==EL_CHECKIN_MATERIAL_VERSION&&same(r.player_id,player)&&
                same(r.world_instance,*world)&&same(r.claim_id,*claim)&&present(r.core_receipt)&&r.original_id>=0&&
                cycle(wall())==r.day&&r.day>=0&&r.expected_attempt==attempt&&eternal::sdk::checkinMaterial(r.item_code,r.count);
        };
        const auto resolved=life->bind(&request);
        if(resolved!=EC_OK)return resolved;
        if(!valid(request))return EC_CONFLICT;
        std::int64_t reserved{};
        if(const auto status=commerce->reserve(&request,&reserved);status!=EC_OK)return status;
        if(reserved<=0||(request.original_id&&request.original_id!=reserved))return EC_CONFLICT;
        const auto pinned=request;
        request.original_id=reserved;
        if(life->bind(&request)!=EC_OK||!valid(request)||request.original_id!=reserved||
           !same(request.core_receipt,pinned.core_receipt)||request.day!=pinned.day||
           request.item_code!=pinned.item_code||request.count!=pinned.count)return EC_CONFLICT;
        const auto current=isolatedWorld(mod,level,LedgerScope::CheckinMaterial);
        const auto currentLedger=isolatedWorld(mod,level);
        if(!current||!currentLedger||!same(*current,*world)||!same(*currentLedger,*world))return EC_DENIED;
        day=request.day;original=reserved;
        return commerce->pickup(&request,prepare,applyStack,context);
    }catch(...){return EC_DENIED;}
}
EcStatus claimCheckinXp(eternal::host::Host& host,const fs::path& mod,Level& level,const EcNativeIngressApi& ingress,
                        const EcNativePlayerIdentity& identity,EcPlayerId player,std::uint64_t generation,
                        std::string_view receipt,std::int64_t before,ElCheckinXpLiveApply applyXp,void* context) noexcept {
    try {
        const auto claim=key(receipt);
        if(!host.onBoundThread()||!present(player)||!generation||!claim||!applyXp||!context||before<0)
            return EC_INVALID_ARGUMENT;
        const auto* xp=service<ElCheckinXpApi>(host,EL_CHECKIN_XP_SERVICE,EL_CHECKIN_XP_VERSION,
            EL_CHECKIN_XP_MAJOR,EL_CHECKIN_XP_MINOR);
        if(!xp||!xp->issue)return EC_DENIED;
        const auto world=isolatedWorld(mod,level,LedgerScope::CheckinXp);
        const auto ledgerWorld=isolatedWorld(mod,level);
        if(!world||!ledgerWorld||!same(*world,*ledgerWorld))return EC_DENIED;
        // Recover asks Core only for the exact original ledger receipt; it cannot settle any money.
        const auto proof=apply(host,mod,level,ingress,identity,player,generation,"recover "+std::string(receipt));
        if(proof!=Outcome::Linked)return EC_CONFLICT;
        const auto current=isolatedWorld(mod,level,LedgerScope::CheckinXp);
        const auto currentLedger=isolatedWorld(mod,level);
        if(!current||!currentLedger||!same(*current,*world)||!same(*currentLedger,*world))return EC_DENIED;
        const ElCheckinXpRequest request{sizeof(request),EL_CHECKIN_XP_VERSION,*world,player,*claim,before,0};
        return xp->issue(&request,applyXp,context);
    }catch(...){return EC_DENIED;}
}
Outcome applyStarterSilver(eternal::host::Host& host,const fs::path& mod,Level& level,const EcNativeIngressApi& ingress,
                           const EcNativePlayerIdentity& identity,EcPlayerId player,std::uint64_t generation,
                           std::string_view receipt,bool confirm) noexcept {
    try {
        const auto claim=key(receipt);
        if(!claim)return Outcome::Invalid;
        if(!host.onBoundThread()||!generation||!present(player)||!ingress.instance_epoch)return Outcome::Disabled;
        const auto* core=service<EcStarterSilverApi>(host,EC_STARTER_SILVER_SERVICE,
            EC_STARTER_SILVER_VERSION,EC_STARTER_SILVER_MAJOR,EC_STARTER_SILVER_MINOR);
        const auto* life=service<ElStarterSilverApi>(host,EL_STARTER_SILVER_SERVICE,
            EC_STARTER_SILVER_VERSION,EC_STARTER_SILVER_MAJOR,EC_STARTER_SILVER_MINOR);
        if(!core||!core->apply||!life||!life->verify)return Outcome::Disabled;
        const auto world=isolatedWorld(mod,level,LedgerScope::StarterSilver);
        if(!world)return Outcome::Disabled;
        EcStarterSilverQuery query{sizeof(query),EC_STARTER_SILVER_VERSION,player,*world,*claim,1,
            confirm?EL_STARTER_SILVER_INSPECT:EL_STARTER_SILVER_FIND_BOUND,0};
        uint32_t linked{};
        const auto eligible=life->verify(&query,nullptr,&linked);
        if(eligible==EC_NOT_FOUND||eligible==EC_CONFLICT)return Outcome::NoMatch;
        if(eligible!=EC_OK||linked>1)return Outcome::Unconfirmed;
        EcStarterSilverRequest request{sizeof(request),EC_STARTER_SILVER_VERSION,query,identity,generation};
        // Never pay again on conflict or ambiguous results; READ_NOT_FOUND is the sole eligible branch.
        request.query.action=EC_STARTER_SILVER_READ;
        EcStarterSilverResult original{sizeof(original),EC_STARTER_SILVER_VERSION};
        auto result=core->apply(ingress.bridge_nonce,&request,&original);
        if(result==EC_NOT_FOUND) {
            if(linked)return Outcome::Unconfirmed; // A lost/restored Core original is not authorization to replace it.
            if(!confirm)return Outcome::NoMatch;
            const auto current=isolatedWorld(mod,level,LedgerScope::StarterSilver);
            if(!current||!same(*current,*world))return Outcome::Disabled;
            query.action=EL_STARTER_SILVER_BIND;
            if(life->verify(&query,nullptr,&linked)!=EC_OK||linked)return Outcome::Unconfirmed;
            const auto bound=isolatedWorld(mod,level,LedgerScope::StarterSilver);
            if(!bound||!same(*bound,*world))return Outcome::Disabled;
            request.query.action=EC_STARTER_SILVER_SETTLE;
            original={sizeof(original),EC_STARTER_SILVER_VERSION};
            result=core->apply(ingress.bridge_nonce,&request,&original);
        } else if(result==EC_CONFLICT) return Outcome::NoMatch;
        if(result!=EC_OK||original.struct_size!=sizeof(original)||original.struct_version!=EC_STARTER_SILVER_VERSION||
           original.reserved||original.plan_version!=1||original.coin_minor!=30000||
           (original.flags&~EC_P2_SUBMISSION_REPLAYED)||!present(original.receipt_id)||
           !same(original.player_id,player)||!same(original.world_instance,*world)||!same(original.claim_id,*claim)||
           !original.completed_at_unix_ms||original.completed_at_unix_ms>wall())return Outcome::Unconfirmed;
        const auto current=isolatedWorld(mod,level,LedgerScope::StarterSilver);
        if(!current||!same(*current,*world))return Outcome::OriginalNeedsLink;
        query.action=EL_STARTER_SILVER_LINK;
        return life->verify(&query,&original,&linked)==EC_OK&&linked==1?Outcome::Linked:Outcome::OriginalNeedsLink;
    }catch(const std::exception&) {return Outcome::Disabled;}
      catch(...) {return Outcome::Unconfirmed;}
}
Outcome apply(eternal::host::Host& host,const fs::path& mod,Level& level,const EcNativeIngressApi& ingress,
              const EcNativePlayerIdentity& identity,EcPlayerId player,std::uint64_t generation,
              std::string_view arguments) noexcept {
    try {
        const bool confirm=arguments.starts_with("confirm ");
        const bool recover=arguments.starts_with("recover ");
        const auto claim=(confirm||recover)?key(arguments.substr(8)):std::nullopt;
        if (!claim) return Outcome::Invalid;
        if (!host.onBoundThread()||!generation||!present(player)||!ingress.instance_epoch) return Outcome::Disabled;
        const auto* core=service<EcNativeLifeCheckinLedgerApi>(host,EC_NATIVE_LIFE_CHECKIN_LEDGER_SERVICE_ID,
            EC_NATIVE_LIFE_CHECKIN_LEDGER_VERSION,EC_NATIVE_LIFE_CHECKIN_LEDGER_MAJOR,EC_NATIVE_LIFE_CHECKIN_LEDGER_MINOR);
        const auto* life=service<ElNativeCheckinLedgerApi>(host,EL_NATIVE_CHECKIN_LEDGER_SERVICE,
            EL_NATIVE_CHECKIN_LEDGER_VERSION,EL_NATIVE_CHECKIN_LEDGER_MAJOR,EL_NATIVE_CHECKIN_LEDGER_MINOR);
        if (!core||!core->checkin_ledger||!life||!life->lookup||!life->link_original) return Outcome::Disabled;
        const auto isolated=isolatedWorld(mod,level);
        if (!isolated) return Outcome::Disabled;
        ElNativeCheckinLedgerQuery selector{sizeof(selector),EL_NATIVE_CHECKIN_LEDGER_VERSION,*isolated,player,*claim,
            confirm?EL_NATIVE_CHECKIN_LEDGER_PREVIEW_TODAY:EL_NATIVE_CHECKIN_LEDGER_FIND_BOUND,0};
        ElNativeCheckinLedgerPlan plan{sizeof(plan),EL_NATIVE_CHECKIN_LEDGER_VERSION};
        const auto found=life->lookup(&selector,&plan);
        if (found==EC_NOT_FOUND||found==EC_CONFLICT) return Outcome::NoMatch;
        if (found!=EC_OK||plan.struct_size!=sizeof(plan)||plan.struct_version!=EL_NATIVE_CHECKIN_LEDGER_VERSION||
            plan.reserved||plan.plan_version!=1||plan.service_day<0||!same(plan.world_instance,*isolated)||
            !same(plan.player_id,player)||!same(plan.claim_id,*claim)) return Outcome::Unconfirmed;

        EcNativeLifeCheckinLedgerRequest request{};
        request.struct_size=sizeof(request);
        request.struct_version=EC_NATIVE_LIFE_CHECKIN_LEDGER_VERSION;
        request.player=identity;
        request.player_id=plan.player_id;
        request.world_instance=plan.world_instance;
        request.claim_id=plan.claim_id;
        request.session_generation=generation;
        request.service_day=plan.service_day;
        request.base_coin_minor=plan.base_coin_minor;
        request.extra_coin_minor=plan.extra_coin_minor;
        request.reputation=plan.reputation;
        request.plan_version=plan.plan_version;
        request.action=EC_NATIVE_LIFE_CHECKIN_LEDGER_READ;
        EcNativeLifeCheckinLedgerResult result{sizeof(result),EC_NATIVE_LIFE_CHECKIN_LEDGER_VERSION};
        auto status=core->checkin_ledger(ingress.bridge_nonce,&request,&result);
        if (status==EC_NOT_FOUND&&confirm) {
            // A refusal, expiry, I/O error or mismatched read is never interpreted as absence.
            const auto exact=isolatedWorld(mod,level);
            if (!exact||!same(*exact,*isolated)||cycle(wall())!=plan.service_day) return Outcome::NoMatch;
            // Only an authenticated Core absence in the same isolation allows
            // a new local binding. Never bind in a misconfigured or refused save.
            selector.action=EL_NATIVE_CHECKIN_LEDGER_BIND_TODAY;
            ElNativeCheckinLedgerPlan pinned{sizeof(pinned),EL_NATIVE_CHECKIN_LEDGER_VERSION};
            if (life->lookup(&selector,&pinned)!=EC_OK||pinned.struct_size!=sizeof(pinned)||
                pinned.struct_version!=EL_NATIVE_CHECKIN_LEDGER_VERSION||pinned.reserved||
                !same(pinned.world_instance,*isolated)||!same(pinned.player_id,player)||!same(pinned.claim_id,*claim)||
                pinned.service_day!=plan.service_day||pinned.plan_version!=plan.plan_version||
                pinned.base_coin_minor!=plan.base_coin_minor||pinned.extra_coin_minor!=plan.extra_coin_minor||
                pinned.reputation!=plan.reputation) return Outcome::Unconfirmed;
            request.action=EC_NATIVE_LIFE_CHECKIN_LEDGER_SETTLE;
            result={sizeof(result),EC_NATIVE_LIFE_CHECKIN_LEDGER_VERSION};
            status=core->checkin_ledger(ingress.bridge_nonce,&request,&result);
        }
        if (status==EC_NOT_FOUND) return Outcome::NoMatch;
        if (status!=EC_OK||result.struct_size!=sizeof(result)||
            result.struct_version!=EC_NATIVE_LIFE_CHECKIN_LEDGER_VERSION||
            result.reserved||(result.flags&~EC_P2_SUBMISSION_REPLAYED)||!present(result.receipt_id)||
            result.plan_version!=plan.plan_version||result.service_day!=plan.service_day||
            result.base_coin_minor!=plan.base_coin_minor||result.extra_coin_minor!=plan.extra_coin_minor||
            result.reputation!=plan.reputation||!same(result.world_instance,*isolated)||
            !same(result.player_id,player)||!same(result.claim_id,*claim)||
            cycle(result.completed_at_unix_ms)!=plan.service_day) return Outcome::Unconfirmed;
        const ElNativeCheckinLedgerProof proof{sizeof(proof),EL_NATIVE_CHECKIN_LEDGER_VERSION,plan,
            result.receipt_id,result.completed_at_unix_ms};
        return life->link_original(&proof)==EC_OK?Outcome::Linked:Outcome::OriginalNeedsLink;
    } catch (...) {return Outcome::Disabled;}
}
}
