#include "EternalSDK/Life/streak_material_policy.hpp"
#include "EternalSDK/Life/makeup_material.hpp"
#include "LifeLedgerBridge.hpp"
#include "EternalSDK/Life/native_makeup_close_abi.h"
#include "EternalSDK/Life/native_makeup_material_preflight_abi.h"
#include "NativePlayerXp.hpp"
#include "EternalSDK/Core/native_life_checkin_ledger_abi.h"
#include "EternalSDK/Core/native_life_starter_silver_abi.h"
#include "EternalSDK/Life/native_checkin_ledger_abi.h"
#include "EternalSDK/Life/native_starter_items_abi.h"
#include "EternalSDK/Life/native_handbook_original_abi.h"
#include "EternalSDK/Life/native_checkin_material_abi.h"
#include "EternalSDK/Life/native_makeup_reservation_abi.h"
#include "EternalSDK/Life/native_checkin_finalize_abi.h"
#include "EternalSDK/Life/native_commission_reward_abi.h"
#include "EternalSDK/Life/native_commission_finalize_abi.h"
#include "EternalSDK/Content/commission_rewards_abi.h"
#include "EternalSDK/Life/checkin_material.hpp"
#include "EternalSDK/Life/checkin_economy.hpp"
#include "EternalSDK/Life/native_paid_title_equipment_abi.h"
#include "EternalSDK/Life/paid_titles.hpp"
#include "ll/api/service/Bedrock.h"
#include "mc/deps/core/file/PathBuffer.h"
#include "mc/entity/components/UserEntityIdentifierComponent.h"
#include "mc/world/level/Level.h"
#include "mc/world/actor/player/Player.h"
#include "mc/world/level/storage/LevelStorage.h"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <array>
#include <algorithm>
#include <iterator>
#include <tuple>
#include <vector>
#include <charconv>
#include <chrono>
#include <cstring>
#include <fstream>
#include <iterator>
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
enum class LedgerScope { Checkin, StarterItems, StarterSilver, CheckinXp, CheckinMaterial, CommissionReward,
                         CommissionXp, MakeupReservation, MakeupXp, PaidTitle, MakeupMaterial, HandbookOriginal, Streak15, Streak15Xp, StreakMaterial, Streak15Player, StreakBundlePlayer, StreakPackageXp };
std::optional<EcId128> isolatedWorld(const fs::path& mod,Level& callerLevel,
                                    LedgerScope scope=LedgerScope::Checkin) {
    const auto live=ll::service::getLevel();
    if (!live||&*live!=&callerLevel) return {};
    std::array<bool,3> seen{};
    bool malformed{};
    const auto configName=scope==LedgerScope::StreakBundlePlayer?"streak-bundle-player.json":
                          scope==LedgerScope::StreakPackageXp?"streak-package-xp.json":
                          scope==LedgerScope::StreakMaterial?"streak-materials.json":
                          scope==LedgerScope::Streak15Player?"streak15-player.json":
                          scope==LedgerScope::Streak15Xp?"streak15-xp.json":
                          scope==LedgerScope::Streak15?"streak15-wallet.json":
                          scope==LedgerScope::HandbookOriginal?"handbook-native.json":
                          scope==LedgerScope::PaidTitle?"paid-titles.json":
                          scope==LedgerScope::MakeupMaterial?"makeup-material.json":
                          scope==LedgerScope::MakeupReservation?"makeup-reservation.json":
                          scope==LedgerScope::MakeupXp?"makeup-xp.json":
                          scope==LedgerScope::CommissionReward?"commission-rewards.json":
                          scope==LedgerScope::CommissionXp?"commission-xp.json":
                          scope==LedgerScope::CheckinMaterial?"checkin-items.json":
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
    const auto markerName=scope==LedgerScope::StreakBundlePlayer?".eternalworld-streak-bundle-player-id":
                          scope==LedgerScope::StreakPackageXp?".eternalworld-streak-package-xp-id":
                          scope==LedgerScope::StreakMaterial?".eternalworld-streak-materials-id":
                          scope==LedgerScope::Streak15Player?".eternalworld-streak15-player-id":
                          scope==LedgerScope::Streak15Xp?".eternalworld-streak15-xp-id":
                          scope==LedgerScope::Streak15?".eternalworld-streak15-wallet-id":
                          scope==LedgerScope::HandbookOriginal?".eternalworld-handbook-native-id":
                          scope==LedgerScope::PaidTitle?".eternalworld-paid-titles-id":
                          scope==LedgerScope::MakeupMaterial?".eternalworld-makeup-material-id":
                          scope==LedgerScope::MakeupReservation?".eternalworld-makeup-reservation-id":
                          scope==LedgerScope::MakeupXp?".eternalworld-makeup-xp-id":
                          scope==LedgerScope::CommissionReward?".eternalworld-commission-rewards-id":
                          scope==LedgerScope::CommissionXp?".eternalworld-commission-xp-id":
                          scope==LedgerScope::CheckinMaterial?".eternalworld-checkin-items-id":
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
std::string_view commissionXpDefinition(const ElCommissionXpPlan& plan) {
    const auto end=std::find(std::begin(plan.definition_key),std::end(plan.definition_key),'\0');
    if(end==std::end(plan.definition_key))return {};
    return {plan.definition_key,static_cast<std::size_t>(end-plan.definition_key)};
}
bool commissionXpPolicy(const fs::path& mod,EcId128 world,const ElCommissionXpPlan& plan) {
    using Rule=std::tuple<std::string,int64_t,int64_t,int64_t>;
    const auto definition=commissionXpDefinition(plan);
    if(definition.empty())return false;
    std::vector<std::vector<std::string>> keys;
    bool invalid{};
    const auto json=nlohmann::json::parse(readPrivate(mod/"config"/"life"/"commission-xp-policy.json"),
        [&](int,nlohmann::json::parse_event_t event,nlohmann::json& token) {
            if(event==nlohmann::json::parse_event_t::object_start)keys.emplace_back();
            else if(event==nlohmann::json::parse_event_t::object_end)keys.pop_back();
            else if(event==nlohmann::json::parse_event_t::key) {
                const auto& name=token.get_ref<const std::string&>();
                if(keys.empty()||std::find(keys.back().begin(),keys.back().end(),name)!=keys.back().end())invalid=true;
                else keys.back().push_back(name);
            }
            return true;
        });
    if(invalid||!json.is_object()||json.size()!=2)return false;
    const auto id=key(json.at("world_instance_id").get<std::string>());
    const auto& rules=json.at("awards");
    if(!id||!same(*id,world)||!rules.is_array()||rules.empty()||rules.size()>16)return false;
    const auto number=[](const nlohmann::json& field,int64_t min,int64_t max)->std::optional<int64_t>{
        if(field.is_number_unsigned()) {
            const auto value=field.get<uint64_t>();
            if(value>static_cast<uint64_t>(max)||value<static_cast<uint64_t>(min))return {};
            return static_cast<int64_t>(value);
        }
        if(!field.is_number_integer())return {};
        const auto value=field.get<int64_t>();
        return value>=min&&value<=max?std::optional<int64_t>{value}:std::nullopt;
    };
    std::vector<Rule> seen;
    bool exact{};
    for(const auto& rule:rules) {
        if(!rule.is_object()||rule.size()!=5)return false;
        const auto label=rule.at("definition_key").get<std::string>();
        const auto version=number(rule.at("content_version"),1,INT64_MAX);
        const auto period=number(rule.at("period"),1,3);
        const auto starts=number(rule.at("starts_at_unix_ms"),259200000,253402271999999LL);
        const auto xp=number(rule.at("xp"),1,1000000);
        if(!label.starts_with("commission-")||label.size()<=11||label.size()>64||
           label.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_-")!=label.npos||
           !version||!period||!starts||!xp)return false;
        const Rule identity{label,*version,*period,*starts};
        if(std::find(seen.begin(),seen.end(),identity)!=seen.end())return false;
        seen.push_back(identity);
        if(label==definition&&*version==plan.version&&*period==plan.period&&*starts==plan.starts_at&&*xp==plan.xp)
            exact=true;
    }
    return exact;
}
struct ScopedCommissionXp {
    const fs::path& mod;
    Level& level;
    EcId128 world;
    const ElCommissionXpPlan& plan;
    std::uint64_t expires;
    ElCommissionXpLiveApply apply;
    void* context;
};
int64_t EC_CALL scopedCommissionXpApply(void* context,int64_t closes,int64_t before,int64_t amount) noexcept {
    try {
        if(!context)return -1;
        const auto& work=*static_cast<const ScopedCommissionXp*>(context);
        const auto world=isolatedWorld(work.mod,work.level,LedgerScope::CommissionXp);
        if(!world||!same(*world,work.world)||closes!=work.plan.ends_at||amount!=work.plan.xp||
           !commissionXpPolicy(work.mod,*world,work.plan)||!wall()||wall()>=work.expires)return -1;
        return work.apply(work.context,closes,before,amount);
    }catch(...){return -1;}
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
EcStatus streak15Wallet(eternal::host::Host& host,const fs::path& mod,Level& level,
    const EcNativeIngressApi& ingress,const EcNativePlayerIdentity& identity,EcPlayerId player,
    std::uint64_t generation,std::int64_t month,bool settle,EcStreak15WalletResult& out) noexcept {
    bool submitted=false;
    try {
        if(!host.onBoundThread()||!host.isDispatching()||!ingress.instance_epoch||!present(ingress.bridge_nonce)||
           !present(player)||!generation||month<197001||month>999912||month%100<1||month%100>12)return EC_DENIED;
        const auto world=isolatedWorld(mod,level,LedgerScope::Streak15);
        if(!world)return EC_DENIED;
        const auto* life=service<ElStreak15OriginalApi>(host,EL_STREAK15_ORIGINAL_SERVICE,
            EC_STREAK15_VERSION,EC_STREAK15_MAJOR,EC_STREAK15_MINOR);
        const auto* core=service<EcStreak15WalletApi>(host,EC_STREAK15_WALLET_SERVICE,
            EC_STREAK15_VERSION,EC_STREAK15_MAJOR,EC_STREAK15_MINOR);
        if(!life||!life->read||!core||!core->apply)return EC_UNSUPPORTED;
        const ElStreak15Query query{sizeof(query),EC_STREAK15_VERSION,player,*world,month};
        ElStreak15Original original{sizeof(original),EC_STREAK15_VERSION};
        if(const auto status=life->read(&query,&original);status!=EC_OK)return status;
        const auto makeup=original.origin_kind==EL_STREAK15_MAKEUP;
        if(original.struct_size!=sizeof(original)||original.struct_version!=EC_STREAK15_VERSION||
           (!makeup&&original.origin_kind!=EL_STREAK15_ORDINARY)||original.tier!=EC_STREAK15_TIER||
           !same(original.player_id,player)||!same(original.world_instance,*world)||!present(original.origin_id)||
           original.calendar_month!=month||original.trigger_day<0||original.earned_at_unix_ms<259200000||
           static_cast<std::uint64_t>(original.earned_at_unix_ms)>wall()||
           original.coin_minor!=(makeup?0:EC_STREAK15_STANDARD_COIN)||
           original.reputation!=EC_STREAK15_REPUTATION||original.xp!=EC_STREAK15_XP)return EC_CONFLICT;
        EcStreak15WalletRequest request{sizeof(request),EC_STREAK15_VERSION};
        request.action=settle?EC_STREAK15_SETTLE:EC_STREAK15_READ;
        request.player=identity;request.session_generation=generation;request.original=original;
        const auto current=isolatedWorld(mod,level,LedgerScope::Streak15);
        if(!current||!same(*world,*current))return EC_DENIED;
        EcStreak15WalletResult result{sizeof(result),EC_STREAK15_VERSION};
        submitted=true;
        if(const auto status=core->apply(ingress.bridge_nonce,&request,&result);status!=EC_OK)return status;
        const auto& echo=result.original;
        if(result.struct_size!=sizeof(result)||result.struct_version!=EC_STREAK15_VERSION||result.reserved||
           (result.flags!=EC_STREAK15_ORIGINAL&&(!settle||result.flags!=EC_STREAK15_POSTED))||
           !present(result.order_id)||!present(result.receipt_id)||same(result.order_id,result.receipt_id)||
           result.committed_at_unix_ms<original.earned_at_unix_ms||
           static_cast<std::uint64_t>(result.committed_at_unix_ms)>wall()||
           result.coin_after<original.coin_minor||result.reputation_after<original.reputation||
           echo.struct_size!=sizeof(echo)||echo.struct_version!=EC_STREAK15_VERSION||echo.origin_kind!=original.origin_kind||
           echo.tier!=original.tier||!same(echo.player_id,player)||!same(echo.world_instance,*world)||
           !same(echo.origin_id,original.origin_id)||echo.calendar_month!=month||echo.trigger_day!=original.trigger_day||
           echo.earned_at_unix_ms!=original.earned_at_unix_ms||echo.coin_minor!=original.coin_minor||
           echo.reputation!=original.reputation||echo.xp!=original.xp)return EC_STORAGE_FAILURE;
        out=result;
        return EC_OK;
    }catch(...){return submitted?EC_INTERNAL_ERROR:EC_DENIED;}
}
bool paidTitleAvailable(eternal::host::Host& host,const fs::path& mod,Level& level) noexcept {
    try {
        if(!host.onBoundThread()||!host.isDispatching()||!isolatedWorld(mod,level,LedgerScope::PaidTitle))
            return false;
        const auto* core=service<EcPaidTitleApi>(host,EC_PAID_TITLE_SERVICE,EC_PAID_TITLE_VERSION,
            EC_PAID_TITLE_MAJOR,EC_PAID_TITLE_MINOR);
        return core&&core->apply;
    }catch(...){return false;}
}
EcStatus paidTitle(eternal::host::Host& host,const fs::path& mod,Level& level,const EcNativeIngressApi& ingress,
    const EcNativePlayerIdentity& identity,EcPlayerId player,std::uint64_t generation,std::uint32_t id,
    PaidTitleAction action,EcPaidTitleOriginal& out) noexcept {
    bool sent{};
    try {
        const auto* rank=eternal::life::paid_titles::find(id);
        if(!rank||!host.onBoundThread()||!host.isDispatching()||!present(ingress.bridge_nonce)||
           !ingress.instance_epoch||!present(player)||!generation)return EC_DENIED;
        const auto world=isolatedWorld(mod,level,LedgerScope::PaidTitle);
        if(!world)return EC_DENIED;
        const auto* core=service<EcPaidTitleApi>(host,EC_PAID_TITLE_SERVICE,EC_PAID_TITLE_VERSION,
            EC_PAID_TITLE_MAJOR,EC_PAID_TITLE_MINOR);
        if(!core||!core->apply)return EC_UNSUPPORTED;
        EcPaidTitleRequest req{sizeof(req),EC_PAID_TITLE_VERSION};
        req.action=action==PaidTitleAction::Buy?EC_PAID_TITLE_BUY:EC_PAID_TITLE_READ;
        req.rank=id;req.player=identity;req.player_id=player;req.world_instance=*world;req.session_generation=generation;
        const auto current=isolatedWorld(mod,level,LedgerScope::PaidTitle);
        if(!current||!same(*current,*world))return EC_DENIED;
        EcPaidTitleOriginal original{sizeof(original),EC_PAID_TITLE_VERSION};
        sent=true;
        const auto status=core->apply(ingress.bridge_nonce,&req,&original);
        if(status!=EC_OK)return status;
        if(original.struct_size!=sizeof(original)||original.struct_version!=EC_PAID_TITLE_VERSION||
           (original.flags!=EC_PAID_TITLE_ORIGINAL&&
            (action!=PaidTitleAction::Buy||original.flags!=EC_PAID_TITLE_POSTED))||
           original.rank!=id||!same(original.player_id,player)||!same(original.world_instance,*world)||
           !present(original.order_id)||!present(original.receipt_id)||original.reputation_required!=rank->reputation||
           original.coin_minor!=rank->coinMinor||original.committed_at_unix_ms<259200000||
           static_cast<std::uint64_t>(original.committed_at_unix_ms)>wall())return EC_STORAGE_FAILURE;
        if(action==PaidTitleAction::Equip){
            const auto* life=service<ElPaidTitleEquipmentApi>(host,EL_PAID_TITLE_EQUIPMENT_SERVICE,
                EL_PAID_TITLE_EQUIPMENT_VERSION,EL_PAID_TITLE_EQUIPMENT_MAJOR,EL_PAID_TITLE_EQUIPMENT_MINOR);
            if(!life||!life->equip)return EC_UNSUPPORTED;
            const auto bound=isolatedWorld(mod,level,LedgerScope::PaidTitle);
            if(!bound||!same(*bound,*world))return EC_DENIED;
            const auto selected=life->equip(&original);
            if(selected!=EC_OK)return selected;
        }
        out=original;
        return EC_OK;
    }catch(...){return sent?EC_INTERNAL_ERROR:EC_DENIED;}
}
CommissionOutcome commissionLedger(eternal::host::Host& host,const fs::path& mod,Level& level,
        const EcNativeIngressApi& ingress,const EcNativePlayerIdentity& identity,EcPlayerId player,
        std::uint64_t generation,EcId128 commissionWorld,std::string_view command,std::string* claimReceipt,
        EcAuthorizedRewardResult* verifiedWallet) noexcept {
    bool submitted=false;
    try {
        if (!host.onBoundThread() || !generation || !present(player) || !present(commissionWorld) ||
            !ingress.instance_epoch) return CommissionOutcome::Disabled;
        const auto world=isolatedWorld(mod,level,LedgerScope::CommissionReward);
        if (!world || !same(*world,commissionWorld)) return CommissionOutcome::Disabled;
        const auto* life=service<ElCommissionRewardApi>(host,EL_COMMISSION_REWARD_SERVICE,EL_COMMISSION_REWARD_VERSION,
            EL_COMMISSION_REWARD_MAJOR,EL_COMMISSION_REWARD_MINOR);
        if (!life || !life->resolve || !life->link_core_original) return CommissionOutcome::Disabled;

        ElCommissionRewardQuery query{sizeof(query),EL_COMMISSION_REWARD_VERSION,EL_COMMISSION_REWARD_READ,0,player,*world};
        const bool confirm=command.starts_with("confirm ");
        std::string_view requestedKey;
        if (confirm) {
            command.remove_prefix(8);
            const auto split=command.find(' ');
            if (split==command.npos) return CommissionOutcome::Invalid;
            requestedKey=command.substr(0,split);
            const auto value=command.substr(split+1);
            if (requestedKey.size()<=11 || requestedKey.size()>=49 || !requestedKey.starts_with("commission-") ||
                requestedKey.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789-_")!=requestedKey.npos ||
                value.empty() || value.size()>19 || value.front()<'1' || value.front()>'9') return CommissionOutcome::Invalid;
            const auto parsed=std::from_chars(value.data(),value.data()+value.size(),query.definition_revision);
            if (parsed.ec!=std::errc{} || parsed.ptr!=value.data()+value.size() || query.definition_revision<=0)
                return CommissionOutcome::Invalid;
            query.action=EL_COMMISSION_REWARD_PREPARE;
            query.definition_key={requestedKey.data(),static_cast<std::uint32_t>(requestedKey.size()),0};
        } else if (command.starts_with("recover ")) {
            const auto claim=key(command.substr(8));
            if (!claim) return CommissionOutcome::Invalid;
            query.claim_id=*claim;
        } else return CommissionOutcome::Invalid;
        ElCommissionRewardPlan plan{sizeof(plan),EL_COMMISSION_REWARD_VERSION};
        const auto resolved=life->resolve(&query,&plan);
        if (resolved==EC_NOT_FOUND) return CommissionOutcome::NoMatch;
        if (resolved!=EC_OK) return CommissionOutcome::Unconfirmed;

        const auto end=std::find(std::begin(plan.definition_key),std::end(plan.definition_key),'\0');
        const auto now=wall();
        if (end==std::end(plan.definition_key) || !now || now>INT64_MAX ||
            plan.struct_size!=sizeof(plan) || plan.struct_version!=EL_COMMISSION_REWARD_VERSION ||
            !same(plan.player_id,player) || !same(plan.world_instance,*world) || !present(plan.claim_id) ||
            plan.definition_revision<=0 || plan.scope_start_ms<0 || plan.scope_end_ms<=plan.scope_start_ms ||
            plan.prepared_at_unix_ms<plan.scope_start_ms || plan.prepared_at_unix_ms>=plan.scope_end_ms ||
            plan.prepared_at_unix_ms>static_cast<int64_t>(now) || plan.target<1 || plan.target>1000000 ||
            plan.coin_minor<0 || plan.coin_minor>static_cast<int64_t>(ETERNAL_COMMISSION_REWARD_MAX_COIN_MINOR) ||
            plan.reputation<0 || plan.reputation>static_cast<int64_t>(ETERNAL_COMMISSION_REWARD_MAX_REPUTATION) ||
            plan.xp<0 || plan.xp>static_cast<int64_t>(ETERNAL_COMMISSION_REWARD_MAX_XP)) return CommissionOutcome::Unconfirmed;
        for (const auto reserved:plan.reserved) if (reserved) return CommissionOutcome::Unconfirmed;
        const std::string_view definition(plan.definition_key,static_cast<std::size_t>(end-plan.definition_key));
        if (definition.size()<=11 || !definition.starts_with("commission-") ||
            definition.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789-_")!=definition.npos ||
            (confirm && (definition!=requestedKey || plan.definition_revision!=query.definition_revision ||
                        static_cast<int64_t>(now)>=plan.scope_end_ms)) ||
            (!confirm && !same(plan.claim_id,query.claim_id))) return CommissionOutcome::Unconfirmed;

        if (claimReceipt) {
            constexpr char digits[]="0123456789abcdef";
            std::string receipt(32,'0');
            for (unsigned i=0;i<16;++i) {
                receipt[i]=digits[(plan.claim_id.high>>((15-i)*4))&15];
                receipt[i+16]=digits[(plan.claim_id.low>>((15-i)*4))&15];
            }
            *claimReceipt=std::move(receipt);
        }
        if (!plan.coin_minor && !plan.reputation) return plan.xp?CommissionOutcome::XpOnly:CommissionOutcome::Unconfirmed;
        const auto getCore=[&] {return service<EcAuthorizedRewardLedgerApi>(host,EC_AUTHORIZED_REWARD_LEDGER_SERVICE,
            EC_AUTHORIZED_REWARD_LEDGER_VERSION,EC_AUTHORIZED_REWARD_LEDGER_MAJOR,EC_AUTHORIZED_REWARD_LEDGER_MINOR);};
        const auto* core=getCore();
        if (!core || !core->apply) return CommissionOutcome::Disabled;
        EcAuthorizedRewardRequest request{sizeof(request),EC_AUTHORIZED_REWARD_LEDGER_VERSION,
            EC_AUTHORIZED_REWARD_COMMISSION,EC_AUTHORIZED_REWARD_READ,identity,generation,player,*world,
            plan.claim_id,plan.claim_id,{},
            {definition.data(),static_cast<std::uint32_t>(definition.size()),0},
            plan.definition_revision,plan.coin_minor,plan.reputation,plan.scope_start_ms,plan.scope_end_ms};
        EcAuthorizedRewardResult receipt{sizeof(receipt),EC_AUTHORIZED_REWARD_LEDGER_VERSION};
        auto outcome=core->apply(ingress.bridge_nonce,&request,&receipt);
        if (outcome==EC_NOT_FOUND) {
            if (!confirm) return CommissionOutcome::NoMatch;
            const auto current=isolatedWorld(mod,level,LedgerScope::CommissionReward);
            const auto time=wall();
            if (!current || !same(*world,*current) || getCore()!=core || !time ||
                time>=static_cast<std::uint64_t>(plan.scope_end_ms)) return CommissionOutcome::Disabled;
            request.action=EC_AUTHORIZED_REWARD_SETTLE;
            receipt={sizeof(receipt),EC_AUTHORIZED_REWARD_LEDGER_VERSION};
            submitted=true;
            outcome=core->apply(ingress.bridge_nonce,&request,&receipt);
        }
        if (outcome!=EC_OK) return CommissionOutcome::Unconfirmed;
        if (receipt.struct_size!=sizeof(receipt) || receipt.struct_version!=EC_AUTHORIZED_REWARD_LEDGER_VERSION ||
            receipt.purpose!=EC_AUTHORIZED_REWARD_COMMISSION || (receipt.flags&~EC_AUTHORIZED_REWARD_REPLAYED) ||
            (request.action==EC_AUTHORIZED_REWARD_READ && !(receipt.flags&EC_AUTHORIZED_REWARD_REPLAYED)) ||
            !same(receipt.player_id,player) || !same(receipt.world_instance,*world) ||
            !same(receipt.origin_id,plan.claim_id) || !same(receipt.authorization_id,plan.claim_id) ||
            !present(receipt.scope_id) || !present(receipt.order_id) || !present(receipt.receipt_id) ||
            receipt.definition_revision!=plan.definition_revision || receipt.scope_start_ms!=plan.scope_start_ms ||
            receipt.scope_end_ms!=plan.scope_end_ms || receipt.coin_minor!=plan.coin_minor ||
            receipt.reputation!=plan.reputation || receipt.completed_at_unix_ms<static_cast<std::uint64_t>(plan.prepared_at_unix_ms) ||
            receipt.completed_at_unix_ms>=static_cast<std::uint64_t>(plan.scope_end_ms) ||
            receipt.completed_at_unix_ms>wall()) return CommissionOutcome::Unconfirmed;
        if (life->link_core_original(&receipt)!=EC_OK) return CommissionOutcome::OriginalNeedsLink;
        if (verifiedWallet) *verifiedWallet=receipt;
        return CommissionOutcome::Linked;
    } catch (...) {return submitted?CommissionOutcome::Unconfirmed:CommissionOutcome::Disabled;}
}

EcStatus finalizeCommission(eternal::host::Host& host,const fs::path& mod,Level& level,
        const EcNativeIngressApi& ingress,const EcNativePlayerIdentity& identity,EcPlayerId player,
        std::uint64_t generation,EcId128 commissionWorld,std::string_view claim,EcId128& completion) noexcept {
    try {
        completion={};
        const auto id=key(claim);
        if (!id || !host.onBoundThread() || !generation || !present(player) || !present(commissionWorld) ||
            !ingress.instance_epoch) return EC_INVALID_ARGUMENT;
        const auto world=isolatedWorld(mod,level,LedgerScope::CommissionReward);
        if (!world || !same(*world,commissionWorld)) return EC_DENIED;
        const auto* plans=service<ElCommissionRewardApi>(host,EL_COMMISSION_REWARD_SERVICE,EL_COMMISSION_REWARD_VERSION,
            EL_COMMISSION_REWARD_MAJOR,EL_COMMISSION_REWARD_MINOR);
        const auto* close=service<ElCommissionFinalizeApi>(host,EL_COMMISSION_FINALIZE_SERVICE,
            EL_COMMISSION_FINALIZE_VERSION,EL_COMMISSION_FINALIZE_MAJOR,EL_COMMISSION_FINALIZE_MINOR);
        if (!plans||!plans->resolve||!close||!close->finalize) return EC_NOT_READY;
        const ElCommissionRewardQuery read{sizeof(read),EL_COMMISSION_REWARD_VERSION,EL_COMMISSION_REWARD_READ,0,
                                          player,*world,*id};
        ElCommissionRewardPlan plan{sizeof(plan),EL_COMMISSION_REWARD_VERSION};
        if (const auto status=plans->resolve(&read,&plan);status!=EC_OK) return status;
        if (plan.struct_size!=sizeof(plan)||plan.struct_version!=EL_COMMISSION_REWARD_VERSION||
            !same(plan.player_id,player)||!same(plan.world_instance,*world)||!same(plan.claim_id,*id)||
            plan.coin_minor<0||plan.reputation<0||plan.xp<0||
            (!plan.coin_minor&&!plan.reputation&&!plan.xp)) return EC_CONFLICT;
        const bool wallet=plan.coin_minor||plan.reputation;
        EcAuthorizedRewardResult proof{};
        if (wallet) {
            // Only READ the actual existing Core original. Never use the
            // confirmation/posting branch from whole-order closure.
            const auto result=commissionLedger(host,mod,level,ingress,identity,player,generation,*world,
                "recover "+std::string(claim),nullptr,&proof);
            if (result==CommissionOutcome::NoMatch) return EC_PENDING;
            if (result!=CommissionOutcome::Linked) return EC_CONFLICT;
        }
        const auto current=isolatedWorld(mod,level,LedgerScope::CommissionReward);
        if (!current||!same(*current,*world)) return EC_DENIED;
        const ElCommissionFinalizeQuery query{sizeof(query),EL_COMMISSION_FINALIZE_VERSION,player,*world,*id};
        ElCommissionFinalization result{sizeof(result),EL_COMMISSION_FINALIZE_VERSION};
        if (const auto status=close->finalize(&query,wallet?&proof:nullptr,&result);status!=EC_OK) return status;
        if (result.struct_size!=sizeof(result)||result.struct_version!=EL_COMMISSION_FINALIZE_VERSION||
            !same(result.player_id,player)||!same(result.world_instance,*world)||!same(result.claim_id,*id)||
            !present(result.close_id)||result.completed_at_unix_ms<=0||
            static_cast<uint64_t>(result.completed_at_unix_ms)>wall()||result.coin_minor!=plan.coin_minor||
            result.reputation!=plan.reputation||result.xp!=plan.xp) return EC_CONFLICT;
        completion=result.close_id;
        return EC_OK;
    } catch (...) {return EC_INTERNAL_ERROR;}
}

std::optional<native_handbook::Original> verifiedHandbookOriginal(eternal::host::Host& host,const fs::path& mod,
        Player& actor,EcPlayerId player,const ItemStack* gesture) noexcept {
    try{
        auto dispatch=host.guardTrustedDispatch();
        if(!dispatch||!present(player))return {};
        auto& level=actor.getLevel();
        const auto world=isolatedWorld(mod,level,LedgerScope::HandbookOriginal);
        if(!world)return {};
        const auto* life=service<ElHandbookOriginalApi>(host,EL_HANDBOOK_ORIGINAL_SERVICE,
            EL_HANDBOOK_ORIGINAL_VERSION,EL_HANDBOOK_ORIGINAL_MAJOR,EL_HANDBOOK_ORIGINAL_MINOR);
        if(!life||!life->check)return {};
        const auto exact=native_handbook::read(mod,actor,player,*world,gesture);
        if(!exact||!same(exact->world,*world))return {};
        const ElHandbookOriginalQuery query{sizeof(query),EL_HANDBOOK_ORIGINAL_VERSION,1,0,player,exact->claim};
        if(life->check(&query)!=EC_OK)return {};
        const auto rebound=isolatedWorld(mod,level,LedgerScope::HandbookOriginal);
        if(!rebound||!same(*rebound,*world)||&actor.getLevel()!=&level)return {};
        return exact;
    }catch(...){return {};}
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
EcStatus pickupStarterBatch(eternal::host::Host& host,const fs::path& mod,Level& level,EcPlayerId player,
    std::string_view receipt,EcStarterBatchPrepare prepare,EcStarterBatchApply apply,void* context,EcStarterBatchResult& out) noexcept {
    try{
        const auto claim=key(receipt);
        if(!host.onBoundThread()||!host.isDispatching()||!present(player)||!claim||!prepare||!apply||!context||
           out.struct_size!=sizeof(out)||out.struct_version!=EC_STARTER_BATCH_VERSION)return EC_INVALID_ARGUMENT;
        const auto* life=service<ElStarterItemsApi>(host,EL_STARTER_ITEMS_SERVICE,
            EL_STARTER_ITEMS_VERSION,EL_STARTER_ITEMS_MAJOR,EL_STARTER_ITEMS_MINOR);
        const auto* commerce=service<EcStarterItemsApi>(host,EC_STARTER_ITEMS_SERVICE,
            EL_STARTER_ITEMS_VERSION,EL_STARTER_ITEMS_MAJOR,EL_STARTER_ITEMS_MINOR);
        const auto* batch=service<EcStarterBatchApi>(host,EC_STARTER_BATCH_SERVICE,
            EC_STARTER_BATCH_VERSION,EC_STARTER_BATCH_MAJOR,EC_STARTER_BATCH_MINOR);
        const auto world=isolatedWorld(mod,level,LedgerScope::StarterItems);
        if(!life||!life->bind||!commerce||!commerce->reserve||!batch||!batch->execute||!world)return EC_DENIED;
        EcStarterBatchRequest q{sizeof(q),EC_STARTER_BATCH_VERSION};
        for(std::uint32_t i=0;i<4;++i){
            const auto current=isolatedWorld(mod,level,LedgerScope::StarterItems);
            if(!current||!same(*current,*world))return EC_DENIED;
            ElStarterItemRequest line{sizeof(line),EL_STARTER_ITEMS_VERSION,*world,player,*claim,i+1,1,0,0};
            std::int64_t linked{},reserved{};
            const auto found=life->bind(&line,&linked);
            if(found!=EC_OK)return found;
            if(linked<0)return EC_CONFLICT;
            line.delivery_id=linked;
            const auto result=commerce->reserve(&line,&reserved);
            if(result!=EC_OK)return result;
            if(reserved<=0||(linked&&linked!=reserved))return EC_CONFLICT;
            line.delivery_id=reserved;
            if(life->bind(&line,&linked)!=EC_OK||linked!=reserved)return EC_CONFLICT;
            q.lines[i]=line;
        }
        struct Scope {eternal::host::Host& host;const fs::path& mod;Level& level;EcId128 world;
            EcStarterBatchPrepare prepare;EcStarterBatchApply apply;void* inner;};
        Scope work{host,mod,level,*world,prepare,apply,context};
        const auto prepareBound=+[](void* c,std::uint32_t mask,EcCommerceClaimPlan* plans) noexcept -> std::uint32_t {
            try{
                auto& w=*static_cast<Scope*>(c);
                const auto current=isolatedWorld(w.mod,w.level,LedgerScope::StarterItems);
                if(!w.host.onBoundThread()||!w.host.isDispatching()||!current||!same(*current,w.world))
                    return EC_COMMERCE_INVENTORY_UNCHANGED;
                return w.prepare(w.inner,mask,plans);
            }catch(...){return EC_COMMERCE_INVENTORY_UNCHANGED;}
        };
        const auto applyBound=+[](void* c,std::uint32_t mask) noexcept -> std::uint32_t {
            try{
                auto& w=*static_cast<Scope*>(c);
                const auto current=isolatedWorld(w.mod,w.level,LedgerScope::StarterItems);
                if(!w.host.onBoundThread()||!w.host.isDispatching()||!current||!same(*current,w.world))
                    return EC_COMMERCE_INVENTORY_UNCHANGED;
                return w.apply(w.inner,mask);
            }catch(...){return EC_COMMERCE_INVENTORY_UNKNOWN;}
        };
        const auto current=isolatedWorld(mod,level,LedgerScope::StarterItems);
        if(!current||!same(*current,*world))return EC_DENIED;
        return batch->execute(&q,prepareBound,applyBound,&work,&out);
    }catch(...){return EC_DENIED;}
}
EcStatus claimCommissionXp(eternal::host::Host& host,const fs::path& mod,Level& level,const EcNativeIngressApi& ingress,
                        const EcNativePlayerIdentity& identity,EcPlayerId player,std::uint64_t generation,
                        EcId128 observerWorld,std::string_view receipt,std::int64_t before,ElCommissionXpLiveApply applyXp,void* context,
                        EcId128& attempt) noexcept {
    try {
        const auto claim=key(receipt);
        if(!host.onBoundThread()||!generation||!present(player)||!claim||!applyXp||!context||before<0)
            return EC_INVALID_ARGUMENT;
        const auto* life=service<ElCommissionXpApi>(host,EL_COMMISSION_XP_SERVICE,
            EL_COMMISSION_XP_VERSION,EL_COMMISSION_XP_MAJOR,EL_COMMISSION_XP_MINOR);
        const auto* core=service<EcCommissionXpPermitApi>(host,EC_COMMISSION_XP_PERMIT_SERVICE,
            EC_COMMISSION_XP_PERMIT_VERSION,EC_COMMISSION_XP_PERMIT_MAJOR,EC_COMMISSION_XP_PERMIT_MINOR);
        if(!life||!life->preview||!life->stage||!life->issue||!core||!core->apply)return EC_DENIED;
        const auto world=isolatedWorld(mod,level,LedgerScope::CommissionXp);
        if(!world||!same(*world,observerWorld))return EC_DENIED;
        const ElCommissionXpScope scope{sizeof(scope),EL_COMMISSION_XP_VERSION,player,*world,*claim,0};
        const auto valid=[&](const ElCommissionXpPlan& p){
            return p.struct_size==sizeof(p)&&p.struct_version==EL_COMMISSION_XP_VERSION&&
                p.scope.struct_size==sizeof(scope)&&p.scope.struct_version==EL_COMMISSION_XP_VERSION&&!p.scope.reserved&&
                same(p.scope.player_id,player)&&same(p.scope.world_instance,*world)&&same(p.scope.claim_id,*claim)&&
                p.version>0&&!p.reserved&&p.period>=1&&p.period<=3&&!commissionXpDefinition(p).empty()&&
                p.starts_at>0&&p.ends_at>p.starts_at&&p.xp>0&&p.xp<=1000000&&
                p.coin_minor>=0&&p.reputation>=0;
        };
        ElCommissionXpPlan plan{sizeof(plan),EL_COMMISSION_XP_VERSION};
        if(const auto found=life->preview(&scope,&plan);found!=EC_OK)return found;
        if(!valid(plan))return EC_CONFLICT;
        if(!commissionXpPolicy(mod,*world,plan))return EC_DENIED;
        auto pinned=plan;
        const bool mixed=plan.coin_minor>0||plan.reputation>0;
        if(mixed) {
            // Dedicated commission recovery reads the real wallet receipt; it never settles.
            const auto original=commissionLedger(host,mod,level,ingress,identity,player,generation,
                *world,"recover "+std::string(receipt));
            if(original!=CommissionOutcome::Linked)return EC_PENDING;
            pinned={sizeof(pinned),EL_COMMISSION_XP_VERSION};
            if(life->preview(&scope,&pinned)!=EC_OK||!valid(pinned)||!present(pinned.core_order)||!present(pinned.core_receipt)||
               pinned.version!=plan.version||pinned.coin_minor!=plan.coin_minor||pinned.reputation!=plan.reputation||
               pinned.xp!=plan.xp||pinned.starts_at!=plan.starts_at||pinned.ends_at!=plan.ends_at||
               pinned.period!=plan.period||commissionXpDefinition(pinned)!=commissionXpDefinition(plan)||
               (present(plan.core_order)&&!same(plan.core_order,pinned.core_order))||
               (present(plan.core_receipt)&&!same(plan.core_receipt,pinned.core_receipt)))return EC_CONFLICT;
        }else if(present(plan.core_order)||present(plan.core_receipt))return EC_CONFLICT;
        const auto current=isolatedWorld(mod,level,LedgerScope::CommissionXp);
        if(!current||!same(*current,*world)||!commissionXpPolicy(mod,*current,pinned))return EC_DENIED;
        ElCommissionXpStage staged{sizeof(staged),EL_COMMISSION_XP_VERSION};
        const auto status=life->stage(&pinned,before,&staged);
        if(status!=EC_OK)return status;
        if(staged.struct_size!=sizeof(staged)||staged.struct_version!=EL_COMMISSION_XP_VERSION||staged.reserved||
           staged.created>1||staged.verified>1||(staged.created&&staged.verified)||!present(staged.attempt_id))
            return EC_CONFLICT;
        attempt=staged.attempt_id;
        // A known attempt is never allowed to start/admit, including an unknown pre-permit attempt.
        if(!staged.created)return staged.verified?EC_OK:EC_PENDING;
        const auto definition=commissionXpDefinition(pinned);
        EcCommissionXpPermitRequest admission{};
        admission.struct_size=sizeof(admission);admission.struct_version=EC_COMMISSION_XP_PERMIT_VERSION;
        admission.action=EC_COMMISSION_XP_PERMIT_ADMIT;admission.player=identity;
        admission.session_generation=generation;admission.player_id=player;admission.world_instance=*world;
        admission.origin_id=*claim;admission.authorization_id=*claim;admission.currency_receipt=pinned.core_receipt;
        admission.definition_key={definition.data(),static_cast<std::uint32_t>(definition.size()),0};
        admission.definition_revision=pinned.version;admission.scope_start_ms=pinned.starts_at;admission.scope_end_ms=pinned.ends_at;
        admission.xp_amount=pinned.xp;admission.before_xp=before;admission.coin_minor=pinned.coin_minor;admission.reputation=pinned.reputation;
        EcCommissionXpPermitResult permit{sizeof(permit),EC_COMMISSION_XP_PERMIT_VERSION};
        const auto admitted=core->apply(ingress.bridge_nonce,&admission,&permit);
        // Read/replay, expiry, failed or otherwise uncertain release has no live mutation path.
        const auto at=wall();
        if(admitted!=EC_OK||permit.struct_size!=sizeof(permit)||permit.struct_version!=EC_COMMISSION_XP_PERMIT_VERSION||
           permit.flags!=EC_COMMISSION_XP_PERMIT_NEW||permit.reserved||!present(permit.permit_id)||
           !same(permit.player_id,player)||!same(permit.world_instance,*world)||!same(permit.origin_id,*claim)||
           !same(permit.authorization_id,*claim)||!same(permit.currency_receipt,pinned.core_receipt)||
           permit.definition_revision!=pinned.version||permit.scope_start_ms!=pinned.starts_at||
           permit.scope_end_ms!=pinned.ends_at||permit.xp_amount!=pinned.xp||permit.before_xp!=before||
           permit.coin_minor!=pinned.coin_minor||permit.reputation!=pinned.reputation||!permit.issued_at_unix_ms||
           permit.issued_at_unix_ms>at||at>=permit.expires_at_unix_ms||
           permit.expires_at_unix_ms>static_cast<std::uint64_t>(pinned.ends_at))return EC_PENDING;
        ScopedCommissionXp work{mod,level,*current,pinned,permit.expires_at_unix_ms,applyXp,context};
        return life->issue(&pinned,attempt,&permit,scopedCommissionXpApply,&work);
    }catch(...){return EC_DENIED;}
}
EcStatus reserveHistoricalMakeup(eternal::host::Host& host,const fs::path& mod,Level& level,EcPlayerId player,
                                 std::int64_t missedDay,EcId128& reservation) noexcept {
    try {
        if(!host.onBoundThread()||!present(player)||missedDay<0)return EC_INVALID_ARGUMENT;
        const auto today=cycle(wall());
        if(today<=missedDay||today-missedDay>7)return EC_INVALID_ARGUMENT;
        const auto world=isolatedWorld(mod,level,LedgerScope::MakeupReservation);
        if(!world)return EC_DENIED;
        const auto* commerce=service<EcMakeupApprovalApi>(host,EC_MAKEUP_APPROVAL_SERVICE,
            EL_MAKEUP_RESERVATION_VERSION,EL_MAKEUP_RESERVATION_MAJOR,EL_MAKEUP_RESERVATION_MINOR);
        const auto* life=service<ElMakeupReservationApi>(host,EL_MAKEUP_RESERVATION_SERVICE,
            EL_MAKEUP_RESERVATION_VERSION,EL_MAKEUP_RESERVATION_MAJOR,EL_MAKEUP_RESERVATION_MINOR);
        if(!commerce||!commerce->read||!life||!life->reserve)return EC_DENIED;
        EcMakeupReservationApproval proof{sizeof(proof),EL_MAKEUP_RESERVATION_VERSION};
        const auto approved=commerce->read(*world,&proof);
        if(approved!=EC_OK)return approved;
        if(proof.struct_size!=sizeof(proof)||proof.struct_version!=EL_MAKEUP_RESERVATION_VERSION||
           !same(proof.world_instance,*world)||proof.execution_day!=today||proof.fee_minor!=15000||
           proof.review_id<=0||proof.first_day>today||today>=proof.end_day)return EC_CONFLICT;
        const auto current=isolatedWorld(mod,level,LedgerScope::MakeupReservation);
        if(!current||!same(*current,*world)||cycle(wall())!=today)return EC_CONFLICT;
        const ElHistoricalMakeupRequest request{sizeof(request),EL_MAKEUP_RESERVATION_VERSION,player,*world,missedDay,proof};
        ElHistoricalMakeupResult result{sizeof(result),EL_MAKEUP_RESERVATION_VERSION};
        const auto recorded=life->reserve(&request,&result);
        if(recorded!=EC_OK)return recorded;
        if(result.struct_size!=sizeof(result)||result.struct_version!=EL_MAKEUP_RESERVATION_VERSION||
           result.reserved||result.created>1||result.missed_day!=missedDay||result.execution_day<=missedDay||
           result.execution_day-missedDay>7||result.execution_day>today||!present(result.reservation_id))return EC_CONFLICT;
        reservation=result.reservation_id;
        return EC_OK;
    }catch(...){return EC_DENIED;}
}
namespace {
struct MakeupPreparedStack {
    EcCommerceApplyStack move{};
    void* engine{};
    EcCommerceClaimPlan plan{};
    std::string item,instruction,after;
};
uint32_t EC_CALL returnMakeupSlotPlan(void* context,EcUtf8View item,EcUtf8View stack,
                                      EcCommerceClaimPlan* plan) noexcept {
    if(!context||!plan||plan->struct_size!=sizeof(*plan)||!item.data||!stack.data||item.reserved||stack.reserved)
        return EC_COMMERCE_INVENTORY_UNCHANGED;
    const auto& held=*static_cast<MakeupPreparedStack*>(context);
    if(held.item!=std::string_view(item.data,item.length)||held.instruction!=std::string_view(stack.data,stack.length))
        return EC_COMMERCE_INVENTORY_UNCHANGED;
    *plan=held.plan;
    plan->expected_after={held.after.data(),static_cast<std::uint32_t>(held.after.size()),0};
    return EC_COMMERCE_INVENTORY_APPLIED;
}
uint32_t EC_CALL applyMakeupSlot(void* context,uint32_t apply,EcUtf8View item,EcUtf8View stack) noexcept {
    EcCommerceClaimPlan plan{sizeof(plan)};
    if(returnMakeupSlotPlan(context,item,stack,&plan)!=EC_COMMERCE_INVENTORY_APPLIED)
        return EC_COMMERCE_INVENTORY_UNCHANGED;
    auto& held=*static_cast<MakeupPreparedStack*>(context);
    return held.move(held.engine,apply,item,stack);
}
}
EcStatus historicalMakeupMaterial(eternal::host::Host& host,const fs::path& mod,Level& level,
    const EcNativeIngressApi& ingress,const EcNativePlayerIdentity& identity,EcPlayerId player,
    std::uint64_t generation,std::int64_t missed,bool advance,EcRequestId admission,
    EcCommercePrepareClaim prepare,EcCommerceApplyStack apply,void* engine,EcMakeupMaterialProof& output) noexcept {
    output={};
    try {
        using namespace eternal::sdk;
        auto dispatch=host.guardTrustedDispatch();
        if(!dispatch||!generation||!present(player)||missed<0)return EC_DENIED;
        const auto world=isolatedWorld(mod,level,LedgerScope::MakeupMaterial);
        const auto originalWorld=isolatedWorld(mod,level,LedgerScope::MakeupReservation);
        if(!world||!originalWorld||!same(*world,*originalWorld))return EC_DENIED;
        const auto stillBound=[&] {
            const auto original=isolatedWorld(mod,level,LedgerScope::MakeupReservation);
            const auto items=isolatedWorld(mod,level,LedgerScope::MakeupMaterial);
            return original&&items&&same(*original,*world)&&same(*items,*world);
        };
        const auto* commerce=service<EcMakeupMaterialApi>(host,EC_MAKEUP_MATERIAL_SERVICE,
            EC_MAKEUP_MATERIAL_VERSION,EC_MAKEUP_MATERIAL_MAJOR,EC_MAKEUP_MATERIAL_MINOR);
        const auto* life=service<ElMakeupMaterialLinkApi>(host,EL_MAKEUP_MATERIAL_LINK_SERVICE,
            EC_MAKEUP_MATERIAL_VERSION,EC_MAKEUP_MATERIAL_MAJOR,EC_MAKEUP_MATERIAL_MINOR);
        if(!commerce||!life||!commerce->reserve||!commerce->pickup||!commerce->read_saved||!life->apply)
            return EC_UNSUPPORTED;
        EcMakeupMaterialRoute q{};
        q.struct_size=sizeof(q);q.struct_version=EC_MAKEUP_MATERIAL_VERSION;
        const auto fee=fundHistoricalMakeup(host,mod,level,ingress,identity,player,generation,missed,false,q.original_fee);
        if(fee!=EC_OK)return fee;
        const auto draw=historicalMakeupDraw(host,mod,level,ingress,identity,player,generation,missed,false,q.original_draw);
        if(draw!=EC_OK)return draw;
        const auto origin=makeupMaterialOriginal(q);
        if(!origin||origin->missed!=missed||!same(q.original_fee.world_instance,*world)||
           !same(q.original_fee.player_id,player)||!stillBound())return EC_CONFLICT;
        ElMakeupMaterialLink route{sizeof(route),EC_MAKEUP_MATERIAL_VERSION};
        const auto validLink=[&](bool fresh) {
            return route.struct_size==sizeof(route)&&route.struct_version==EC_MAKEUP_MATERIAL_VERSION&&
                !route.reserved&&(!route.flags||(fresh&&route.flags==EL_MAKEUP_MATERIAL_FRESH_ADMISSION))&&
                (origin->code?route.original_id>0:route.original_id==0)&&
                (present(route.admission_id)?(origin->code&&route.admitted_at_ms>=origin->frozenAt):
                                            route.admitted_at_ms==0);
        };
        auto linked=life->apply(&q,&route); // LOOKUP: no store writes.
        if(linked==EC_NOT_FOUND&&advance) {
            std::int64_t id=0;
            if(!stillBound())return EC_DENIED;
            const auto reserved=commerce->reserve(&q,&id);
            if(reserved!=EC_OK)return reserved;
            if(origin->code?id<=0:id!=0)return EC_CONFLICT;
            q.original_id=id;q.mode=EL_MAKEUP_MATERIAL_BIND;
            linked=life->apply(&q,&route);
            if(linked==EC_OK&&route.original_id!=id)return EC_CONFLICT;
        }
        if(linked!=EC_OK)return linked;
        if(!validLink(false)||!stillBound())return EC_CONFLICT;
        q.original_id=route.original_id;q.mode=EL_MAKEUP_MATERIAL_LOOKUP;
        q.admission_id=route.admission_id;q.admitted_at_ms=route.admitted_at_ms;
        if(!origin->code||present(route.admission_id)) {
            EcMakeupMaterialProof proof{sizeof(proof),EC_MAKEUP_MATERIAL_VERSION};
            const auto saved=commerce->read_saved(&q,&proof);
            if(saved!=EC_OK)return saved;
            const auto hex=[](const char (&bytes)[64]) {
                const std::string_view value(bytes,64);
                return value.find_first_not_of('0')!=value.npos&&
                       value.find_first_not_of("0123456789abcdef")==value.npos;
            };
            if(proof.struct_size!=sizeof(proof)||proof.struct_version!=EC_MAKEUP_MATERIAL_VERSION||
               !hex(proof.proof_digest)||!stillBound())return EC_STORAGE_FAILURE;
            if(origin->code){
                if(proof.flags!=EC_MAKEUP_MATERIAL_SAVED||proof.original_id!=q.original_id||proof.attempt!=1||
                   !same(proof.admission_id,q.admission_id)||proof.reviewed_at_ms<q.admitted_at_ms||
                   static_cast<uint64_t>(proof.reviewed_at_ms)>wall()||proof.slot>35||!hex(proof.before_hash)||
                   !hex(proof.after_hash)||std::memcmp(proof.before_hash,proof.after_hash,64)==0)return EC_STORAGE_FAILURE;
            } else if(proof.flags!=EC_MAKEUP_MATERIAL_EMPTY||proof.original_id||proof.attempt||
                      proof.reviewed_at_ms||present(proof.admission_id)||proof.slot||
                      std::any_of(std::begin(proof.before_hash),std::end(proof.before_hash),[](char c){return c;})||
                      std::any_of(std::begin(proof.after_hash),std::end(proof.after_hash),[](char c){return c;}))
                return EC_STORAGE_FAILURE;
            output=proof;
            return EC_OK;
        }
        if(!advance)return EC_PENDING;
        if(!prepare||!apply||!engine||!present(admission))return EC_INVALID_ARGUMENT;
        // Validate the original Commerce ID before staging any engine attempt.
        std::int64_t exact=0;
        const auto originalParcel=commerce->reserve(&q,&exact);
        if(originalParcel!=EC_OK)return originalParcel;
        if(exact!=q.original_id)return EC_CONFLICT;
        const auto* spec=checkinMaterial(origin->code,origin->count);
        if(!spec||!stillBound())return EC_DENIED;
        MakeupPreparedStack stack{apply,engine,{sizeof(EcCommerceClaimPlan)},
            std::string(spec->stackItem()),makeupMaterialInstruction(origin->code,origin->count),{}};
        const auto nativeView=[](std::string_view v) {
            return EcUtf8View{v.data(),static_cast<std::uint32_t>(v.size()),0};
        };
        if(prepare(engine,nativeView(stack.item),nativeView(stack.instruction),&stack.plan)!=EC_COMMERCE_INVENTORY_APPLIED)
            return EC_NOT_READY;
        if(stack.plan.struct_size!=sizeof(stack.plan)||stack.plan.slot>35||stack.plan.reserved||
           !stack.plan.expected_after.data||!stack.plan.expected_after.length||stack.plan.expected_after.reserved||
           stack.plan.expected_after.length>EC_COMMERCE_INVENTORY_MAX_NBT||!stillBound())return EC_CONFLICT;
        stack.after.assign(stack.plan.expected_after.data,stack.plan.expected_after.length);
        q.mode=EL_MAKEUP_MATERIAL_ADMIT;q.admission_id=admission;
        route={sizeof(route),EC_MAKEUP_MATERIAL_VERSION};
        const auto status=life->apply(&q,&route);
        if(status!=EC_OK)return status;
        if(!validLink(true)||route.flags!=EL_MAKEUP_MATERIAL_FRESH_ADMISSION||
           !same(route.admission_id,admission)||route.original_id!=q.original_id||!stillBound())return EC_PENDING;
        q.admitted_at_ms=route.admitted_at_ms;
        // This is deliberately not reachable from a player command before the
        // complete historical wallet/XP/material close is integrated.
        const auto handed=commerce->pickup(&q,returnMakeupSlotPlan,applyMakeupSlot,&stack);
        return handed==EC_OK?EC_PENDING:handed;
    }catch(...){return EC_STORAGE_FAILURE;}
}

EcStatus fundHistoricalMakeup(eternal::host::Host& host,const fs::path& mod,Level& level,
        const EcNativeIngressApi& ingress,const EcNativePlayerIdentity& identity,EcPlayerId player,
        std::uint64_t generation,std::int64_t missed,bool debit,EcMakeupFeeResult& result,
        const ElHistoricalMakeupStartResult* start,bool preflight) noexcept {
    try{
        result={};
        auto dispatch=host.guardTrustedDispatch();
        if(!dispatch||!generation||!present(player)||missed<0||debit!=(start!=nullptr)||(debit&&preflight))
            return EC_INVALID_ARGUMENT;
        const auto world=isolatedWorld(mod,level,LedgerScope::MakeupReservation);
        if(!world)return EC_DENIED;
        const auto* life=service<ElMakeupOriginalApi>(host,EL_MAKEUP_ORIGINAL_SERVICE,
            EL_MAKEUP_ORIGINAL_VERSION,EL_MAKEUP_ORIGINAL_MAJOR,EL_MAKEUP_ORIGINAL_MINOR);
        const auto* core=service<EcMakeupFeeApi>(host,EC_MAKEUP_FEE_SERVICE,
            EC_MAKEUP_FEE_VERSION,EC_MAKEUP_FEE_MAJOR,EC_MAKEUP_FEE_MINOR);
        if(!life||!life->read||!core||!core->apply)return EC_UNSUPPORTED;
        EcMakeupFeeRequest request{};
        request.struct_size=sizeof(request);request.struct_version=EC_MAKEUP_FEE_VERSION;
        request.action=EC_MAKEUP_FEE_READ;request.player=identity;request.session_generation=generation;
        request.original={sizeof(request.original),EL_MAKEUP_ORIGINAL_VERSION};
        const auto found=life->read(player,*world,missed,&request.original);
        if(found!=EC_OK)return found;
        const auto& original=request.original;
        const auto& stored=original.original_approval;
        if(original.struct_size!=sizeof(original)||original.struct_version!=EL_MAKEUP_ORIGINAL_VERSION||
           !same(original.player_id,player)||!same(original.world_instance,*world)||!present(original.reservation_id)||
           original.missed_day!=missed||original.plan_version!=1||original.ordinary_conflict>1||
           original.reserved_at_unix_ms<=0||stored.struct_size!=sizeof(stored)||
           stored.struct_version!=EL_MAKEUP_RESERVATION_VERSION||
           !same(stored.world_instance,*world)||stored.fee_minor!=EC_MAKEUP_FEE_MINOR_UNITS)return EC_CONFLICT;
        auto apply=[&]()->EcStatus{
            EcMakeupFeeResult proof{sizeof(proof),EC_MAKEUP_FEE_VERSION};
            const auto status=core->apply(ingress.bridge_nonce,&request,&proof);
            if(status!=EC_OK)return status;
            if(proof.flags==EC_MAKEUP_FEE_READY) {
                if(request.action!=EC_MAKEUP_FEE_PREFLIGHT||proof.struct_size!=sizeof(proof)||
                   proof.struct_version!=EC_MAKEUP_FEE_VERSION||proof.reserved||
                   !same(proof.player_id,player)||!same(proof.world_instance,*world)||
                   !same(proof.reservation_id,original.reservation_id)||proof.missed_day!=missed||
                   proof.charged_day!=request.current_approval.execution_day||
                   proof.fee_minor!=EC_MAKEUP_FEE_MINOR_UNITS||proof.coin_after||
                   present(proof.order_id)||present(proof.receipt_id)||proof.committed_at_unix_ms)
                    return EC_STORAGE_FAILURE;
                result=proof;return EC_OK;
            }
            if(proof.struct_size!=sizeof(proof)||proof.struct_version!=EC_MAKEUP_FEE_VERSION||proof.reserved||
               (proof.flags!=EC_MAKEUP_FEE_ORIGINAL&&
                (request.action!=EC_MAKEUP_FEE_DEBIT||proof.flags!=EC_MAKEUP_FEE_POSTED))||
               !same(proof.player_id,player)||!same(proof.world_instance,*world)||
               !same(proof.reservation_id,original.reservation_id)||!present(proof.order_id)||!present(proof.receipt_id)||
               proof.missed_day!=missed||proof.charged_day<stored.execution_day||
               proof.charged_day<=missed||proof.charged_day-missed>7||
               proof.fee_minor!=EC_MAKEUP_FEE_MINOR_UNITS||proof.coin_after<0||
               proof.committed_at_unix_ms<original.reserved_at_unix_ms||
               cycle(static_cast<uint64_t>(proof.committed_at_unix_ms))!=proof.charged_day||
               static_cast<uint64_t>(proof.committed_at_unix_ms)>wall())return EC_STORAGE_FAILURE;
            result=proof;
            return EC_OK;
        };
        // Recovery is never a debit. An old or revoked policy or an ordinary
        // record later restored to Life must not conceal an actual original ledger.
        const auto originalFee=apply();
        if(originalFee!=EC_NOT_FOUND||(!debit&&!preflight))return originalFee;
        if(original.ordinary_conflict)return EC_CONFLICT;
        const auto now=wall();
        const auto today=cycle(now);
        if(today<=missed||today-missed>7||today<stored.execution_day)return EC_DENIED;
        if(debit&&(!start||start->struct_size!=sizeof(*start)||start->struct_version!=EL_MAKEUP_START_VERSION||
           start->reserved||start->flags!=EL_MAKEUP_START_FRESH||!present(start->start_id)||
           !same(start->player_id,player)||!same(start->world_instance,*world)||
           !same(start->reservation_id,original.reservation_id)||start->missed_day!=missed||start->charged_day!=today||
           start->fee_minor!=EC_MAKEUP_FEE_MINOR_UNITS||start->staged_at_unix_ms<original.reserved_at_unix_ms||
           static_cast<uint64_t>(start->staged_at_unix_ms)>now||
           now-static_cast<uint64_t>(start->staged_at_unix_ms)>5000))return EC_DENIED;
        const auto* commerce=service<EcMakeupApprovalApi>(host,EC_MAKEUP_APPROVAL_SERVICE,
            EL_MAKEUP_RESERVATION_VERSION,EL_MAKEUP_RESERVATION_MAJOR,EL_MAKEUP_RESERVATION_MINOR);
        if(!commerce||!commerce->read)return EC_UNSUPPORTED;
        const auto currentWorld=isolatedWorld(mod,level,LedgerScope::MakeupReservation);
        if(!currentWorld||!same(*currentWorld,*world))return EC_DENIED;
        auto& approval=request.current_approval;
        approval={sizeof(approval),EL_MAKEUP_RESERVATION_VERSION};
        const auto active=commerce->read(*currentWorld,&approval);
        if(active!=EC_OK)return active;
        const auto verified=wall();
        if(verified<now||verified-now>5000||cycle(verified)!=today||approval.execution_day!=today||
           !same(approval.world_instance,*currentWorld)||approval.review_id!=stored.review_id||
           approval.approved_at!=stored.approved_at||approval.first_day!=stored.first_day||
           approval.end_day!=stored.end_day||approval.fee_minor!=stored.fee_minor||
           approval.expected_upper_numerator!=stored.expected_upper_numerator||
           !std::equal(std::begin(stored.scope_digest),std::end(stored.scope_digest),std::begin(approval.scope_digest))||
           !std::equal(std::begin(stored.system_snapshot),std::end(stored.system_snapshot),std::begin(approval.system_snapshot))||
           !std::equal(std::begin(stored.assessment_hash),std::end(stored.assessment_hash),std::begin(approval.assessment_hash)))
            return EC_CONFLICT;
        request.commerce_verified_at_unix_ms=static_cast<int64_t>(verified);
        request.action=debit?EC_MAKEUP_FEE_DEBIT:EC_MAKEUP_FEE_PREFLIGHT;
        return apply();
    }catch(...){return EC_STORAGE_FAILURE;}
}
EcStatus historicalMakeupDraw(eternal::host::Host& host,const fs::path& mod,Level& level,
        const EcNativeIngressApi& ingress,const EcNativePlayerIdentity& identity,EcPlayerId player,
        std::uint64_t generation,std::int64_t missed,bool freeze,ElHistoricalMakeupDrawResult& output) noexcept {
    output={};
    try {
        auto dispatch=host.guardTrustedDispatch();
        if(!dispatch)return EC_DENIED;
        const auto* life=service<ElMakeupDrawApi>(host,EL_MAKEUP_DRAW_SERVICE,
            EL_MAKEUP_DRAW_VERSION,EL_MAKEUP_DRAW_MAJOR,EL_MAKEUP_DRAW_MINOR);
        if(!life||!life->apply)return EC_UNSUPPORTED;
        ElHistoricalMakeupDrawRequest query{};
        query.struct_size=sizeof(query);query.struct_version=EL_MAKEUP_DRAW_VERSION;
        query.action=freeze?EL_MAKEUP_DRAW_FREEZE:EL_MAKEUP_DRAW_READ;
        const auto fee=fundHistoricalMakeup(host,mod,level,ingress,identity,player,generation,missed,false,query.fee);
        if(fee!=EC_OK)return fee;
        const auto& f=query.fee;
        if(f.flags!=EC_MAKEUP_FEE_ORIGINAL)return EC_CONFLICT;
        const auto current=isolatedWorld(mod,level,LedgerScope::MakeupReservation);
        if(!current||!same(*current,f.world_instance))return EC_DENIED;
        ElHistoricalMakeupDrawResult result{sizeof(result),EL_MAKEUP_DRAW_VERSION};
        const auto status=life->apply(&query,&result);
        if(status!=EC_OK)return status;
        using namespace eternal::sdk;
        if(result.struct_size!=sizeof(result)||result.struct_version!=EL_MAKEUP_DRAW_VERSION||result.reserved||
           (result.flags!=0&&(!freeze||result.flags!=EL_MAKEUP_DRAW_CREATED))||result.plan_version!=1||
           !same(result.player_id,player)||!same(result.world_instance,*current)||
           !same(result.reservation_id,f.reservation_id)||!same(result.fee_order_id,f.order_id)||
           !same(result.fee_receipt_id,f.receipt_id)||result.missed_day!=missed||
           result.charged_day!=f.charged_day||result.fee_committed_at_unix_ms!=f.committed_at_unix_ms||
           result.frozen_at_unix_ms<f.committed_at_unix_ms||static_cast<uint64_t>(result.frozen_at_unix_ms)>wall()||
           result.base_coin_minor%100||result.base_coin_minor<100*checkinV1BaseMin||
           result.base_coin_minor>100*checkinV1BaseMax||result.xp<checkinV1XpMin||result.xp>checkinV1XpMax||
           result.reputation!=checkinV1Reputation)return EC_STORAGE_FAILURE;
        const auto end=std::end(result.item_key);
        const auto nul=std::find(std::begin(result.item_key),end,'\0');
        if(nul==end||!std::all_of(nul,end,[](char c){return c=='\0';}))return EC_STORAGE_FAILURE;
        const std::string_view item(result.item_key,static_cast<std::size_t>(nul-std::begin(result.item_key)));
        const auto branch=std::find_if(checkinV1Drops.begin(),checkinV1Drops.end(),
                                           [&](const auto& drop){return drop.id==item;});
        if(branch==checkinV1Drops.end())return EC_STORAGE_FAILURE;
        if(item.empty()) {
            if(result.item_count||result.extra_coin_minor%100||result.extra_coin_minor<100*branch->min||
               result.extra_coin_minor>100*branch->max)return EC_STORAGE_FAILURE;
        }else if(result.extra_coin_minor||result.item_count<static_cast<uint32_t>(branch->min)||
                 result.item_count>static_cast<uint32_t>(branch->max))return EC_STORAGE_FAILURE;
        output=result;
        return EC_OK;
    }catch(...){return EC_STORAGE_FAILURE;}
}
EcStatus historicalMakeupWallet(eternal::host::Host& host,const fs::path& mod,Level& level,
        const EcNativeIngressApi& ingress,const EcNativePlayerIdentity& identity,EcPlayerId player,
        std::uint64_t generation,std::int64_t missed,bool settle,EcMakeupWalletResult& output) noexcept {
    output={};
    try {
        auto dispatch=host.guardTrustedDispatch();
        if(!dispatch||!generation||!present(player)||missed<0)return EC_DENIED;
        const auto world=isolatedWorld(mod,level,LedgerScope::MakeupReservation);
        if(!world)return EC_DENIED;
        const auto* life=service<ElMakeupOriginalApi>(host,EL_MAKEUP_ORIGINAL_SERVICE,
            EL_MAKEUP_ORIGINAL_VERSION,EL_MAKEUP_ORIGINAL_MAJOR,EL_MAKEUP_ORIGINAL_MINOR);
        const auto* core=service<EcMakeupWalletApi>(host,EC_MAKEUP_WALLET_SERVICE,
            EC_MAKEUP_WALLET_VERSION,EC_MAKEUP_WALLET_MAJOR,EC_MAKEUP_WALLET_MINOR);
        if(!life||!life->read||!core||!core->apply)return EC_UNSUPPORTED;
        EcMakeupWalletRequest request{};
        request.struct_size=sizeof(request);request.struct_version=EC_MAKEUP_WALLET_VERSION;
        request.action=settle?EC_MAKEUP_WALLET_SETTLE:EC_MAKEUP_WALLET_READ;
        request.player=identity;request.session_generation=generation;
        request.original={sizeof(request.original),EL_MAKEUP_ORIGINAL_VERSION};
        const auto original=life->read(player,*world,missed,&request.original);
        if(original!=EC_OK)return original;
        const auto fee=fundHistoricalMakeup(host,mod,level,ingress,identity,player,generation,missed,false,request.fee);
        if(fee!=EC_OK)return fee;
        const auto draw=historicalMakeupDraw(host,mod,level,ingress,identity,player,generation,missed,false,request.draw);
        if(draw!=EC_OK)return draw;
        const auto& f=request.fee;
        const auto& d=request.draw;
        const auto current=isolatedWorld(mod,level,LedgerScope::MakeupReservation);
        if(!current||!same(*current,*world)||!same(f.world_instance,*world)||
           !same(f.reservation_id,request.original.reservation_id)||!same(d.fee_receipt_id,f.receipt_id)||
           f.flags!=EC_MAKEUP_FEE_ORIGINAL||d.flags)return EC_CONFLICT;
        EcMakeupWalletResult result{sizeof(result),EC_MAKEUP_WALLET_VERSION};
        const auto applied=core->apply(ingress.bridge_nonce,&request,&result);
        if(applied!=EC_OK)return applied;
        if(result.struct_size!=sizeof(result)||result.struct_version!=EC_MAKEUP_WALLET_VERSION||result.reserved||
           (result.flags!=EC_MAKEUP_WALLET_ORIGINAL&&(!settle||result.flags!=EC_MAKEUP_WALLET_POSTED))||
           !same(result.player_id,player)||!same(result.world_instance,*world)||
           !same(result.reservation_id,f.reservation_id)||!same(result.fee_receipt_id,f.receipt_id)||
           !same(result.fee_order_id,f.order_id)||!present(result.receipt_id)||!present(result.order_id)||
           same(result.receipt_id,f.receipt_id)||same(result.order_id,f.order_id)||
           result.missed_day!=missed||result.charged_day!=f.charged_day||result.fee_committed_at_unix_ms!=f.committed_at_unix_ms||
           result.source_frozen_at_unix_ms<f.committed_at_unix_ms||
           result.committed_at_unix_ms<result.source_frozen_at_unix_ms||
           (result.flags==EC_MAKEUP_WALLET_POSTED&&result.source_frozen_at_unix_ms!=d.frozen_at_unix_ms)||
           static_cast<std::uint64_t>(result.committed_at_unix_ms)>wall()||
           result.coin_minor!=d.base_coin_minor+d.extra_coin_minor||result.reputation!=d.reputation||
           result.coin_after<result.coin_minor||result.reputation_after<result.reputation)
            return EC_STORAGE_FAILURE;
        output=result;
        return EC_OK;
    }catch(...){return EC_STORAGE_FAILURE;}
}
namespace {
bool historicalXpPlayer(Player& player,const EcNativePlayerIdentity& identity,Level& level) {
    if(player.isSimulated()||!player.isPlayerInitialized()||player.isLoading()||!player.isAlive()||
       &player.getLevel()!=&level||identity.is_fully_authenticated!=1||identity.is_simulated||!identity.trusted_xuid)
        return false;
    const auto mode=player.getPlayerGameType();
    if(mode!=GameType::Survival&&mode!=GameType::Adventure)return false;
    const auto c = player.getEntityContext().tryGetComponent<UserEntityIdentifierComponent>();
    if(!c||c->mAuthenticationType!=PlayerAuthenticationType::Full)return false;
    const auto& trusted=c->mTrustedPlayerInfo.get();
    const auto uuid=[](const EcUuid& id){
        constexpr char hex[]="0123456789abcdef";
        std::string out;
        out.reserve(36);
        for(unsigned i=0;i<16;++i) {
            if(i==4||i==6||i==8||i==10)out+='-';
            out+=hex[id.bytes[i]>>4];out+=hex[id.bytes[i]&15];
        }
        return out;
    };
    return trusted.Xuid.get()==std::to_string(identity.trusted_xuid)&&
        trusted.AuthenticatedUuid->asString()==uuid(identity.trusted_uuid)&&
        c->mClientUUID->asString()==uuid(identity.client_uuid);
}
struct HistoricalXpWork {
    const fs::path& mod;
    Player& actor;
    Level& level;
    const EcNativePlayerIdentity& identity;
    EcId128 world;
    int64_t expires;
};
int64_t EC_CALL applyHistoricalXp(void* context,int64_t before,int64_t xp) noexcept {
    try {
        if(!context||xp<60||xp>120)return -1;
        auto& work=*static_cast<HistoricalXpWork*>(context);
        const auto admission=isolatedWorld(work.mod,work.level,LedgerScope::MakeupReservation);
        const auto xpWorld=isolatedWorld(work.mod,work.level,LedgerScope::MakeupXp);
        if(!admission||!xpWorld||!same(*admission,work.world)||!same(*xpWorld,work.world)||
           !historicalXpPlayer(work.actor,work.identity,work.level)||wall()>=static_cast<uint64_t>(work.expires))
            return -1;
        const auto after=native_player_xp::applyExact(work.actor,work.level,before,xp);
        return historicalXpPlayer(work.actor,work.identity,work.level)?after:-1;
    }catch(...){return -1;}
}
}
namespace {
template<std::size_t N> std::optional<std::string_view> streakMaterialText(const char (&text)[N]) {
    const auto end=std::find(text,text+N,'\0');
    if(end==text+N||!std::all_of(end,text+N,[](char c){return c=='\0';}))return {};
    return std::string_view(text,static_cast<std::size_t>(end-text));
}
}
EcStatus streakMaterialPolicy(eternal::host::Host& host,const fs::path& mod,Player& actor,
    EcPlayerId player,std::int64_t month,std::uint32_t tier,std::string_view expected,
    StreakMaterialSessionProof currentSession,void* context,EcStreakMaterialPolicyProof& output) noexcept {
    using namespace eternal::sdk;
    output={};
    try {
        auto dispatch=host.guardTrustedDispatch();
        if(!dispatch||!currentSession||!context||!currentSession(context,actor,player)||actor.isSimulated()||
           !actor.isPlayerInitialized()||actor.isLoading()||!actor.isInWorld()||!streakMaterialId(player)||
           !streakMaterialKind(tier)||!streakMaterialValidMonth(month)||
           (!expected.empty()&&!streakMaterialHex(expected,64)))return EC_DENIED;
        auto& level=actor.getLevel();
        const auto world=isolatedWorld(mod,level,LedgerScope::StreakMaterial);
        if(!world)return EC_NOT_READY;
        const auto* life=service<ElStreakMaterialOriginalApi>(host,EL_STREAK_MATERIAL_ORIGINAL_SERVICE,
            EC_STREAK_MATERIAL_POLICY_VERSION,EC_STREAK_MATERIAL_POLICY_MAJOR,EC_STREAK_MATERIAL_POLICY_MINOR);
        const auto* commerce=service<EcStreakMaterialPolicyApi>(host,EC_STREAK_MATERIAL_POLICY_SERVICE,
            EC_STREAK_MATERIAL_POLICY_VERSION,EC_STREAK_MATERIAL_POLICY_MAJOR,EC_STREAK_MATERIAL_POLICY_MINOR);
        if(!life||!life->read||!commerce||!commerce->read)return EC_UNSUPPORTED;
        const ElStreakMaterialQuery lookup{sizeof(lookup),EC_STREAK_MATERIAL_POLICY_VERSION,tier,0,player,*world,month};
        ElStreakMaterialOriginal o{sizeof(o),EC_STREAK_MATERIAL_POLICY_VERSION};
        if(const auto read=life->read(&lookup,&o);read!=EC_OK)return read;
        const auto now=static_cast<std::int64_t>(wall());
        if(!streakMaterialOriginalValid(o,now)||o.tier!=tier||o.calendar_month!=month||
           !streakMaterialSame(o.player_id,player)||!streakMaterialSame(o.world_instance,*world))return EC_CONFLICT;
        EcStreakMaterialPolicyQuery q{sizeof(q),EC_STREAK_MATERIAL_POLICY_VERSION,o,{}};
        if(!expected.empty())std::memcpy(q.expected_digest,expected.data(),64);
        EcStreakMaterialPolicyProof p{sizeof(p),EC_STREAK_MATERIAL_POLICY_VERSION};
        if(const auto read=commerce->read(&q,&p);read!=EC_OK)return read;
        const std::string_view binding(p.original_policy_digest,64);
        if(p.struct_size!=sizeof(p)||p.struct_version!=EC_STREAK_MATERIAL_POLICY_VERSION||
           !sameStreakMaterialOriginal(o,p.original)||!p.revision||p.revision>1000000||p.revision<0||
           p.approved_at_unix_ms>now||streakMaterialMonth(p.approved_at_unix_ms)!=month||
           p.stack_count>EC_STREAK_MATERIAL_MAX_STACKS||p.page_count>EC_STREAK_MATERIAL_MAX_PAGES||
           !streakMaterialHex({p.policy_digest,64},64)||!streakMaterialHex({p.assessment_digest,64},64)||
           !streakMaterialHex(binding,64)||(!expected.empty()&&binding!=expected))return EC_STORAGE_FAILURE;
        const auto book=streakMaterialText(p.collectible_item),title=streakMaterialText(p.collectible_title),
                   author=streakMaterialText(p.collectible_author);
        if(!book||!title||!author)return EC_STORAGE_FAILURE;
        if(tier==30) {
            if(p.stack_count||!p.page_count||*book!=monthlyStreakBook||*title!=monthlyStreakTitle||author->empty())
                return EC_STORAGE_FAILURE;
        } else if(!p.stack_count||p.page_count||!book->empty()||!title->empty()||!author->empty())
            return EC_STORAGE_FAILURE;
        std::string_view last;
        for(std::uint32_t i=0;i<EC_STREAK_MATERIAL_MAX_STACKS;++i){
            const auto& slot=p.stacks[i];const auto id=streakMaterialText(slot.item);
            if(!id||slot.reserved)return EC_STORAGE_FAILURE;
            if(i<p.stack_count) {
                if(!slot.quantity||slot.quantity>64||*id<=last||
                   std::find(streakMaterialVanilla.begin(),streakMaterialVanilla.end(),*id)==streakMaterialVanilla.end())
                    return EC_STORAGE_FAILURE;
                last=*id;
            } else if(slot.quantity||!id->empty())return EC_STORAGE_FAILURE;
        }
        for(std::uint32_t i=0;i<EC_STREAK_MATERIAL_MAX_PAGES;++i) {
            const auto page=streakMaterialText(p.pages[i]);
            if(!page||((i<p.page_count)==page->empty()))return EC_STORAGE_FAILURE;
        }
        const auto current=isolatedWorld(mod,level,LedgerScope::StreakMaterial);
        if(!current||!streakMaterialSame(*current,*world)||&actor.getLevel()!=&level||!currentSession(context,actor,player))
            return EC_REVOKED;
        ElStreakMaterialOriginal repeat{sizeof(repeat),EC_STREAK_MATERIAL_POLICY_VERSION};
        if(life->read(&lookup,&repeat)!=EC_OK||!sameStreakMaterialOriginal(o,repeat)||
           !streakMaterialOriginalValid(repeat,static_cast<std::int64_t>(wall())))return EC_CONFLICT;
        output=p;return EC_OK;
    }catch(...){return EC_NOT_READY;}
}

EcStatus streakPackage(eternal::host::Host& host,const fs::path& mod,Player& actor,EcPlayerId player,
    std::int64_t month,std::uint32_t tier,StreakPackageAction mode,std::string_view expectedPolicy,
    EcRequestId fresh,StreakMaterialSessionProof session,
    StreakPackagePrepare prepare,StreakPackageApply apply,void* context,EcStreakPackageResult& output) noexcept {
    using namespace eternal::sdk;
    output={};
    try {
        auto trusted=host.guardTrustedDispatch();
        if(!trusted||!session||!context||(tier!=3&&tier!=7)||!session(context,actor,player)||
           (mode!=StreakPackageAction::Read&&mode!=StreakPackageAction::Preflight&&mode!=StreakPackageAction::Advance)||
           ((mode==StreakPackageAction::Advance)!=streakMaterialId(fresh))||
           ((mode==StreakPackageAction::Advance||!expectedPolicy.empty())&&!streakMaterialHex(expectedPolicy,64)))
            return EC_DENIED;
        auto& level=actor.getLevel();
        const auto world=isolatedWorld(mod,level,LedgerScope::StreakMaterial);
        if(!world)return EC_NOT_READY;
        auto stillCurrent=[&]{
            const auto current=isolatedWorld(mod,level,LedgerScope::StreakMaterial);
            return current&&streakMaterialSame(*world,*current)&& &actor.getLevel()==&level&&
                streakMaterialMonth(wall())==month&&session(context,actor,player);
        };
        const auto* originals=service<ElStreakMaterialOriginalApi>(host,EL_STREAK_MATERIAL_ORIGINAL_SERVICE,
            EC_STREAK_MATERIAL_POLICY_VERSION,EC_STREAK_MATERIAL_POLICY_MAJOR,EC_STREAK_MATERIAL_POLICY_MINOR);
        const auto* life=service<ElStreakPackageApi>(host,EL_STREAK_PACKAGE_SERVICE,
            EC_STREAK_PACKAGE_VERSION,EC_STREAK_PACKAGE_MAJOR,EC_STREAK_PACKAGE_MINOR);
        const auto* commerce=service<EcStreakPackageApi>(host,EC_STREAK_PACKAGE_SERVICE,
            EC_STREAK_PACKAGE_VERSION,EC_STREAK_PACKAGE_MAJOR,EC_STREAK_PACKAGE_MINOR);
        if(!originals||!originals->read||!life||!life->find||!life->admit_new||
           !commerce||!commerce->can_stage||!commerce->lookup||!commerce->stage_new)return EC_UNSUPPORTED;
        const ElStreakMaterialQuery key{sizeof(key),EC_STREAK_MATERIAL_POLICY_VERSION,tier,0,player,*world,month};
        ElStreakMaterialOriginal original{sizeof(original),EC_STREAK_MATERIAL_POLICY_VERSION};
        if(const auto found=originals->read(&key,&original);found!=EC_OK)return found;
        if(!streakMaterialOriginalValid(original,wall())||original.tier!=tier||original.calendar_month!=month||
           !streakMaterialSame(original.player_id,player)||!streakMaterialSame(original.world_instance,*world)||
           !stillCurrent())return EC_CONFLICT;
        EcStreakPackageRequest existing{sizeof(existing),EC_STREAK_PACKAGE_VERSION};
        EcStreakPackageResult result{sizeof(result),EC_STREAK_PACKAGE_VERSION};
        const auto valid=[&](const EcStreakPackageRequest& q,const EcStreakPackageResult& r) {
            if(r.struct_size!=sizeof(r)||r.struct_version!=EC_STREAK_PACKAGE_VERSION||
               !streakMaterialSame(r.order_id,q.order_id)||
               std::memcmp(r.original_policy_digest,q.original_policy_digest,64)!=0||
               r.prepared_at_unix_ms<original.earned_at_unix_ms||r.prepared_at_unix_ms>wall()||
               !r.stack_count||r.stack_count>EC_STREAK_MATERIAL_MAX_STACKS||r.saved_count>r.stack_count)return false;
            for(std::uint32_t i=0;i<EC_STREAK_MATERIAL_MAX_STACKS;++i)
                if((i<r.stack_count&&r.delivery_ids[i]<=0)||(i>=r.stack_count&&r.delivery_ids[i]))return false;
            const std::string_view savedProof(r.saved_proof_digest,64);
            return r.saved_count==r.stack_count?streakMaterialHex(savedProof,64):
                savedProof.find_first_not_of('\0')==savedProof.npos;
        };
        const auto prior=life->find(&original,&existing);
        if(prior==EC_OK) {
            if(existing.struct_size!=sizeof(existing)||existing.struct_version!=EC_STREAK_PACKAGE_VERSION||
               !sameStreakMaterialOriginal(existing.original,original)||!streakMaterialId(existing.order_id)||
               !streakMaterialHex({existing.original_policy_digest,64},64)||
               (!expectedPolicy.empty()&&expectedPolicy!=std::string_view(existing.original_policy_digest,64))||
               !stillCurrent())return EC_CONFLICT;
            if(mode==StreakPackageAction::Preflight)return EC_CONFLICT;
            const auto status=commerce->lookup(&existing,&result);
            if(status==EC_NOT_FOUND)return EC_PENDING; // a one-sided rollback is never a new issuance
            if(status!=EC_OK)return status;
            if(!valid(existing,result)||!stillCurrent())return EC_STORAGE_FAILURE;
            output=result;
            return result.saved_count==result.stack_count?EC_OK:EC_PENDING;
        }
        if(prior!=EC_NOT_FOUND||mode==StreakPackageAction::Read)return prior;
        if(!prepare||(mode==StreakPackageAction::Advance&&!apply))return EC_INVALID_ARGUMENT;
        EcStreakMaterialPolicyProof approved{};
        const auto preflight=streakMaterialPolicy(host,mod,actor,player,month,tier,expectedPolicy,session,context,approved);
        if(preflight!=EC_OK)return preflight;
        if(!sameStreakMaterialOriginal(approved.original,original))return EC_CONFLICT;
        std::array<EcStreakPackageLine,EC_STREAK_MATERIAL_MAX_STACKS> plan{};
        if(!prepare(context,approved,plan.data())||!stillCurrent())return EC_NOT_READY;
        EcStreakMaterialPolicyQuery exactTerms{sizeof(exactTerms),EC_STREAK_MATERIAL_POLICY_VERSION,original,{}};
        std::memcpy(exactTerms.expected_digest,approved.original_policy_digest,64);
        const auto permitted=commerce->can_stage(&exactTerms);
        if(permitted!=EC_OK||!stillCurrent())return permitted==EC_OK?EC_REVOKED:permitted;
        if(mode==StreakPackageAction::Preflight){
            output={sizeof(output),EC_STREAK_PACKAGE_VERSION,approved.stack_count,0,{},{},{},{}};
            std::memcpy(output.original_policy_digest,approved.original_policy_digest,64);
            return EC_OK; // no existing order or permission to execute later
        }
        EcStreakPackageRequest stage{sizeof(stage),EC_STREAK_PACKAGE_VERSION,original,fresh,{}};
        std::memcpy(stage.original_policy_digest,approved.original_policy_digest,64);
        // Group plans and every target slot become durable in Commerce together.
        // A fresh independent Life admission is still required before touching
        // inventory; neither stage can later become a new permit.
        const auto staged=commerce->stage_new(&stage,plan.data(),approved.stack_count,&result);
        if(staged!=EC_OK)return staged;
        if(!valid(stage,result)||result.stack_count!=approved.stack_count||result.saved_count||!stillCurrent())return EC_PENDING;
        const auto admitted=life->admit_new(&stage);
        if(admitted!=EC_OK)return EC_PENDING;
        output=result;
        EcStreakMaterialPolicyProof finalPolicy{};
        if(!stillCurrent()||streakMaterialPolicy(host,mod,actor,player,month,tier,
           {stage.original_policy_digest,64},session,context,finalPolicy)!=EC_OK||
           !sameStreakMaterialOriginal(finalPolicy.original,original)||!stillCurrent()||
           wall()<result.prepared_at_unix_ms||wall()-result.prepared_at_unix_ms>15000)return EC_PENDING;
        // The engine's result is only a live observation. Do not claim saved
        // delivery, and never try a different slot or another attempt.
        (void)apply(context,finalPolicy);
        return EC_PENDING;
    }catch(...){return EC_STORAGE_FAILURE;}
}

EcStatus streak15Xp(eternal::host::Host& host,const fs::path& mod,Player& actor,
        const EcNativeIngressApi& ingress,const EcNativePlayerIdentity& identity,EcPlayerId player,
        std::uint64_t generation,std::int64_t month,bool issue,Streak15XpSessionProof currentSession,void* context,
        ElStreak15XpProgress& out,std::int64_t expectedBefore) noexcept {
    out={};
    bool freshStage=false;
    try {
        auto dispatch=host.guardTrustedDispatch();
        if(!dispatch||!currentSession||!context||!currentSession(context)||!generation||!present(player)||
           !ingress.instance_epoch||!present(ingress.bridge_nonce))return EC_DENIED;
        auto& level=actor.getLevel();
        if(!historicalXpPlayer(actor,identity,level))return EC_REVOKED;
        const auto xpWorld=isolatedWorld(mod,level,LedgerScope::Streak15Xp);
        if(!xpWorld)return EC_DENIED;
        const auto* life=service<ElStreak15XpApi>(host,EL_STREAK15_XP_SERVICE,
            EC_STREAK15_VERSION,EC_STREAK15_MAJOR,EC_STREAK15_MINOR);
        const auto* core=service<EcStreak15XpPermitApi>(host,EC_STREAK15_XP_PERMIT_SERVICE,
            EC_STREAK15_VERSION,EC_STREAK15_MAJOR,EC_STREAK15_MINOR);
        if(!life||!life->stage||!life->pin||!life->observe||!core||!core->apply)return EC_UNSUPPORTED;
        ElStreak15XpRequest q{sizeof(q),EC_STREAK15_VERSION};
        const auto walletStatus=streak15Wallet(host,mod,level,ingress,identity,player,generation,month,false,q.wallet);
        if(walletStatus!=EC_OK)return walletStatus; // Never creates a wallet payment inside the XP leg.
        if(!same(q.wallet.original.world_instance,*xpWorld))return EC_DENIED;
        const auto scoped=[&] {
            if(!currentSession(context)||!historicalXpPlayer(actor,identity,level))return false;
            const auto current=isolatedWorld(mod,level,LedgerScope::Streak15Xp);
            const auto original=isolatedWorld(mod,level,LedgerScope::Streak15);
            return current&&original&&same(*current,*xpWorld)&&same(*original,*xpWorld);
        };
        if(!scoped())return EC_REVOKED;
        q.action=issue?EL_STREAK15_XP_STAGE:EL_STREAK15_XP_READ;
        q.core_epoch=ingress.instance_epoch;q.session_generation=generation;
        const auto before=issue?native_player_xp::total(actor):std::optional<std::int64_t>{0};
        if(!before||(issue&&expectedBefore>=0&&*before!=expectedBefore))return EC_NOT_READY;
        q.before_xp=*before;
        ElStreak15XpProgress progress{sizeof(progress),EC_STREAK15_VERSION};
        if(const auto status=life->stage(&q,&progress);status!=EC_OK)return status;
        const auto validStage=[](const ElStreak15XpStage& a) {
            return a.struct_size==sizeof(a)&&a.struct_version==EC_STREAK15_VERSION&&!a.reserved0&&!a.reserved1;
        };
        const auto sameStage=[&](const ElStreak15XpStage& a,const ElStreak15XpStage& b) {
            return validStage(a)&&validStage(b)&&
                same(a.attempt_id,b.attempt_id)&&a.core_epoch==b.core_epoch&&
                a.session_generation==b.session_generation&&a.before_xp==b.before_xp&&
                a.staged_at_unix_ms==b.staged_at_unix_ms;
        };
        freshStage=(progress.flags&EL_STREAK15_XP_CREATED)!=0;
        const bool verified=(progress.flags&EL_STREAK15_XP_VERIFIED)!=0;
        if(progress.struct_size!=sizeof(progress)||progress.struct_version!=EC_STREAK15_VERSION||
           progress.reserved||(progress.flags&~(EL_STREAK15_XP_CREATED|EL_STREAK15_XP_VERIFIED))||
           !validStage(progress.stage)||!present(progress.stage.attempt_id)||!progress.stage.core_epoch||
           !progress.stage.session_generation||progress.stage.before_xp<0||progress.stage.before_xp>999999500||
           progress.stage.staged_at_unix_ms<q.wallet.committed_at_unix_ms||
           static_cast<std::uint64_t>(progress.stage.staged_at_unix_ms)>wall()||
           (freshStage&&(!issue||verified||progress.stage.core_epoch!=ingress.instance_epoch||
                        progress.stage.session_generation!=generation||progress.stage.before_xp!=*before||
                        present(progress.permit_id)||progress.observed_at_unix_ms||progress.reviewed_at_unix_ms))||
           (verified&&(!present(progress.permit_id)||!progress.observed_at_unix_ms||
                       progress.reviewed_at_unix_ms<=progress.observed_at_unix_ms||
                       static_cast<std::uint64_t>(progress.reviewed_at_unix_ms)>wall())))
            return EC_STORAGE_FAILURE;
        out=progress;
        out.flags&=~EL_STREAK15_XP_VERIFIED; // The original Core lease must also survive and match.
        if(!scoped())return EC_PENDING;
        EcStreak15XpPermitRequest request{sizeof(request),EC_STREAK15_VERSION};
        request.action=freshStage?EC_STREAK15_XP_ADMIT:EC_STREAK15_XP_READ;
        request.player=identity;request.session_generation=generation;request.wallet=q.wallet;request.stage=progress.stage;
        EcStreak15XpPermit permission{sizeof(permission),EC_STREAK15_VERSION};
        const auto admissionStarted=std::chrono::steady_clock::now();
        if(core->apply(ingress.bridge_nonce,&request,&permission)!=EC_OK)return EC_PENDING;
        const auto withinLease=[&]() {
            const auto at=static_cast<std::int64_t>(wall());
            return at>=permission.issued_at_unix_ms&&at<permission.expires_at_unix_ms&&
                std::chrono::steady_clock::now()-admissionStarted<std::chrono::milliseconds(EC_STREAK15_XP_LEASE_MS);
        };
        const auto at=static_cast<std::int64_t>(wall());
        const auto& original=q.wallet.original;
        if(permission.struct_size!=sizeof(permission)||permission.struct_version!=EC_STREAK15_VERSION||permission.reserved||
           permission.flags!=(freshStage?EC_STREAK15_XP_FRESH:EC_STREAK15_XP_ORIGINAL)||!present(permission.permit_id)||
           !sameStage(permission.stage,progress.stage)||!same(permission.player_id,player)||
           !same(permission.world_instance,*xpWorld)||!same(permission.origin_id,original.origin_id)||
           !same(permission.wallet_order,q.wallet.order_id)||!same(permission.wallet_receipt,q.wallet.receipt_id)||
           permission.calendar_month!=month||permission.xp!=EC_STREAK15_XP||
           permission.issued_at_unix_ms<progress.stage.staged_at_unix_ms||permission.issued_at_unix_ms>at||
           permission.expires_at_unix_ms<=permission.issued_at_unix_ms||
           permission.expires_at_unix_ms-permission.issued_at_unix_ms!=EC_STREAK15_XP_LEASE_MS)return EC_PENDING;
        if(!freshStage) {
            if(!verified||!same(permission.permit_id,progress.permit_id)||
               progress.observed_at_unix_ms<permission.issued_at_unix_ms||
               progress.observed_at_unix_ms>=permission.expires_at_unix_ms)return EC_PENDING;
            out=progress;
            return EC_OK; // Only a read of independently confirmed delivery.
        }
        if(!scoped()||!withinLease()||life->pin(&q.wallet,&permission)!=EC_OK)return EC_PENDING;
        out.permit_id=permission.permit_id;
        if(!scoped()||!withinLease())return EC_PENDING;
        // This is the only native write site. A prior stage or permit can
        // never reach it, including after unknown results or a restart.
        const auto after=native_player_xp::applyExact(actor,level,progress.stage.before_xp,EC_STREAK15_XP);
        if(after!=progress.stage.before_xp+EC_STREAK15_XP||!scoped()||!withinLease()||
           life->observe(&q.wallet,&permission,after)!=EC_OK)return EC_PENDING;
        return EC_PENDING; // Online equality alone is not a saved delivery.
    } catch(...) {return freshStage?EC_PENDING:EC_STORAGE_FAILURE;}
}
namespace {
bool packageXpIsolated(const fs::path& mod,Level& level,const ElStreakMaterialOriginal& source) {
    const auto xp=isolatedWorld(mod,level,LedgerScope::StreakPackageXp);
    const auto material=isolatedWorld(mod,level,LedgerScope::StreakMaterial);
    return xp&&material&&same(*xp,source.world_instance)&&same(*material,source.world_instance);
}
}
EcStatus streakPackageXpReady(eternal::host::Host& host,const fs::path& mod,Player& actor,
        const EcNativeIngressApi& ingress,const EcNativePlayerIdentity& identity,EcPlayerId player,
        std::uint64_t generation,const ElStreakMaterialOriginal& source,Streak15XpSessionProof currentSession,void* context,
        EcStreakPackageXpReadyResult& out) noexcept {
    out={};
    try {
        auto dispatch=host.guardTrustedDispatch();
        if(!dispatch||!currentSession||!context||!generation||!ingress.instance_epoch||!present(ingress.bridge_nonce)||
           !eternal::sdk::streakMaterialOriginalValid(source,static_cast<std::int64_t>(wall()))||!same(source.player_id,player))return EC_DENIED;
        auto& level=actor.getLevel();
        const auto scoped=[&]{
            return currentSession(context)&&historicalXpPlayer(actor,identity,level)&&packageXpIsolated(mod,level,source);
        };
        if(!scoped())return EC_REVOKED;
        const auto* life=service<ElStreakPackageXpApi>(host,EL_STREAK_PACKAGE_XP_SERVICE,
            EC_STREAK_PACKAGE_VERSION,EC_STREAK_PACKAGE_MAJOR,EC_STREAK_PACKAGE_MINOR);
        const auto* core=service<EcStreakPackageXpReadyApi>(host,EC_STREAK_PACKAGE_XP_READY_SERVICE,
            EC_STREAK_PACKAGE_VERSION,EC_STREAK_PACKAGE_MAJOR,EC_STREAK_PACKAGE_MINOR);
        const auto* permits=service<EcStreakPackageXpPermitApi>(host,EC_STREAK_PACKAGE_XP_PERMIT_SERVICE,
            EC_STREAK_PACKAGE_VERSION,EC_STREAK_PACKAGE_MAJOR,EC_STREAK_PACKAGE_MINOR);
        const auto* ledger=service<EcStreakPackageWalletApi>(host,EC_STREAK_PACKAGE_WALLET_SERVICE,
            EC_STREAK_PACKAGE_VERSION,EC_STREAK_PACKAGE_MAJOR,EC_STREAK_PACKAGE_MINOR);
        if(!life||!life->ready||!life->stage||!life->pin||!life->observe||!core||!core->check||
           !permits||!permits->apply||!ledger||!ledger->apply)return EC_UNSUPPORTED;
        const auto before=native_player_xp::total(actor);
        const auto xp=ec_streak_package_xp(source.tier);
        if(!before||!xp||*before<0||*before>1000000000-xp)return EC_NOT_READY;
        if(const auto status=life->ready(&source,*before);status!=EC_OK)return status;
        if(!scoped())return EC_REVOKED;
        EcStreakPackageXpReadyRequest request{sizeof(request),EC_STREAK_PACKAGE_VERSION,identity,generation,source,*before};
        EcStreakPackageXpReadyResult result{sizeof(result),EC_STREAK_PACKAGE_VERSION};
        if(const auto status=core->check(ingress.bridge_nonce,&request,&result);status!=EC_OK)return status;
        const auto now=static_cast<std::int64_t>(wall());
        if(result.struct_size!=sizeof(result)||result.struct_version!=EC_STREAK_PACKAGE_VERSION||
           !eternal::sdk::sameStreakMaterialOriginal(result.original,source)||result.before_xp!=*before||result.xp!=xp||
           result.checked_at_unix_ms<source.earned_at_unix_ms||result.checked_at_unix_ms>now||
           now-result.checked_at_unix_ms>1000||!scoped()||native_player_xp::total(actor)!=before)return EC_REVOKED;
        out=result;return EC_OK;
    }catch(...){return EC_NOT_READY;}
}
EcStatus streakPackageXp(eternal::host::Host& host,const fs::path& mod,Player& actor,
        const EcNativeIngressApi& ingress,const EcNativePlayerIdentity& identity,EcPlayerId player,
        std::uint64_t generation,const ElStreakMaterialOriginal& source,bool issue,Streak15XpSessionProof currentSession,void* context,
        ElStreakPackageXpProgress& out,std::int64_t expectedBefore) noexcept {
    out={};
    bool freshStage=false;
    try {
        auto dispatch=host.guardTrustedDispatch();
        if(!dispatch||!currentSession||!context||!currentSession(context)||!generation||!present(player)||
           !ingress.instance_epoch||!present(ingress.bridge_nonce))return EC_DENIED;
        auto& level=actor.getLevel();
        if(!historicalXpPlayer(actor,identity,level))return EC_REVOKED;
        const auto xp=ec_streak_package_xp(source.tier);
        if(!xp||!eternal::sdk::streakMaterialOriginalValid(source,issue?static_cast<std::int64_t>(wall()):source.earned_at_unix_ms)||
           !same(source.player_id,player)||(issue&&expectedBefore<0))return EC_CONFLICT;
        const auto scoped=[&] {
            return currentSession(context)&&historicalXpPlayer(actor,identity,level)&&packageXpIsolated(mod,level,source);
        };
        if(!scoped())return EC_DENIED;
        const auto* life=service<ElStreakPackageXpApi>(host,EL_STREAK_PACKAGE_XP_SERVICE,
            EC_STREAK_PACKAGE_VERSION,EC_STREAK_PACKAGE_MAJOR,EC_STREAK_PACKAGE_MINOR);
        const auto* core=service<EcStreakPackageXpPermitApi>(host,EC_STREAK_PACKAGE_XP_PERMIT_SERVICE,
            EC_STREAK_PACKAGE_VERSION,EC_STREAK_PACKAGE_MAJOR,EC_STREAK_PACKAGE_MINOR);
        const auto* ledger=service<EcStreakPackageWalletApi>(host,EC_STREAK_PACKAGE_WALLET_SERVICE,
            EC_STREAK_PACKAGE_VERSION,EC_STREAK_PACKAGE_MAJOR,EC_STREAK_PACKAGE_MINOR);
        if(!life||!life->stage||!life->pin||!life->observe||!core||!core->apply||!ledger||!ledger->apply)
            return EC_UNSUPPORTED;
        EcStreakPackageWalletRequest readWallet{sizeof(readWallet),EC_STREAK_PACKAGE_VERSION};
        readWallet.player=identity;readWallet.session_generation=generation;readWallet.original=source;
        readWallet.action=EC_STREAK_PACKAGE_READ;
        ElStreakPackageXpRequest q{sizeof(q),EC_STREAK_PACKAGE_VERSION};
        q.wallet.struct_size=sizeof(q.wallet);q.wallet.struct_version=EC_STREAK_PACKAGE_VERSION;
        if(const auto status=ledger->apply(ingress.bridge_nonce,&readWallet,&q.wallet);status!=EC_OK)return status;
        if(q.wallet.struct_size!=sizeof(q.wallet)||q.wallet.struct_version!=EC_STREAK_PACKAGE_VERSION||
           q.wallet.flags!=EC_STREAK_PACKAGE_ORIGINAL||q.wallet.reserved||
           !eternal::sdk::sameStreakMaterialOriginal(q.wallet.original,source)||!present(q.wallet.order_id)||!present(q.wallet.receipt_id)||
           same(q.wallet.order_id,q.wallet.receipt_id)||q.wallet.coin_minor!=ec_streak_package_coin(source.tier,source.origin_kind)||
           q.wallet.reputation!=ec_streak_package_reputation(source.tier)||q.wallet.coin_after<q.wallet.coin_minor||
           q.wallet.reputation_after<q.wallet.reputation||q.wallet.committed_at_unix_ms<source.earned_at_unix_ms||
           static_cast<std::uint64_t>(q.wallet.committed_at_unix_ms)>wall())return EC_CONFLICT;
        if(!scoped())return EC_REVOKED;
        q.action=issue?EL_STREAK_PACKAGE_XP_STAGE:EL_STREAK_PACKAGE_XP_READ;
        q.core_epoch=ingress.instance_epoch;q.session_generation=generation;
        const auto before=issue?native_player_xp::total(actor):std::optional<std::int64_t>{0};
        if(!before||(issue&&*before!=expectedBefore))return EC_NOT_READY;
        q.before_xp=*before;
        ElStreakPackageXpProgress progress{sizeof(progress),EC_STREAK_PACKAGE_VERSION};
        if(const auto status=life->stage(&q,&progress);status!=EC_OK)return status;
        const auto validStage=[](const ElStreakPackageXpStage& a) {
            return a.struct_size==sizeof(a)&&a.struct_version==EC_STREAK_PACKAGE_VERSION&&!a.reserved0&&!a.reserved1;
        };
        const auto sameStage=[&](const ElStreakPackageXpStage& a,const ElStreakPackageXpStage& b) {
            return validStage(a)&&validStage(b)&&
                same(a.attempt_id,b.attempt_id)&&a.core_epoch==b.core_epoch&&
                a.session_generation==b.session_generation&&a.before_xp==b.before_xp&&
                a.staged_at_unix_ms==b.staged_at_unix_ms;
        };
        freshStage=(progress.flags&EL_STREAK_PACKAGE_XP_CREATED)!=0;
        const bool verified=(progress.flags&EL_STREAK_PACKAGE_XP_VERIFIED)!=0;
        if(progress.struct_size!=sizeof(progress)||progress.struct_version!=EC_STREAK_PACKAGE_VERSION||
           progress.reserved||(progress.flags&~(EL_STREAK_PACKAGE_XP_CREATED|EL_STREAK_PACKAGE_XP_VERIFIED))||
           !validStage(progress.stage)||!present(progress.stage.attempt_id)||!progress.stage.core_epoch||
           !progress.stage.session_generation||progress.stage.before_xp<0||progress.stage.before_xp>1000000000-xp||
           progress.stage.staged_at_unix_ms<q.wallet.committed_at_unix_ms||
           static_cast<std::uint64_t>(progress.stage.staged_at_unix_ms)>wall()||
           (freshStage&&(!issue||verified||progress.stage.core_epoch!=ingress.instance_epoch||
                        progress.stage.session_generation!=generation||progress.stage.before_xp!=*before||
                        present(progress.permit_id)||progress.observed_at_unix_ms||progress.reviewed_at_unix_ms))||
           (verified&&(!present(progress.permit_id)||!progress.observed_at_unix_ms||
                       progress.reviewed_at_unix_ms<=progress.observed_at_unix_ms||
                       static_cast<std::uint64_t>(progress.reviewed_at_unix_ms)>wall())))
            return EC_STORAGE_FAILURE;
        out=progress;
        out.flags&=~EL_STREAK_PACKAGE_XP_VERIFIED; // The original Core lease must also survive and match.
        if(!scoped())return EC_PENDING;
        EcStreakPackageXpPermitRequest request{sizeof(request),EC_STREAK_PACKAGE_VERSION};
        request.action=freshStage?EC_STREAK_PACKAGE_XP_ADMIT:EC_STREAK_PACKAGE_XP_READ;
        request.player=identity;request.session_generation=generation;request.wallet=q.wallet;request.stage=progress.stage;
        EcStreakPackageXpPermit permission{sizeof(permission),EC_STREAK_PACKAGE_VERSION};
        const auto admissionStarted=std::chrono::steady_clock::now();
        if(core->apply(ingress.bridge_nonce,&request,&permission)!=EC_OK)return EC_PENDING;
        const auto withinLease=[&]() {
            const auto at=static_cast<std::int64_t>(wall());
            return at>=permission.issued_at_unix_ms&&at<permission.expires_at_unix_ms&&
                std::chrono::steady_clock::now()-admissionStarted<std::chrono::milliseconds(EC_STREAK_PACKAGE_XP_LEASE_MS);
        };
        const auto at=static_cast<std::int64_t>(wall());
        const auto& original=q.wallet.original;
        if(permission.struct_size!=sizeof(permission)||permission.struct_version!=EC_STREAK_PACKAGE_VERSION||permission.tier!=source.tier||
           permission.flags!=(freshStage?EC_STREAK_PACKAGE_XP_FRESH:EC_STREAK_PACKAGE_XP_ORIGINAL)||!present(permission.permit_id)||
           !sameStage(permission.stage,progress.stage)||!same(permission.player_id,player)||
           !same(permission.world_instance,source.world_instance)||!same(permission.origin_id,original.origin_id)||
           !same(permission.wallet_order,q.wallet.order_id)||!same(permission.wallet_receipt,q.wallet.receipt_id)||
           permission.calendar_month!=source.calendar_month||permission.xp!=xp||
           permission.issued_at_unix_ms<progress.stage.staged_at_unix_ms||permission.issued_at_unix_ms>at||
           permission.expires_at_unix_ms<=permission.issued_at_unix_ms||
           permission.expires_at_unix_ms-permission.issued_at_unix_ms!=EC_STREAK_PACKAGE_XP_LEASE_MS)return EC_PENDING;
        if(!freshStage) {
            if(!verified||!same(permission.permit_id,progress.permit_id)||
               progress.observed_at_unix_ms<permission.issued_at_unix_ms||
               progress.observed_at_unix_ms>=permission.expires_at_unix_ms)return EC_PENDING;
            out=progress;
            return EC_OK; // Only a read of independently confirmed delivery.
        }
        if(!scoped()||!withinLease()||native_player_xp::total(actor)!=before||life->pin(&q.wallet,&permission)!=EC_OK)return EC_PENDING;
        out.permit_id=permission.permit_id;
        if(!scoped()||!withinLease())return EC_PENDING;
        // This is the only native write site. A prior stage or permit can
        // never reach it, including after unknown results or a restart.
        const auto after=native_player_xp::applyExact(actor,level,progress.stage.before_xp,xp);
        if(after!=progress.stage.before_xp+xp||!scoped()||!withinLease()||
           life->observe(&q.wallet,&permission,after)!=EC_OK)return EC_PENDING;
        return EC_PENDING; // Online equality alone is not a saved delivery.
    } catch(...) {return freshStage?EC_PENDING:EC_STORAGE_FAILURE;}
}
namespace {
bool sameStreak15Original(const ElStreak15Original& a,const ElStreak15Original& b) {
    return a.struct_size==sizeof(a)&&b.struct_size==sizeof(b)&&a.struct_version==EC_STREAK15_VERSION&&
        b.struct_version==EC_STREAK15_VERSION&&a.origin_kind==b.origin_kind&&a.tier==EC_STREAK15_TIER&&b.tier==a.tier&&
        same(a.player_id,b.player_id)&&same(a.world_instance,b.world_instance)&&same(a.origin_id,b.origin_id)&&
        a.calendar_month==b.calendar_month&&a.trigger_day==b.trigger_day&&a.earned_at_unix_ms==b.earned_at_unix_ms&&
        a.coin_minor==b.coin_minor&&a.reputation==b.reputation&&a.xp==b.xp;
}
}
EcStatus streak15Lifecycle(eternal::host::Host& host,const fs::path& mod,Player& actor,const EcNativeIngressApi& ingress,
        const EcNativePlayerIdentity& identity,EcPlayerId player,std::uint64_t generation,std::int64_t month,
        Streak15Action action,EcId128 ticket,const Streak15Offer* expected,Streak15XpSessionProof alive,void* context,
        Streak15Progress& state) noexcept {
    state={};
    try {
        auto guard=host.guardTrustedDispatch();
        if(!guard||!alive||!context||!alive(context)||!generation||!ingress.instance_epoch||
           !present(player)||!present(ingress.bridge_nonce)||month<197001||month>999912||month%100<1||month%100>12)
            return EC_DENIED;
        auto& level=actor.getLevel();
        const auto playerSave=isolatedWorld(mod,level,LedgerScope::Streak15Player);
        if(!playerSave||!historicalXpPlayer(actor,identity,level))return EC_DENIED;
        const auto sameWorld=[&](LedgerScope scope) {
            const auto actual=isolatedWorld(mod,level,scope);
            return actual&&same(*actual,*playerSave);
        };
        const auto current=[&] {
            return alive(context)&&historicalXpPlayer(actor,identity,level)&&sameWorld(LedgerScope::Streak15Player)&&alive(context);
        };
        if(!sameWorld(LedgerScope::Streak15)||!current())return EC_DENIED;
        const auto* originalApi=service<ElStreak15OriginalApi>(host,EL_STREAK15_ORIGINAL_SERVICE,
            EC_STREAK15_VERSION,EC_STREAK15_MAJOR,EC_STREAK15_MINOR);
        const auto* life=service<ElStreak15LifecycleApi>(host,EL_STREAK15_CLOSE_SERVICE,
            EC_STREAK15_VERSION,EC_STREAK15_MAJOR,EC_STREAK15_MINOR);
        if(!originalApi||!originalApi->read||!life||!life->apply)return EC_UNSUPPORTED;
        const ElStreak15Query key{sizeof(key),EC_STREAK15_VERSION,player,*playerSave,month};
        ElStreak15LifecycleRequest q{sizeof(q),EC_STREAK15_VERSION};
        q.original={sizeof(q.original),EC_STREAK15_VERSION};
        if(const auto found=originalApi->read(&key,&q.original);found!=EC_OK)return found;
        const auto& original=q.original;
        const bool makeup=original.origin_kind==EL_STREAK15_MAKEUP;
        if(original.struct_size!=sizeof(original)||original.struct_version!=EC_STREAK15_VERSION||
           original.tier!=EC_STREAK15_TIER||(!makeup&&original.origin_kind!=EL_STREAK15_ORDINARY)||
           !same(original.player_id,player)||!same(original.world_instance,*playerSave)||!present(original.origin_id)||
           original.calendar_month!=month||original.trigger_day<0||original.earned_at_unix_ms<259200000||
           static_cast<std::uint64_t>(original.earned_at_unix_ms)>wall()||original.xp!=EC_STREAK15_XP||
           original.reputation!=EC_STREAK15_REPUTATION||original.coin_minor!=(makeup?0:EC_STREAK15_STANDARD_COIN))
            return EC_STORAGE_FAILURE;
        state.qualified=true;state.scope.original=original;
        const auto lifeCall=[&](ElStreak15LifecycleResult& out) {
            out={sizeof(out),EC_STREAK15_VERSION};
            if(!current())return static_cast<EcStatus>(EC_REVOKED);
            const auto code=life->apply(&q,&out);
            if(code!=EC_OK)return code;
            constexpr uint32_t allowed=EL_STREAK15_STARTED|EL_STREAK15_NEW_START|EL_STREAK15_CLOSED|EL_STREAK15_NEW_CLOSE;
            if(out.struct_size!=sizeof(out)||out.struct_version!=EC_STREAK15_VERSION||out.reserved||(out.flags&~allowed)||
               !same(out.player_id,player)||!same(out.world_instance,*playerSave)||!same(out.origin_id,original.origin_id)||
               out.calendar_month!=month||static_cast<bool>(out.flags&EL_STREAK15_STARTED)!=present(out.confirmation_ticket)||
               static_cast<bool>(out.flags&EL_STREAK15_CLOSED)!=present(out.completion_id)||
               static_cast<bool>(out.flags&EL_STREAK15_STARTED)!=(out.started_at_unix_ms!=0)||
               static_cast<bool>(out.flags&EL_STREAK15_CLOSED)!=(out.closed_at_unix_ms!=0)||
               ((out.flags&EL_STREAK15_NEW_START)&&(q.action!=EL_STREAK15_START||!(out.flags&EL_STREAK15_STARTED)))||
               ((out.flags&EL_STREAK15_NEW_CLOSE)&&(q.action!=EL_STREAK15_CLOSE||!(out.flags&EL_STREAK15_CLOSED))))
                return static_cast<EcStatus>(EC_STORAGE_FAILURE);
            return static_cast<EcStatus>(EC_OK);
        };
        ElStreak15LifecycleResult lifecycle{};
        if(const auto read=lifeCall(lifecycle);read!=EC_OK)return read;
        state.started=(lifecycle.flags&EL_STREAK15_STARTED)!=0;
        const bool existingClosure=(lifecycle.flags&EL_STREAK15_CLOSED)!=0;
        if(action==Streak15Action::Preflight||action==Streak15Action::Start) {
            if(state.started||existingClosure)return EC_CONFLICT;
            if(!sameWorld(LedgerScope::Streak15Xp)||!current())return EC_DENIED;
            const auto* ready=service<EcStreak15ReadyApi>(host,EC_STREAK15_READY_SERVICE,
                EC_STREAK15_VERSION,EC_STREAK15_MAJOR,EC_STREAK15_MINOR);
            const auto* xpCore=service<EcStreak15XpPermitApi>(host,EC_STREAK15_XP_PERMIT_SERVICE,
                EC_STREAK15_VERSION,EC_STREAK15_MAJOR,EC_STREAK15_MINOR);
            const auto* xpLife=service<ElStreak15XpApi>(host,EL_STREAK15_XP_SERVICE,
                EC_STREAK15_VERSION,EC_STREAK15_MAJOR,EC_STREAK15_MINOR);
            if(!ready||!ready->check||!xpCore||!xpCore->apply||!xpLife||!xpLife->stage||!xpLife->pin||!xpLife->observe)
                return EC_UNSUPPORTED;
            const auto before=native_player_xp::total(actor);
            // The isolated observer supports up through level 10000. Do not
            // start if the exact +500 could leave the observable native range.
            const auto nativeCeiling=Player::getXpNeededForLevelRange(0,10000);
            if(!before||*before<0||*before>999999500||nativeCeiling<=0||*before+EC_STREAK15_XP>=nativeCeiling)
                return EC_NOT_READY;
            if(action==Streak15Action::Start&&(!expected||!present(ticket)||
               !sameStreak15Original(expected->original,original)||expected->beforeXp!=*before))return EC_EXPIRED;
            EcStreak15ReadyRequest check{sizeof(check),EC_STREAK15_VERSION};
            check.player=identity;check.session_generation=generation;check.original=original;check.before_xp=*before;
            EcStreak15ReadyResult plan{sizeof(plan),EC_STREAK15_VERSION};
            if(const auto approved=ready->check(ingress.bridge_nonce,&check,&plan);approved!=EC_OK)return approved;
            if(plan.struct_size!=sizeof(plan)||plan.struct_version!=EC_STREAK15_VERSION||
               !sameStreak15Original(plan.original,original)||plan.before_xp!=*before||
               plan.checked_at_unix_ms<original.earned_at_unix_ms||
               static_cast<std::uint64_t>(plan.checked_at_unix_ms)>wall()||!current())return EC_REVOKED;
            state.scope.beforeXp=*before;state.ready=true;
            if(action==Streak15Action::Preflight)return EC_OK;
            if(!sameWorld(LedgerScope::Streak15Xp)||native_player_xp::total(actor)!=before)return EC_REVOKED;
            q.action=EL_STREAK15_START;q.confirmation_ticket=ticket;
            q.core_epoch=ingress.instance_epoch;q.session_generation=generation;q.before_xp=*before;
            // Once the request can reach storage the original may have been
            // burned, even if the response is unknown. Never try to resume it.
            state.started=true;
            if(lifeCall(lifecycle)!=EC_OK||!(lifecycle.flags&EL_STREAK15_NEW_START)||
               !same(lifecycle.confirmation_ticket,ticket)||lifecycle.started_at_unix_ms<plan.checked_at_unix_ms)
                return EC_PENDING;
            if(!current()||!sameWorld(LedgerScope::Streak15Xp)||native_player_xp::total(actor)!=before)return EC_PENDING;
            EcStreak15WalletResult submitted{};
            const auto paid=streak15Wallet(host,mod,level,ingress,identity,player,generation,month,true,submitted);
            if(paid!=EC_OK||submitted.flags!=EC_STREAK15_POSTED||!sameStreak15Original(submitted.original,original)||
               submitted.committed_at_unix_ms<lifecycle.started_at_unix_ms||!current())return EC_PENDING;
            if(streak15Wallet(host,mod,level,ingress,identity,player,generation,month,false,q.wallet)!=EC_OK||
               !same(q.wallet.order_id,submitted.order_id)||!same(q.wallet.receipt_id,submitted.receipt_id)||
               !sameStreak15Original(q.wallet.original,original))return EC_PENDING;
            state.wallet=true;
            if(!current()||!sameWorld(LedgerScope::Streak15Xp)||native_player_xp::total(actor)!=before)return EC_PENDING;
            (void)streak15Xp(host,mod,actor,ingress,identity,player,generation,month,true,alive,context,q.xp,*before);
            return EC_PENDING; // This call cannot manufacture independent saved XP proof.
        }
        if(!current())return EC_REVOKED;
        const auto wallet=streak15Wallet(host,mod,level,ingress,identity,player,generation,month,false,q.wallet);
        if(wallet!=EC_OK)return wallet==EC_NOT_FOUND?EC_PENDING:wallet;
        if(!sameStreak15Original(q.wallet.original,original)||q.wallet.flags!=EC_STREAK15_ORIGINAL)return EC_CONFLICT;
        state.wallet=true;
        if(!current()||!sameWorld(LedgerScope::Streak15Xp))return EC_PENDING;
        const auto xp=streak15Xp(host,mod,actor,ingress,identity,player,generation,month,false,alive,context,q.xp);
        if(xp!=EC_OK)return xp==EC_NOT_FOUND?EC_PENDING:xp;
        if(q.xp.flags!=EL_STREAK15_XP_VERIFIED)return EC_PENDING;
        state.xp=true;
        // Real proof services are re-read above on every Verify or Close,
        // including replay. This call links only the immutable terminal row.
        q.action=action==Streak15Action::Close?EL_STREAK15_CLOSE:EL_STREAK15_VERIFY;
        if(const auto proof=lifeCall(lifecycle);proof!=EC_OK)return proof;
        state.closed=(lifecycle.flags&EL_STREAK15_CLOSED)!=0;
        state.newClose=(lifecycle.flags&EL_STREAK15_NEW_CLOSE)!=0;
        state.canClose=!state.closed;
        state.completion=lifecycle.completion_id;
        return EC_OK;
    }catch(...){return state.started?EC_PENDING:EC_STORAGE_FAILURE;}
}
EcStatus historicalMakeupXp(eternal::host::Host& host,const fs::path& mod,Player& actor,
        const EcNativeIngressApi& ingress,const EcNativePlayerIdentity& identity,EcPlayerId player,
        std::uint64_t generation,std::int64_t missed,bool issue,ElHistoricalMakeupXpResult& out) noexcept {
    out={};
    try {
        auto dispatch=host.guardTrustedDispatch();
        if(!dispatch||!generation||!present(player)||!ingress.instance_epoch)return EC_DENIED;
        auto& level=actor.getLevel();
        if(!historicalXpPlayer(actor,identity,level))return EC_REVOKED;
        const auto world=isolatedWorld(mod,level,LedgerScope::MakeupXp);
        if(!world)return EC_DENIED;
        const auto* life=service<ElMakeupXpApi>(host,EL_MAKEUP_XP_SERVICE,
            EL_MAKEUP_XP_VERSION,EL_MAKEUP_XP_MAJOR,EL_MAKEUP_XP_MINOR);
        const auto* original=service<ElMakeupOriginalApi>(host,EL_MAKEUP_ORIGINAL_SERVICE,
            EL_MAKEUP_ORIGINAL_VERSION,EL_MAKEUP_ORIGINAL_MAJOR,EL_MAKEUP_ORIGINAL_MINOR);
        const auto* core=service<EcMakeupXpPermitApi>(host,EC_MAKEUP_XP_PERMIT_SERVICE,
            EC_MAKEUP_XP_PERMIT_VERSION,EC_MAKEUP_XP_PERMIT_MAJOR,EC_MAKEUP_XP_PERMIT_MINOR);
        if(!life||!life->lookup||!life->issue||!original||!original->read||!core||!core->apply)return EC_UNSUPPORTED;
        ElHistoricalMakeupXpRequest q{};
        q.struct_size=sizeof(q);q.struct_version=EL_MAKEUP_XP_VERSION;
        if(const auto draw=historicalMakeupDraw(host,mod,level,ingress,identity,player,generation,missed,false,q.draw);
           draw!=EC_OK)return draw;
        if(!same(q.draw.world_instance,*world))return EC_DENIED;
        EcMakeupXpPermitRequest request{};
        request.struct_size=sizeof(request);request.struct_version=EC_MAKEUP_XP_PERMIT_VERSION;
        request.player=identity;request.session_generation=generation;request.draw=q.draw;
        request.original={sizeof(request.original),EL_MAKEUP_ORIGINAL_VERSION};
        if(const auto status=original->read(player,*world,missed,&request.original);status!=EC_OK)return status;
        const auto latest=isolatedWorld(mod,level,LedgerScope::MakeupXp);
        if(!latest||!same(*latest,*world)||!historicalXpPlayer(actor,identity,level))return EC_DENIED;
        const auto before=issue?native_player_xp::total(actor):std::optional<std::int64_t>{0};
        if(!before)return EC_NOT_READY;
        q.action=issue?EL_MAKEUP_XP_STAGE:EL_MAKEUP_XP_READ;q.before_xp=*before;
        ElHistoricalMakeupXpResult staged{sizeof(staged),EL_MAKEUP_XP_VERSION};
        if(const auto status=life->lookup(&q,&staged);status!=EC_OK)return status;
        if(staged.struct_size!=sizeof(staged)||staged.struct_version!=EL_MAKEUP_XP_VERSION||
           staged.created>1||staged.verified>1||(!issue&&staged.created)||(staged.created&&staged.verified)||
           !present(staged.attempt_id)||staged.staged_at_unix_ms<q.draw.frozen_at_unix_ms||staged.xp!=q.draw.xp||
           (staged.created&&staged.before_xp!=*before)||(staged.verified&&(!staged.exact_live_at_unix_ms||
              staged.reviewed_at_unix_ms<=staged.exact_live_at_unix_ms)))
            return EC_STORAGE_FAILURE;
        out=staged;
        // No created stage means a read only; never re-admit after a failed/unknown call.
        request.action=staged.created?EC_MAKEUP_XP_PERMIT_ADMIT:EC_MAKEUP_XP_PERMIT_READ;
        request.attempt_id=staged.attempt_id;request.before_xp=staged.before_xp;
        request.staged_at_unix_ms=staged.staged_at_unix_ms;
        EcMakeupXpPermitResult permit{sizeof(permit),EC_MAKEUP_XP_PERMIT_VERSION};
        const auto status=core->apply(ingress.bridge_nonce,&request,&permit);
        const auto at=static_cast<int64_t>(wall());
        if(status!=EC_OK||permit.struct_size!=sizeof(permit)||permit.struct_version!=EC_MAKEUP_XP_PERMIT_VERSION||
           permit.flags!=(staged.created?EC_MAKEUP_XP_PERMIT_FRESH:EC_MAKEUP_XP_PERMIT_ORIGINAL)||permit.reserved||
           !present(permit.permit_id)||!same(permit.player_id,player)||!same(permit.world_instance,*world)||
           !same(permit.reservation_id,q.draw.reservation_id)||!same(permit.fee_receipt_id,q.draw.fee_receipt_id)||
           !same(permit.attempt_id,staged.attempt_id)||permit.missed_day!=missed||permit.xp!=q.draw.xp||
           permit.before_xp!=staged.before_xp||permit.staged_at_unix_ms!=staged.staged_at_unix_ms||
           permit.issued_at_unix_ms<staged.staged_at_unix_ms||permit.issued_at_unix_ms>at||
           permit.expires_at_unix_ms<=permit.issued_at_unix_ms||
           permit.expires_at_unix_ms-permit.issued_at_unix_ms!=15000) {
            out.verified=0;
            return EC_PENDING;
        }
        if(!staged.created)return staged.verified?EC_OK:EC_PENDING;
        if(at>=permit.expires_at_unix_ms)return EC_PENDING;
        HistoricalXpWork work{mod,actor,level,identity,*world,permit.expires_at_unix_ms};
        return life->issue(&q.draw,&permit,applyHistoricalXp,&work);
    }catch(...){return EC_STORAGE_FAILURE;}
}
EcStatus historicalMakeupPaid(eternal::host::Host& host,const fs::path& mod,Player& actor,
    const EcNativeIngressApi& ingress,const EcNativePlayerIdentity& identity,EcPlayerId player,
    std::uint64_t generation,std::int64_t missed,MakeupPaidAction action,EcId128 materialAttempt,
    EcCommercePrepareClaim prepare,EcCommerceApplyStack apply,void* inventory,
    MakeupSessionProof alive,void* lease,MakeupPaidProgress& output) noexcept {
    output={};
    try {
        auto dispatch=host.guardTrustedDispatch();
        if(!dispatch||!alive||!lease||!alive(lease)||!generation||!present(player)||missed<0)
            return EC_DENIED;
        auto& level=actor.getLevel();
        const auto world=isolatedWorld(mod,level,LedgerScope::MakeupReservation);
        if(!world||!historicalXpPlayer(actor,identity,level))return EC_DENIED;
        const auto* originals=service<ElMakeupOriginalApi>(host,EL_MAKEUP_ORIGINAL_SERVICE,
            EL_MAKEUP_ORIGINAL_VERSION,EL_MAKEUP_ORIGINAL_MAJOR,EL_MAKEUP_ORIGINAL_MINOR);
        const auto* starts=service<ElMakeupStartApi>(host,EL_MAKEUP_START_SERVICE,
            EL_MAKEUP_START_VERSION,EL_MAKEUP_START_MAJOR,EL_MAKEUP_START_MINOR);
        if(!originals||!originals->read||!starts||!starts->apply)return EC_UNSUPPORTED;
        ElHistoricalMakeupStartRequest request{};
        request.struct_size=sizeof(request);request.struct_version=EL_MAKEUP_START_VERSION;
        request.original={sizeof(request.original),EL_MAKEUP_ORIGINAL_VERSION};
        const auto original=originals->read(player,*world,missed,&request.original);
        if(original!=EC_OK)return original;
        const auto& o=request.original;
        if(o.struct_size!=sizeof(o)||o.struct_version!=EL_MAKEUP_ORIGINAL_VERSION||o.plan_version!=1||
           o.ordinary_conflict||!same(o.player_id,player)||!same(o.world_instance,*world)||
           !present(o.reservation_id)||o.missed_day!=missed)return EC_CONFLICT;
        ElHistoricalMakeupStartResult staged{sizeof(staged),EL_MAKEUP_START_VERSION};
        const auto exactStage=[&](bool allowFresh) {
            return staged.struct_size==sizeof(staged)&&staged.struct_version==EL_MAKEUP_START_VERSION&&
                !staged.reserved&&(!staged.flags||(allowFresh&&staged.flags==EL_MAKEUP_START_FRESH))&&
                same(staged.player_id,player)&&same(staged.world_instance,*world)&&
                same(staged.reservation_id,o.reservation_id)&&present(staged.start_id)&&staged.missed_day==missed&&
                staged.fee_minor==EC_MAKEUP_FEE_MINOR_UNITS&&staged.staged_at_unix_ms>=o.reserved_at_unix_ms&&
                staged.charged_day==cycle(static_cast<uint64_t>(staged.staged_at_unix_ms))&&
                staged.charged_day>missed&&staged.charged_day-missed<=7;
        };
        const auto stage=starts->apply(&request,&staged);
        if(stage!=EC_OK&&stage!=EC_NOT_FOUND&&stage!=EC_PENDING)return stage;
        output.startPinned=stage==EC_OK||stage==EC_PENDING;
        if(stage==EC_OK&&!exactStage(false))return EC_STORAGE_FAILURE;
        EcMakeupFeeResult fee{};
        auto paid=fundHistoricalMakeup(host,mod,level,ingress,identity,player,generation,missed,false,fee);
        if(paid!=EC_OK&&paid!=EC_NOT_FOUND)return paid;
        if(paid==EC_OK) {
            if(stage==EC_OK&&(fee.charged_day!=staged.charged_day||
               fee.committed_at_unix_ms<staged.staged_at_unix_ms))return EC_CONFLICT;
            output.fee=true;
            // A repeated START/quote returns the old original, without touching any reward.
            if(action!=MakeupPaidAction::Continue)return EC_OK;
        } else {
            if(output.startPinned)return EC_PENDING; // No fee retry across ambiguity or an independent restore.
            if(action==MakeupPaidAction::Continue)return EC_NOT_FOUND;
        }
        const auto bound=[&] {
            if(!alive(lease)||!historicalXpPlayer(actor,identity,level))return false;
            const auto f=isolatedWorld(mod,level,LedgerScope::MakeupReservation);
            const auto m=isolatedWorld(mod,level,LedgerScope::MakeupMaterial);
            const auto x=isolatedWorld(mod,level,LedgerScope::MakeupXp);
            return f&&m&&x&&same(*f,*world)&&same(*m,*world)&&same(*x,*world);
        };
        if(!prepare||!apply||!inventory||(action!=MakeupPaidAction::Check&&!present(materialAttempt))||!bound())
            return EC_DENIED;
        const auto* parcels=service<EcMakeupMaterialApi>(host,EC_MAKEUP_MATERIAL_SERVICE,EC_MAKEUP_MATERIAL_VERSION,
            EC_MAKEUP_MATERIAL_MAJOR,EC_MAKEUP_MATERIAL_MINOR);
        const auto* link=service<ElMakeupMaterialLinkApi>(host,EL_MAKEUP_MATERIAL_LINK_SERVICE,EC_MAKEUP_MATERIAL_VERSION,
            EC_MAKEUP_MATERIAL_MAJOR,EC_MAKEUP_MATERIAL_MINOR);
        const auto* xp=service<ElMakeupXpApi>(host,EL_MAKEUP_XP_SERVICE,EL_MAKEUP_XP_VERSION,EL_MAKEUP_XP_MAJOR,EL_MAKEUP_XP_MINOR);
        const auto* permit=service<EcMakeupXpPermitApi>(host,EC_MAKEUP_XP_PERMIT_SERVICE,EC_MAKEUP_XP_PERMIT_VERSION,
            EC_MAKEUP_XP_PERMIT_MAJOR,EC_MAKEUP_XP_PERMIT_MINOR);
        const auto* draw=service<ElMakeupDrawApi>(host,EL_MAKEUP_DRAW_SERVICE,EL_MAKEUP_DRAW_VERSION,
            EL_MAKEUP_DRAW_MAJOR,EL_MAKEUP_DRAW_MINOR);
        const auto* wallet=service<EcMakeupWalletApi>(host,EC_MAKEUP_WALLET_SERVICE,EC_MAKEUP_WALLET_VERSION,
            EC_MAKEUP_WALLET_MAJOR,EC_MAKEUP_WALLET_MINOR);
        const auto* close=service<ElMakeupCloseApi>(host,EL_MAKEUP_CLOSE_SERVICE,EL_MAKEUP_CLOSE_VERSION,
            EL_MAKEUP_CLOSE_MAJOR,EL_MAKEUP_CLOSE_MINOR);
        if(!parcels||!parcels->reserve||!parcels->pickup||!parcels->read_saved||!link||!link->apply||!xp||!xp->lookup||
           !xp->issue||!permit||!permit->apply||!draw||!draw->apply||!wallet||!wallet->apply||!close||!close->apply)
            return EC_UNSUPPORTED;
        if(paid==EC_NOT_FOUND) {
            const auto* pool=service<EcMakeupMaterialPreflightApi>(host,EC_MAKEUP_MATERIAL_PREFLIGHT_SERVICE,
                EC_MAKEUP_MATERIAL_PREFLIGHT_VERSION,EC_MAKEUP_MATERIAL_PREFLIGHT_MAJOR,EC_MAKEUP_MATERIAL_PREFLIGHT_MINOR);
            if(!pool||!pool->read)return EC_UNSUPPORTED;
            EcMakeupMaterialPreflightResult preflight{sizeof(preflight),EC_MAKEUP_MATERIAL_PREFLIGHT_VERSION};
            if(const auto status=pool->read(&o,&preflight);status!=EC_OK)return status;
            const auto total=native_player_xp::total(actor);
            if(!total||*total<0||*total>Player::getXpNeededForLevelRange(0,10000)-eternal::sdk::checkinV1XpMax)
                return EC_NOT_READY;
            using namespace eternal::sdk;
            if(preflight.struct_size!=sizeof(preflight)||preflight.struct_version!=EC_MAKEUP_MATERIAL_PREFLIGHT_VERSION||
               preflight.reserved||preflight.variants!=EC_MAKEUP_MATERIAL_PREFLIGHT_ALL||
               !same(preflight.approval.world_instance,*world)||preflight.approval.review_id!=o.original_approval.review_id)
                return EC_CONFLICT;
            // This callback is the same engine-only preparation used by the
            // real parcel. Reinitialize and encode every possible quantity in
            // one actual empty slot, without sending or inserting any item.
            const auto v=[](std::string_view s){return EcUtf8View{s.data(),static_cast<uint32_t>(s.size()),0};};
            std::optional<uint32_t> slot;
            for(uint32_t code=1;code<=checkinMaterials.size();++code) {
                const auto& spec=checkinMaterials[code-1];
                for(auto count=spec.minimum;count<=spec.maximum;++count) {
                    const auto instruction=makeupMaterialInstruction(code,count);
                    EcCommerceClaimPlan plan{sizeof(plan)};
                    if(instruction.empty()||!alive(lease)||
                       prepare(inventory,v(spec.stackItem()),v(instruction),&plan)!=EC_COMMERCE_INVENTORY_APPLIED||
                       plan.struct_size!=sizeof(plan)||plan.slot>35||plan.reserved||
                       !plan.expected_after.data||!plan.expected_after.length||plan.expected_after.reserved||
                       plan.expected_after.length>EC_COMMERCE_INVENTORY_MAX_NBT||(slot&&plan.slot!=*slot))
                        return EC_NOT_READY;
                    slot=plan.slot;
                }
            }
            if(!slot||!bound())return EC_NOT_READY;
            auto status=fundHistoricalMakeup(host,mod,level,ingress,identity,player,generation,missed,false,
                request.readiness,nullptr,true);
            if(status!=EC_OK)return status;
            if(request.readiness.flags==EC_MAKEUP_FEE_ORIGINAL) {
                output.fee=true;return EC_OK;
            }
            if(request.readiness.flags!=EC_MAKEUP_FEE_READY||
               request.readiness.charged_day!=preflight.approval.execution_day||!bound())return EC_CONFLICT;
            output.ready=true;
            if(action==MakeupPaidAction::Check)return EC_OK;
            request.action=EL_MAKEUP_START_STAGE;
            status=starts->apply(&request,&staged);
            output.startPinned=true;
            if(status!=EC_OK||!exactStage(true)||staged.flags!=EL_MAKEUP_START_FRESH||!bound())return EC_PENDING;
            EcMakeupFeeResult submitted{};
            // This is the only path issuing a fee. Do not use its mutation
            // result as a reward proof; take the exact Core read afterward.
            (void)fundHistoricalMakeup(host,mod,level,ingress,identity,player,generation,missed,true,submitted,&staged);
            if(!bound())return EC_PENDING;
            paid=fundHistoricalMakeup(host,mod,level,ingress,identity,player,generation,missed,false,fee);
            if(paid!=EC_OK||fee.charged_day!=staged.charged_day||fee.committed_at_unix_ms<staged.staged_at_unix_ms)
                return EC_PENDING;
            output.fee=true;
        }
        if(fee.flags!=EC_MAKEUP_FEE_ORIGINAL||!bound())return EC_PENDING;
        ElHistoricalMakeupDrawResult immutable{};
        if(historicalMakeupDraw(host,mod,level,ingress,identity,player,generation,missed,true,immutable)!=EC_OK||
           !same(immutable.fee_receipt_id,fee.receipt_id)||!bound())return EC_PENDING;
        EcMakeupWalletResult actualWallet{};
        if(historicalMakeupWallet(host,mod,level,ingress,identity,player,generation,missed,true,actualWallet)!=EC_OK||
           !same(actualWallet.fee_receipt_id,fee.receipt_id)||!bound())return EC_PENDING;
        output.wallet=true;
        EcMakeupMaterialProof material{};
        output.material=historicalMakeupMaterial(host,mod,level,ingress,identity,player,generation,missed,true,
            materialAttempt,prepare,apply,inventory,material)==EC_OK;
        if(!bound())return EC_PENDING;
        ElHistoricalMakeupXpResult native{};
        output.xp=historicalMakeupXp(host,mod,actor,ingress,identity,player,generation,missed,true,native)==EC_OK&&native.verified;
        return output.material&&output.xp?EC_OK:EC_PENDING;
    }catch(...){return EC_STORAGE_FAILURE;}
}
EcStatus historicalMakeupClose(eternal::host::Host& host,const fs::path& mod,Player& actor,
        const EcNativeIngressApi& ingress,const EcNativePlayerIdentity& identity,EcPlayerId player,
        std::uint64_t generation,std::int64_t missed,bool close,MakeupSessionProof lease,void* context,
        MakeupCloseProgress& state) noexcept {
    state={};
    try{
        auto dispatch=host.guardTrustedDispatch();
        if(!dispatch||!lease||!context||!lease(context)||!present(player)||!generation||missed<0)return EC_DENIED;
        auto& level=actor.getLevel();
        const auto world=isolatedWorld(mod,level,LedgerScope::MakeupReservation);
        if(!world)return EC_DENIED;
        // Recheck the real engine connection and the exact actual isolated
        // storage for every proof and again before marking the original day.
        const auto current=[&] {
            if(!lease(context)||&actor.getLevel()!=&level)return false;
            const auto actual=isolatedWorld(mod,level,LedgerScope::MakeupReservation);
            return actual&&same(*actual,*world)&&lease(context);
        };
        const auto* originalApi=service<ElMakeupOriginalApi>(host,EL_MAKEUP_ORIGINAL_SERVICE,
            EL_MAKEUP_ORIGINAL_VERSION,EL_MAKEUP_ORIGINAL_MAJOR,EL_MAKEUP_ORIGINAL_MINOR);
        if(!originalApi||!originalApi->read)return EC_UNSUPPORTED;
        ElHistoricalMakeupOriginal original{sizeof(original),EL_MAKEUP_ORIGINAL_VERSION};
        if(!current())return EC_REVOKED;
        auto status=originalApi->read(player,*world,missed,&original);
        if(status!=EC_OK)return status;
        if(original.struct_size!=sizeof(original)||original.struct_version!=EL_MAKEUP_ORIGINAL_VERSION||
           !same(original.player_id,player)||!same(original.world_instance,*world)||!present(original.reservation_id)||
           original.missed_day!=missed||original.plan_version!=1||original.ordinary_conflict>1||
           original.reserved_at_unix_ms<=0)return EC_STORAGE_FAILURE;
        state.reserved=true;
        if(!current())return EC_REVOKED;
        EcMakeupFeeResult fee{};
        status=fundHistoricalMakeup(host,mod,level,ingress,identity,player,generation,missed,false,fee);
        if(status!=EC_OK)return status==EC_NOT_FOUND?EC_PENDING:status;
        if(!same(fee.reservation_id,original.reservation_id)||!same(fee.player_id,player)||
           !same(fee.world_instance,*world)||!present(fee.order_id)||!present(fee.receipt_id)||fee.missed_day!=missed||
           fee.flags!=EC_MAKEUP_FEE_ORIGINAL||fee.fee_minor!=EC_MAKEUP_FEE_MINOR_UNITS||
           fee.committed_at_unix_ms<original.reserved_at_unix_ms)return EC_STORAGE_FAILURE;
        state.paid=true;
        ElHistoricalMakeupCloseRequest request{};
        request.struct_size=sizeof(request);request.struct_version=EL_MAKEUP_CLOSE_VERSION;
        request.action=EL_MAKEUP_CLOSE_READ;
        if(!current())return EC_REVOKED;
        status=historicalMakeupDraw(host,mod,level,ingress,identity,player,generation,missed,false,request.draw);
        if(status!=EC_OK)return status==EC_NOT_FOUND?EC_PENDING:status;
        const auto& draw=request.draw;
        if(!same(draw.player_id,player)||!same(draw.world_instance,*world)||
           !same(draw.reservation_id,original.reservation_id)||!same(draw.fee_receipt_id,fee.receipt_id)||
           !same(draw.fee_order_id,fee.order_id)||draw.flags||draw.plan_version!=original.plan_version||
           draw.missed_day!=missed||draw.charged_day!=fee.charged_day||
           draw.fee_committed_at_unix_ms!=fee.committed_at_unix_ms||
           draw.frozen_at_unix_ms<fee.committed_at_unix_ms)return EC_STORAGE_FAILURE;
        state.frozen=true;
        const auto partial=[](EcStatus result){return result==EC_NOT_FOUND||result==EC_PENDING||result==EC_UNSUPPORTED;};
        if(!current())return EC_REVOKED;
        auto leg=historicalMakeupWallet(host,mod,level,ingress,identity,player,generation,missed,false,request.wallet);
        if(leg==EC_OK){
            const auto& proof=request.wallet;
            if(proof.flags!=EC_MAKEUP_WALLET_ORIGINAL||!same(proof.player_id,player)||!same(proof.world_instance,*world)||
               !same(proof.reservation_id,original.reservation_id)||!same(proof.fee_receipt_id,fee.receipt_id)||
               !same(proof.fee_order_id,fee.order_id)||proof.missed_day!=missed||proof.charged_day!=fee.charged_day||
               proof.fee_committed_at_unix_ms!=fee.committed_at_unix_ms||!present(proof.order_id)||!present(proof.receipt_id)||
               proof.coin_minor!=draw.base_coin_minor+draw.extra_coin_minor||proof.reputation!=draw.reputation)
                return EC_STORAGE_FAILURE;
            state.wallet=true;
        }else if(!partial(leg))return leg;
        if(!current())return EC_REVOKED;
        leg=historicalMakeupXp(host,mod,actor,ingress,identity,player,generation,missed,false,request.xp);
        if(leg==EC_OK) {
            const auto& proof=request.xp;
            if(proof.struct_size!=sizeof(proof)||proof.struct_version!=EL_MAKEUP_XP_VERSION||proof.created||
               proof.verified!=1||!present(proof.attempt_id)||proof.xp!=draw.xp||proof.before_xp<0||
               proof.staged_at_unix_ms<draw.frozen_at_unix_ms||proof.exact_live_at_unix_ms<proof.staged_at_unix_ms||
               proof.reviewed_at_unix_ms<=proof.exact_live_at_unix_ms||
               static_cast<std::uint64_t>(proof.reviewed_at_unix_ms)>wall())return EC_STORAGE_FAILURE;
            state.xp=true;
        }else if(!partial(leg))return leg;
        if(!current())return EC_REVOKED;
        leg=historicalMakeupMaterial(host,mod,level,ingress,identity,player,generation,missed,
                                     false,{},nullptr,nullptr,nullptr,request.material);
        if(leg==EC_OK) {
            const auto& proof=request.material;
            const auto hex=[](const char (&hash)[64]){
                const std::string_view value(hash,64);
                return value.find_first_not_of("0123456789abcdef")==value.npos&&value.find_first_not_of('0')!=value.npos;
            };
            const auto absent=[](const char (&hash)[64]){
                return std::all_of(std::begin(hash),std::end(hash),[](char c){return c==0;});
            };
            if(proof.struct_size!=sizeof(proof)||proof.struct_version!=EC_MAKEUP_MATERIAL_VERSION||
               !hex(proof.proof_digest))return EC_STORAGE_FAILURE;
            if(proof.flags==EC_MAKEUP_MATERIAL_EMPTY) {
                if(draw.item_count||draw.item_key[0]||proof.slot||proof.original_id||proof.attempt||proof.reviewed_at_ms||
                   present(proof.admission_id)||!absent(proof.before_hash)||!absent(proof.after_hash))return EC_STORAGE_FAILURE;
                state.empty=true;
            }else if(proof.flags==EC_MAKEUP_MATERIAL_SAVED) {
                if(!draw.item_count||!draw.item_key[0]||proof.slot>=36||proof.original_id<=0||proof.attempt!=1||
                   !present(proof.admission_id)||proof.reviewed_at_ms<draw.frozen_at_unix_ms||
                   static_cast<std::uint64_t>(proof.reviewed_at_ms)>wall()||!hex(proof.before_hash)||!hex(proof.after_hash)||
                   std::equal(std::begin(proof.before_hash),std::end(proof.before_hash),std::begin(proof.after_hash)))
                    return EC_STORAGE_FAILURE;
            }else return EC_STORAGE_FAILURE;
            state.material=true;
        }else if(!partial(leg))return leg;
        if(!state.wallet||!state.xp||!state.material)return EC_PENDING;
        const auto* life=service<ElMakeupCloseApi>(host,EL_MAKEUP_CLOSE_SERVICE,
            EL_MAKEUP_CLOSE_VERSION,EL_MAKEUP_CLOSE_MAJOR,EL_MAKEUP_CLOSE_MINOR);
        if(!life||!life->apply)return EC_UNSUPPORTED;
        if(!current())return EC_REVOKED;
        ElHistoricalMakeupCloseResult reply{sizeof(reply),EL_MAKEUP_CLOSE_VERSION};
        status=life->apply(&request,&reply);
        if(status!=EC_OK)return status;
        const auto checked=[&](bool applied) {
            if(reply.struct_size!=sizeof(reply)||reply.struct_version!=EL_MAKEUP_CLOSE_VERSION||
               reply.found>1||reply.created>1||(!applied&&reply.created)||(!reply.found&&reply.created))return false;
            if(!reply.found)return !applied&&reply.closed_at_unix_ms==0;
            const auto lastEvidence=std::max({fee.committed_at_unix_ms,request.wallet.committed_at_unix_ms,
                request.xp.reviewed_at_unix_ms,request.material.reviewed_at_ms});
            return reply.missed_day==missed&&same(reply.reservation_id,original.reservation_id)&&
                reply.closed_at_unix_ms>=lastEvidence&&static_cast<std::uint64_t>(reply.closed_at_unix_ms)<=wall();
        };
        if(!checked(false))return EC_STORAGE_FAILURE;
        state.closed=reply.found!=0;
        state.ready=true;
        if(state.closed||!close)return EC_OK;
        if(!current())return EC_REVOKED;
        request.action=EL_MAKEUP_CLOSE_APPLY;
        reply={sizeof(reply),EL_MAKEUP_CLOSE_VERSION};
        status=life->apply(&request,&reply);
        if(status!=EC_OK)return status;
        if(!checked(true))return EC_STORAGE_FAILURE;
        state.closed=true;
        state.created=reply.created!=0;
        return EC_OK;
    }catch(...){return EC_STORAGE_FAILURE;}
}
EcStatus finalizeCheckin(eternal::host::Host& host,const fs::path& mod,Level& level,const EcNativeIngressApi& ingress,
                         const EcNativePlayerIdentity& identity,EcPlayerId player,std::uint64_t generation,
                         std::string_view receipt,std::int64_t& day,std::optional<std::int64_t> expectedDay) noexcept {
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
        switch(apply(host,mod,level,ingress,identity,player,generation,"recover "+std::string(receipt),expectedDay)){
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
           !present(plan.core_receipt)||plan.day<0||(expectedDay&&plan.day!=*expectedDay)||plan.core_committed_at<=0||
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
            static_cast<uint32_t>(confirm?EL_STARTER_SILVER_INSPECT:EL_STARTER_SILVER_FIND_BOUND),0};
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
              std::string_view arguments,std::optional<std::int64_t> expectedDay) noexcept {
    try {
        const bool confirm=arguments.starts_with("confirm ");
        const bool recover=arguments.starts_with("recover ");
        if(expectedDay&&(!recover||*expectedDay<=0))return Outcome::Invalid;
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

        // A form selects an original date, never a new payout or another day on that account.
        if(expectedDay&&plan.service_day!=*expectedDay)return Outcome::NoMatch;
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
#include "StreakBundleFlow.inc"

}
