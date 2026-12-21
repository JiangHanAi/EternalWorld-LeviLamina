#include "EternalSDK/Life/streak_material_policy.hpp"
#include "EternalSDK/Commerce/acquisition_wire.hpp"
#include "EternalSDK/Life/makeup_draw_v1.hpp"
#include "Runtime.hpp"
#include "EternalSDK/Presentation/fenghua.hpp"
#include "EternalSDK/Life/paid_titles.hpp"
#include "EternalSDK/Life/streak_material_policy.hpp"
#include "../domain/Core.hpp"
#include "../domain/Sha256.hpp"
#include <nlohmann/json.hpp>
#include <Windows.h>
#include <bcrypt.h>
#include <algorithm>
#include <array>
#include <bit>
#include <charconv>
#include <chrono>
#include <cstring>
#include <fstream>
#include <iterator>
#include <limits>
#include <map>
#include <sstream>
#include <thread>
#include <vector>
#pragma comment(lib,"bcrypt.lib")

namespace eternal::core::runtime {
namespace {
using Json=nlohmann::json;
template<class T> T dto(){T value{};value.struct_size=sizeof(T);value.struct_version=1;return value;}
template<class T> bool valid(const T* value){return value&&value->struct_size==sizeof(T)&&value->struct_version==1;}
bool equal(EcId128 a,EcId128 b){return a.low==b.low&&a.high==b.high;}
bool zero(EcId128 a){return !a.low&&!a.high;}
bool zero(EcUuid a){for(auto b:a.bytes)if(b)return false;return true;}
bool equal(EcUuid a,EcUuid b){return !std::memcmp(a.bytes,b.bytes,16);}
std::uint64_t wall(){return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count());}
std::uint64_t steady(){return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());}
EcId128 randomId(){EcId128 value{};if(BCryptGenRandom(nullptr,reinterpret_cast<PUCHAR>(&value),sizeof(value),BCRYPT_USE_SYSTEM_PREFERRED_RNG)<0||zero(value))throw std::runtime_error("Secure random source unavailable");return value;}
std::string hex64(std::uint64_t value){std::array<char,16> out{};out.fill('0');std::array<char,16> raw{};auto end=std::to_chars(raw.data(),raw.data()+raw.size(),value,16).ptr;std::copy(raw.data(),end,out.end()-(end-raw.data()));return {out.data(),out.size()};}
std::string id(EcId128 value){return hex64(value.high)+hex64(value.low);}
EcId128 parseId(std::string_view value){EcId128 out{};if(value.size()!=32)return out;auto a=std::from_chars(value.data(),value.data()+16,out.high,16);auto b=std::from_chars(value.data()+16,value.data()+32,out.low,16);if(a.ec!=std::errc{}||a.ptr!=value.data()+16||b.ec!=std::errc{}||b.ptr!=value.data()+32)return {};return out;}
EcId128 keyId(std::string_view key){return parseId(detail::sha256(key).substr(0,32));}
std::string uuid(EcUuid value){constexpr char chars[]="0123456789abcdef";std::string out;for(unsigned i=0;i<16;++i){if(i==4||i==6||i==8||i==10)out+='-';out+=chars[value.bytes[i]>>4];out+=chars[value.bytes[i]&15];}return out;}
EcUuid uuid(std::string_view value){EcUuid out{};std::string flat;for(char c:value)if(c!='-')flat+=c;if(flat.size()!=32)return out;for(unsigned i=0;i<16;++i){unsigned byte=0;auto result=std::from_chars(flat.data()+i*2,flat.data()+i*2+2,byte,16);if(result.ec!=std::errc{}||result.ptr!=flat.data()+i*2+2)return {};out.bytes[i]=static_cast<uint8_t>(byte);}return out;}
EcId128 playerId(std::string_view value){return value.starts_with("player_")?parseId(value.substr(7)):EcId128{};}
std::string playerKey(EcId128 value){return "player_"+id(value);}
bool textValid(std::string_view value,std::size_t limit,bool empty=false){
    if(value.size()>limit||(!empty&&value.empty()))return false;
    for(std::size_t i=0;i<value.size();){auto byte=static_cast<unsigned char>(value[i++]);if(byte<32||byte==127)return false;if(byte<128)continue;
        unsigned count=0;std::uint32_t scalar=0,min=0;
        if(byte>=0xc2&&byte<=0xdf){count=1;scalar=byte&31;min=128;}else if(byte>=0xe0&&byte<=0xef){count=2;scalar=byte&15;min=2048;}else if(byte>=0xf0&&byte<=0xf4){count=3;scalar=byte&7;min=65536;}else return false;
        if(i+count>value.size())return false;while(count--){auto next=static_cast<unsigned char>(value[i++]);if((next&0xc0)!=0x80)return false;scalar=(scalar<<6)|(next&63);}
        if(scalar<min||scalar>0x10ffff||(scalar>=0x80&&scalar<=0x9f)||(scalar>=0xd800&&scalar<=0xdfff))return false;
    }return true;
}
std::optional<std::string> text(EcUtf8View value,std::size_t maximum,bool empty=false){if(value.reserved||value.length>maximum||(!value.data&&value.length))return {};std::string out(value.data?value.data:"",value.length);if(!textValid(out,maximum,empty))return {};return out;}
EcStatus buffer(EcUtf8Buffer* out,std::string_view value){if(!out||(!out->data&&out->capacity))return EC_INVALID_ARGUMENT;out->required=static_cast<uint32_t>(value.size()+1);if(!out->data||out->capacity<out->required)return EC_BUFFER_TOO_SMALL;std::memcpy(out->data,value.data(),value.size());out->data[value.size()]=0;return EC_OK;}
EcStatus status(Status value){switch(value){case Status::Ok:return EC_OK;case Status::Busy:return EC_PENDING;case Status::Invalid:return EC_INVALID_ARGUMENT;case Status::Overflow:return EC_LIMIT_EXCEEDED;case Status::PermissionDenied:return EC_DENIED;case Status::Conflict:return EC_CONFLICT;case Status::NotFound:return EC_NOT_FOUND;case Status::InsufficientFunds:return EC_INSUFFICIENT_COIN;default:return EC_STORAGE_FAILURE;}}
Status denialStatus(EcStatus value){if(value==EC_CONFLICT)return Status::Conflict;if(value==EC_NOT_FOUND)return Status::NotFound;if(value==EC_STORAGE_FAILURE)return Status::StorageError;if(value==EC_INVALID_ARGUMENT||value==EC_ABI_MISMATCH||value==EC_INVALID_UTF8)return Status::Invalid;return Status::PermissionDenied;}
Asset asset(std::uint32_t value){return value==EC_P2_ASSET_REPUTATION?Asset::Reputation:Asset::Coin;}
std::uint64_t permissionBit(std::uint32_t operation){return operation>=1&&operation<=11?UINT64_C(1)<<(operation-1):0;}
std::uint64_t moduleCap(std::uint32_t operation,std::uint32_t which){if(operation==EC_P2_OP_IDENTITY_READ||operation==EC_P2_OP_ROLE_READ)return EC_MODULE_CAP_PLAYER_READ;if(operation==EC_P2_OP_PERMISSION_CHECK||operation==EC_P2_OP_ROLE_GRANT||operation==EC_P2_OP_ROLE_REVOKE)return EC_MODULE_CAP_PERMISSION_CHECK;if(operation==EC_P2_OP_OUTBOX_READ)return EC_MODULE_CAP_EVENTS;if(operation==EC_P2_OP_RECEIPT_READ)return EC_MODULE_CAP_AUDIT;return which==EC_P2_ASSET_REPUTATION?EC_MODULE_CAP_REPUTATION:EC_MODULE_CAP_MONEY;}
Permission permission(std::uint32_t operation,std::uint32_t which){switch(operation){case EC_P2_OP_IDENTITY_READ:return Permission::IdentityRead;case EC_P2_OP_RECEIPT_READ:case EC_P2_OP_OUTBOX_READ:case EC_P2_OP_ROLE_READ:case EC_P2_OP_PERMISSION_CHECK:return Permission::PermissionRead;case EC_P2_OP_ROLE_GRANT:case EC_P2_OP_ROLE_REVOKE:return Permission::RoleManage;case EC_P2_OP_ASSET_READ:return which==EC_P2_ASSET_REPUTATION?Permission::ReputationRead:Permission::MoneyRead;case EC_P2_OP_TRANSFER:return Permission::MoneyTransfer;default:return which==EC_P2_ASSET_REPUTATION?Permission::ReputationAdjust:Permission::MoneyAdjust;}}
std::optional<Role> role(std::string_view value){constexpr std::array<std::string_view,13> names{"Build","Economy","Law","Content","Resources","Operations","Owner","Administrator","ContentManager","EconomyManager","Builder","Moderator","Player"};for(std::size_t i=0;i<names.size();++i)if(names[i]==value)return static_cast<Role>(i);return {};}
std::string operationName(std::uint32_t op){switch(op){case EC_P2_OP_ASSET_ADD:return "asset.add";case EC_P2_OP_ASSET_DEDUCT:return "asset.deduct";case EC_P2_OP_TRANSFER:return "money.transfer";case EC_P2_OP_ROLE_GRANT:return "role.grant";case EC_P2_OP_ROLE_REVOKE:return "role.revoke";default:return "core.query";}}
}

struct Runtime::Impl {
    template<class T> static bool validWithholding(const T& request) {
        const auto tax = request.reserved[0];
        if (!tax) return request.reserved[1] == 0;
        return request.reserved[1] == EC_P2_TRANSFER_WITHHOLD_V1 &&
               request.operation == EC_P2_OP_TRANSFER && request.asset == EC_P2_ASSET_MONEY &&
               request.minor_units > 0 && tax < static_cast<uint64_t>(request.minor_units);
    }
    struct Session{Actor actor;std::uint64_t generation;bool online;};
    struct Binding{EternalCorePhase2Api table{};std::string module;std::uint64_t caps{},permissions{},generation{},period{60000},window{},issuedAt{};std::int64_t moneyLimit{},repLimit{},moneyBudget{},repBudget{},moneySpent{},repSpent{};bool active{true};};
    struct Capability{EcCapability token;std::string binding,actorUuid,target,recipient;std::uint64_t identityRevision{},roleRevision{},session{},issuedAt{},expires{};std::uint32_t operation{},asset{};std::int64_t amount{};std::uint64_t roleMask{},expectedRevision{};bool developmentOnly{};std::uint64_t taxMinor{};};
    struct Route{std::string binding,name;std::uint64_t operations{};EcPhase2CommandCallback callback{};void* user{};unsigned active{};};
    struct Invocation{std::string binding,actorUuid;std::uint64_t identityRevision{},roleRevision{},session{},generation{},issuedAt{},expires{},operations{};bool developmentOnly{};std::string requestId,route,arguments;};
    struct Consumer{EcConsumerHandle handle;std::string binding,localKey,persistentName;};
    struct Delivery{EcDeliveryToken token;std::string consumer;std::uint64_t event{},expires{};bool acknowledged{};};
    struct Pending{EcPhase2MutationRequest request{};std::string reason;std::string actorUuid;std::uint64_t expires{};std::optional<Actor> attributedActor;std::string module;std::uint64_t roleRevision{},accountRevision{};};
    struct Cached{std::string fingerprint,content;EcNativeReply reply{};std::uint64_t expires{};std::string bucket;std::uint64_t session{},roleRevision{};};
    static inline Impl* current{};
    std::filesystem::path configDirectory,dataDirectory;
    TestClock clock;std::string failure;std::unique_ptr<Core> core;
    bool loaded{},enabled{},devValidation{},validatedAssets{},validationTransferIncidents{};
    std::uint32_t validationTransferHoldMs{};
    bool validationRapidCoinGain{};
    bool validationGiftFundingHold{};
    EmHostContext host{};std::thread::id thread;std::uint64_t epoch{};HANDLE ownerThread{};
    EternalCorePhase2Api shared{};EcNativeIngressApi ingress{};
    EcNativeLifeCheckinLedgerApi lifeCheckinLedger{};
    EcAcquisitionEarningApi acquisitionEarningApi{};
    EcId128 acquisitionWorld{};
    std::optional<AcquisitionEarningPolicy> acquisitionPolicy;
    EcFirstJoinApi firstJoin{};
    EcMaintenanceApi maintenance{};
    static EcStatus EC_CALL checkStaff(EcNativeBridgeToken token, std::uint64_t xuid) noexcept {
        return call([&](Impl& self) -> EcStatus {
            const auto gate=self.bridge(token);
            if(gate!=EC_OK) return gate;
            if(!xuid) return EC_INVALID_ARGUMENT;
            return self.core->maintenanceStaff(std::to_string(xuid)) ? EC_OK : EC_DENIED;
        });
    }
    EcId128 lifeCheckinWorld{};
    EcStarterSilverApi lifeStarterSilver{};
    EcId128 lifeStarterWorld{};
    EcAuthorizedRewardLedgerApi authorizedRewardLedger{};
    EcCommissionXpPermitApi commissionXpPermitApi{};
    EcWorldHomeHoldApi worldHomeHoldApi{};
    EcId128 worldHomeHoldWorld{};
    EcWorldDeathFareApi worldDeathFareApi{};
    EcId128 worldDeathFareWorld{};
    std::uint64_t worldDeathEpochStart{};
    EcWorldRoamFareApi worldRoamFareApi{};
    EcWorldRemoteFareApi worldRemoteFareApi{};
    EcId128 worldRoamFareWorld{};
    EcExpansionFareApi worldLandFareApi{};
    EcId128 worldLandFareWorld{};
    EcWorldPairFareApi worldPairFareApi{};
    EcId128 worldPairFareWorld{};
    std::uint64_t worldRoamEpochStart{};
    EcMakeupFeeApi makeupFeeApi{};
    EcMakeupWalletApi makeupWalletApi{};
    EcStreakPackageWalletApi streakPackageWalletApi{};
    std::optional<StreakPackageWalletPolicy> streakPackageWalletPolicy;
    std::string streakPackageWalletApprovedBytes;
    std::uint32_t streakPackageWalletTierMask{};
    EcStreak15WalletApi streak15WalletApi{};
    EcStreak15XpPermitApi streak15XpPermitApi{};
    EcStreak15ReadyApi streak15ReadyApi{};
    bool streak15XpApproved{};
    std::optional<Streak15WalletPolicy> streak15Policy;
    std::string streak15ApprovedWalletBytes;
    EcStreakPackageXpPermitApi streakPackageXpPermitApi{};
    EcStreakPackageXpReadyApi streakPackageXpReadyApi{};
    std::optional<StreakPackageXpPolicy> streakPackageXpPolicy;
    std::string streakPackageXpApprovedBytes;
    EcPaidTitleApi paidTitleApi{};
    EcFenghuaApi fenghuaApi{};
    EcId128 fenghuaWorld{};
    EcId128 paidTitleWorld{};
    EcMakeupXpPermitApi makeupXpPermitApi{};
    EcId128 makeupFeeWorld{};
    std::string makeupFeeScope,makeupFeeSystem;
    std::vector<EcId128> commissionXpWorlds;
    std::vector<CommissionXpPermitPolicy> commissionXpPolicies;
    std::vector<EcId128> rewardWorlds;
    std::vector<AuthorizedRewardPolicy> rewardPolicies;
    std::map<std::string,std::uint64_t> policies,generations;
    std::map<std::string,Session> sessions;
    std::map<std::string,std::unique_ptr<Binding>> bindings;
    std::map<std::string,Capability> capabilities;
    std::map<std::string,Route> routes;
    std::map<std::string,Invocation> invocations;
    std::map<std::string,Consumer> consumers;
    std::map<std::string,Delivery> deliveries;
    unsigned activeCallbacks{};
    std::map<std::string,Pending> pending;
    std::map<std::string,Cached> cache;
    std::string nativeBinding;
    std::uint64_t lastNoticePoll{};bool noticePolled{};
#ifdef ETERNAL_CORE_RUNTIME_TESTING
    std::uint64_t testFeatures{};
#endif
    Impl(std::filesystem::path c,std::filesystem::path d,TestClock t):configDirectory(std::move(c)),dataDirectory(std::move(d)),clock(t?std::move(t):TestClock{steady}){}
    std::uint64_t now()const{return clock();}
    bool developmentAvailable()const{
#ifdef ETERNAL_CORE_VALIDATION_BUILD
        return devValidation||validatedAssets;
#else
        return false;
#endif
    }
    bool lifeCheckinLedgerAvailable()const noexcept {
#ifdef ETERNAL_CORE_VALIDATION_BUILD
        return core&&devValidation&&validatedAssets&&!zero(lifeCheckinWorld);
#else
        return false;
#endif
    }
    bool commissionXpAvailable() const noexcept {
#ifdef ETERNAL_CORE_VALIDATION_BUILD
        return core&&devValidation&&validatedAssets&&!commissionXpWorlds.empty();
#else
        return false;
#endif
    }
#ifdef ETERNAL_CORE_VALIDATION_BUILD
    void loadCommissionXpPolicies(const Json& config) {
        if(!devValidation||!validatedAssets||!config.is_object()||config.size()!=2||
           !config.contains("worlds")||!config.contains("rules"))
            throw std::runtime_error("Commission XP requires an explicit isolated validation manifest");
        const auto& worlds=config.at("worlds");
        const auto& rules=config.at("rules");
        if(!worlds.is_array()||worlds.empty()||worlds.size()>8||!rules.is_array()||rules.size()>32)
            throw std::runtime_error("Commission XP manifest exceeds bounds");
        const auto canonicalId=[](const Json& input) {
            const auto value=input.get<std::string>();
            const auto parsed=parseId(value);
            if(zero(parsed)||id(parsed)!=value)throw std::runtime_error("Invalid commission XP world");
            return parsed;
        };
        const auto integer=[](const Json& raw)->std::int64_t {
            if(!raw.is_number_integer()||(raw.is_number_unsigned()&&raw.get<std::uint64_t>()>static_cast<std::uint64_t>(INT64_MAX)))
                throw std::runtime_error("Commission XP fields require bounded integers");
            return raw.get<std::int64_t>();
        };
        for(const auto& world:worlds){
            const auto parsed=canonicalId(world);
            if(std::any_of(commissionXpWorlds.begin(),commissionXpWorlds.end(),[&](auto w){return equal(w,parsed);}))
                throw std::runtime_error("Duplicate commission XP world");
            commissionXpWorlds.push_back(parsed);
        }
        for(const auto& row:rules){
            if(!row.is_object()||row.size()!=11)throw std::runtime_error("Invalid commission XP rule shape");
            const auto world=canonicalId(row.at("world"));
            if(std::none_of(commissionXpWorlds.begin(),commissionXpWorlds.end(),[&](auto w){return equal(w,world);}))
                throw std::runtime_error("Commission XP rule has no configured isolated world");
            CommissionXpPermitPolicy rule{{id(world),row.at("definitionKey").get<std::string>(),
                integer(row.at("revision")),integer(row.at("scopeStartMs")),integer(row.at("scopeEndMs")),
                integer(row.at("xpAmount")),integer(row.at("coinMinor")),integer(row.at("reputation"))},
                integer(row.at("validFromMs")),integer(row.at("validUntilMs")),integer(row.at("maxPermits"))};
            if(!Core::validCommissionXpPermitPolicy(rule))throw std::runtime_error("Invalid commission XP rule");
            for(const auto& prior:commissionXpPolicies)
                if(prior.spec.world==rule.spec.world&&prior.spec.definition==rule.spec.definition&&
                   prior.spec.revision==rule.spec.revision&&prior.spec.scopeStart==rule.spec.scopeStart)
                    throw std::runtime_error("Duplicate commission XP rule scope");
            commissionXpPolicies.push_back(std::move(rule));
        }
    }
#endif
    bool authorizedRewardAvailable() const noexcept {
#ifdef ETERNAL_CORE_VALIDATION_BUILD
        return core&&devValidation&&validatedAssets&&!rewardWorlds.empty();
#else
        return false;
#endif
    }
#ifdef ETERNAL_CORE_VALIDATION_BUILD
    void loadAuthorizedRewardPolicies(const Json& config) {
        if(!devValidation||!validatedAssets||!config.is_object()||config.size()!=2||
           !config.contains("worlds")||!config.contains("rules"))
            throw std::runtime_error("Reward rules require an explicit isolated validation manifest");
        const auto& worlds=config.at("worlds");
        const auto& rules=config.at("rules");
        if(!worlds.is_array()||worlds.empty()||worlds.size()>8||!rules.is_array()||rules.size()>32)
            throw std::runtime_error("Reward world/rule manifest exceeds bounds");
        const auto canonicalId=[](const Json& input) {
            const auto value=input.get<std::string>();
            const auto parsed=parseId(value);
            if(zero(parsed)||id(parsed)!=value)throw std::runtime_error("Invalid reward world");
            return parsed;
        };
        const auto integer=[](const Json& raw)->std::int64_t {
            if(!raw.is_number_integer()||(raw.is_number_unsigned()&&raw.get<std::uint64_t>()>static_cast<std::uint64_t>(INT64_MAX)))
                throw std::runtime_error("Reward fields require bounded integers");
            return raw.get<std::int64_t>();
        };
        for(const auto& world:worlds){
            const auto parsed=canonicalId(world);
            if(std::any_of(rewardWorlds.begin(),rewardWorlds.end(),[&](auto w){return equal(w,parsed);}))
                throw std::runtime_error("Duplicate reward world");
            rewardWorlds.push_back(parsed);
        }
        for(const auto& row:rules){
            if(!row.is_object()||row.size()!=11)throw std::runtime_error("Invalid reward rule shape");
            const auto kind=row.at("purpose").get<std::string>();
            const auto world=canonicalId(row.at("world"));
            if(std::none_of(rewardWorlds.begin(),rewardWorlds.end(),[&](auto w){return equal(w,world);}))
                throw std::runtime_error("Reward rule has no configured isolated world");
            const auto purpose=kind=="commission"?EC_AUTHORIZED_REWARD_COMMISSION:
                               kind=="encounter"?EC_AUTHORIZED_REWARD_ENCOUNTER:0u;
            AuthorizedRewardPolicy rule{{purpose,id(world),row.at("definitionKey").get<std::string>(),
                integer(row.at("revision")),integer(row.at("coinMinor")),integer(row.at("reputation")),
                integer(row.at("scopeStartMs")),integer(row.at("scopeEndMs"))},
                integer(row.at("validFromMs")),integer(row.at("validUntilMs")),integer(row.at("maxAwards"))};
            if(!Core::validAuthorizedRewardPolicy(rule))throw std::runtime_error("Invalid reward rule");
            for(const auto& prior:rewardPolicies)
                if(prior.spec.purpose==rule.spec.purpose&&prior.spec.world==rule.spec.world&&
                   prior.spec.definition==rule.spec.definition&&prior.spec.revision==rule.spec.revision&&
                   prior.spec.scopeStart==rule.spec.scopeStart&&prior.spec.scopeEnd==rule.spec.scopeEnd)
                    throw std::runtime_error("Duplicate reward rule scope");
            rewardPolicies.push_back(std::move(rule));
        }
    }
#endif
    bool worldHomeHoldAvailable()const noexcept {
#ifdef ETERNAL_CORE_VALIDATION_BUILD
        return core&&devValidation&&validatedAssets&&!zero(worldHomeHoldWorld);
#else
        return false;
#endif
    }
    bool fenghuaAvailable()const noexcept {
#ifdef ETERNAL_CORE_VALIDATION_BUILD
        return core&&devValidation&&validatedAssets&&!zero(fenghuaWorld);
#else
        return false;
#endif
    }
    bool paidTitleAvailable()const noexcept {
#ifdef ETERNAL_CORE_VALIDATION_BUILD
        return core&&devValidation&&validatedAssets&&!zero(paidTitleWorld);
#else
        return false;
#endif
    }
    bool makeupFeeAvailable()const noexcept {
#ifdef ETERNAL_CORE_VALIDATION_BUILD
        return core&&devValidation&&validatedAssets&&!zero(makeupFeeWorld);
#else
        return false;
#endif
    }
    static constexpr auto streakPackageWalletFile="streak-package-wallet-validation.json";
    std::optional<std::string> streakPackageWalletPolicyBytes()const {
        const auto file=configDirectory/streakPackageWalletFile;
        std::error_code error;
        if(std::filesystem::symlink_status(file,error).type()!=std::filesystem::file_type::regular||error)
            return {};
        std::ifstream input(file,std::ios::binary);
        if(!input)return {};
        std::array<char,1025> raw{};
        input.read(raw.data(),static_cast<std::streamsize>(raw.size()));
        const auto read=input.gcount();
        if(input.bad()||!input.eof()||read<1||read>=static_cast<std::streamsize>(raw.size()))return {};
        return std::string(raw.data(),static_cast<std::size_t>(read));
    }
    bool streakPackageWalletAvailable()const noexcept {
#ifdef ETERNAL_CORE_VALIDATION_BUILD
        return core&&devValidation&&validatedAssets&&streakPackageWalletPolicy.has_value()&&
               streakPackageWalletTierMask!=0;
#else
        return false;
#endif
    }
    bool streakPackageWalletTierAllowed(std::uint32_t tier)const noexcept {
        return (tier==3||tier==7)&&(streakPackageWalletTierMask&(UINT32_C(1)<<tier));
    }
    bool currentStreakPackageWalletApproval()const {
        if(!streakPackageWalletAvailable()||streakPackageWalletApprovedBytes.empty())return false;
        const auto bytes=streakPackageWalletPolicyBytes();
        return bytes&&*bytes==streakPackageWalletApprovedBytes;
    }
    void loadStreakPackageWalletScope(){
        streakPackageWalletPolicy.reset();
        streakPackageWalletApprovedBytes.clear();
        streakPackageWalletTierMask=0;
        const auto file=configDirectory/streakPackageWalletFile;
        std::error_code error;
        const auto fileStatus=std::filesystem::symlink_status(file,error);
        if(fileStatus.type()==std::filesystem::file_type::not_found&&
           (!error||error==std::errc::no_such_file_or_directory))return;
#ifndef ETERNAL_CORE_VALIDATION_BUILD
        throw std::runtime_error("Package streak wallet scope is prohibited in production");
#else
        if(error||fileStatus.type()!=std::filesystem::file_type::regular||!core||!devValidation||!validatedAssets)
            throw std::runtime_error("Package streak wallet requires independent isolated approval");
        const auto bytes=streakPackageWalletPolicyBytes();
        if(!bytes)throw std::runtime_error("Package streak wallet approval unavailable");
        std::array<bool,5> seen{};
        bool invalid=false;
        const auto config=Json::parse(*bytes,[&](int depth,Json::parse_event_t event,Json& value){
            if(depth>2||(event==Json::parse_event_t::object_start&&depth!=0)||
               (event==Json::parse_event_t::array_start&&depth!=1))invalid=true;
            if(event==Json::parse_event_t::key){
                const auto& field=value.get_ref<const std::string&>();
                const unsigned i=field=="world"?0u:field=="player"?1u:field=="month"?2u:
                                 field=="maxAwards"?3u:field=="tiers"?4u:5u;
                if(depth!=1||i>=seen.size()||seen[i])invalid=true;
                else seen[i]=true;
            }
            return true;
        });
        const auto number=[](const Json& node){
            if(!node.is_number_integer()||(node.is_number_unsigned()&&node.get<std::uint64_t>()>INT64_MAX))
                throw std::runtime_error("Expected exact package streak wallet integer");
            return node.get<std::int64_t>();
        };
        if(invalid||!config.is_object()||config.size()!=seen.size())
            throw std::runtime_error("Invalid private package streak wallet shape");
        StreakPackageWalletPolicy policy{config.at("world").get<std::string>(),config.at("player").get<std::string>(),
            number(config.at("month")),number(config.at("maxAwards"))};
        const auto& tiers=config.at("tiers");
        if(!Core::validStreakPackageWalletPolicy(policy)||!tiers.is_array()||tiers.empty()||tiers.size()>2)
            throw std::runtime_error("Invalid package streak wallet scope");
        std::uint32_t mask=0;
        std::int64_t previous=0;
        for(const auto& node:tiers){
            const auto tier=number(node);
            if((tier!=3&&tier!=7)||tier<=previous)throw std::runtime_error("Unapproved package streak wallet tier");
            mask|=UINT32_C(1)<<static_cast<unsigned>(tier);
            previous=tier;
        }
        streakPackageWalletPolicy=std::move(policy);
        streakPackageWalletApprovedBytes=*bytes;
        streakPackageWalletTierMask=mask;
#endif
    }
    bool streak15Available()const noexcept {
#ifdef ETERNAL_CORE_VALIDATION_BUILD
        return core&&devValidation&&validatedAssets&&streak15Policy.has_value();
#else
        return false;
#endif
    }
    void loadStreak15WalletScope() {
        streak15Policy.reset();
        streak15ApprovedWalletBytes.clear();
        const auto file=configDirectory/"streak15-wallet-validation.json";
        std::error_code error;
        const auto fileStatus=std::filesystem::symlink_status(file,error);
        if(fileStatus.type()==std::filesystem::file_type::not_found&&
           (!error||error==std::errc::no_such_file_or_directory))return;
#ifndef ETERNAL_CORE_VALIDATION_BUILD
        throw std::runtime_error("Streak milestone wallet scope is prohibited in production");
#else
        if(error||fileStatus.type()!=std::filesystem::file_type::regular||!core||!devValidation||!validatedAssets)
            throw std::runtime_error("Streak milestone wallet needs an explicit isolated Core scope");
        std::ifstream input(file,std::ios::binary);
        std::array<char,1025> raw{};
        if(!input)throw std::runtime_error("Streak milestone wallet scope unreadable");
        input.read(raw.data(),static_cast<std::streamsize>(raw.size()));
        if(input.bad()||!input.eof()||input.gcount()<1||input.gcount()>=static_cast<std::streamsize>(raw.size()))
            throw std::runtime_error("Invalid streak milestone wallet scope size");
        std::array<bool,3> seen{};
        bool invalid{};
        const auto config=Json::parse(raw.begin(),raw.begin()+input.gcount(),
            [&](int,Json::parse_event_t event,Json& value){
                if(event==Json::parse_event_t::key){
                    const auto& field=value.get_ref<const std::string&>();
                    const unsigned index=field=="world"?0u:field=="month"?1u:field=="maxAwards"?2u:3u;
                    if(index>=seen.size()||seen[index])invalid=true;
                    else seen[index]=true;
                }
                return true;
            });
        const auto number=[](const Json& node){
            if(!node.is_number_integer()||(node.is_number_unsigned()&&node.get<std::uint64_t>()>INT64_MAX))
                throw std::runtime_error("Expected bounded integer in streak wallet scope");
            return node.get<std::int64_t>();
        };
        if(invalid||!config.is_object()||config.size()!=3)throw std::runtime_error("Invalid streak wallet scope shape");
        Streak15WalletPolicy policy{config.at("world").get<std::string>(),number(config.at("month")),
                                    number(config.at("maxAwards"))};
        if(!Core::validStreak15WalletPolicy(policy))throw std::runtime_error("Invalid streak wallet authorization");
        streak15Policy=std::move(policy);
        streak15ApprovedWalletBytes.assign(raw.data(),static_cast<std::size_t>(input.gcount()));
#endif
    }
    bool currentStreak15Approval() const {
#ifdef ETERNAL_CORE_VALIDATION_BUILD
        if(!streak15Available()||!streak15XpApproved||streak15ApprovedWalletBytes.empty())return false;
        const auto readBounded=[&](std::string_view file,std::size_t limit)->std::optional<std::string>{
            const auto path=configDirectory/std::filesystem::u8path(file);
            std::error_code error;
            if(std::filesystem::symlink_status(path,error).type()!=std::filesystem::file_type::regular||error)
                return {};
            std::array<char,1025> bytes{};
            if(limit>=bytes.size())return {};
            std::ifstream in(path,std::ios::binary);
            if(!in)return {};
            in.read(bytes.data(),static_cast<std::streamsize>(limit+1));
            const auto read=in.gcount();
            if(in.bad()||!in.eof()||read<=0||static_cast<std::size_t>(read)>limit)return {};
            return std::string(bytes.data(),static_cast<std::size_t>(read));
        };
        const auto wallet=readBounded("streak15-wallet-validation.json",1024);
        if(!wallet||*wallet!=streak15ApprovedWalletBytes)return false;
        auto xp=readBounded("streak15-xp-validation.id",34);
        if(!xp)return false;
        if(xp->back()=='\n'){
            xp->pop_back();
            if(!xp->empty()&&xp->back()=='\r')xp->pop_back();
        }
        return *xp==streak15Policy->world;
#else
        return false;
#endif
    }
    void loadStreak15XpScope() {
        streak15XpApproved=false;
        const auto file=configDirectory/"streak15-xp-validation.id";
        std::error_code error;
        const auto fileStatus=std::filesystem::symlink_status(file,error);
        if(fileStatus.type()==std::filesystem::file_type::not_found&&
           (!error||error==std::errc::no_such_file_or_directory))return;
#ifndef ETERNAL_CORE_VALIDATION_BUILD
        throw std::runtime_error("Streak milestone native XP validation is prohibited in production");
#else
        if(error||fileStatus.type()!=std::filesystem::file_type::regular||!streak15Available())
            throw std::runtime_error("Streak XP requires separate isolated approval of the wallet world");
        std::ifstream input(file,std::ios::binary);
        std::array<char,35> raw{};
        if(!input)throw std::runtime_error("Streak XP approval unreadable");
        input.read(raw.data(),static_cast<std::streamsize>(raw.size()));
        if(input.bad()||!input.eof()||input.gcount()<32||input.gcount()>34)
            throw std::runtime_error("Invalid streak XP approval size");
        std::string marker(raw.data(),static_cast<std::size_t>(input.gcount()));
        if(!marker.empty()&&marker.back()=='\n'){
            marker.pop_back();if(!marker.empty()&&marker.back()=='\r')marker.pop_back();
        }
        if(marker!=streak15Policy->world)throw std::runtime_error("Streak XP approval does not match wallet world");
        streak15XpApproved=true;
#endif
    }
    std::optional<std::string> readStreakPackageXpApproval() const {
        const auto path=configDirectory/"streak-package-xp-validation.json";
        std::error_code error;
        if(std::filesystem::symlink_status(path,error).type()!=std::filesystem::file_type::regular||error)return {};
        std::ifstream in(path,std::ios::binary);
        std::array<char,1025> bytes{};
        if(!in)return {};
        in.read(bytes.data(),static_cast<std::streamsize>(bytes.size()));
        if(in.bad()||!in.eof()||in.gcount()<=0||in.gcount()>=static_cast<std::streamsize>(bytes.size()))return {};
        return std::string(bytes.data(),static_cast<std::size_t>(in.gcount()));
    }
    void loadStreakPackageXpScope() {
        streakPackageXpPolicy.reset();streakPackageXpApprovedBytes.clear();
        const auto path=configDirectory/"streak-package-xp-validation.json";
        std::error_code error;
        const auto file=std::filesystem::symlink_status(path,error);
        if(file.type()==std::filesystem::file_type::not_found&&
           (!error||error==std::errc::no_such_file_or_directory))return;
#ifndef ETERNAL_CORE_VALIDATION_BUILD
        throw std::runtime_error("Material streak XP validation is prohibited in production");
#else
        if(error||!streakPackageWalletAvailable()||!currentStreakPackageWalletApproval())
            throw std::runtime_error("Material streak XP requires a separate approved wallet validation scope");
        const auto snapshot=readStreakPackageXpApproval();
        if(!snapshot)throw std::runtime_error("Invalid material streak XP authorization file");
        std::array<bool,4> seen{};bool invalid=false;
        const auto config=Json::parse(*snapshot,[&](int,Json::parse_event_t tag,Json& node){
            if(tag==Json::parse_event_t::key){
                const auto& key=node.get_ref<const std::string&>();
                const unsigned at=key=="player"?0u:key=="world"?1u:key=="month"?2u:key=="tier"?3u:4u;
                if(at>=seen.size()||seen[at])invalid=true;
                else seen[at]=true;
            }
            return true;
        });
        if(invalid||!config.is_object()||config.size()!=4)
            throw std::runtime_error("Invalid material streak XP authorization fields");
        const auto readNumber=[](const Json& node) {
            if(!node.is_number_integer()||(node.is_number_unsigned()&&node.get<std::uint64_t>()>INT64_MAX))
                throw std::runtime_error("Invalid material streak XP authorization number");
            return node.get<std::int64_t>();
        };
        const auto tier=readNumber(config.at("tier"));
        const auto& wallet=*streakPackageWalletPolicy;
        if(tier<0||tier>UINT32_MAX||!streakPackageWalletTierAllowed(static_cast<std::uint32_t>(tier))||
           wallet.player!=config.at("player").get<std::string>()||
           wallet.world!=config.at("world").get<std::string>()||wallet.calendarMonth!=readNumber(config.at("month")))
            throw std::runtime_error("Material streak XP authorization is not the exact wallet scope");
        streakPackageXpPolicy=StreakPackageXpPolicy{wallet,static_cast<std::uint32_t>(tier)};
        streakPackageXpApprovedBytes=*snapshot;
#endif
    }
    void loadWorldHomeHoldScope() {
        worldHomeHoldWorld={};
#ifdef ETERNAL_CORE_VALIDATION_BUILD
        const auto file=configDirectory/"world-home-hold-validation.id";
        std::error_code error;
        const auto fileStatus=std::filesystem::symlink_status(file,error);
        if (fileStatus.type()==std::filesystem::file_type::not_found &&
            (!error || error==std::errc::no_such_file_or_directory)) return;
        if (error || fileStatus.type()!=std::filesystem::file_type::regular ||
            !devValidation || !validatedAssets || !core)
            throw std::runtime_error("World home holds need an isolated Core scope");
        std::ifstream input(file,std::ios::binary);
        std::array<char,35> data{};
        if (!input) throw std::runtime_error("World home hold marker unreadable");
        input.read(data.data(),static_cast<std::streamsize>(data.size()));
        if (input.bad() || !input.eof() || input.gcount()<32)
            throw std::runtime_error("Invalid World home hold marker length");
        std::string_view line(data.data(),static_cast<std::size_t>(input.gcount()));
        if (line.ends_with("\n")) line.remove_suffix(1);
        if (line.ends_with("\r")) line.remove_suffix(1);
        const auto world=parseId(line);
        if (zero(world)||id(world)!=line) throw std::runtime_error("Invalid World home hold marker");
        worldHomeHoldWorld=world;
#endif
    }
    bool worldDeathFareAvailable()const noexcept {
#ifdef ETERNAL_CORE_VALIDATION_BUILD
        return core&&devValidation&&validatedAssets&&!zero(worldDeathFareWorld);
#else
        return false;
#endif
    }
    void loadWorldDeathFareScope() {
        worldDeathFareWorld={};
#ifdef ETERNAL_CORE_VALIDATION_BUILD
        const auto file=configDirectory/"world-death-fare-validation.id";
        std::error_code error;
        const auto fileStatus=std::filesystem::symlink_status(file,error);
        if (fileStatus.type()==std::filesystem::file_type::not_found &&
            (!error || error==std::errc::no_such_file_or_directory)) return;
        if (error || fileStatus.type()!=std::filesystem::file_type::regular ||
            !devValidation || !validatedAssets || !core)
            throw std::runtime_error("World death-return fares need an isolated Core scope");
        std::ifstream input(file,std::ios::binary);
        std::array<char,35> data{};
        if (!input) throw std::runtime_error("World death-return fare marker unreadable");
        input.read(data.data(),static_cast<std::streamsize>(data.size()));
        if (input.bad() || !input.eof() || input.gcount()<32)
            throw std::runtime_error("Invalid World death-return fare marker length");
        std::string_view line(data.data(),static_cast<std::size_t>(input.gcount()));
        if (line.ends_with("\n")) line.remove_suffix(1);
        if (line.ends_with("\r")) line.remove_suffix(1);
        const auto world=parseId(line);
        if (zero(world)||id(world)!=line) throw std::runtime_error("Invalid World death-return fare marker");
        worldDeathFareWorld=world;
#endif
    }
    bool worldRoamFareAvailable()const noexcept {
#ifdef ETERNAL_CORE_VALIDATION_BUILD
        return core&&devValidation&&validatedAssets&&!zero(worldRoamFareWorld);
#else
        return false;
#endif
    }
    void loadWorldRoamFareScope() {
        worldRoamFareWorld={};
#ifdef ETERNAL_CORE_VALIDATION_BUILD
        const auto file=configDirectory/"world-roam-fare-validation.id";
        std::error_code error;
        const auto fileStatus=std::filesystem::symlink_status(file,error);
        if (fileStatus.type()==std::filesystem::file_type::not_found &&
            (!error || error==std::errc::no_such_file_or_directory)) return;
        if (error || fileStatus.type()!=std::filesystem::file_type::regular ||
            !devValidation || !validatedAssets || !core)
            throw std::runtime_error("World roam fares need an isolated Core scope");
        std::ifstream input(file,std::ios::binary);
        std::array<char,35> data{};
        if (!input) throw std::runtime_error("World roam fare marker unreadable");
        input.read(data.data(),static_cast<std::streamsize>(data.size()));
        if (input.bad() || !input.eof() || input.gcount()<32)
            throw std::runtime_error("Invalid World roam fare marker length");
        std::string_view line(data.data(),static_cast<std::size_t>(input.gcount()));
        if (line.ends_with("\n")) line.remove_suffix(1);
        if (line.ends_with("\r")) line.remove_suffix(1);
        const auto world=parseId(line);
        if (zero(world)||id(world)!=line) throw std::runtime_error("Invalid World roam fare marker");
        worldRoamFareWorld=world;
#endif
    }
    bool worldPairFareAvailable()const noexcept {
#ifdef ETERNAL_CORE_VALIDATION_BUILD
        return core&&devValidation&&validatedAssets&&!zero(worldPairFareWorld);
#else
        return false;
#endif
    }
    void loadWorldPairFareScope() {
        worldPairFareWorld={};
#ifdef ETERNAL_CORE_VALIDATION_BUILD
        const auto file=configDirectory/"world-pair-fare-validation.id";
        std::error_code error;
        const auto fileStatus=std::filesystem::symlink_status(file,error);
        if (fileStatus.type()==std::filesystem::file_type::not_found &&
            (!error || error==std::errc::no_such_file_or_directory)) return;
        if (error || fileStatus.type()!=std::filesystem::file_type::regular ||
            !devValidation || !validatedAssets || !core)
            throw std::runtime_error("World pair fares need an isolated Core scope");
        std::ifstream input(file,std::ios::binary);
        std::array<char,35> data{};
        if (!input) throw std::runtime_error("World pair fare marker unreadable");
        input.read(data.data(),static_cast<std::streamsize>(data.size()));
        if (input.bad() || !input.eof() || input.gcount()<32)
            throw std::runtime_error("Invalid World pair fare marker length");
        std::string_view line(data.data(),static_cast<std::size_t>(input.gcount()));
        if (line.ends_with("\n")) line.remove_suffix(1);
        if (line.ends_with("\r")) line.remove_suffix(1);
        const auto world=parseId(line);
        if (zero(world)||id(world)!=line) throw std::runtime_error("Invalid World pair fare marker");
        worldPairFareWorld=world;
#endif
    }
    bool worldLandFareAvailable()const noexcept {
#ifdef ETERNAL_CORE_VALIDATION_BUILD
        return core&&devValidation&&validatedAssets&&!zero(worldLandFareWorld);
#else
        return false;
#endif
    }
    void loadWorldLandFareScope() {
        worldLandFareWorld={};
#ifdef ETERNAL_CORE_VALIDATION_BUILD
        const auto file=configDirectory/"world-land-fare-validation.id";
        std::error_code error;
        const auto fileStatus=std::filesystem::symlink_status(file,error);
        if (fileStatus.type()==std::filesystem::file_type::not_found &&
            (!error || error==std::errc::no_such_file_or_directory)) return;
        if (error || fileStatus.type()!=std::filesystem::file_type::regular ||
            !devValidation || !validatedAssets || !core)
            throw std::runtime_error("World land expansion fares need an isolated Core scope");
        std::ifstream input(file,std::ios::binary);
        std::array<char,35> data{};
        if (!input) throw std::runtime_error("World land expansion fare marker unreadable");
        input.read(data.data(),static_cast<std::streamsize>(data.size()));
        if (input.bad() || !input.eof() || input.gcount()<32)
            throw std::runtime_error("Invalid World land expansion fare marker length");
        std::string_view line(data.data(),static_cast<std::size_t>(input.gcount()));
        if (line.ends_with("\n")) line.remove_suffix(1);
        if (line.ends_with("\r")) line.remove_suffix(1);
        const auto world=parseId(line);
        if (zero(world)||id(world)!=line) throw std::runtime_error("Invalid World land expansion fare marker");
        worldLandFareWorld=world;
#endif
    }
#ifdef ETERNAL_CORE_VALIDATION_BUILD
    void loadAcquisitionEarning(const Json& node) {
        using eternal::sdk::acquisitionHex;
        if(!devValidation||!validatedAssets||!node.is_object()||node.size()!=3)
            throw std::runtime_error("Acquisition requires explicit isolated validation policy");
        const auto world=node.at("world").get<std::string>();
        if(!acquisitionHex(world,32))throw std::runtime_error("Invalid isolated acquisition world");
        acquisitionWorld=parseId(world);
        const auto numeric=[](const Json& value) -> std::int64_t {
            if(!value.is_number_integer() ||
               (value.is_number_unsigned()&&value.get<std::uint64_t>()>static_cast<std::uint64_t>(INT64_MAX)))
                throw std::runtime_error("Invalid acquisition integer");
            return value.get<std::int64_t>();
        };
        const auto cutoff=numeric(node.at("cutoffMs"));
        const auto& row=node.at("grant");
        if(row.is_null()&&cutoff==0)return; // Exact world retained; own existing receipt recovery only.
        if(!row.is_object()||row.size()!=12)throw std::runtime_error("Invalid exact acquisition grant");
        AcquisitionEarningPolicy proposed{{row.at("world").get<std::string>(),row.at("seller").get<std::string>(),
            row.at("quote").get<std::string>(),row.at("custody").get<std::string>(),
            row.at("approval").get<std::string>(),row.at("item").get<std::string>(),row.at("seal").get<std::string>(),
            numeric(row.at("order")),numeric(row.at("quantity")),numeric(row.at("amountMinor")),
            numeric(row.at("quotedAtMs")),numeric(row.at("approvedAtMs"))},cutoff};
        if(proposed.terms.world!=world||!Core::validAcquisitionEarningPolicy(proposed))
            throw std::runtime_error("Invalid acquisition terms, digest or cutoff");
        acquisitionPolicy=std::move(proposed);
    }
    static EcStatus EC_CALL executeAcquisitionEarning(EcNativeBridgeToken nonce,const EcAcquisitionEarnRequest* q,
                                                       EcAcquisitionEarnReply* out) noexcept {
        return call([&](Impl& self)->EcStatus{
            using namespace eternal::sdk;
            auto access=self.bridge(nonce);if(access!=EC_OK)return access;
            if(!self.acquisitionEarningApi.execute)return EC_UNSUPPORTED;
            if(!valid(q)||!valid(out)||q->reserved||q->action>EC_ACQUISITION_BEGIN||!q->session_generation||
               !acquisitionOriginValid(q->origin))return EC_INVALID_ARGUMENT;
            if(!equal(q->origin.world,self.acquisitionWorld))return EC_DENIED;
            Session* session=nullptr;
            access=self.extract(q->player,session);if(access!=EC_OK)return access;
            const auto& o=q->origin;
            if(session->generation!=q->session_generation||!equal(playerId(session->actor.playerId()),o.seller))
                return EC_REVOKED;
            const bool begin=q->action==EC_ACQUISITION_BEGIN;
            if(begin&&zero(q->original_attempt))return EC_INVALID_ARGUMENT;
            const AcquisitionEarningTerms terms{id(o.world),id(o.seller),id(o.quote),id(o.custody),id(o.approval),
                std::string(acquisitionText(o.item)),std::string(acquisitionText(o.seal)),o.order_id,o.quantity,
                o.amount_minor,o.quoted_at_ms,o.approved_at_ms};
            const auto proof=self.core->acquisitionEarning(session->actor,terms,
                zero(q->original_attempt)?std::string{}:id(q->original_attempt),q->staged_at_ms,
                self.acquisitionPolicy?&*self.acquisitionPolicy:nullptr,begin);
            if(proof.status!=Status::Ok)return status(proof.status);
            if(proof.transactionId.size()!=35||!proof.transactionId.starts_with("tx_"))return EC_STORAGE_FAILURE;
            const auto receipt=parseId(std::string_view(proof.transactionId).substr(3)),attempt=parseId(proof.attempt);
            if(zero(receipt)||zero(attempt)||proof.stagedAt<o.approved_at_ms||proof.completedAt<proof.stagedAt)
                return EC_STORAGE_FAILURE;
            *out={sizeof(*out),EC_ACQUISITION_PAYOUT_VERSION,o,attempt,receipt,proof.stagedAt,proof.completedAt};
            return EC_OK;
        });
    }
    void loadMakeupFeePolicy(const Json& rule) {
        if(!devValidation||!validatedAssets||!rule.is_object()||rule.size()!=3)
            throw std::runtime_error("Makeup fee requires a private isolated exact policy");
        const auto world=rule.at("world").get<std::string>();
        const auto scope=rule.at("scopeDigest").get<std::string>();
        const auto snapshot=rule.at("systemSnapshot").get<std::string>();
        const auto validHash=[](std::string_view value){
            return value.size()==64&&value.find_first_not_of("0123456789abcdef")==value.npos&&
                value.find_first_not_of('0')!=value.npos;
        };
        makeupFeeWorld=parseId(world);
        if(zero(makeupFeeWorld)||id(makeupFeeWorld)!=world||!validHash(scope)||!validHash(snapshot))
            throw std::runtime_error("Invalid exact isolated makeup fee policy");
        makeupFeeScope=scope;makeupFeeSystem=snapshot;
    }
#endif
    bool starterSilverAvailable()const noexcept {
#ifdef ETERNAL_CORE_VALIDATION_BUILD
        return core&&devValidation&&validatedAssets&&!zero(lifeStarterWorld);
#else
        return false;
#endif
    }
    EcStatus gate()const {if(!enabled)return EC_NOT_READY;if(std::this_thread::get_id()!=thread)return EC_WRONG_THREAD;return EC_OK;}
    std::uint64_t productionFeatures()const{
#ifdef ETERNAL_CORE_RUNTIME_TESTING
        return testFeatures;
#else
        return 0;
#endif
    }
    EcStatus bridge(EcNativeBridgeToken token,bool terminalRevoke=false)const{auto result=gate();if(result==EC_WRONG_THREAD&&terminalRevoke&&ownerThread&&WaitForSingleObject(ownerThread,0)==WAIT_OBJECT_0)result=EC_OK;if(result!=EC_OK)return result;if(!equal(token,ingress.bridge_nonce)||zero(token))return EC_DENIED;return core?EC_OK:EC_UNSUPPORTED;}
    template<class F> static EcStatus call(F action)noexcept{try{if(!current)return EC_NOT_READY;return action(*current);}catch(...){return EC_INTERNAL_ERROR;}}
    void purge(){auto t=now();std::erase_if(capabilities,[&](const auto& row){return row.second.expires+240000<t;});std::erase_if(pending,[&](const auto& row){return row.second.expires+240000<t;});std::erase_if(cache,[&](const auto& row){return row.second.expires<t;});std::erase_if(deliveries,[&](const auto& row){return row.second.expires<t;});}
    std::string diagnostics()const{Json out{{"healthOnly",!core},{"phase2ProductionFeatures",0},{"legacyFeatures",0},{"enabled",enabled},{"developmentValidation",devValidation}};if(core){auto result=core->selfcheck();out["selfcheck"]=name(result.status);if(result.status==Status::Ok){out["players"]=result.value.players;out["transactions"]=result.value.transactions;out["ledgerConsistent"]=result.value.ledgerConsistent;out["receiptsConsistent"]=result.value.receiptsConsistent;}}return out.dump();}
    bool load(){
        if(loaded){failure="Already loaded";return false;}
        validationTransferIncidents=false;
        validationRapidCoinGain=false;
        validationTransferHoldMs=0;
        validationGiftFundingHold=false;
        try{
            auto filename=configDirectory/"core.json";
            if(std::filesystem::exists(filename)){
                std::ifstream input(filename,std::ios::binary);if(!input)throw std::runtime_error("Private Core config unreadable");
                std::vector<std::vector<std::string>> keys;auto callback=[&](int,Json::parse_event_t event,Json& parsed){if(event==Json::parse_event_t::object_start)keys.emplace_back();else if(event==Json::parse_event_t::object_end)keys.pop_back();else if(event==Json::parse_event_t::key){auto k=parsed.get<std::string>();if(std::find(keys.back().begin(),keys.back().end(),k)!=keys.back().end())throw std::runtime_error("Duplicate Core config key");keys.back().push_back(k);}return true;};
                auto config=Json::parse(input,callback);if(!config.is_object())throw std::runtime_error("Invalid Core config");
                for(auto it=config.begin();it!=config.end();++it)if(it.key()!="ownerXuid"&&it.key()!="developmentValidation"&&it.key()!="validatedAssets"&&it.key()!="validationLifeCheckinWorld"&&it.key()!="validationLifeStarterWorld"&&it.key()!="validationTransferIncidents"&&it.key()!="validationRapidCoinGain"&&it.key()!="validationTransferSoftFreeze"&&it.key()!="validationGiftFundingSoftFreeze"&&it.key()!="validationAuthorizedRewards"&&it.key()!="validationCommissionXp"&&it.key()!="validationAcquisitionPayout"&&it.key()!="validationMakeupFee"&&it.key()!="validationPaidTitleWorld"&&it.key()!="validationFenghuaWorld"&&it.key()!="moduleCapabilities"&&it.key()!="roleDisplayNames")throw std::runtime_error("Unknown Core config field");
                if(config.contains("developmentValidation")){if(!config["developmentValidation"].is_boolean())throw std::runtime_error("Invalid developmentValidation");devValidation=config["developmentValidation"].get<bool>();}
                if(config.contains("validatedAssets")){if(!config["validatedAssets"].is_boolean())throw std::runtime_error("Invalid validatedAssets");validatedAssets=config["validatedAssets"].get<bool>();}
#ifndef ETERNAL_CORE_VALIDATION_BUILD
                if(devValidation||validatedAssets||config.contains("validationLifeCheckinWorld")||config.contains("validationLifeStarterWorld")||config.contains("validationTransferIncidents")||config.contains("validationRapidCoinGain")||config.contains("validationTransferSoftFreeze")||config.contains("validationGiftFundingSoftFreeze")||config.contains("validationAuthorizedRewards")||config.contains("validationCommissionXp")||config.contains("validationAcquisitionPayout")||config.contains("validationMakeupFee")||config.contains("validationPaidTitleWorld")||config.contains("validationFenghuaWorld"))
                    throw std::runtime_error("Validation settings are prohibited in a production build");
#else
                if(config.contains("validationAcquisitionPayout"))
                    loadAcquisitionEarning(config.at("validationAcquisitionPayout"));
                if(config.contains("validationMakeupFee"))
                    loadMakeupFeePolicy(config.at("validationMakeupFee"));
                if(config.contains("validationFenghuaWorld")) {
                    const auto key=config.at("validationFenghuaWorld").get<std::string>();
                    fenghuaWorld=parseId(key);
                    if(!devValidation||!validatedAssets||zero(fenghuaWorld)||id(fenghuaWorld)!=key)
                        throw std::runtime_error("Fenghua requires an isolated Core validation world");
                }
                if(config.contains("validationPaidTitleWorld")) {
                    const auto name=config.at("validationPaidTitleWorld").get<std::string>();
                    paidTitleWorld=parseId(name);
                    if(!devValidation||!validatedAssets||zero(paidTitleWorld)||id(paidTitleWorld)!=name)
                        throw std::runtime_error("Paid title purchases require an isolated Core validation world");
                }

                if(config.contains("validationCommissionXp"))
                    loadCommissionXpPolicies(config.at("validationCommissionXp"));
                if(config.contains("validationAuthorizedRewards"))
                    loadAuthorizedRewardPolicies(config.at("validationAuthorizedRewards"));
                if(config.contains("validationRapidCoinGain")){
                    const auto& node=config.at("validationRapidCoinGain");
                    if(!node.is_boolean()||!devValidation||!validatedAssets)
                        throw std::runtime_error("Rapid coin gain detection requires isolated validation settings");
                    validationRapidCoinGain=node.get<bool>();
                }
                if(config.contains("validationTransferIncidents")) {
                    const auto& node=config.at("validationTransferIncidents");
                    if(!devValidation||!validatedAssets||!node.is_boolean())
                        throw std::runtime_error("Transfer incidents need isolated validation settings");
                    validationTransferIncidents=node.get<bool>();
                }
                if(config.contains("validationTransferSoftFreeze")) {
                    const auto& policy=config.at("validationTransferSoftFreeze");
                    if(!validationTransferIncidents||!policy.is_object()||policy.size()!=2||
                       !policy.contains("scope")||policy.at("scope")!="outbound_transfer"||
                       !policy.contains("durationMs")||!policy.at("durationMs").is_number_unsigned())
                        throw std::runtime_error("Transfer hold requires independent narrow validation policy");
                    const auto duration=policy.at("durationMs").get<std::uint64_t>();
                    if(!duration||duration>UINT32_MAX)
                        throw std::runtime_error("Transfer hold duration missing or outside its unsigned encoding");
                    validationTransferHoldMs=static_cast<std::uint32_t>(duration);
                }
                if(config.contains("validationGiftFundingSoftFreeze")){
                    const auto& giftPolicy=config.at("validationGiftFundingSoftFreeze");
                    if(!giftPolicy.is_boolean()||(giftPolicy.get<bool>()&&!validationTransferHoldMs))
                        throw std::runtime_error("Gift funding hold requires the isolated transfer incident hold policy");
                    validationGiftFundingHold=giftPolicy.get<bool>();
                }

                if(config.contains("validationLifeStarterWorld")) {
                    const auto& node=config.at("validationLifeStarterWorld");
                    if(!devValidation||!validatedAssets||!node.is_string())
                        throw std::runtime_error("Starter silver needs isolated validation settings");
                    const auto world=node.get<std::string>();
                    lifeStarterWorld=parseId(world);
                    if(zero(lifeStarterWorld)||id(lifeStarterWorld)!=world)
                        throw std::runtime_error("Invalid isolated starter silver world identifier");
                }
                if(config.contains("validationLifeCheckinWorld")) {
                    const auto& node=config.at("validationLifeCheckinWorld");
                    if(!devValidation||!validatedAssets||!node.is_string())
                        throw std::runtime_error("Life check-in ledger needs isolated validation settings");
                    const auto world=node.get<std::string>();
                    lifeCheckinWorld=parseId(world);
                    if(zero(lifeCheckinWorld)||id(lifeCheckinWorld)!=world)
                        throw std::runtime_error("Invalid isolated Life check-in world identifier");
                }
#endif
                if(config.contains("moduleCapabilities")){
                    auto& list=config["moduleCapabilities"];if(!list.is_object()||list.size()>64)throw std::runtime_error("Invalid module policies");
                    constexpr std::array<std::string_view,6> names{EC_MODULE_CAP_PLAYER_READ_NAME,EC_MODULE_CAP_PERMISSION_CHECK_NAME,EC_MODULE_CAP_MONEY_NAME,EC_MODULE_CAP_REPUTATION_NAME,EC_MODULE_CAP_AUDIT_NAME,EC_MODULE_CAP_EVENTS_NAME};
                    for(auto it=list.begin();it!=list.end();++it){if(!moduleName(it.key())||!it.value().is_array()||it.value().size()>6)throw std::runtime_error("Invalid module policy");std::uint64_t mask=0;for(const auto& entry:it.value()){if(!entry.is_string())throw std::runtime_error("Invalid module capability");auto label=entry.get<std::string>();auto pos=std::find(names.begin(),names.end(),label);if(pos==names.end())throw std::runtime_error("Unknown module capability");auto bit=UINT64_C(1)<<std::distance(names.begin(),pos);if(mask&bit)throw std::runtime_error("Duplicate module capability");mask|=bit;}policies[it.key()]=mask;}
                }
                if(config.contains("roleDisplayNames")){if(!config["roleDisplayNames"].is_object())throw std::runtime_error("Invalid role display names");for(auto it=config["roleDisplayNames"].begin();it!=config["roleDisplayNames"].end();++it)if(!role(it.key())||!it.value().is_string()||!textValid(it.value().get<std::string>(),128))throw std::runtime_error("Invalid role display name");}
                if(config.contains("ownerXuid")){
                    if(!config["ownerXuid"].is_string())throw std::runtime_error("Owner identifier must be a canonical string");auto owner=config["ownerXuid"].get<std::string>();std::uint64_t numeric=0;auto result=std::from_chars(owner.data(),owner.data()+owner.size(),numeric);if(result.ec!=std::errc{}||result.ptr!=owner.data()+owner.size()||!numeric||std::to_string(numeric)!=owner)throw std::runtime_error("Invalid Owner identifier");
                    std::filesystem::create_directories(dataDirectory);core=std::make_unique<Core>((dataDirectory/"core.sqlite3").string(),owner,FaultHook{},validationTransferIncidents,validationTransferHoldMs,validationGiftFundingHold,validationRapidCoinGain);
                    if(core->registerConsumer("core.notice")!=Status::Ok)throw std::runtime_error("Core notice consumer unavailable");
                }
            }
            loadWorldHomeHoldScope();
            loadWorldDeathFareScope();
            loadWorldRoamFareScope();
            loadWorldPairFareScope();
            loadWorldLandFareScope();
            loadStreakPackageWalletScope();
            loadStreak15WalletScope();
            loadStreak15XpScope();
            loadStreakPackageXpScope();
            loaded=true;return true;
        }catch(const std::exception&){failure="Core private configuration or database failed validation";core.reset();policies.clear();return false;}
    }
    static bool moduleName(std::string_view name){return !name.empty()&&name.size()<=64&&std::all_of(name.begin(),name.end(),[](unsigned char c){return(c>='a'&&c<='z')||(c>='0'&&c<='9')||c=='_'||c=='-';});}
    void tables(){
        worldRemoteFareApi={};
#ifdef ETERNAL_CORE_VALIDATION_BUILD
        if(core&&devValidation&&validatedAssets)
            worldRemoteFareApi={sizeof(worldRemoteFareApi),EC_WORLD_REMOTE_FARE_VERSION,
                EC_WORLD_REMOTE_FARE_MAJOR,EC_WORLD_REMOTE_FARE_MINOR,applyWorldRemoteFare};
#endif
        shared={};shared.v1_0=*EternalCore_QueryApi(EC_API_MAJOR,EC_API_MINOR);
        shared.struct_size=sizeof(shared);shared.struct_version=1;shared.api_major=EC_PHASE2_API_MAJOR;shared.api_minor=EC_PHASE2_API_MINOR;shared.instance_epoch=epoch;
        shared.get_phase2_features=getFeatures;shared.read_identity_v2=readIdentity;shared.read_roles=readRoles;shared.check_permission=checkPermission;
        shared.read_asset=readAsset;shared.submit_mutation=submitMutation;shared.poll_receipt_v2=pollReceipt;shared.read_outbox=readOutbox;
        shared.register_command_route=registerRoute;shared.unregister_command_route=unregisterRoute;shared.authorize_invocation=authorizeInvocation;
        shared.register_consumer=registerConsumer;shared.query_consumer=queryConsumer;shared.ack_consumer_event=ackConsumer;shared.retry_consumer_event=retryConsumer;
        shared.read_coin_leaders=readCoinLeaders;shared.read_coin_ledger=readCoinLedger;shared.submit_coin_gift=submitCoinGift;
        shared.submit_market_debit=submitMarketDebit;
        shared.read_market_debit_receipt=readMarketDebitReceipt;
        shared.read_acquisition_credit=readAcquisitionCredit;
        ingress={sizeof(ingress),1,EC_NATIVE_INGRESS_MAJOR,EC_NATIVE_INGRESS_MINOR,randomId(),epoch,bindModule,revokeModule,authenticate,disconnect,command,complete,tick,{}};
        maintenance={sizeof(maintenance),EC_MAINTENANCE_VERSION,EC_MAINTENANCE_MAJOR,
                     EC_MAINTENANCE_MINOR,checkStaff};
        firstJoin={sizeof(firstJoin),EC_FIRST_JOIN_VERSION,EC_FIRST_JOIN_MAJOR,EC_FIRST_JOIN_MINOR,readFirstJoin};
        lifeCheckinLedger={};
        lifeStarterSilver={};
        authorizedRewardLedger={};
        commissionXpPermitApi={};
        makeupFeeApi={};
        makeupWalletApi={};
        streakPackageWalletApi={};
        streak15WalletApi={};
        streak15XpPermitApi={};
        streak15ReadyApi={};
        paidTitleApi={};
        fenghuaApi={};
        worldHomeHoldApi={};
        worldDeathFareApi={};
        worldRoamFareApi={};
        worldPairFareApi={};
        worldLandFareApi={};
        acquisitionEarningApi={};
#ifdef ETERNAL_CORE_VALIDATION_BUILD
        if(worldDeathFareAvailable()) {
            worldDeathFareApi={sizeof(worldDeathFareApi),EC_WORLD_DEATH_HOLD_VERSION,
                EC_WORLD_DEATH_HOLD_MAJOR,EC_WORLD_DEATH_HOLD_MINOR,applyWorldDeathFare,lookupWorldDeathFare};
        }
        if(worldRoamFareAvailable()) {
            worldRoamFareApi={sizeof(worldRoamFareApi),EC_WORLD_ROAM_HOLD_VERSION,
                EC_WORLD_ROAM_HOLD_MAJOR,EC_WORLD_ROAM_HOLD_MINOR,applyWorldRoamFare,lookupWorldRoamFare};
        }
        if(worldPairFareAvailable()) {
            worldPairFareApi={sizeof(worldPairFareApi),EC_WORLD_PAIR_HOLD_VERSION,
                EC_WORLD_PAIR_HOLD_MAJOR,EC_WORLD_PAIR_HOLD_MINOR,applyWorldPairFare,lookupWorldPairFare};
        }
        if(worldLandFareAvailable()) {
            worldLandFareApi={sizeof(worldLandFareApi),EC_EXPANSION_FARE_VERSION,
                EC_EXPANSION_FARE_MAJOR,EC_EXPANSION_FARE_MINOR,applyWorldLandFare};
        }
        if(worldHomeHoldAvailable()) {
            worldHomeHoldApi={sizeof(worldHomeHoldApi),EC_WORLD_HOME_HOLD_VERSION,
                EC_WORLD_HOME_HOLD_MAJOR,EC_WORLD_HOME_HOLD_MINOR,applyWorldHomeHold,lookupWorldHomeHold};
        }
        if(core&&devValidation&&validatedAssets&&!zero(acquisitionWorld)) {
            acquisitionEarningApi={sizeof(acquisitionEarningApi),EC_ACQUISITION_PAYOUT_VERSION,
                EC_ACQUISITION_PAYOUT_MAJOR,EC_ACQUISITION_PAYOUT_MINOR,executeAcquisitionEarning};
        }
        if(fenghuaAvailable()){
            fenghuaApi={sizeof(fenghuaApi),EC_FENGHUA_VERSION,EC_FENGHUA_MAJOR,EC_FENGHUA_MINOR,applyFenghua};
        }
        if(paidTitleAvailable()){
            paidTitleApi={sizeof(paidTitleApi),EC_PAID_TITLE_VERSION,EC_PAID_TITLE_MAJOR,
                EC_PAID_TITLE_MINOR,applyPaidTitle};
        }
        if(makeupFeeAvailable()){
            makeupFeeApi={sizeof(makeupFeeApi),EC_MAKEUP_FEE_VERSION,EC_MAKEUP_FEE_MAJOR,EC_MAKEUP_FEE_MINOR,applyMakeupFee};
            makeupWalletApi={sizeof(makeupWalletApi),EC_MAKEUP_WALLET_VERSION,EC_MAKEUP_WALLET_MAJOR,
                EC_MAKEUP_WALLET_MINOR,applyMakeupWallet};
        }
        makeupXpPermitApi={};
        if(makeupFeeAvailable())
            makeupXpPermitApi={sizeof(makeupXpPermitApi),EC_MAKEUP_XP_PERMIT_VERSION,
                EC_MAKEUP_XP_PERMIT_MAJOR,EC_MAKEUP_XP_PERMIT_MINOR,applyMakeupXpPermit};
        if(commissionXpAvailable()){
            commissionXpPermitApi={sizeof(commissionXpPermitApi),EC_COMMISSION_XP_PERMIT_VERSION,
                EC_COMMISSION_XP_PERMIT_MAJOR,EC_COMMISSION_XP_PERMIT_MINOR,applyCommissionXpPermit};
        }
        if(streakPackageWalletAvailable()){
            streakPackageWalletApi={sizeof(streakPackageWalletApi),EC_STREAK_PACKAGE_VERSION,
                EC_STREAK_PACKAGE_MAJOR,EC_STREAK_PACKAGE_MINOR,applyStreakPackageWallet};
        }
        if(streak15Available()){
            streak15WalletApi={sizeof(streak15WalletApi),EC_STREAK15_VERSION,EC_STREAK15_MAJOR,
                EC_STREAK15_MINOR,applyStreak15Wallet};
        }
        if(streak15Available()&&streak15XpApproved){
            streak15XpPermitApi={sizeof(streak15XpPermitApi),EC_STREAK15_VERSION,EC_STREAK15_MAJOR,
                EC_STREAK15_MINOR,applyStreak15XpPermit};
            streak15ReadyApi={sizeof(streak15ReadyApi),EC_STREAK15_VERSION,EC_STREAK15_MAJOR,
                EC_STREAK15_MINOR,checkStreak15Ready};
        }
        streakPackageXpPermitApi={};streakPackageXpReadyApi={};
        if(streakPackageWalletAvailable()&&streakPackageXpPolicy){
            streakPackageXpPermitApi={sizeof(streakPackageXpPermitApi),EC_STREAK_PACKAGE_VERSION,EC_STREAK_PACKAGE_MAJOR,
                EC_STREAK_PACKAGE_MINOR,applyStreakPackageXpPermit};
            streakPackageXpReadyApi={sizeof(streakPackageXpReadyApi),EC_STREAK_PACKAGE_VERSION,EC_STREAK_PACKAGE_MAJOR,
                EC_STREAK_PACKAGE_MINOR,checkStreakPackageXpReady};
        }
        if(authorizedRewardAvailable()){
            authorizedRewardLedger={sizeof(authorizedRewardLedger),EC_AUTHORIZED_REWARD_LEDGER_VERSION,
                EC_AUTHORIZED_REWARD_LEDGER_MAJOR,EC_AUTHORIZED_REWARD_LEDGER_MINOR,applyAuthorizedReward};
        }
        if(starterSilverAvailable()) {
            lifeStarterSilver={sizeof(lifeStarterSilver),EC_STARTER_SILVER_VERSION,
                EC_STARTER_SILVER_MAJOR,EC_STARTER_SILVER_MINOR,applyStarterSilver};
        }
        if(lifeCheckinLedgerAvailable()) {
            lifeCheckinLedger={sizeof(lifeCheckinLedger),EC_NATIVE_LIFE_CHECKIN_LEDGER_VERSION,
                EC_NATIVE_LIFE_CHECKIN_LEDGER_MAJOR,EC_NATIVE_LIFE_CHECKIN_LEDGER_MINOR,checkinLedger};
        }
#endif
    }
    EmStatus enable(const EmHostContext& value){
        if(!loaded)return EM_NOT_READY;if(enabled||current)return EM_CONFLICT;
        if(!valid(&value)||value.abi_major!=EM_ABI_MAJOR||value.abi_minor<EM_ABI_MINOR||!value.instance||!value.publish_service)return EM_ABI_MISMATCH;
        host=value;thread=std::this_thread::get_id();ownerThread=OpenThread(SYNCHRONIZE,FALSE,GetCurrentThreadId());if(!ownerThread)return EM_INTERNAL_ERROR;epoch=randomId().low;if(!epoch)epoch=1;worldDeathEpochStart=now();worldRoamEpochStart=worldDeathEpochStart;tables();enabled=true;current=this;
        if(core){auto policy=policies.find("core");if(policy!=policies.end()&&policy->second)nativeBinding=createBinding("core",1,policy->second,EC_P2_PERMISSION_ALL,1000000,10000,6000000,60000,60000);}
        // Module adapter owns publication/rollback of the enabled services.
        return EM_OK;
    }
    EmStatus disable()noexcept{if(activeCallbacks)return EM_CONFLICT;enabled=false;routes.clear();invocations.clear();consumers.clear();deliveries.clear();capabilities.clear();pending.clear();cache.clear();bindings.clear();sessions.clear();generations.clear();nativeBinding.clear();ingress.bridge_nonce={};maintenance={};firstJoin={};lifeCheckinLedger={};lifeStarterSilver={};authorizedRewardLedger={};commissionXpPermitApi={};worldHomeHoldApi={};worldDeathFareApi={};acquisitionEarningApi={};worldRoamFareApi={};worldPairFareApi={};worldLandFareApi={};makeupFeeApi={};makeupWalletApi={};streakPackageWalletApi={};streak15WalletApi={};streak15XpPermitApi={};streak15ReadyApi={};streakPackageXpPermitApi={};streakPackageXpReadyApi={};makeupXpPermitApi={};paidTitleApi={};fenghuaApi={};if(ownerThread){CloseHandle(ownerThread);ownerThread=nullptr;}if(current==this)current=nullptr;host={};return EM_OK;}
    std::string createBinding(std::string module,std::uint64_t generation,std::uint64_t caps,std::uint64_t permissions,std::int64_t ml,std::int64_t rl,std::int64_t mb,std::int64_t rb,std::uint64_t period){auto b=std::make_unique<Binding>();b->module=std::move(module);b->generation=generation;b->caps=caps;b->permissions=permissions;b->moneyLimit=ml;b->repLimit=rl;b->moneyBudget=mb;b->repBudget=rb;b->period=period;b->window=now();b->issuedAt=b->window;b->table=shared;b->table.caller_context=randomId();b->table.caller_generation=generation;auto key=id(b->table.caller_context);bindings.emplace(key,std::move(b));return key;}
    EcStatus extract(const EcNativePlayerIdentity& identity,Session*& out){
        if(!valid(&identity)||identity.is_fully_authenticated!=1||identity.is_simulated||!identity.trusted_xuid||zero(identity.trusted_uuid)||!equal(identity.trusted_uuid,identity.client_uuid)||!text(identity.display_name,128))return EC_DENIED;
        auto found=sessions.find(uuid(identity.client_uuid));if(found==sessions.end()||!found->second.online||found->second.actor.xuid()!=std::to_string(identity.trusted_xuid))return EC_DENIED;
        auto snap=core->player(found->second.actor.playerId());if(!snap.player||snap.player->identityVersion!=found->second.actor.identityVersion())return EC_REVOKED;out=&found->second;return EC_OK;
    }
    std::string issue(Session& session,const std::string& binding,std::uint32_t op,std::uint32_t which,const std::string& target,const std::string& recipient,std::int64_t amount,std::uint64_t roleMask){
        purge();if(capabilities.size()>=4096)throw std::runtime_error("Capability capacity reached");auto issuedAt=now();if(issuedAt>UINT64_MAX-60000)throw std::overflow_error("Capability lifetime overflow");auto token=randomId();Capability cap{token,binding,session.actor.uuid(),target,recipient,session.actor.identityVersion(),core->permissionRevision(session.actor.uuid()).value_or(0),session.generation,issuedAt,issuedAt+60000,op,which,amount,roleMask,0};auto key=id(token);capabilities.emplace(key,std::move(cap));return key;
    }
    EcStatus authorize(const EcPhase2RequestMeta& meta,std::uint32_t size,std::uint32_t op,std::uint32_t which,std::string_view target,std::string_view recipient,std::int64_t amount,std::uint64_t roleMask,Capability*& granted,Binding*& binding,Session*& session){
        auto result=gate();if(result!=EC_OK)return result;
        if(meta.struct_size!=size||meta.struct_version!=1)return EC_ABI_MISMATCH;
        if(meta.reserved||zero(meta.caller_context)||zero(meta.capability))return EC_INVALID_ARGUMENT;
        auto found=capabilities.find(id(meta.capability));if(found==capabilities.end())return EC_DENIED;granted=&found->second;
        auto b=bindings.find(id(meta.caller_context));if(b==bindings.end()||!b->second->active||granted->binding!=b->first)return EC_DENIED;binding=b->second.get();
        if(granted->expires<=now())return EC_EXPIRED;
        auto s=sessions.find(granted->actorUuid);if(s==sessions.end()||!s->second.online||s->second.generation!=granted->session)return EC_REVOKED;session=&s->second;
        auto snapshot=core->player(session->actor.playerId());if(!snapshot.player||snapshot.player->identityVersion!=granted->identityRevision||snapshot.player->permissionRevision!=granted->roleRevision)return EC_REVOKED;
        if(granted->operation!=op||granted->asset!=which||granted->target!=target||granted->recipient!=recipient||granted->amount!=amount||granted->roleMask!=roleMask||granted->expectedRevision!=meta.expected_revision)return EC_DENIED;
        auto cap=moduleCap(op,which);if(!(binding->caps&cap)||!(binding->permissions&permissionBit(op)))return EC_DENIED;
        if(!core->hasPermission(session->actor,permission(op,which)))return EC_DENIED;
        if(op==EC_P2_OP_TRANSFER&&target!=session->actor.uuid())return EC_DENIED;
        if(op==EC_P2_OP_ASSET_ADD||op==EC_P2_OP_ASSET_DEDUCT||op==EC_P2_OP_TRANSFER){auto limit=which==EC_P2_ASSET_REPUTATION?binding->repLimit:binding->moneyLimit;if(amount<=0||amount>limit)return EC_BUDGET_EXCEEDED;}
        return EC_OK;
    }
    Json canonical(const EcPhase2MutationRequest& request,std::string_view reason){
        Json payload{{"asset",request.asset},{"expectedRevision",request.meta.expected_revision},{"minorUnits",request.minor_units},{"operation",request.operation},{"reason",reason},{"recipient",id(request.recipient)},{"roleMask",request.role_mask},{"target",id(request.target)}};
        if(request.reserved[0])payload["taxMinor"]=request.reserved[0];
        return payload;
    }
    DomainRequestMetadata metadata(const EcPhase2MutationRequest& request,const Capability& cap,const Binding& b,std::string_view reason){return {b.module,operationName(request.operation),id(request.meta.request_id),cap.roleRevision,canonical(request,reason).dump()};}
    void audit(EcStatus result,const Session* actor,std::string_view module,std::string_view action,std::string_view target){if(core)core->auditDenied({actor?std::optional<std::string>{actor->actor.uuid()}:std::nullopt,std::string(module),std::string(action),std::string(target),"Runtime authorization rejected",{}, {},denialStatus(result),actor?core->permissionRevision(actor->actor.uuid()).value_or(0):0});}
    Result mutate(const EcPhase2MutationRequest& request,bool trustedDevelopment,EcStatus& code,
                  NativeAssetAuditOrigin auditOrigin=NativeAssetAuditOrigin::None){
        Result failed{Status::Invalid,{},false,{}};code=EC_INVALID_ARGUMENT;auto reason=text(request.reason,256);
        bool roleChange=request.operation==EC_P2_OP_ROLE_GRANT||request.operation==EC_P2_OP_ROLE_REVOKE;
        bool moneyChange=request.operation==EC_P2_OP_ASSET_ADD||request.operation==EC_P2_OP_ASSET_DEDUCT||request.operation==EC_P2_OP_TRANSFER;
        if(!validWithholding(request)||!reason||zero(request.meta.request_id)||zero(request.meta.idempotency_key)||(!roleChange&&!moneyChange))return failed;
        if(roleChange&&(request.asset||request.minor_units||!zero(request.recipient)||!std::has_single_bit(request.role_mask)||(request.role_mask&~EC_P2_ROLE_ALL)))return failed;
        if(moneyChange&&((request.asset!=EC_P2_ASSET_MONEY&&request.asset!=EC_P2_ASSET_REPUTATION)||request.role_mask||request.minor_units<=0||(request.operation!=EC_P2_OP_TRANSFER&&!zero(request.recipient))||(request.operation==EC_P2_OP_TRANSFER&&(request.asset!=EC_P2_ASSET_MONEY||zero(request.recipient)))))return failed;
        auto target=core->player(playerKey(request.target));auto recipient=zero(request.recipient)?PlayerResult{}:core->player(playerKey(request.recipient));
        if(!target.player||(request.operation==EC_P2_OP_TRANSFER&&!recipient.player)){
            code=EC_NOT_FOUND;auto cap=capabilities.find(id(request.meta.capability));auto binding=bindings.find(id(request.meta.caller_context));
            if(cap!=capabilities.end()&&binding!=bindings.end()&&cap->second.binding==binding->first){auto actor=core->restoreActor(cap->second.actorUuid);if(actor.actor){auto meta=metadata(request,cap->second,*binding->second,*reason);return core->recordRejectedRequest(*actor.actor,playerKey(request.target),meta.action,meta.canonicalRequestPayload,*reason,id(request.meta.idempotency_key),Status::NotFound,meta);}}
            audit(code,nullptr,"unknown",operationName(request.operation),playerKey(request.target));failed.status=Status::NotFound;return failed;
        }
        Capability* cap=nullptr;Binding* b=nullptr;Session* session=nullptr;
        code=authorize(request.meta,sizeof(request),request.operation,request.asset,target.player->uuid,recipient.player?recipient.player->uuid:"",request.minor_units,request.role_mask,cap,b,session);
        auto saveRejected=[&](EcStatus rejected){
            if(cap&&b){auto actor=core->restoreActor(cap->actorUuid);if(actor.actor){auto meta=metadata(request,*cap,*b,*reason);return core->recordRejectedRequest(*actor.actor,target.player->uuid,operationName(request.operation),meta.canonicalRequestPayload,*reason,id(request.meta.idempotency_key),denialStatus(rejected),meta);}}
            audit(rejected,session,b?b->module:"unknown",operationName(request.operation),target.player->uuid);return Result{denialStatus(rejected),{},false,{}};
        };
        if(code!=EC_OK)return saveRejected(code);
        if(cap->taxMinor!=request.reserved[0]){code=EC_DENIED;return saveRejected(code);}
        if(auditOrigin!=NativeAssetAuditOrigin::None&&
           (!trustedDevelopment||b->module!="core"||nativeBinding!=id(request.meta.caller_context)||
            (request.operation!=EC_P2_OP_ASSET_ADD&&request.operation!=EC_P2_OP_ASSET_DEDUCT))){
            code=EC_DENIED;return saveRejected(code);
        }
        auto feature=roleChange?EC_P2_FEATURE_ROLES:EC_P2_FEATURE_ASSET_MUTATION;
        if(!(productionFeatures()&feature)&&!(developmentAvailable()&&(trustedDevelopment||cap->developmentOnly))){code=EC_UNSUPPORTED;return saveRejected(code);}
        if(roleChange&&(request.role_mask&~EC_P2_ROLE_MUTABLE_ALL)){code=EC_DENIED;return saveRejected(code);}
        auto meta=metadata(request,*cap,*b,*reason);
        auto prior=core->receipt(session->actor,id(request.meta.idempotency_key),meta);
        if(prior.status==Status::NotFound&&moneyChange){
            if(now()-b->window>=b->period){b->window=now();b->moneySpent=b->repSpent=0;}
            auto spent=request.asset==EC_P2_ASSET_REPUTATION?b->repSpent:b->moneySpent;auto budget=request.asset==EC_P2_ASSET_REPUTATION?b->repBudget:b->moneyBudget;
            if(request.minor_units>budget-spent){code=EC_BUDGET_EXCEEDED;return saveRejected(code);}
            if(request.meta.expected_revision){auto currentBalance=core->balance(target.player->uuid,asset(request.asset));if(currentBalance.status!=Status::Ok||currentBalance.revision!=request.meta.expected_revision){code=EC_CONFLICT;return saveRejected(code);}}
        }
        Result result;
        if(roleChange)result=core->setRole(session->actor,target.player->uuid,static_cast<Role>(std::countr_zero(request.role_mask)),request.operation==EC_P2_OP_ROLE_GRANT,*reason,id(request.meta.idempotency_key),meta);
        else if(request.operation==EC_P2_OP_TRANSFER)result=core->transfer(session->actor,recipient.player->uuid,request.minor_units,*reason,id(request.meta.idempotency_key),meta,static_cast<std::int64_t>(cap->taxMinor));
        else result=core->adjustAsset(session->actor,target.player->uuid,asset(request.asset),request.operation==EC_P2_OP_ASSET_DEDUCT?-request.minor_units:request.minor_units,*reason,id(request.meta.idempotency_key),meta,auditOrigin);
        code=status(result.status);if(result.status==Status::Conflict)result=core->recordRejectedRequest(session->actor,target.player->uuid,operationName(request.operation),meta.canonicalRequestPayload,*reason,id(request.meta.idempotency_key),Status::Conflict,meta);
        if(result.status==Status::Ok&&!result.replayed&&moneyChange){auto& spent=request.asset==EC_P2_ASSET_REPUTATION?b->repSpent:b->moneySpent;spent+=request.minor_units;}
        return result;
    }
    EcStatus consumerScope(EcCallerContext context,Binding*& binding)const{
        auto code=gate();if(code!=EC_OK)return code;if(!core)return EC_UNSUPPORTED;
        auto found=bindings.find(id(context));if(found==bindings.end()||!found->second->active)return EC_DENIED;
        binding=found->second.get();auto required=EC_MODULE_CAP_EVENTS|EC_MODULE_CAP_AUDIT;
        if((binding->caps&required)!=required||!(binding->permissions&permissionBit(EC_P2_OP_OUTBOX_READ)))return EC_DENIED;
        return (productionFeatures()&EC_P2_FEATURE_OUTBOX_CONSUMERS)||developmentAvailable()?EC_OK:EC_UNSUPPORTED;
    }
    EcStatus consumer(EcCallerContext context,EcConsumerHandle handle,Consumer*& consumerOut,Binding*& binding){
        auto code=consumerScope(context,binding);if(code!=EC_OK)return code;
        auto found=consumers.find(id(handle));if(found==consumers.end()||found->second.binding!=id(context))return EC_DENIED;
        consumerOut=&found->second;return EC_OK;
    }
    EcStatus delivery(EcCallerContext context,EcConsumerHandle handle,EcDeliveryToken token,std::uint64_t event,Consumer*& consumerOut,Delivery*& deliveryOut){
        Binding* binding=nullptr;auto code=consumer(context,handle,consumerOut,binding);if(code!=EC_OK)return code;
        auto found=deliveries.find(id(token));if(found==deliveries.end()||found->second.consumer!=id(handle)||found->second.event!=event)return EC_DENIED;
        if(found->second.expires<=now())return EC_EXPIRED;deliveryOut=&found->second;return EC_OK;
    }
    EcStatus projectEvent(const OutboxEvent& event,EcPhase2OutboxEvent& row){
        auto target=core->player(event.targetUuid);if(!target.player||!event.txId.starts_with("tx_"))return EC_STORAGE_FAILURE;
        auto payload=Json::parse(event.payload);row=dto<EcPhase2OutboxEvent>();row.event_id=static_cast<uint64_t>(event.id);row.receipt_id=parseId(std::string_view(event.txId).substr(3));row.target=playerId(target.player->playerId);row.type=event.type=="role_changed"?EC_P2_OUTBOX_ROLE_CHANGED:EC_P2_OUTBOX_ASSET_CHANGED;row.request_id=parseId(event.requestId);row.occurred_at_unix_ms=static_cast<uint64_t>(event.createdAt);
        if(row.type==EC_P2_OUTBOX_ROLE_CHANGED){row.asset=EC_P2_ASSET_NONE;row.account_revision=target.player->permissionRevision;}
        else{auto label=payload.value("asset","");if(label!="coin"&&label!="reputation")return EC_STORAGE_FAILURE;row.asset=label=="reputation"?EC_P2_ASSET_REPUTATION:EC_P2_ASSET_MONEY;auto balance=core->balance(event.targetUuid,asset(row.asset));if(balance.status!=Status::Ok)return status(balance.status);row.authoritative_balance=balance.amount;row.account_revision=balance.revision;}
        return EC_OK;
    }
    static EcStatus EC_CALL registerConsumer(const EcPhase2ConsumerRegistrationRequest* request,EcPhase2ConsumerRegistration* out)noexcept{return call([&](Impl& self)->EcStatus{
        if(!valid(request)||!valid(out)||request->reserved)return EC_INVALID_ARGUMENT;
        auto local=text(request->local_key,32);if(!local||!moduleName(*local))return EC_INVALID_ARGUMENT;
        Binding* binding=nullptr;auto code=self.consumerScope(request->caller_context,binding);if(code!=EC_OK)return code;auto bindingKey=id(request->caller_context);
        auto found=std::find_if(self.consumers.begin(),self.consumers.end(),[&](const auto& row){return row.second.binding==bindingKey&&row.second.localKey==*local;});
        if(found==self.consumers.end()){
            auto count=std::count_if(self.consumers.begin(),self.consumers.end(),[&](const auto& row){return row.second.binding==bindingKey;});if(count>=4||self.consumers.size()>=128)return EC_LIMIT_EXCEEDED;
            auto handle=randomId();auto persistent="sdk."+detail::sha256(binding->module+":"+*local);code=status(self.core->registerConsumer(persistent));if(code!=EC_OK)return code;
            found=self.consumers.emplace(id(handle),Consumer{handle,bindingKey,*local,std::move(persistent)}).first;
        }
        *out=dto<EcPhase2ConsumerRegistration>();out->consumer=found->second.handle;out->caller_generation=binding->generation;out->instance_epoch=self.epoch;return EC_OK;
    });}
    static EcStatus EC_CALL queryConsumer(const EcPhase2ConsumerQueryRequest* request,EcPhase2ConsumerBuffer* out)noexcept{return call([&](Impl& self)->EcStatus{
        if(!valid(request)||!valid(out)||request->reserved0||request->reserved1||request->limit<1||request->limit>100||out->reserved0||out->reserved1||out->capacity>100||(!out->data&&out->capacity))return EC_INVALID_ARGUMENT;
        Consumer* consumer=nullptr;Binding* binding=nullptr;auto code=self.consumer(request->caller_context,request->consumer,consumer,binding);if(code!=EC_OK)return code;
        auto events=self.core->consumerEvents(consumer->persistentName,request->limit);out->count=0;out->required=static_cast<uint32_t>(events.size());out->last_event_id=events.empty()?0:static_cast<uint64_t>(events.back().id);
        if(out->capacity<events.size())return EC_BUFFER_TOO_SMALL;self.purge();if(self.now()>UINT64_MAX-300000)return EC_LIMIT_EXCEEDED;
        std::vector<EcPhase2ConsumerEvent> rows;rows.reserve(events.size());std::size_t needed=0;auto consumerKey=id(request->consumer);
        for(const auto& event:events){auto row=EcPhase2ConsumerEvent{};code=self.projectEvent(event,row.event);if(code!=EC_OK)return code;row.retry_count=event.retryCount;row.next_attempt_at_unix_ms=static_cast<uint64_t>(event.nextAttemptAt);row.delivery_state=event.deliveryStatus=="offline"?EC_P2_DELIVERY_OFFLINE:event.deliveryStatus=="retry"?EC_P2_DELIVERY_RETRY:EC_P2_DELIVERY_PENDING;
            auto token=std::find_if(self.deliveries.begin(),self.deliveries.end(),[&](const auto& value){return value.second.consumer==consumerKey&&value.second.event==static_cast<uint64_t>(event.id)&&value.second.expires>self.now();});
            if(token==self.deliveries.end())++needed;else row.delivery=token->second.token;rows.push_back(row);
        }
        if(needed>4096-self.deliveries.size())return EC_LIMIT_EXCEEDED;
        for(auto& row:rows)if(zero(row.delivery)){row.delivery=randomId();self.deliveries.emplace(id(row.delivery),Delivery{row.delivery,consumerKey,row.event.event_id,self.now()+300000,false});}
        std::copy(rows.begin(),rows.end(),out->data);out->count=out->required;return EC_OK;
    });}
    static EcStatus EC_CALL ackConsumer(const EcPhase2ConsumerEventRequest* request)noexcept{return call([&](Impl& self)->EcStatus{
        if(!valid(request)||request->reserved||zero(request->request_id)||!request->event_id||request->event_id>static_cast<std::uint64_t>(INT64_MAX))return EC_INVALID_ARGUMENT;
        Consumer* consumer=nullptr;Delivery* delivered=nullptr;auto code=self.delivery(request->caller_context,request->consumer,request->delivery,request->event_id,consumer,delivered);if(code!=EC_OK)return code;
        if(delivered->acknowledged)return EC_OK;code=status(self.core->acknowledgeOutbox(consumer->persistentName,static_cast<int64_t>(request->event_id)));if(code==EC_OK)delivered->acknowledged=true;return code;
    });}
    static EcStatus EC_CALL retryConsumer(const EcPhase2ConsumerRetryRequest* request)noexcept{return call([&](Impl& self)->EcStatus{
        if(!valid(request)||request->reserved[0]||request->reserved[1]||zero(request->request_id)||!request->event_id||request->event_id>static_cast<std::uint64_t>(INT64_MAX)||request->delay_ms>86400000)return EC_INVALID_ARGUMENT;
        auto error=text(request->error,512);if(!error)return EC_INVALID_UTF8;
        Consumer* consumer=nullptr;Delivery* delivered=nullptr;auto code=self.delivery(request->caller_context,request->consumer,request->delivery,request->event_id,consumer,delivered);if(code!=EC_OK)return code;if(delivered->acknowledged)return EC_CONFLICT;
        return status(self.core->recordOutboxAttempt(consumer->persistentName,static_cast<int64_t>(request->event_id),*error,static_cast<int64_t>(request->delay_ms)));
    });}
    static EcStatus EC_CALL getFeatures(EcPhase2FeatureInfo* out)noexcept{return call([&](Impl& self)->EcStatus{if(!valid(out))return EC_INVALID_ARGUMENT;auto code=self.gate();if(code!=EC_OK)return code;*out=dto<EcPhase2FeatureInfo>();out->instance_epoch=self.epoch;out->lifecycle=EC_LIFECYCLE_READY;out->domain_thread_model=EC_THREAD_DOMAIN_GAME_THREAD;out->implemented=self.core?EC_P2_FEATURE_ALL:0;out->development_only=self.developmentAvailable()&&self.core?EC_P2_FEATURE_ALL:0;out->enabled=self.productionFeatures();return EC_OK;});}
    EcStatus production(const EcPhase2RequestMeta& meta,std::uint64_t feature)const{
        auto code=gate();if(code!=EC_OK)return code;if(!core)return EC_UNSUPPORTED;
        auto cap=capabilities.find(id(meta.capability));if(cap==capabilities.end())return EC_DENIED;
        auto b=bindings.find(id(meta.caller_context));if(b==bindings.end()||!b->second->active||cap->second.binding!=b->first)return EC_DENIED;
        if(cap->second.expires<=now())return EC_EXPIRED;
        auto s=sessions.find(cap->second.actorUuid);if(s==sessions.end()||!s->second.online||s->second.generation!=cap->second.session)return EC_REVOKED;
        auto actor=core->player(s->second.actor.playerId());if(!actor.player||actor.player->identityVersion!=cap->second.identityRevision||actor.player->permissionRevision!=cap->second.roleRevision)return EC_REVOKED;
        return (productionFeatures()&feature)==feature||(developmentAvailable()&&cap->second.developmentOnly)?EC_OK:EC_UNSUPPORTED;
    }
    static EcStatus EC_CALL registerRoute(const EcPhase2CommandRouteRequest* request)noexcept{return call([&](Impl& self)->EcStatus{
        auto code=self.gate();if(code!=EC_OK)return code;if(!self.core)return EC_UNSUPPORTED;
        if(!valid(request)||request->reserved||!request->callback||!request->operation_mask||(request->operation_mask&~EC_P2_PERMISSION_ALL))return EC_INVALID_ARGUMENT;
        auto name=text(request->route_id,64);if(!name||!moduleName(*name))return EC_INVALID_ARGUMENT;
        auto b=self.bindings.find(id(request->caller_context));if(b==self.bindings.end()||!b->second->active)return EC_DENIED;
        if(request->operation_mask&~b->second->permissions)return EC_DENIED;
        for(unsigned op=1;op<=11;++op)if(request->operation_mask&permissionBit(op)){
            auto cap=moduleCap(op,EC_P2_ASSET_MONEY);if(op==EC_P2_OP_ASSET_READ||op==EC_P2_OP_ASSET_ADD||op==EC_P2_OP_ASSET_DEDUCT)cap|=EC_MODULE_CAP_REPUTATION;
            if(!(b->second->caps&cap))return EC_DENIED;
        }
        if(*name=="market-buy"&&b->second->module=="commerce"&&
           request->operation_mask!=permissionBit(EC_P2_OP_ASSET_READ))return EC_DENIED;
        auto key=b->first+"/"+*name;if(self.routes.contains(key))return EC_CONFLICT;
        auto count=std::count_if(self.routes.begin(),self.routes.end(),[&](const auto& row){return row.second.binding==b->first;});
        const auto limit=b->second->module=="commerce"?18:b->second->module=="life"?24:16;
        if(count>=limit||self.routes.size()>=128)return EC_LIMIT_EXCEEDED;
        self.routes.emplace(key,Route{b->first,*name,request->operation_mask,request->callback,request->user,0});return EC_OK;
    });}
    static EcStatus EC_CALL unregisterRoute(const EcPhase2RouteRemovalRequest* request)noexcept{return call([&](Impl& self)->EcStatus{
        auto code=self.gate();if(code!=EC_OK)return code;if(!valid(request)||request->reserved)return EC_INVALID_ARGUMENT;
        auto name=text(request->route_id,64);if(!name||!moduleName(*name))return EC_INVALID_ARGUMENT;
        auto b=self.bindings.find(id(request->caller_context));if(b==self.bindings.end()||!b->second->active)return EC_DENIED;
        auto found=self.routes.find(b->first+"/"+*name);if(found==self.routes.end())return EC_NOT_FOUND;
        if(found->second.active)return EC_CONFLICT;self.routes.erase(found);return EC_OK;
    });}
    static EcStatus EC_CALL authorizeInvocation(const EcPhase2InvocationAuthorization* request,EcPhase2InvocationGrant* out)noexcept{return call([&](Impl& self)->EcStatus{
        auto run=[&]()->EcStatus{
        auto code=self.gate();if(code!=EC_OK)return code;if(!self.core)return EC_UNSUPPORTED;
        if(!valid(request)||!valid(out)||!permissionBit(request->operation))return EC_INVALID_ARGUMENT;
        const bool contentManage=request->reserved[1]==EC_P2_CONTENT_MANAGE_V1;
        if(contentManage){
            if(request->reserved[0]||request->asset||request->role_mask||request->minor_units||
               request->expected_revision||request->operation!=EC_P2_OP_PERMISSION_CHECK||
               !zero(request->recipient))return EC_INVALID_ARGUMENT;
        }else if(!validWithholding(*request))return EC_INVALID_ARGUMENT;
        auto inv=self.invocations.find(id(request->invocation));if(inv==self.invocations.end())return EC_REVOKED;
        auto b=self.bindings.find(id(request->caller_context));if(b==self.bindings.end()||!b->second->active||inv->second.binding!=b->first)return EC_DENIED;
        if(request->reserved[0]&&b->second->module!="commerce")return EC_DENIED;
        if(contentManage&&b->second->module!="content")return EC_DENIED;
        auto& ticket=inv->second;if(ticket.expires<=self.now())return EC_EXPIRED;
        auto s=self.sessions.find(ticket.actorUuid);if(s==self.sessions.end()||!s->second.online||s->second.generation!=ticket.session)return EC_REVOKED;
        auto actor=self.core->player(s->second.actor.playerId());if(!actor.player||actor.player->identityVersion!=ticket.identityRevision||actor.player->permissionRevision!=ticket.roleRevision||b->second->generation!=ticket.generation)return EC_REVOKED;
        if(!(ticket.operations&permissionBit(request->operation)))return EC_DENIED;
        if(contentManage&&(!equal(request->target,playerId(s->second.actor.playerId()))||
                           !self.core->hasPermission(s->second.actor,Permission::ContentManage)))return EC_DENIED;
        auto target=self.core->player(playerKey(request->target));if(!target.player)return EC_NOT_FOUND;
        auto op=request->operation;bool mutation=op==EC_P2_OP_ASSET_ADD||op==EC_P2_OP_ASSET_DEDUCT||op==EC_P2_OP_TRANSFER;
        bool roles=op==EC_P2_OP_ROLE_GRANT||op==EC_P2_OP_ROLE_REVOKE;
        if(roles&&(request->asset||request->minor_units||!zero(request->recipient)||!std::has_single_bit(request->role_mask)||(request->role_mask&~EC_P2_ROLE_MUTABLE_ALL)))return EC_DENIED;
        if(mutation&&((request->asset!=1&&request->asset!=2)||request->minor_units<=0||request->role_mask||(op!=EC_P2_OP_TRANSFER&&!zero(request->recipient))||(op==EC_P2_OP_TRANSFER&&(request->asset!=1||zero(request->recipient)))))return EC_INVALID_ARGUMENT;
        if(!mutation&&!roles&&op!=EC_P2_OP_PERMISSION_CHECK&&(request->minor_units||request->role_mask||!zero(request->recipient)))return EC_INVALID_ARGUMENT;
        if(op==EC_P2_OP_PERMISSION_CHECK&&(request->minor_units<0||!zero(request->recipient)||(request->role_mask&&(!std::has_single_bit(request->role_mask)||(request->role_mask&~EC_P2_ROLE_ALL)))))return EC_INVALID_ARGUMENT;
        if(op==EC_P2_OP_ASSET_READ&&(request->asset!=1&&request->asset!=2))return EC_INVALID_ARGUMENT;
        if((op==EC_P2_OP_IDENTITY_READ||op==EC_P2_OP_ROLE_READ||op==EC_P2_OP_RECEIPT_READ||op==EC_P2_OP_OUTBOX_READ)&&request->asset)return EC_INVALID_ARGUMENT;
        if(op==EC_P2_OP_PERMISSION_CHECK&&request->asset>2)return EC_INVALID_ARGUMENT;
        if(op==EC_P2_OP_RECEIPT_READ||op==EC_P2_OP_OUTBOX_READ){if(target.player->uuid!=s->second.actor.uuid())return EC_DENIED;}
        else if(!mutation&&!roles&&!self.readTarget(s->second,*target.player)&&!(op==EC_P2_OP_ASSET_READ&&self.core->hasRole(s->second.actor,Role::EconomyManager)))return EC_DENIED;
        auto recipient=zero(request->recipient)?PlayerResult{}:self.core->player(playerKey(request->recipient));if(!zero(request->recipient)&&!recipient.player)return EC_NOT_FOUND;
        auto key=self.issue(s->second,b->first,op,request->asset,target.player->uuid,recipient.player?recipient.player->uuid:"",request->minor_units,request->role_mask);
        auto& grant=self.capabilities.at(key);grant.expectedRevision=request->expected_revision;grant.developmentOnly=ticket.developmentOnly&&self.developmentAvailable();
        grant.taxMinor=request->reserved[0];
        EcPhase2RequestMeta meta{sizeof(meta),1,b->second->table.caller_context,grant.token,{},{},request->expected_revision,0};Capability* cap=nullptr;Binding* approved=nullptr;Session* subject=nullptr;
        code=self.authorize(meta,sizeof(meta),op,request->asset,target.player->uuid,recipient.player?recipient.player->uuid:"",request->minor_units,request->role_mask,cap,approved,subject);
        if(code!=EC_OK){self.capabilities.erase(key);return code;}
        if(mutation){if(self.now()-approved->window>=approved->period){approved->window=self.now();approved->moneySpent=approved->repSpent=0;}auto spent=request->asset==2?approved->repSpent:approved->moneySpent;auto budget=request->asset==2?approved->repBudget:approved->moneyBudget;if(request->minor_units>budget-spent){self.capabilities.erase(key);return EC_BUDGET_EXCEEDED;}}
        *out=dto<EcPhase2InvocationGrant>();out->capability=grant.token;out->subject=playerId(s->second.actor.playerId());out->issued_at_steady_ms=grant.issuedAt;out->expires_at_steady_ms=grant.expires;out->caller_generation=approved->generation;if(grant.developmentOnly)out->flags=EC_P2_CAPABILITY_DEVELOPMENT_ONLY;return EC_OK;
        };auto result=run();
        if(result!=EC_OK&&valid(request)&&self.core&&self.gate()==EC_OK){auto inv=self.invocations.find(id(request->invocation));if(inv!=self.invocations.end()){auto b=self.bindings.find(inv->second.binding);if(b!=self.bindings.end())self.core->auditDenied({inv->second.actorUuid,b->second->module,"invocation.authorize",playerKey(request->target),"Core invocation authorization rejected",inv->second.requestId,{},denialStatus(result),inv->second.roleRevision});}}
        return result;
    });}
    static EcStatus EC_CALL readIdentity(const EcPhase2QueryRequest* request,EcPhase2IdentitySnapshot* out,EcUtf8Buffer* name)noexcept{return call([&](Impl& self)->EcStatus{if(!request||!valid(out)||!name||request->reserved)return EC_INVALID_ARGUMENT;auto code=self.production(request->meta,EC_P2_FEATURE_IDENTITY);if(code!=EC_OK)return code;return self.identity(*request,*out,name);});}
    EcStatus identity(const EcPhase2QueryRequest& request,EcPhase2IdentitySnapshot& out,EcUtf8Buffer* display){
        auto target=core->player(playerKey(request.target));if(!target.player)return EC_NOT_FOUND;Capability* cap=nullptr;Binding* binding=nullptr;Session* session=nullptr;
        auto code=authorize(request.meta,sizeof(request),EC_P2_OP_IDENTITY_READ,0,target.player->uuid,"",0,0,cap,binding,session);if(code!=EC_OK)return code;
        if(request.meta.expected_revision&&request.meta.expected_revision!=target.player->identityVersion)return EC_CONFLICT;
        code=buffer(display,target.player->displayName);if(code!=EC_OK)return code;
        out=dto<EcPhase2IdentitySnapshot>();out.player_id=playerId(target.player->playerId);out.uuid=uuid(target.player->uuid);
        std::from_chars(target.player->xuid.data(),target.player->xuid.data()+target.player->xuid.size(),out.xuid);
        out.first_seen_unix_ms=target.player->firstSeen;out.last_seen_unix_ms=target.player->lastSeen;out.identity_revision=target.player->identityVersion;out.role_revision=target.player->permissionRevision;
        auto online=sessions.find(target.player->uuid);if(online!=sessions.end()&&online->second.online){out.flags|=EC_P2_IDENTITY_ONLINE;out.session_generation=online->second.generation;}
        auto actor=core->restoreActor(target.player->uuid);if(actor.actor&&core->hasRole(*actor.actor,Role::Owner))out.flags|=EC_P2_IDENTITY_OWNER;return EC_OK;
    }
    static EcStatus EC_CALL readRoles(const EcPhase2QueryRequest* request,EcPhase2RoleSnapshot* out)noexcept{return call([&](Impl& self)->EcStatus{if(!request||!valid(out)||request->reserved)return EC_INVALID_ARGUMENT;auto code=self.production(request->meta,EC_P2_FEATURE_ROLES);if(code!=EC_OK)return code;auto target=self.core->restoreActor(playerKey(request->target));if(!target.actor)return EC_NOT_FOUND;Capability* cap=nullptr;Binding* b=nullptr;Session* s=nullptr;code=self.authorize(request->meta,sizeof(*request),EC_P2_OP_ROLE_READ,0,target.actor->uuid(),"",0,0,cap,b,s);if(code!=EC_OK)return code;*out=dto<EcPhase2RoleSnapshot>();out->player_id=request->target;out->role_revision=self.core->permissionRevision(target.actor->uuid()).value_or(0);for(unsigned i=0;i<13;++i)if(self.core->hasRole(*target.actor,static_cast<Role>(i)))out->role_mask|=UINT64_C(1)<<i;for(unsigned operation=1;operation<=11;++operation)if(self.core->hasPermission(*target.actor,permission(operation,0)))out->permission_mask|=permissionBit(operation);return EC_OK;});}
    static EcStatus EC_CALL checkPermission(const EcPhase2PermissionRequest* request,EcPhase2PermissionDecision* out)noexcept{return call([&](Impl& self)->EcStatus{if(!request||!valid(out)||request->reserved||!permissionBit(request->operation))return EC_INVALID_ARGUMENT;auto code=self.production(request->meta,EC_P2_FEATURE_PERMISSIONS);if(code!=EC_OK)return code;auto target=self.core->player(playerKey(request->target));if(!target.player)return EC_NOT_FOUND;Capability* cap=nullptr;Binding* b=nullptr;Session* s=nullptr;code=self.authorize(request->meta,sizeof(*request),EC_P2_OP_PERMISSION_CHECK,request->asset,target.player->uuid,"",request->minor_units,request->role_mask,cap,b,s);if(code!=EC_OK)return code;if(!equal(request->subject,playerId(s->actor.playerId())))return EC_DENIED;*out=dto<EcPhase2PermissionDecision>();out->subject=request->subject;out->allowed=self.core->hasPermission(s->actor,permission(request->operation,request->asset));out->result=out->allowed?EC_OK:EC_DENIED;out->role_revision=cap->roleRevision;out->identity_revision=cap->identityRevision;out->session_generation=cap->session;return EC_OK;});}
    static EcStatus EC_CALL readAsset(const EcPhase2AssetRequest* request,EcPhase2AssetSnapshot* out)noexcept{return call([&](Impl& self)->EcStatus{if(!request||!valid(out)||request->reserved0||request->reserved1||(request->asset!=1&&request->asset!=2))return EC_INVALID_ARGUMENT;auto code=self.production(request->meta,EC_P2_FEATURE_ASSET_READ);if(code!=EC_OK)return code;auto target=self.core->player(playerKey(request->target));if(!target.player)return EC_NOT_FOUND;Capability* cap=nullptr;Binding* b=nullptr;Session* s=nullptr;code=self.authorize(request->meta,sizeof(*request),EC_P2_OP_ASSET_READ,request->asset,target.player->uuid,"",0,0,cap,b,s);if(code!=EC_OK)return code;auto balance=self.core->balance(target.player->uuid,asset(request->asset));if(balance.status!=Status::Ok)return status(balance.status);*out=dto<EcPhase2AssetSnapshot>();out->player_id=request->target;out->asset=request->asset;out->minor_units=balance.amount;out->account_revision=balance.revision;return EC_OK;});}
    EcStatus bankSubject(const EcPhase2AssetRequest& request,bool leaders,Session*& session) {
        if(request.reserved0||request.reserved1||request.asset!=EC_P2_ASSET_MONEY)
            return EC_INVALID_ARGUMENT;
        const auto features=EC_P2_FEATURE_ASSET_READ|(leaders?EC_P2_FEATURE_IDENTITY:0);
        auto code=production(request.meta,features);
        if(code!=EC_OK)return code;
        // Even an owner/admin grant for another player is not a bank grant.
        // Resolve only the existing capability subject, never a user-specified ID.
        const auto& scope=capabilities.at(id(request.meta.capability));
        Capability* grant=nullptr;
        Binding* binding=nullptr;
        code=authorize(request.meta,sizeof(request),EC_P2_OP_ASSET_READ,EC_P2_ASSET_MONEY,
                       scope.actorUuid,"",0,0,grant,binding,session);
        if(code!=EC_OK)return code;
        if(!equal(request.target,playerId(session->actor.playerId())))return EC_DENIED;
        if(leaders&&(!(binding->caps&EC_MODULE_CAP_PLAYER_READ)||
                     !(binding->permissions&permissionBit(EC_P2_OP_IDENTITY_READ))||
                     !core->hasPermission(session->actor,Permission::IdentityRead)))return EC_DENIED;
        return EC_OK;
    }
    static EcStatus EC_CALL readCoinLeaders(const EcPhase2AssetRequest* request,EcPhase2CoinLeaders* out)noexcept {
        return call([&](Impl& self)->EcStatus{
            if(!request||!valid(out))return EC_INVALID_ARGUMENT;
            *out=dto<EcPhase2CoinLeaders>();
            Session* session=nullptr;
            auto code=self.bankSubject(*request,true,session);
            if(code!=EC_OK)return code;
            const auto page=self.core->coinLeaders();
            if(page.status!=Status::Ok)return status(page.status);
            static_assert(bankPageSize==EC_PHASE2_BANK_PAGE_SIZE);
            if(page.names.size()>EC_PHASE2_BANK_PAGE_SIZE)return EC_STORAGE_FAILURE;
            auto result=dto<EcPhase2CoinLeaders>();
            for(const auto& name:page.names){
                if(name.empty()||name.size()>EC_PHASE2_MAX_NAME_UTF8_BYTES)return EC_STORAGE_FAILURE;
                auto& row=result.rows[result.count++];
                row.name_length=static_cast<uint32_t>(name.size());
                std::memcpy(row.name,name.data(),name.size());
            }
            *out=result;
            return EC_OK;
        });
    }
    static EcStatus EC_CALL readCoinLedger(const EcPhase2AssetRequest* request,EcPhase2CoinLedger* out)noexcept {
        return call([&](Impl& self)->EcStatus{
            if(!request||!valid(out))return EC_INVALID_ARGUMENT;
            *out=dto<EcPhase2CoinLedger>();
            Session* session=nullptr;
            auto code=self.bankSubject(*request,false,session);
            if(code!=EC_OK)return code;
            const auto page=self.core->coinLedger(session->actor);
            if(page.status!=Status::Ok)return status(page.status);
            if(page.rows.size()>EC_PHASE2_BANK_PAGE_SIZE)return EC_STORAGE_FAILURE;
            for(const auto& entry:page.rows)
                out->rows[out->count++]={entry.timeMs,entry.delta,entry.balanceAfter};
            return EC_OK;
        });
    }
    void submission(const Result& result,EcStatus code,const EcPhase2MutationRequest& request,EcPhase2Submission& out){out=dto<EcPhase2Submission>();out.request_id=request.meta.request_id;out.result=code;out.state=code==EC_OK?EC_RECEIPT_COMMITTED:EC_RECEIPT_REJECTED;out.accepted_at_unix_ms=wall();if(result.replayed)out.flags|=EC_P2_SUBMISSION_REPLAYED;if(!result.receipt.empty()){auto json=Json::parse(result.receipt);auto tx=json.value("transactionId","");if(tx.starts_with("tx_"))out.receipt_id=parseId(std::string_view(tx).substr(3));}}
    bool giftEscrowAvailable() const {
        return (productionFeatures()&EC_P2_FEATURE_COIN_GIFT_ESCROW) || developmentAvailable();
    }
    EcStatus checkedCommerceInvocation(EcCallerContext caller,EcInvocationToken token,
                                       std::uint64_t feature,Binding*& binding,
                                       Invocation*& ticket,Session*& session,
                                       std::uint64_t routeOperations=UINT64_C(1)<<(EC_P2_OP_ASSET_READ-1)) {
        auto code=gate();
        if(code!=EC_OK)return code;
        if(!core || (!(productionFeatures()&feature)&&!developmentAvailable()))return EC_UNSUPPORTED;
        auto b=bindings.find(id(caller));
        auto i=invocations.find(id(token));
        if(b==bindings.end()||!b->second->active||b->second->module!="commerce"||
           i==invocations.end()||i->second.binding!=b->first)
            return EC_DENIED;
        binding=b->second.get();
        ticket=&i->second;
        if(ticket->expires<=now())return EC_EXPIRED;
        if(!(binding->caps&EC_MODULE_CAP_MONEY)||
           (binding->permissions&routeOperations)!=routeOperations||ticket->operations!=routeOperations)
            return EC_DENIED;
        if(!(productionFeatures()&feature)&&!ticket->developmentOnly)return EC_UNSUPPORTED;
        auto s=sessions.find(ticket->actorUuid);
        if(s==sessions.end()||!s->second.online||s->second.generation!=ticket->session||
           ticket->generation!=binding->generation)
            return EC_REVOKED;
        auto snapshot=core->player(s->second.actor.playerId());
        if(!snapshot.player||snapshot.player->identityVersion!=ticket->identityRevision||
           snapshot.player->permissionRevision!=ticket->roleRevision)
            return EC_REVOKED;
        session=&s->second;
        return EC_OK;
    }

    EcStatus authorizeCommerceDebit(Binding& binding,const Actor& actor,
                                     std::string_view key,int64_t debit) {
        const auto existing=core->receipt(actor,key,{"commerce"});
        if(existing.status==Status::StorageError||existing.status==Status::Busy)
            return status(existing.status);
        // Existing keys must reach the canonical Core replay/conflict check even if
        // the current budget is exhausted. Only an entirely new spend uses budget.
        if(existing.status!=Status::NotFound)return EC_OK;
        if(now()-binding.window>=binding.period){
            binding.window=now();binding.moneySpent=binding.repSpent=0;
        }
        if(debit>binding.moneyLimit||debit>binding.moneyBudget-binding.moneySpent)
            return EC_BUDGET_EXCEEDED;
        return EC_OK;
    }
    static EcStatus EC_CALL submitCoinGift(const EcPhase2CoinGiftRequest* request,
                                          EcPhase2CoinGiftResult* out) noexcept {
        return call([&](Impl& self)->EcStatus{
            if(!valid(request)||!valid(out)||request->reserved)return EC_INVALID_ARGUMENT;
            Binding* b=nullptr;
            Invocation* i=nullptr;
            Session* session=nullptr;
            auto code=self.checkedCommerceInvocation(request->caller_context,request->invocation,
                EC_P2_FEATURE_COIN_GIFT_ESCROW,b,i,session);
            if(code!=EC_OK)return code;
            if(i->route!="gift"&&i->route!="gift-claim")return EC_DENIED;
            auto& binding=*b;
            const auto& ticket=*i;
            const auto& actor=session->actor;
            const std::string_view args=ticket.arguments;
            Result result;
            if(ticket.route=="gift"){
                const auto split=args.find(' ');
                if(split==std::string_view::npos)return EC_INVALID_ARGUMENT;
                auto shares=args.substr(0,split), slotsText=args.substr(split+1);
                int64_t share{};
                unsigned slots{};
                const auto a=std::from_chars(shares.data(),shares.data()+shares.size(),share);
                const auto n=std::from_chars(slotsText.data(),slotsText.data()+slotsText.size(),slots);
                if(a.ec!=std::errc{}||a.ptr!=shares.data()+shares.size()||
                   n.ec!=std::errc{}||n.ptr!=slotsText.data()+slotsText.size()||
                   slots<giftMinSlots||slots>giftMaxSlots||share<giftMinShareMinor||share>giftMaxTotalMinor/slots)
                    return EC_INVALID_ARGUMENT;
                const auto principal=share*slots;
                const auto debit=principal+principal*giftFeePermille/1000;
                code=self.authorizeCommerceDebit(binding,actor,ticket.requestId,debit);
                if(code!=EC_OK)return code;
                result=self.core->fundGift(actor,share,slots,ticket.requestId,ticket.roleRevision);
                if(result.status==Status::Ok&&!result.replayed)binding.moneySpent+=debit;
            } else {
                const bool recover=args.starts_with("recover ");
                const auto token=recover?args.substr(8):args;
                const auto gift=parseId(token);
                if(token.size()!=32||zero(gift)||id(gift)!=token)return EC_INVALID_ARGUMENT;
                // Recovery never creates a claim or money write. Both paths are
                // restricted to the authenticated recipient in the Core ticket.
                result=recover?self.core->readGiftClaim(actor,"tx_"+id(gift)):
                    self.core->claimGift(actor,"tx_"+id(gift),ticket.requestId,ticket.roleRevision);
            }
            *out=dto<EcPhase2CoinGiftResult>();
            if(result.status!=Status::Ok)return status(result.status);
            auto receipt=Json::parse(result.receipt);
            const auto tx=receipt.at("transactionId").get<std::string>();
            const auto gift=receipt.at("giftId").get<std::string>();
            if(tx.size()!=35||gift.size()!=35||!tx.starts_with("tx_")||!gift.starts_with("tx_"))
                return EC_STORAGE_FAILURE;
            out->gift_id=parseId(std::string_view(gift).substr(3));
            out->receipt_id=parseId(std::string_view(tx).substr(3));
            if(zero(out->gift_id)||zero(out->receipt_id))return EC_STORAGE_FAILURE;
            out->principal_minor=receipt.at("minorUnits").get<int64_t>();
            out->fee_minor=receipt.at("feeMinor").get<int64_t>();
            out->expires_at_unix_ms=receipt.at("expiresAt").get<uint64_t>();
            if(result.replayed)out->flags=EC_P2_SUBMISSION_REPLAYED;
            return EC_OK;
        });
    }
    static bool marketPositive(std::string_view value,std::int64_t& amount) {
        if(value.empty()||value.front()<'1'||value.front()>'9')return false;
        const auto end=std::from_chars(value.data(),value.data()+value.size(),amount);
        return end.ec==std::errc{}&&end.ptr==value.data()+value.size()&&amount>0;
    }
    static bool marketItem(std::string_view item) {
        return item.starts_with("minecraft:")&&item.size()>10&&item.size()<=74&&
               std::all_of(item.begin()+10,item.end(),[](char c){
                   return (c>='a'&&c<='z')||(c>='0'&&c<='9')||c=='_';
               });
    }
    static Json marketDebitPayload(const Actor& actor,std::int64_t order,std::string_view item,
                                   std::int64_t quantity,std::int64_t total) {
        return {{"operation",EC_P2_OP_ASSET_DEDUCT},{"asset",EC_P2_ASSET_MONEY},
                {"target",id(playerId(actor.playerId()))},{"recipient",id({})},
                {"minorUnits",total},{"roleMask",0},{"expectedRevision",0},
                {"orderId",order},{"item",item},{"quantity",quantity}};
    }
    static EcStatus EC_CALL submitMarketDebit(const EcPhase2MarketDebitRequest* request,
                                               EcPhase2MarketDebitResult* out) noexcept {
        return call([&](Impl& self)->EcStatus{
            if(!valid(request)||!valid(out)||request->reserved)return EC_INVALID_ARGUMENT;
            Binding* binding=nullptr;
            Invocation* ticket=nullptr;
            Session* session=nullptr;
            auto code=self.checkedCommerceInvocation(request->caller_context,request->invocation,
                EC_P2_FEATURE_SYSTEM_MARKET_DEBIT,binding,ticket,session);
            if(code!=EC_OK)return code;
            if(ticket->route!="market-buy")return EC_DENIED;
            // The command copied by Core is the maximum authority. The module cannot
            // substitute a different quote, SKU or quantity in the debit request.
            std::array<std::string_view,4> fields{};
            std::string_view remainder=ticket->arguments;
            for(std::size_t i=0;i<fields.size();++i){
                const auto split=remainder.find(' ');
                if((i+1==fields.size())!=(split==remainder.npos))return EC_INVALID_ARGUMENT;
                fields[i]=remainder.substr(0,split);
                if(fields[i].empty())return EC_INVALID_ARGUMENT;
                if(split!=remainder.npos)remainder.remove_prefix(split+1);
            }
            const auto item=fields[1];
            int64_t order{},quantity{},total{};
            if(!marketItem(item)||!marketPositive(fields[0],order)||
               !marketPositive(fields[2],quantity)||quantity>64||
               !marketPositive(fields[3],total)||total%quantity)return EC_INVALID_ARGUMENT;
            // The buyer and order id scope the durable key. A fresh Native request
            // id is merely attribution, so resuming this order cannot charge twice.
            const auto key=marketOrderKey(order);
            const auto& actor=session->actor;
            code=self.authorizeCommerceDebit(*binding,actor,key,total);
            if(code!=EC_OK)return code;
            const auto payload=marketDebitPayload(actor,order,item,quantity,total);
            const auto debit=self.core->marketDebit(actor,order,total,
                {"commerce","market.debit",ticket->requestId,ticket->roleRevision,payload.dump()});
            *out=dto<EcPhase2MarketDebitResult>();
            if(debit.status!=Status::Ok)return status(debit.status);
            if(!debit.replayed)binding->moneySpent+=total;
            const auto receipt=Json::parse(debit.receipt);
            const auto tx=receipt.at("transactionId").get<std::string>();
            if(tx.size()!=35||!tx.starts_with("tx_")||
               receipt.at("request").at("minorUnits").get<int64_t>()!=total)
                return EC_STORAGE_FAILURE;
            out->receipt_id=parseId(std::string_view(tx).substr(3));
            if(zero(out->receipt_id))return EC_STORAGE_FAILURE;
            out->minor_units=total;
            if(debit.replayed)out->flags=EC_P2_SUBMISSION_REPLAYED;
            return EC_OK;
        });
    }
    static EcStatus EC_CALL readMarketDebitReceipt(const EcPhase2MarketReceiptRequest* request,
                                                   EcPhase2MarketReceiptResult* out) noexcept {
        return call([&](Impl& self)->EcStatus{
            if(!valid(request)||!valid(out)||request->reserved)return EC_INVALID_ARGUMENT;
            Binding* binding=nullptr;
            Invocation* ticket=nullptr;
            Session* session=nullptr;
            constexpr auto reads=(UINT64_C(1)<<(EC_P2_OP_ASSET_READ-1))|
                                 (UINT64_C(1)<<(EC_P2_OP_ROLE_READ-1));
            const auto access=self.checkedCommerceInvocation(request->caller_context,request->invocation,
                EC_P2_FEATURE_SYSTEM_MARKET_DEBIT,binding,ticket,session,reads);
            if(access!=EC_OK)return access;
            if(ticket->route!="market")return EC_DENIED;
            std::string_view args=ticket->arguments;
            if(args.starts_with("receipt ")||args.starts_with("recover "))args.remove_prefix(8);
            else if(args.starts_with("close-rejected "))args.remove_prefix(15);
            else return EC_DENIED;
            int64_t order{};
            const auto quantity=request->expected_quantity,total=request->expected_total_minor;
            const auto item=text(request->expected_item,74);
            if(!marketPositive(args,order)||!item||!marketItem(*item)||
               quantity<1||quantity>64||total<1||total>1000000||total%quantity)return EC_INVALID_ARGUMENT;
            const auto& actor=session->actor;
            const auto expected=marketDebitPayload(actor,order,*item,quantity,total);
            const auto canonical=expected.dump();
            // Never call replay or mutation: the presence of a transaction and
            // its original outcome are established by a single Core-owned SELECT.
            const auto lookup=self.core->marketDebitReceipt(actor,order,canonical);
            if(lookup.receipt.empty())return lookup.status==Status::Ok?EC_STORAGE_FAILURE:status(lookup.status);
            const bool committed=lookup.status==Status::Ok;
            try {
                const auto receipt=Json::parse(lookup.receipt);
                const auto tx=receipt.at("transactionId").get<std::string>();
                if(tx.size()!=35||!tx.starts_with("tx_")||receipt.at("operation")!="market_debit"||
                   receipt.at("moduleId")!="commerce"||receipt.at("idempotencyKey")!=marketOrderKey(order)||
                   receipt.at("targetUuid")!=actor.uuid()||receipt.at("request")!=expected||
                   receipt.at("requestHash")!=detail::sha256(canonical)||
                   receipt.at("status")!=(committed?"committed":"rejected")||
                   (committed&&(receipt.at("asset")!="coin"||!receipt.at("amount").is_number_integer()||
                               receipt.at("amount").get<int64_t>()!=-total))||
                   (!committed&&receipt.at("result")!=name(lookup.status)))
                    return EC_STORAGE_FAILURE;
                auto result=dto<EcPhase2MarketReceiptResult>();
                result.receipt_id=parseId(std::string_view(tx).substr(3));
                if(zero(result.receipt_id))return EC_STORAGE_FAILURE;
                result.state=committed?EC_RECEIPT_COMMITTED:EC_RECEIPT_REJECTED;
                result.result=status(lookup.status);
                result.minor_units=committed?total:0;
                *out=result;
                return EC_OK;
            } catch(const Json::exception&) { return EC_STORAGE_FAILURE; }
        });
    }
    static EcStatus EC_CALL readAcquisitionCredit(const EcPhase2AcquisitionReceiptRequest* request,
                                                   EcPhase2AcquisitionReceiptResult* out) noexcept {
        return call([&](Impl& self)->EcStatus {
            if(!valid(request)||!valid(out)||request->reserved||
               zero(request->expected_seller)||request->expected_minor_units<=0)
                return EC_INVALID_ARGUMENT;
            Binding* binding=nullptr;
            Invocation* ticket=nullptr;
            Session* session=nullptr;
            constexpr auto operations=(UINT64_C(1)<<(EC_P2_OP_ROLE_READ-1))|
                (UINT64_C(1)<<(EC_P2_OP_ASSET_ADD-1))|(UINT64_C(1)<<(EC_P2_OP_RECEIPT_READ-1));
            const auto access=self.checkedCommerceInvocation(request->caller_context,request->invocation,
                EC_P2_FEATURE_RECEIPTS,binding,ticket,session,operations);
            if(access!=EC_OK)return access;
            if(ticket->route!="acquire-approve"||!(binding->caps&EC_MODULE_CAP_AUDIT)||
               !self.core->hasRole(session->actor,Role::Owner))return EC_DENIED;
            std::string_view args=ticket->arguments;
            const auto rejected=args.size()>23&&args.starts_with("close-rejected ")&&args.ends_with(" confirm");
            if(rejected){args.remove_prefix(15); args.remove_suffix(8);}
            else if(args.starts_with("proof "))args.remove_prefix(6);
            else if(args.starts_with("recover "))args.remove_prefix(8);
            else return EC_DENIED;
            std::int64_t order{};
            if(!marketPositive(args,order))return EC_INVALID_ARGUMENT;
            const auto seller=self.core->player(playerKey(request->expected_seller));
            if(seller.status!=Status::Ok||!seller.player)
                return seller.status==Status::Ok?EC_STORAGE_FAILURE:status(seller.status);
            const auto key=id({static_cast<uint64_t>(order),EC_PHASE2_ACQUISITION_KEY_DOMAIN});
            // Reconstruct the original signed amount, fields and unchanged reason.
            // No authorization grant, submit/replay path or wallet query is entered.
            EcPhase2MutationRequest original{};
            original.operation=EC_P2_OP_ASSET_ADD;original.asset=EC_P2_ASSET_MONEY;
            original.target=request->expected_seller;original.minor_units=request->expected_minor_units;
            const auto expected=self.canonical(original,"Commerce acquisition approved");
            const auto canonical=expected.dump();
            const auto proof=self.core->acquisitionCreditReceipt(session->actor,key,seller.player->uuid,
                                                                original.minor_units,canonical,rejected);
            if(proof.status!=Status::Ok)return status(proof.status);
            try {
                const auto receipt=Json::parse(proof.receipt);
                const auto tx=receipt.at("transactionId").get<std::string>();
                const auto requestId=receipt.at("requestId").get<std::string>();
                if(tx.size()!=35||!tx.starts_with("tx_")||receipt.at("operation")!="adjust_asset"||
                   receipt.at("status")!=(rejected?"rejected":"committed")||receipt.at("moduleId")!="commerce"||
                   receipt.at("idempotencyKey")!=key||receipt.at("targetUuid")!=seller.player->uuid||
                   receipt.at("request")!=expected||receipt.at("requestHash")!=detail::sha256(canonical)||
                   !receipt.at("completedAt").is_number_integer()||!receipt.at("createdAt").is_number_integer())
                    return EC_STORAGE_FAILURE;
                if(rejected) {
                    if(receipt.at("result")!=name(Status::Overflow)||receipt.contains("amount")||
                       receipt.contains("asset")||receipt.contains("balance"))return EC_STORAGE_FAILURE;
                } else if(receipt.at("asset")!="coin"||!receipt.at("amount").is_number_integer()||
                          receipt.at("amount").get<int64_t>()!=original.minor_units||
                          !receipt.at("balance").is_number_integer())return EC_STORAGE_FAILURE;
                const auto completed=receipt.at("completedAt").get<int64_t>();
                if(completed<=0||completed<receipt.at("createdAt").get<int64_t>())return EC_STORAGE_FAILURE;
                auto result=dto<EcPhase2AcquisitionReceiptResult>();
                result.receipt_id=parseId(std::string_view(tx).substr(3));
                result.original_request_id=parseId(requestId);
                if(zero(result.receipt_id)||zero(result.original_request_id)||
                   tx!="tx_"+id(result.receipt_id)||requestId!=id(result.original_request_id))
                    return EC_STORAGE_FAILURE;
                result.completed_at_unix_ms=static_cast<uint64_t>(completed);
                result.minor_units=rejected?0:original.minor_units;
                *out=result;
                return EC_OK;
            } catch(const Json::exception&) { return EC_STORAGE_FAILURE; }
        });
    }
    static EcStatus EC_CALL submitMutation(const EcPhase2MutationRequest* request,EcPhase2Submission* out)noexcept{return call([&](Impl& self)->EcStatus{if(!request||!valid(out))return EC_INVALID_ARGUMENT;auto code=self.gate();if(code!=EC_OK)return code;if(!self.core)return EC_UNSUPPORTED;auto result=self.mutate(*request,false,code);self.submission(result,code,*request,*out);return code;});}
    EcStatus receiptValue(const Result& receipt,EcPhase2Receipt& out){
        if(receipt.receipt.empty())return status(receipt.status);
        auto json=Json::parse(receipt.receipt);if(!json.contains("request")||!json.contains("accounts")||!json.contains("players"))return EC_UNSUPPORTED;
        auto& request=json.at("request");out=dto<EcPhase2Receipt>();
        auto tx=json.at("transactionId").get<std::string>();if(!tx.starts_with("tx_"))return EC_STORAGE_FAILURE;
        out.receipt_id=parseId(std::string_view(tx).substr(3));out.request_id=parseId(json.value("requestId",""));
        out.state=json.value("status","")=="committed"?EC_RECEIPT_COMMITTED:EC_RECEIPT_REJECTED;out.result=status(receipt.status);
        out.operation=request.at("operation").get<uint32_t>();out.asset=request.at("asset").get<uint32_t>();
        out.target=parseId(request.at("target").get<std::string>());out.recipient=parseId(request.at("recipient").get<std::string>());
        out.minor_units=request.at("minorUnits").get<int64_t>();out.role_mask=request.at("roleMask").get<uint64_t>();
        out.completed_at_unix_ms=json.at("completedAt").get<uint64_t>();out.ledger_revision=json.at("ledgerRevision").get<uint64_t>();out.audit_revision=json.at("auditRevision").get<uint64_t>();
        auto target=core->player(playerKey(out.target));auto recipient=zero(out.recipient)?PlayerResult{}:core->player(playerKey(out.recipient));
        const std::string label=out.asset==EC_P2_ASSET_REPUTATION?"reputation":"coin";
        for(const auto& account:json.at("accounts"))if(account.at("asset")==label){auto who=account.at("uuid").get<std::string>();if(target.player&&who==target.player->uuid){out.target_balance=account.at("balance").get<int64_t>();out.target_revision=account.at("revision").get<uint64_t>();}if(recipient.player&&who==recipient.player->uuid){out.recipient_balance=account.at("balance").get<int64_t>();out.recipient_revision=account.at("revision").get<uint64_t>();}}
        if(out.operation==EC_P2_OP_ROLE_GRANT||out.operation==EC_P2_OP_ROLE_REVOKE){for(const auto& player:json.at("players"))if(target.player&&player.at("uuid")==target.player->uuid)out.target_revision=player.at("permissionRevision").get<uint64_t>();}
        if(receipt.replayed)out.flags|=EC_P2_SUBMISSION_REPLAYED;return EC_OK;
    }
    EcStatus consignmentBuyProof(const Binding& binding,const Session& actor,EcRequestId original,
                                 EcPhase2Receipt& out) {
        if(!developmentAvailable()||binding.module!="commerce"||!(binding.caps&EC_MODULE_CAP_MONEY))
            return EC_DENIED;
        const auto key=id(original);
        const auto result=core->consignmentBuyReceipt(actor.actor,key);
        if(result.status!=Status::Ok)return status(result.status);
        try {
            const auto receipt=Json::parse(result.receipt);
            const auto tx=receipt.at("transactionId").get<std::string>();
            if(tx.size()!=35||!tx.starts_with("tx_")||receipt.at("idempotencyKey")!=key||
               receipt.at("requestId")!=key||receipt.at("moduleId")!="commerce"||
               receipt.at("operation")!="transfer"||receipt.at("status")!="committed"||
               receipt.at("sourceUuid")!=actor.actor.uuid()||!receipt.at("amount").is_number_integer()||
               !receipt.at("sourceBalance").is_number_integer()||!receipt.at("targetBalance").is_number_integer()||
               !receipt.at("createdAt").is_number_integer()||!receipt.at("completedAt").is_number_integer())
                return EC_STORAGE_FAILURE;
            const auto seller=core->player(receipt.at("targetUuid").get<std::string>());
            const auto gross=receipt.at("amount").get<std::int64_t>();
            const auto completed=receipt.at("completedAt").get<std::int64_t>();
            if(seller.status!=Status::Ok||!seller.player||gross<=0||completed<=0||
               completed<receipt.at("createdAt").get<std::int64_t>())return EC_STORAGE_FAILURE;
            EcPhase2MutationRequest expected{};
            expected.operation=EC_P2_OP_TRANSFER;expected.asset=EC_P2_ASSET_MONEY;
            expected.target=playerId(actor.actor.playerId());expected.recipient=playerId(seller.player->playerId);
            expected.minor_units=gross;expected.reserved[0]=static_cast<uint64_t>(gross/20);
            const auto request=canonical(expected,"Commerce buy");
            if(receipt.at("request")!=request||receipt.at("requestHash")!=detail::sha256(request.dump()))
                return EC_CONFLICT;
            auto proof=dto<EcPhase2Receipt>();
            proof.receipt_id=parseId(std::string_view(tx).substr(3));
            if(zero(proof.receipt_id)||tx!="tx_"+id(proof.receipt_id)||zero(expected.recipient))
                return EC_STORAGE_FAILURE;
            proof.request_id=original;proof.operation=EC_P2_OP_TRANSFER;proof.asset=EC_P2_ASSET_MONEY;
            proof.state=EC_RECEIPT_COMMITTED;proof.result=EC_OK;
            proof.target=expected.target;proof.recipient=expected.recipient;proof.minor_units=gross;
            proof.completed_at_unix_ms=static_cast<uint64_t>(completed);
            out=proof;
            return EC_OK;
        }catch(const Json::exception&){return EC_STORAGE_FAILURE;}
    }
    static EcStatus EC_CALL pollReceipt(const EcPhase2ReceiptRequest* request,EcPhase2Receipt* out)noexcept{return call([&](Impl& self)->EcStatus{
        if(!request||!valid(out)||zero(request->receipt_id)||
           (request->reserved&&request->reserved!=EC_P2_RECEIPT_CONSIGNMENT_BUY_V1))return EC_INVALID_ARGUMENT;
        auto code=self.production(request->meta,EC_P2_FEATURE_RECEIPTS);if(code!=EC_OK)return code;auto found=self.capabilities.find(id(request->meta.capability));if(found==self.capabilities.end())return EC_DENIED;
        Capability* cap=nullptr;Binding* binding=nullptr;Session* actor=nullptr;code=self.authorize(request->meta,sizeof(*request),EC_P2_OP_RECEIPT_READ,0,found->second.actorUuid,"",0,0,cap,binding,actor);if(code!=EC_OK)return code;
        if(request->reserved==EC_P2_RECEIPT_CONSIGNMENT_BUY_V1){
            if(!cap->developmentOnly)return EC_UNSUPPORTED;
            return self.consignmentBuyProof(*binding,*actor,request->receipt_id,*out);
        }
        DomainRequestMetadata metadata;metadata.moduleId=binding->module;return self.receiptValue(self.core->receiptById(actor->actor,"tx_"+id(request->receipt_id),metadata),*out);
    });}
    static EcStatus EC_CALL readOutbox(const EcPhase2OutboxRequest* request,EcPhase2OutboxBuffer* out)noexcept{return call([&](Impl& self)->EcStatus{if(!request||!valid(out)||request->reserved0||request->reserved1||out->reserved0||out->reserved1||(!out->data&&out->capacity)||request->limit<1||request->limit>100||request->after_event_id>static_cast<std::uint64_t>(INT64_MAX))return EC_INVALID_ARGUMENT;auto code=self.production(request->meta,EC_P2_FEATURE_OUTBOX);if(code!=EC_OK)return code;auto cap=self.capabilities.find(id(request->meta.capability));if(cap==self.capabilities.end())return EC_DENIED;Capability* grant=nullptr;Binding* b=nullptr;Session* s=nullptr;code=self.authorize(request->meta,sizeof(*request),EC_P2_OP_OUTBOX_READ,0,cap->second.actorUuid,"",0,0,grant,b,s);if(code!=EC_OK)return code;std::vector<EcPhase2OutboxEvent> rows;auto entries=self.core->eventsAfter(static_cast<int64_t>(request->after_event_id),request->limit);out->next_event_id=request->after_event_id;for(const auto& event:entries){out->next_event_id=static_cast<uint64_t>(event.id);if(event.targetUuid!=s->actor.uuid()&&!self.core->hasRole(s->actor,Role::Owner)&&!self.core->hasRole(s->actor,Role::Admin))continue;auto target=self.core->player(event.targetUuid);if(!target.player)continue;auto payload=Json::parse(event.payload);auto row=dto<EcPhase2OutboxEvent>();row.event_id=static_cast<uint64_t>(event.id);row.receipt_id=parseId(std::string_view(event.txId).substr(3));row.target=playerId(target.player->playerId);row.type=event.type=="role_changed"?EC_P2_OUTBOX_ROLE_CHANGED:EC_P2_OUTBOX_ASSET_CHANGED;row.request_id=parseId(event.requestId);row.occurred_at_unix_ms=static_cast<uint64_t>(event.createdAt);if(row.type==EC_P2_OUTBOX_ROLE_CHANGED){row.asset=EC_P2_ASSET_NONE;row.account_revision=target.player->permissionRevision;}else{auto label=payload.value("asset","");if(label!="coin"&&label!="reputation")return EC_STORAGE_FAILURE;row.asset=label=="reputation"?EC_P2_ASSET_REPUTATION:EC_P2_ASSET_MONEY;auto currentBalance=self.core->balance(event.targetUuid,asset(row.asset));if(currentBalance.status!=Status::Ok)return status(currentBalance.status);row.authoritative_balance=currentBalance.amount;row.account_revision=currentBalance.revision;}rows.push_back(row);}out->required=static_cast<uint32_t>(rows.size());out->count=0;if(out->capacity<rows.size())return EC_BUFFER_TOO_SMALL;std::copy(rows.begin(),rows.end(),out->data);out->count=out->required;return EC_OK;});}
#ifdef ETERNAL_CORE_VALIDATION_BUILD
    static EcStatus EC_CALL applyCommissionXpPermit(EcNativeBridgeToken nonce,const EcCommissionXpPermitRequest* request,
                                                   EcCommissionXpPermitResult* out) noexcept {
        return call([&](Impl& self)->EcStatus {
            const auto bridge=self.bridge(nonce);
            if(bridge!=EC_OK)return bridge;
            if(!self.commissionXpAvailable())return EC_UNSUPPORTED;
            if(!valid(request)||!valid(out)||!valid(&request->player)||!request->session_generation||request->reserved||
               zero(request->player_id)||zero(request->world_instance)||zero(request->origin_id)||
               zero(request->authorization_id)||
               (request->action!=EC_COMMISSION_XP_PERMIT_READ&&request->action!=EC_COMMISSION_XP_PERMIT_ADMIT))
                return EC_INVALID_ARGUMENT;
            const auto definition=text(request->definition_key,64);
            if(!definition)return EC_INVALID_ARGUMENT;
            if(std::none_of(self.commissionXpWorlds.begin(),self.commissionXpWorlds.end(),
                            [&](auto w){return equal(w,request->world_instance);}))return EC_DENIED;
            Session* session=nullptr;
            const auto verified=self.extract(request->player,session);
            if(verified!=EC_OK)return verified;
            if(session->generation!=request->session_generation||
               !equal(playerId(session->actor.playerId()),request->player_id))return EC_REVOKED;
            const CommissionXpPermitIntent intent{{id(request->world_instance),*definition,
                request->definition_revision,request->scope_start_ms,request->scope_end_ms,
                request->xp_amount,request->coin_minor,request->reputation},
                id(request->origin_id),id(request->authorization_id),
                zero(request->currency_receipt)?std::string{}:id(request->currency_receipt),request->before_xp};
            const auto rule=std::find_if(self.commissionXpPolicies.begin(),self.commissionXpPolicies.end(),
                [&](const auto& policy){return policy.spec==intent.spec;});
            const bool admit=request->action==EC_COMMISSION_XP_PERMIT_ADMIT;
            const auto proof=self.core->commissionXpPermit(session->actor,intent,
                rule==self.commissionXpPolicies.end()?nullptr:&*rule,admit);
            if(proof.status!=Status::Ok)return status(proof.status);
            if(proof.issuedAt<=0||proof.expiresAt<=proof.issuedAt||proof.fresh!=admit)
                return EC_STORAGE_FAILURE;
            auto answer=dto<EcCommissionXpPermitResult>();
            answer.player_id=request->player_id;
            answer.world_instance=request->world_instance;
            answer.origin_id=request->origin_id;
            answer.authorization_id=request->authorization_id;
            answer.currency_receipt=request->currency_receipt;
            answer.permit_id=parseId(proof.permitId);
            if(zero(answer.permit_id)||proof.permitId!=id(answer.permit_id))return EC_STORAGE_FAILURE;
            answer.definition_revision=request->definition_revision;
            answer.scope_start_ms=request->scope_start_ms;
            answer.scope_end_ms=request->scope_end_ms;
            answer.xp_amount=request->xp_amount;
            answer.before_xp=request->before_xp;
            answer.coin_minor=request->coin_minor;
            answer.reputation=request->reputation;
            answer.issued_at_unix_ms=static_cast<uint64_t>(proof.issuedAt);
            answer.expires_at_unix_ms=static_cast<uint64_t>(proof.expiresAt);
            answer.flags=admit?EC_COMMISSION_XP_PERMIT_NEW:EC_COMMISSION_XP_PERMIT_READ_ONLY;
            *out=answer;
            return EC_OK;
        });
    }
    static EcStatus EC_CALL applyFenghua(EcNativeBridgeToken nonce,const EcFenghuaRequest* request,
                                         EcFenghuaOriginal* out) noexcept {
        return call([&](Impl& self)->EcStatus {
            const auto bridge=self.bridge(nonce);
            if(bridge!=EC_OK)return bridge;
            if(!self.fenghuaAvailable())return EC_UNSUPPORTED;
            if(!valid(request)||!valid(out)||!valid(&request->player)||request->reserved||
               !request->session_generation||zero(request->player_id)||zero(request->world_instance))
                return EC_INVALID_ARGUMENT;
            if(!equal(self.fenghuaWorld,request->world_instance))return EC_DENIED;
            Session* session{};
            const auto verified=self.extract(request->player,session);
            if(verified!=EC_OK)return verified;
            if(!session||session->generation!=request->session_generation||
               !equal(playerId(session->actor.playerId()),request->player_id))return EC_REVOKED;
            FenghuaAction action{};
            switch(request->action){
            case EC_FENGHUA_READ:action=FenghuaAction::Read;break;
            case EC_FENGHUA_BUY:action=FenghuaAction::Buy;break;
            case EC_FENGHUA_EQUIP:action=FenghuaAction::Equip;break;
            case EC_FENGHUA_OFF:action=FenghuaAction::Off;break;
            case EC_FENGHUA_ACTIVE:action=FenghuaAction::Active;break;
            default:return EC_INVALID_ARGUMENT;
            }
            const auto proof=self.core->fenghua(session->actor,id(request->world_instance),request->style,request->tier,action);
            if(proof.status!=Status::Ok)return status(proof.status);
            auto answer=dto<EcFenghuaOriginal>();
            answer.player_id=request->player_id;answer.world_instance=request->world_instance;
            if(!proof.style&&!proof.tier&&(action==FenghuaAction::Off||action==FenghuaAction::Active)){
                answer.flags=EC_FENGHUA_INACTIVE;*out=answer;return EC_OK;
            }
            const auto cost=eternal::presentation::fenghua::fee(proof.tier);
            if(!cost||!eternal::presentation::fenghua::style(proof.style)||
               !std::string_view(proof.transaction).starts_with("tx_")||
               proof.committedAt<259200000||proof.committedAt>253402271999999LL||
               (!proof.replayed&&action!=FenghuaAction::Buy))return EC_STORAGE_FAILURE;
            answer.style=proof.style;answer.tier=proof.tier;answer.coin_minor=cost;
            answer.flags=proof.replayed?EC_FENGHUA_ORIGINAL:EC_FENGHUA_POSTED;
            answer.order_id=parseId(proof.order);
            answer.receipt_id=parseId(std::string_view(proof.transaction).substr(3));
            answer.committed_at_unix_ms=proof.committedAt;
            if(zero(answer.order_id)||zero(answer.receipt_id))return EC_STORAGE_FAILURE;
            *out=answer;return EC_OK;
        });
    }
    static EcStatus EC_CALL applyPaidTitle(EcNativeBridgeToken nonce,const EcPaidTitleRequest* request,
                                          EcPaidTitleOriginal* out) noexcept {
        return call([&](Impl& self)->EcStatus {
            const auto bridge=self.bridge(nonce);
            if(bridge!=EC_OK)return bridge;
            if(!self.paidTitleAvailable())return EC_UNSUPPORTED;
            if(!valid(request)||!valid(out)||!valid(&request->player)||!request->session_generation||
               zero(request->player_id)||zero(request->world_instance)||
               (request->action!=EC_PAID_TITLE_READ&&request->action!=EC_PAID_TITLE_BUY))
                return EC_INVALID_ARGUMENT;
            const auto* rank=eternal::life::paid_titles::find(request->rank);
            if(!rank)return EC_INVALID_ARGUMENT;
            if(!equal(self.paidTitleWorld,request->world_instance))return EC_DENIED;
            Session* session{};
            const auto authenticated=self.extract(request->player,session);
            if(authenticated!=EC_OK)return authenticated;
            if(!session||session->generation!=request->session_generation||
               !equal(playerId(session->actor.playerId()),request->player_id))return EC_REVOKED;
            const auto buy=request->action==EC_PAID_TITLE_BUY;
            const auto proof=self.core->paidTitle(session->actor,id(request->world_instance),rank->id,buy);
            if(proof.status!=Status::Ok)return status(proof.status);
            if(!std::string_view(proof.transaction).starts_with("tx_")||
               (!buy&&!proof.replayed)||proof.committedAt<259200000||proof.committedAt>253402271999999LL)
                return EC_STORAGE_FAILURE;
            auto result=dto<EcPaidTitleOriginal>();
            result.flags=proof.replayed?EC_PAID_TITLE_ORIGINAL:EC_PAID_TITLE_POSTED;
            result.rank=rank->id;
            result.player_id=request->player_id;
            result.world_instance=request->world_instance;
            result.order_id=parseId(proof.order);
            result.receipt_id=parseId(std::string_view(proof.transaction).substr(3));
            if(zero(result.order_id)||zero(result.receipt_id))return EC_STORAGE_FAILURE;
            result.reputation_required=rank->reputation;
            result.coin_minor=rank->coinMinor;
            result.committed_at_unix_ms=proof.committedAt;
            *out=result;
            return EC_OK;
        });
    }
    static EcStatus EC_CALL checkStreak15Ready(EcNativeBridgeToken nonce,const EcStreak15ReadyRequest* input,
                                                EcStreak15ReadyResult* out) noexcept {
        return call([&](Impl& self)->EcStatus{
            const auto trusted=self.bridge(nonce);
            if(trusted!=EC_OK)return trusted;
            if(!self.streak15Available()||!self.streak15XpApproved||
               !self.streak15WalletApi.apply||!self.streak15XpPermitApi.apply)return EC_UNSUPPORTED;
            if(!self.currentStreak15Approval())return EC_DENIED;
            if(!valid(input)||!valid(out)||!valid(&input->original)||!input->session_generation)return EC_INVALID_ARGUMENT;
            const auto& p=input->original;
            const bool makeup=p.origin_kind==EL_STREAK15_MAKEUP;
            if((!makeup&&p.origin_kind!=EL_STREAK15_ORDINARY)||p.tier!=EC_STREAK15_TIER||
               zero(p.world_instance)||zero(p.origin_id)||zero(p.player_id)||p.xp!=EC_STREAK15_XP||
               p.coin_minor!=(makeup?0:EC_STREAK15_STANDARD_COIN)||p.reputation!=EC_STREAK15_REPUTATION)
                return EC_CONFLICT;
            Session* session{};
            const auto current=self.extract(input->player,session);
            if(current!=EC_OK)return current;
            if(session->generation!=input->session_generation||!equal(playerId(session->actor.playerId()),p.player_id))
                return EC_REVOKED;
            const auto proof=self.core->streak15Ready(session->actor,{id(p.world_instance),id(p.origin_id),p.calendar_month,
                    p.trigger_day,p.earned_at_unix_ms,makeup},*self.streak15Policy,input->before_xp);
            if(proof.status!=Status::Ok)return status(proof.status);
            auto result=dto<EcStreak15ReadyResult>();
            result.original=p;result.before_xp=input->before_xp;result.checked_at_unix_ms=proof.checkedAt;
            *out=result;return EC_OK;
        });
    }
    static EcStatus EC_CALL applyStreak15XpPermit(EcNativeBridgeToken nonce,const EcStreak15XpPermitRequest* input,
                                                   EcStreak15XpPermit* out) noexcept {
        return call([&](Impl& self)->EcStatus{
            const auto trusted=self.bridge(nonce);
            if(trusted!=EC_OK)return trusted;
            if(!self.streak15Available()||!self.streak15XpApproved)return EC_UNSUPPORTED;
            if(!valid(input)||!valid(out)||!valid(&input->wallet)||!valid(&input->wallet.original)||!valid(&input->stage)||
               input->reserved||(input->action!=EC_STREAK15_XP_READ&&input->action!=EC_STREAK15_XP_ADMIT)||
               input->wallet.flags!=EC_STREAK15_ORIGINAL||input->wallet.reserved||input->stage.reserved0||input->stage.reserved1||
               !input->session_generation||!input->stage.core_epoch||!input->stage.session_generation||
               input->stage.session_generation>static_cast<std::uint64_t>(INT64_MAX)||zero(input->stage.attempt_id))
                return EC_INVALID_ARGUMENT;
            const auto& original=input->wallet.original;
            const bool makeup=original.origin_kind==EL_STREAK15_MAKEUP;
            if((!makeup&&original.origin_kind!=EL_STREAK15_ORDINARY)||original.tier!=EC_STREAK15_TIER||
               zero(original.player_id)||zero(original.origin_id)||zero(original.world_instance)||
               zero(input->wallet.order_id)||zero(input->wallet.receipt_id)||
               equal(input->wallet.order_id,input->wallet.receipt_id)||original.xp!=EC_STREAK15_XP||
               original.reputation!=EC_STREAK15_REPUTATION||original.coin_minor!=(makeup?0:EC_STREAK15_STANDARD_COIN))
                return EC_CONFLICT;
            Session* session{};
            const auto authenticated=self.extract(input->player,session);
            if(authenticated!=EC_OK)return authenticated;
            if(!equal(playerId(session->actor.playerId()),original.player_id)||
               session->generation!=input->session_generation)return EC_REVOKED;
            const bool admit=input->action==EC_STREAK15_XP_ADMIT;
            if(admit&&(input->stage.core_epoch!=self.epoch||input->stage.session_generation!=session->generation))
                return EC_REVOKED;
            if(admit&&!self.currentStreak15Approval())return EC_DENIED;
            const Streak15XpPermitIntent intent{
                {id(original.world_instance),id(original.origin_id),original.calendar_month,original.trigger_day,
                    original.earned_at_unix_ms,makeup},id(input->wallet.order_id),"tx_"+id(input->wallet.receipt_id),
                id(input->stage.attempt_id),hex64(input->stage.core_epoch),input->wallet.committed_at_unix_ms,
                input->wallet.coin_after,input->wallet.reputation_after,static_cast<int64_t>(input->stage.session_generation),
                input->stage.before_xp,input->stage.staged_at_unix_ms};
            const auto proof=self.core->streak15XpPermit(session->actor,intent,*self.streak15Policy,admit);
            if(proof.status!=Status::Ok)return status(proof.status);
            if(proof.fresh!=admit)return EC_STORAGE_FAILURE;
            auto result=dto<EcStreak15XpPermit>();
            result.flags=proof.fresh?EC_STREAK15_XP_FRESH:EC_STREAK15_XP_ORIGINAL;
            result.stage=input->stage;result.permit_id=parseId(proof.permit);
            if(zero(result.permit_id))return EC_STORAGE_FAILURE;
            result.player_id=original.player_id;result.world_instance=original.world_instance;
            result.origin_id=original.origin_id;result.wallet_order=input->wallet.order_id;
            result.wallet_receipt=input->wallet.receipt_id;result.calendar_month=original.calendar_month;
            result.issued_at_unix_ms=proof.issuedAt;result.expires_at_unix_ms=proof.expiresAt;result.xp=EC_STREAK15_XP;
            *out=result;return EC_OK;
        });
    }
    static EcStatus EC_CALL applyStreakPackageWallet(EcNativeBridgeToken nonce,const EcStreakPackageWalletRequest* request,
                                                   EcStreakPackageWalletResult* out) noexcept {
        return call([&](Impl& self)->EcStatus{
            const auto trusted=self.bridge(nonce);
            if(trusted!=EC_OK)return trusted;
            if(!self.streakPackageWalletAvailable())return EC_UNSUPPORTED;
            if(!valid(request)||!valid(out)||request->reserved||!request->session_generation||
               (request->action!=EC_STREAK_PACKAGE_READ&&request->action!=EC_STREAK_PACKAGE_SETTLE&&
                request->action!=EC_STREAK_PACKAGE_CHECK))
                return EC_INVALID_ARGUMENT;
            const auto& original=request->original;
            const auto time=wall();
            if(time>static_cast<std::uint64_t>(INT64_MAX)||
               !eternal::sdk::streakMaterialOriginalValid(original,static_cast<std::int64_t>(time)))
                return EC_CONFLICT;
            if(!self.streakPackageWalletTierAllowed(original.tier))return EC_UNSUPPORTED;
            Session* session{};
            const auto authenticated=self.extract(request->player,session);
            if(authenticated!=EC_OK)return authenticated;
            if(request->session_generation!=session->generation||
               !equal(playerId(session->actor.playerId()),original.player_id))return EC_REVOKED;
            const auto& policy=*self.streakPackageWalletPolicy;
            if(id(original.player_id)!=policy.player||id(original.world_instance)!=policy.world||
               original.calendar_month!=policy.calendarMonth)return EC_DENIED;
            const bool settle=request->action==EC_STREAK_PACKAGE_SETTLE;
            const bool check=request->action==EC_STREAK_PACKAGE_CHECK;
            // Only trusted Host may present a fresh, exact isolated Life
            // original; UI, console and business modules cannot call here.
            // Revoking the independent approval stops new credit immediately.
            if((settle||check)&&!self.currentStreakPackageWalletApproval())return EC_DENIED;
            const StreakPackageWalletIntent intent{id(original.world_instance),id(original.origin_id),
                original.calendar_month,original.trigger_day,original.earned_at_unix_ms,original.tier,
                original.origin_kind==EL_STREAK_MATERIAL_MAKEUP};
            const auto proof=self.core->streakPackageWallet(session->actor,intent,policy,settle,check);
            if(proof.status!=Status::Ok)return status(proof.status);
            if(proof.coinMinor!=ec_streak_package_coin(original.tier,original.origin_kind)||
               proof.reputation!=ec_streak_package_reputation(original.tier)||
               proof.coinAfter<proof.coinMinor||proof.reputationAfter<proof.reputation)
                return EC_STORAGE_FAILURE;
            auto result=dto<EcStreakPackageWalletResult>();
            result.original=original;
            result.coin_minor=proof.coinMinor;
            result.reputation=proof.reputation;
            result.coin_after=proof.coinAfter;
            result.reputation_after=proof.reputationAfter;
            if(proof.ready){
                if(!check||proof.replayed||proof.committedAt||!proof.order.empty()||!proof.transactionId.empty())
                    return EC_STORAGE_FAILURE;
                result.flags=EC_STREAK_PACKAGE_READY;
            } else {
                if(!std::string_view(proof.transactionId).starts_with("tx_")||(!settle&&!proof.replayed)||
                   proof.committedAt<original.earned_at_unix_ms||
                   static_cast<std::uint64_t>(proof.committedAt)>wall())return EC_STORAGE_FAILURE;
                result.flags=proof.replayed?EC_STREAK_PACKAGE_ORIGINAL:EC_STREAK_PACKAGE_POSTED;
                result.order_id=parseId(proof.order);
                result.receipt_id=parseId(std::string_view(proof.transactionId).substr(3));
                if(zero(result.order_id)||zero(result.receipt_id)||equal(result.order_id,result.receipt_id))
                    return EC_STORAGE_FAILURE;
                result.committed_at_unix_ms=proof.committedAt;
            }
            *out=result;
            return EC_OK;
        });
    }
    static EcStatus EC_CALL checkStreakPackageXpReady(EcNativeBridgeToken nonce,
            const EcStreakPackageXpReadyRequest* input,EcStreakPackageXpReadyResult* out) noexcept {
        return call([&](Impl& self)->EcStatus{
            const auto trusted=self.bridge(nonce);
            if(trusted!=EC_OK)return trusted;
            if(!self.streakPackageWalletAvailable()||!self.streakPackageXpPolicy)return EC_UNSUPPORTED;
            if(!valid(input)||!valid(out)||!input->session_generation)return EC_INVALID_ARGUMENT;
            const auto& o=input->original;
            if(!eternal::sdk::streakMaterialOriginalValid(o,static_cast<std::int64_t>(wall())))return EC_CONFLICT;
            if(!self.streakPackageWalletTierAllowed(o.tier))return EC_UNSUPPORTED;
            Session* session{};
            const auto authenticated=self.extract(input->player,session);
            if(authenticated!=EC_OK)return authenticated;
            if(!equal(playerId(session->actor.playerId()),o.player_id)||session->generation!=input->session_generation)
                return EC_REVOKED;
            const auto approval=self.readStreakPackageXpApproval();
            if(!self.currentStreakPackageWalletApproval()||!approval||*approval!=self.streakPackageXpApprovedBytes)
                return EC_DENIED;
            const StreakPackageWalletIntent f{id(o.world_instance),id(o.origin_id),o.calendar_month,o.trigger_day,
                o.earned_at_unix_ms,o.tier,o.origin_kind==EL_STREAK_MATERIAL_MAKEUP};
            const auto checked=self.core->streakPackageXpReady(session->actor,f,*self.streakPackageXpPolicy,input->before_xp);
            if(checked.status!=Status::Ok)return status(checked.status);
            auto result=dto<EcStreakPackageXpReadyResult>();
            result.original=o;result.before_xp=input->before_xp;result.xp=ec_streak_package_xp(o.tier);
            result.checked_at_unix_ms=checked.checkedAt;
            *out=result;return EC_OK;
        });
    }
    static EcStatus EC_CALL applyStreakPackageXpPermit(EcNativeBridgeToken nonce,
            const EcStreakPackageXpPermitRequest* input,EcStreakPackageXpPermit* out) noexcept {
        return call([&](Impl& self)->EcStatus{
            const auto trusted=self.bridge(nonce);
            if(trusted!=EC_OK)return trusted;
            if(!self.streakPackageWalletAvailable()||!self.streakPackageXpPolicy)return EC_UNSUPPORTED;
            if(!valid(input)||!valid(out)||!valid(&input->wallet)||!valid(&input->stage)||input->reserved||
               (input->action!=EC_STREAK_PACKAGE_XP_READ&&input->action!=EC_STREAK_PACKAGE_XP_ADMIT)||
               input->wallet.flags!=EC_STREAK_PACKAGE_ORIGINAL||input->wallet.reserved||
               input->stage.reserved0||input->stage.reserved1||!input->session_generation||!input->stage.core_epoch||
               !input->stage.session_generation||input->stage.session_generation>static_cast<std::uint64_t>(INT64_MAX)||
               zero(input->stage.attempt_id))return EC_INVALID_ARGUMENT;
            const auto& o=input->wallet.original;
            const auto& wallet=input->wallet;
            const auto xp=ec_streak_package_xp(o.tier);
            if(!eternal::sdk::streakMaterialOriginalValid(o,o.earned_at_unix_ms)||!xp||
               zero(wallet.order_id)||zero(wallet.receipt_id)||equal(wallet.order_id,wallet.receipt_id)||
               wallet.coin_minor!=ec_streak_package_coin(o.tier,o.origin_kind)||
               wallet.reputation!=ec_streak_package_reputation(o.tier))return EC_CONFLICT;
            if(!self.streakPackageWalletTierAllowed(o.tier))return EC_UNSUPPORTED;
            Session* session{};
            const auto authenticated=self.extract(input->player,session);
            if(authenticated!=EC_OK)return authenticated;
            if(!equal(playerId(session->actor.playerId()),o.player_id)||session->generation!=input->session_generation)
                return EC_REVOKED;
            const bool admit=input->action==EC_STREAK_PACKAGE_XP_ADMIT;
            if(admit){
                if(input->stage.core_epoch!=self.epoch||input->stage.session_generation!=session->generation)
                    return EC_REVOKED;
                const auto approval=self.readStreakPackageXpApproval();
                if(!self.currentStreakPackageWalletApproval()||!approval||*approval!=self.streakPackageXpApprovedBytes)
                    return EC_DENIED;
            }
            const StreakPackageXpPermitIntent intent{
                {id(o.world_instance),id(o.origin_id),o.calendar_month,o.trigger_day,o.earned_at_unix_ms,o.tier,
                    o.origin_kind==EL_STREAK_MATERIAL_MAKEUP},id(wallet.order_id),"tx_"+id(wallet.receipt_id),
                id(input->stage.attempt_id),hex64(input->stage.core_epoch),wallet.committed_at_unix_ms,
                wallet.coin_after,wallet.reputation_after,static_cast<std::int64_t>(input->stage.session_generation),
                input->stage.before_xp,input->stage.staged_at_unix_ms};
            const auto proof=self.core->streakPackageXpPermit(session->actor,intent,*self.streakPackageXpPolicy,admit);
            if(proof.status!=Status::Ok)return status(proof.status);
            if(proof.fresh!=admit)return EC_STORAGE_FAILURE;
            auto result=dto<EcStreakPackageXpPermit>();
            result.flags=proof.fresh?EC_STREAK_PACKAGE_XP_FRESH:EC_STREAK_PACKAGE_XP_ORIGINAL;
            result.tier=o.tier;result.stage=input->stage;result.permit_id=parseId(proof.permit);
            if(zero(result.permit_id))return EC_STORAGE_FAILURE;
            result.player_id=o.player_id;result.world_instance=o.world_instance;result.origin_id=o.origin_id;
            result.wallet_order=wallet.order_id;result.wallet_receipt=wallet.receipt_id;
            result.calendar_month=o.calendar_month;result.issued_at_unix_ms=proof.issuedAt;
            result.expires_at_unix_ms=proof.expiresAt;result.xp=xp;
            *out=result;return EC_OK;
        });
    }
    static EcStatus EC_CALL applyStreak15Wallet(EcNativeBridgeToken nonce,const EcStreak15WalletRequest* request,
                                              EcStreak15WalletResult* out) noexcept {
        return call([&](Impl& self)->EcStatus{
            const auto bridge=self.bridge(nonce);
            if(bridge!=EC_OK)return bridge;
            if(!self.streak15Available())return EC_UNSUPPORTED;
            if(!valid(request)||!valid(out)||!valid(&request->original)||request->reserved||!request->session_generation||
               (request->action!=EC_STREAK15_READ&&request->action!=EC_STREAK15_SETTLE))return EC_INVALID_ARGUMENT;
            const auto& p=request->original;
            const bool makeup=p.origin_kind==EL_STREAK15_MAKEUP;
            if((!makeup&&p.origin_kind!=EL_STREAK15_ORDINARY)||p.tier!=EC_STREAK15_TIER||
               zero(p.player_id)||zero(p.world_instance)||zero(p.origin_id)||p.coin_minor!=(makeup?0:EC_STREAK15_STANDARD_COIN)||
               p.xp!=EC_STREAK15_XP||p.reputation!=EC_STREAK15_REPUTATION||p.earned_at_unix_ms<259200000||
               static_cast<std::uint64_t>(p.earned_at_unix_ms)>wall())return EC_CONFLICT;
            Session* session{};
            const auto verified=self.extract(request->player,session);
            if(verified!=EC_OK)return verified;
            if(request->session_generation!=session->generation||!equal(playerId(session->actor.playerId()),p.player_id))
                return EC_REVOKED;
            const Streak15WalletIntent intent{id(p.world_instance),id(p.origin_id),p.calendar_month,p.trigger_day,
                                             p.earned_at_unix_ms,makeup};
            const bool settle=request->action==EC_STREAK15_SETTLE;
            if(settle&&!self.currentStreak15Approval())return EC_DENIED;
            const auto proof=self.core->streak15Wallet(session->actor,intent,*self.streak15Policy,settle);
            if(proof.status!=Status::Ok)return status(proof.status);
            if(!std::string_view(proof.transaction).starts_with("tx_")||(!settle&&!proof.replayed))
                return EC_STORAGE_FAILURE;
            auto result=dto<EcStreak15WalletResult>();
            result.flags=proof.replayed?EC_STREAK15_ORIGINAL:EC_STREAK15_POSTED;result.original=p;
            result.order_id=parseId(proof.order);result.receipt_id=parseId(std::string_view(proof.transaction).substr(3));
            if(zero(result.order_id)||zero(result.receipt_id)||equal(result.order_id,result.receipt_id))
                return EC_STORAGE_FAILURE;
            result.committed_at_unix_ms=proof.committedAt;result.coin_after=proof.coinAfter;
            result.reputation_after=proof.reputationAfter;
            *out=result;
            return EC_OK;
        });
    }
    static EcStatus EC_CALL applyMakeupWallet(EcNativeBridgeToken nonce,const EcMakeupWalletRequest* request,
                                             EcMakeupWalletResult* out) noexcept {
        return call([&](Impl& self)->EcStatus {
            const auto bridge=self.bridge(nonce);
            if(bridge!=EC_OK)return bridge;
            if(!self.makeupFeeAvailable())return EC_UNSUPPORTED;
            if(!valid(request)||!valid(out)||!request->session_generation||request->reserved||
               (request->action!=EC_MAKEUP_WALLET_READ&&request->action!=EC_MAKEUP_WALLET_SETTLE)||
               !valid(&request->original)||!valid(&request->fee)||!valid(&request->draw))
                return EC_INVALID_ARGUMENT;
            const auto& original=request->original;
            const auto& stored=original.original_approval;
            const auto& fee=request->fee;
            const auto& draw=request->draw;
            const bool settle=request->action==EC_MAKEUP_WALLET_SETTLE;
            if(!equal(self.makeupFeeWorld,original.world_instance))return EC_DENIED;
            if(!valid(&stored)||stored.fee_minor!=EC_MAKEUP_FEE_MINOR_UNITS||
               !equal(stored.world_instance,original.world_instance)||zero(original.player_id)||
               zero(original.reservation_id)||original.ordinary_conflict>1||
               (settle&&original.ordinary_conflict)||fee.flags!=EC_MAKEUP_FEE_ORIGINAL||fee.reserved||
               fee.fee_minor!=EC_MAKEUP_FEE_MINOR_UNITS||zero(fee.order_id)||zero(fee.receipt_id)||
               !equal(fee.player_id,original.player_id)||!equal(fee.world_instance,original.world_instance)||
               !equal(fee.reservation_id,original.reservation_id)||fee.missed_day!=original.missed_day||
               draw.flags||draw.reserved||draw.plan_version!=original.plan_version||
               !equal(draw.player_id,original.player_id)||!equal(draw.world_instance,original.world_instance)||
               !equal(draw.reservation_id,original.reservation_id)||!equal(draw.fee_order_id,fee.order_id)||
               !equal(draw.fee_receipt_id,fee.receipt_id)||draw.missed_day!=fee.missed_day||
               draw.charged_day!=fee.charged_day||draw.fee_committed_at_unix_ms!=fee.committed_at_unix_ms||
               draw.frozen_at_unix_ms<fee.committed_at_unix_ms||draw.frozen_at_unix_ms<=0||
               static_cast<std::uint64_t>(draw.frozen_at_unix_ms)>wall())return EC_CONFLICT;
            const auto end=std::end(draw.item_key),start=std::begin(draw.item_key);
            const auto nul=std::find(start,end,'\0');
            if(nul==end||!std::all_of(nul,end,[](char c){return c=='\0';}))return EC_INVALID_ARGUMENT;
            Session* session{};
            const auto verified=self.extract(request->player,session);
            if(verified!=EC_OK)return verified;
            if(session->generation!=request->session_generation||
               !equal(playerId(session->actor.playerId()),original.player_id))return EC_REVOKED;
            const MakeupWalletIntent intent{{id(original.world_instance),id(original.reservation_id),
                std::string(stored.scope_digest,64),std::string(stored.system_snapshot,64),std::string(stored.assessment_hash,64),
                original.missed_day,original.reserved_at_unix_ms,stored.execution_day,stored.review_id,stored.approved_at,
                stored.first_day,stored.end_day,stored.expected_upper_numerator,original.plan_version},
                id(fee.order_id),"tx_"+id(fee.receipt_id),std::string(start,nul),fee.charged_day,fee.committed_at_unix_ms,
                fee.coin_after,draw.frozen_at_unix_ms,draw.base_coin_minor,draw.extra_coin_minor,draw.xp,draw.reputation,
                draw.item_count};
            // The immutable fee hash and its actual persisted wallet debit retain the
            // economic authority present when the player paid. Expiry does not erase
            // a funded obligation, but cannot authorize a new historical original.
            const auto proof=self.core->makeupWallet(session->actor,intent,settle);
            if(proof.status!=Status::Ok)return status(proof.status);
            if(!std::string_view(proof.transaction).starts_with("tx_")||(!settle&&!proof.replayed))return EC_STORAGE_FAILURE;
            auto result=dto<EcMakeupWalletResult>();
            result.flags=proof.replayed?EC_MAKEUP_WALLET_ORIGINAL:EC_MAKEUP_WALLET_POSTED;
            result.player_id=original.player_id;result.world_instance=original.world_instance;
            result.reservation_id=original.reservation_id;result.fee_order_id=fee.order_id;result.fee_receipt_id=fee.receipt_id;
            result.order_id=parseId(proof.order);result.receipt_id=parseId(std::string_view(proof.transaction).substr(3));
            if(zero(result.order_id)||zero(result.receipt_id)||equal(result.receipt_id,fee.receipt_id)||
               equal(result.order_id,fee.order_id))return EC_STORAGE_FAILURE;
            result.missed_day=original.missed_day;result.charged_day=fee.charged_day;
            result.fee_committed_at_unix_ms=fee.committed_at_unix_ms;result.source_frozen_at_unix_ms=proof.sourceFrozenAt;
            result.committed_at_unix_ms=proof.committedAt;result.coin_minor=proof.coinMinor;
            result.reputation=proof.reputation;result.coin_after=proof.coinAfter;result.reputation_after=proof.reputationAfter;
            *out=result;
            return EC_OK;
        });
    }
    static EcStatus EC_CALL applyMakeupFee(EcNativeBridgeToken nonce,const EcMakeupFeeRequest* request,
                                          EcMakeupFeeResult* out) noexcept {
        return call([&](Impl& self)->EcStatus {
            const auto bridge=self.bridge(nonce);
            if(bridge!=EC_OK)return bridge;
            if(!self.makeupFeeAvailable())return EC_UNSUPPORTED;
            if(!valid(request)||!valid(out)||!valid(&request->player)||!request->session_generation||request->reserved||
               request->action>EC_MAKEUP_FEE_PREFLIGHT||
               !valid(&request->original))return EC_INVALID_ARGUMENT;
            const auto& original=request->original;
            const auto& stored=original.original_approval;
            if(!valid(&stored)||stored.fee_minor!=EC_MAKEUP_FEE_MINOR_UNITS||
               !equal(stored.world_instance,original.world_instance)||original.ordinary_conflict>1||
               zero(original.player_id)||zero(original.reservation_id)||zero(original.world_instance))
                return EC_INVALID_ARGUMENT;
            if(!equal(self.makeupFeeWorld,original.world_instance))return EC_DENIED;
            Session* session{};
            const auto verified=self.extract(request->player,session);
            if(verified!=EC_OK)return verified;
            if(session->generation!=request->session_generation||
               !equal(playerId(session->actor.playerId()),original.player_id))return EC_REVOKED;
            const auto& current=request->current_approval;
            std::optional<MakeupFeeAdmission> admission;
            if(request->action!=EC_MAKEUP_FEE_READ){
                if(original.ordinary_conflict||!valid(&current)||
                   !equal(current.world_instance,stored.world_instance)||current.review_id!=stored.review_id||
                   current.approved_at!=stored.approved_at||current.first_day!=stored.first_day||
                   current.end_day!=stored.end_day||current.fee_minor!=stored.fee_minor||
                   current.expected_upper_numerator!=stored.expected_upper_numerator||
                   std::memcmp(current.scope_digest,stored.scope_digest,64)||
                   std::memcmp(current.system_snapshot,stored.system_snapshot,64)||
                   std::memcmp(current.assessment_hash,stored.assessment_hash,64)||
                   self.makeupFeeScope!=std::string_view(stored.scope_digest,64)||
                   self.makeupFeeSystem!=std::string_view(stored.system_snapshot,64)||
                   current.execution_day<stored.execution_day||request->commerce_verified_at_unix_ms<=0)return EC_DENIED;
                admission=MakeupFeeAdmission{current.execution_day,request->commerce_verified_at_unix_ms};
            }else if(request->commerce_verified_at_unix_ms||current.struct_size||current.struct_version||!zero(current.world_instance)||current.review_id||
               current.approved_at||current.execution_day||current.first_day||current.end_day||current.fee_minor||
               current.expected_upper_numerator||
               std::any_of(std::begin(current.scope_digest),std::end(current.scope_digest),[](char c){return c!=0;})||
               std::any_of(std::begin(current.system_snapshot),std::end(current.system_snapshot),[](char c){return c!=0;})||
               std::any_of(std::begin(current.assessment_hash),std::end(current.assessment_hash),[](char c){return c!=0;}))
                return EC_INVALID_ARGUMENT;
            const MakeupFeeIntent terms{id(original.world_instance),id(original.reservation_id),
                std::string(stored.scope_digest,64),std::string(stored.system_snapshot,64),std::string(stored.assessment_hash,64),
                original.missed_day,original.reserved_at_unix_ms,stored.execution_day,stored.review_id,
                stored.approved_at,stored.first_day,stored.end_day,stored.expected_upper_numerator,original.plan_version};
            const bool preflight=request->action==EC_MAKEUP_FEE_PREFLIGHT;
            const auto proof=self.core->makeupFee(session->actor,terms,admission,preflight);
            if(proof.status!=Status::Ok)return status(proof.status);
            auto result=dto<EcMakeupFeeResult>();
            result.flags=proof.replayed?EC_MAKEUP_FEE_ORIGINAL:EC_MAKEUP_FEE_POSTED;
            result.player_id=original.player_id;
            result.world_instance=original.world_instance;
            result.reservation_id=original.reservation_id;
            if(proof.ready) {
                if(!preflight||proof.replayed||proof.committedAt||!proof.order.empty()||!proof.transaction.empty()||
                   proof.balanceAfter<EC_MAKEUP_FEE_MINOR_UNITS)return EC_STORAGE_FAILURE;
                result.flags=EC_MAKEUP_FEE_READY;result.missed_day=original.missed_day;
                result.charged_day=proof.chargedDay;result.fee_minor=EC_MAKEUP_FEE_MINOR_UNITS;
                result.coin_after=0; // No quote exposes the pre-debit balance.
                *out=result;
                return EC_OK;
            }
            if(!std::string_view(proof.transaction).starts_with("tx_"))return EC_STORAGE_FAILURE;
            result.order_id=parseId(proof.order);
            result.receipt_id=parseId(std::string_view(proof.transaction).substr(3));
            if(zero(result.order_id)||zero(result.receipt_id)||!proof.committedAt||(!admission&&!proof.replayed))
                return EC_STORAGE_FAILURE;
            result.missed_day=original.missed_day;
            result.charged_day=proof.chargedDay;
            result.fee_minor=EC_MAKEUP_FEE_MINOR_UNITS;
            result.coin_after=proof.balanceAfter;
            result.committed_at_unix_ms=proof.committedAt;
            *out=result;
            return EC_OK;
        });
    }
    static EcStatus EC_CALL applyMakeupXpPermit(EcNativeBridgeToken nonce,const EcMakeupXpPermitRequest* request,
                                               EcMakeupXpPermitResult* out) noexcept {
        return call([&](Impl& self)->EcStatus {
            const auto bound=self.bridge(nonce);
            if(bound!=EC_OK)return bound;
            if(!self.makeupFeeAvailable())return EC_UNSUPPORTED;
            if(!valid(request)||!valid(out)||!valid(&request->player)||!request->session_generation||request->reserved||
               request->action>EC_MAKEUP_XP_PERMIT_ADMIT||!valid(&request->original)||!valid(&request->draw)||
               zero(request->attempt_id))return EC_INVALID_ARGUMENT;
            const auto& original=request->original;
            const auto& stored=original.original_approval;
            const auto& draw=request->draw;
            if(!valid(&stored)||stored.fee_minor!=EC_MAKEUP_FEE_MINOR_UNITS||
               !equal(stored.world_instance,self.makeupFeeWorld)||!equal(original.world_instance,self.makeupFeeWorld)||
               !equal(draw.world_instance,original.world_instance)||!equal(draw.player_id,original.player_id)||
               !equal(draw.reservation_id,original.reservation_id)||draw.missed_day!=original.missed_day||
               zero(draw.player_id)||zero(draw.reservation_id)||zero(draw.fee_receipt_id)||zero(draw.fee_order_id)||
               draw.flags||draw.reserved||draw.plan_version!=1||original.plan_version!=1||original.ordinary_conflict)
                return EC_CONFLICT;
            Session* session{};
            const auto verified=self.extract(request->player,session);
            if(verified!=EC_OK)return verified;
            if(session->generation!=request->session_generation||
               !equal(playerId(session->actor.playerId()),original.player_id))return EC_REVOKED;
            const auto feeReceipt=id(draw.fee_receipt_id);
            const auto expected=eternal::sdk::decodeOriginalMakeupV1(feeReceipt);
            const auto end=std::end(draw.item_key);
            const auto nul=std::find(std::begin(draw.item_key),end,'\0');
            if(!expected||nul==end||!std::all_of(nul,end,[](char c){return c=='\0';})||
               std::string_view(draw.item_key,static_cast<std::size_t>(nul-std::begin(draw.item_key)))!=expected->item||
               draw.xp!=expected->xp||draw.base_coin_minor!=expected->baseCoinMinor||draw.reputation!=expected->reputation||
               draw.extra_coin_minor!=expected->extraCoinMinor||draw.item_count!=static_cast<uint32_t>(expected->itemCount))
                return EC_CONFLICT;
            const MakeupFeeIntent fee{id(original.world_instance),id(original.reservation_id),
                std::string(stored.scope_digest,64),std::string(stored.system_snapshot,64),std::string(stored.assessment_hash,64),
                original.missed_day,original.reserved_at_unix_ms,stored.execution_day,stored.review_id,
                stored.approved_at,stored.first_day,stored.end_day,stored.expected_upper_numerator,original.plan_version};
            const MakeupXpPermitIntent terms{fee,id(draw.fee_order_id),feeReceipt,id(request->attempt_id),
                draw.charged_day,draw.fee_committed_at_unix_ms,draw.frozen_at_unix_ms,
                request->staged_at_unix_ms,request->before_xp,draw.xp};
            const bool admit=request->action==EC_MAKEUP_XP_PERMIT_ADMIT;
            const auto proof=self.core->makeupXpPermit(session->actor,terms,admit);
            if(proof.status!=Status::Ok)return status(proof.status);
            auto dtoResult=dto<EcMakeupXpPermitResult>();
            dtoResult.permit_id=parseId(proof.permit);
            if(zero(dtoResult.permit_id)||id(dtoResult.permit_id)!=proof.permit||proof.fresh!=admit)
                return EC_STORAGE_FAILURE;
            dtoResult.flags=proof.fresh?EC_MAKEUP_XP_PERMIT_FRESH:EC_MAKEUP_XP_PERMIT_ORIGINAL;
            dtoResult.player_id=draw.player_id;dtoResult.world_instance=draw.world_instance;
            dtoResult.reservation_id=draw.reservation_id;dtoResult.fee_receipt_id=draw.fee_receipt_id;
            dtoResult.attempt_id=request->attempt_id;dtoResult.missed_day=draw.missed_day;dtoResult.before_xp=terms.before;
            dtoResult.xp=terms.xp;dtoResult.staged_at_unix_ms=terms.stagedAt;dtoResult.issued_at_unix_ms=proof.issuedAt;
            dtoResult.expires_at_unix_ms=proof.expiresAt;*out=dtoResult;
            return EC_OK;
        });
    }
    static EcStatus EC_CALL applyAuthorizedReward(EcNativeBridgeToken nonce,const EcAuthorizedRewardRequest* request,
                                                  EcAuthorizedRewardResult* out) noexcept {
        return call([&](Impl& self)->EcStatus {
            const auto bridge=self.bridge(nonce);
            if(bridge!=EC_OK)return bridge;
            if(!self.authorizedRewardAvailable())return EC_UNSUPPORTED;
            if(!valid(request)||!valid(out)||!valid(&request->player)||!request->session_generation||
               zero(request->player_id)||zero(request->world_instance)||zero(request->origin_id)||
               zero(request->authorization_id)||
               (request->action!=EC_AUTHORIZED_REWARD_READ&&request->action!=EC_AUTHORIZED_REWARD_SETTLE))
                return EC_INVALID_ARGUMENT;
            const auto key=text(request->definition_key,64);
            if(!key)return EC_INVALID_ARGUMENT;
            if(std::none_of(self.rewardWorlds.begin(),self.rewardWorlds.end(),
                            [&](auto w){return equal(w,request->world_instance);}))return EC_DENIED;
            Session* session=nullptr;
            const auto issuer=self.extract(request->player,session);
            if(issuer!=EC_OK)return issuer;
            if(session->generation!=request->session_generation||
               !equal(playerId(session->actor.playerId()),request->player_id))return EC_REVOKED;
            const AuthorizedRewardIntent intent{{request->purpose,id(request->world_instance),*key,
                request->definition_revision,request->coin_minor,request->reputation,
                request->scope_start_ms,request->scope_end_ms},id(request->origin_id),id(request->authorization_id),
                zero(request->scope_id)?std::string{}:id(request->scope_id)};
            const auto rule=std::find_if(self.rewardPolicies.begin(),self.rewardPolicies.end(),
                [&](const auto& policy){return policy.spec==intent.spec;});
            const auto proof=self.core->authorizedReward(session->actor,intent,
                rule==self.rewardPolicies.end()?nullptr:&*rule,request->action==EC_AUTHORIZED_REWARD_SETTLE);
            if(proof.status!=Status::Ok)return status(proof.status);
            if(proof.transactionId.size()!=35||!proof.transactionId.starts_with("tx_")||proof.completedAt<=0)
                return EC_STORAGE_FAILURE;
            auto answer=dto<EcAuthorizedRewardResult>();
            answer.purpose=request->purpose;
            answer.player_id=request->player_id;
            answer.world_instance=request->world_instance;
            answer.origin_id=request->origin_id;
            answer.authorization_id=request->authorization_id;
            answer.scope_id=parseId(proof.scope);
            answer.order_id=parseId(proof.order);
            answer.receipt_id=parseId(std::string_view(proof.transactionId).substr(3));
            if(zero(answer.scope_id)||proof.scope!=id(answer.scope_id)||zero(answer.order_id)||
               proof.order!=id(answer.order_id)||zero(answer.receipt_id)||proof.transactionId!="tx_"+id(answer.receipt_id))
                return EC_STORAGE_FAILURE;
            answer.definition_revision=request->definition_revision;
            answer.coin_minor=request->coin_minor;
            answer.reputation=request->reputation;
            answer.scope_start_ms=request->scope_start_ms;
            answer.scope_end_ms=request->scope_end_ms;
            answer.completed_at_unix_ms=static_cast<uint64_t>(proof.completedAt);
            if(proof.replayed)answer.flags=EC_AUTHORIZED_REWARD_REPLAYED;
            *out=answer;
            return EC_OK;
        });
    }
    static EcStatus EC_CALL applyWorldHomeHold(EcNativeBridgeToken nonce,const EcWorldHomeHoldRequest* request,
                                                EcWorldHomeHoldResult* out) noexcept {
        return call([&](Impl& self)->EcStatus {
            const auto bridge=self.bridge(nonce);
            if(bridge!=EC_OK)return bridge;
            if(!self.worldHomeHoldAvailable())return EC_UNSUPPORTED;
            if(!valid(request)||!valid(out)||request->reserved||request->dimension!=0||
               zero(request->world_instance)||zero(request->order_id)||zero(request->home_revision)||
               !request->session_generation||request->action<EC_WORLD_HOME_READ||
               request->action>EC_WORLD_HOME_RELEASE||request->slot<1||request->slot>4)
                return EC_INVALID_ARGUMENT;
            if(!equal(request->world_instance,self.worldHomeHoldWorld))return EC_DENIED;
            const bool capture=request->action==EC_WORLD_HOME_CAPTURE;
            const bool needsProof=request->action==EC_WORLD_HOME_HOLD||request->action==EC_WORLD_HOME_BEGIN||capture;
            const unsigned exact=needsProof?EC_WORLD_HOME_EXACT_ORDINARY:0u;
            const unsigned required=exact|(capture?EC_WORLD_HOME_OBSERVED_ARRIVAL:0u);
            if(request->proof_flags!=required||
               (capture?(zero(request->attempt_id)||zero(request->arrival_observation)):
                        (!zero(request->attempt_id)||!zero(request->arrival_observation))))
                return EC_INVALID_ARGUMENT;
            Session* session=nullptr;
            const auto checked=self.extract(request->player,session);
            if(checked!=EC_OK)return checked;
            if(session->generation!=request->session_generation||
               !equal(playerId(session->actor.playerId()),request->player_id))return EC_REVOKED;
            static_assert(static_cast<unsigned>(WorldHomeAction::Release)==EC_WORLD_HOME_RELEASE);
            static_assert(static_cast<unsigned>(WorldHomeState::Released)==EC_WORLD_HOME_RELEASED);
            const WorldHomeIntent scope{id(request->order_id),id(request->world_instance),id(request->home_revision),
                id(EcId128{self.epoch,0}),capture?id(request->attempt_id):std::string{},
                capture?id(request->arrival_observation):std::string{},session->generation,request->slot,
                request->x,request->y,request->z};
            const auto proof=self.core->worldHomeHold(session->actor,static_cast<WorldHomeAction>(request->action),scope);
            if(proof.status!=Status::Ok)return status(proof.status);
            if(proof.openedAt<=0||proof.changedAt<proof.openedAt)return EC_STORAGE_FAILURE;
            const auto tx=[](std::string_view value)->std::optional<EcReceiptId> {
                if(value.size()!=35||!value.starts_with("tx_"))return {};
                const auto result=parseId(value.substr(3));
                if(zero(result)||value.substr(3)!=id(result))return {};
                return result;
            };
            const auto hold=tx(proof.holdTx);
            if(!hold)return EC_STORAGE_FAILURE;
            auto result=dto<EcWorldHomeHoldResult>();
            result.player_id=request->player_id;
            result.world_instance=request->world_instance;
            result.order_id=request->order_id;
            result.home_revision=request->home_revision;
            result.state=static_cast<uint32_t>(proof.state);
            result.hold_receipt=*hold;
            result.opened_at_unix_ms=static_cast<uint64_t>(proof.openedAt);
            result.changed_at_unix_ms=static_cast<uint64_t>(proof.changedAt);
            if(!proof.attempt.empty()) {
                result.attempt_id=parseId(proof.attempt);
                if(zero(result.attempt_id)||id(result.attempt_id)!=proof.attempt)return EC_STORAGE_FAILURE;
            }
            if(!proof.arrival.empty()) {
                result.arrival_observation=parseId(proof.arrival);
                if(zero(result.arrival_observation)||id(result.arrival_observation)!=proof.arrival)return EC_STORAGE_FAILURE;
            }
            if(proof.state==WorldHomeState::Held||proof.state==WorldHomeState::Begun)
                result.held_minor=worldHomeFeeMinor;
            else if(proof.state==WorldHomeState::Captured) result.captured_minor=worldHomeFeeMinor;
            else if(proof.state==WorldHomeState::Released) {
                const auto release=tx(proof.releaseTx);
                if(!release)return EC_STORAGE_FAILURE;
                result.release_receipt=*release;
            } else return EC_STORAGE_FAILURE;
            if(proof.fresh) {
                if(request->action!=EC_WORLD_HOME_BEGIN||proof.state!=WorldHomeState::Begun||
                   zero(result.attempt_id))return EC_STORAGE_FAILURE;
                result.flags=EC_WORLD_HOME_FRESH_ATTEMPT;
            }
            *out=result;
            return EC_OK;
        });
    }
    static EcStatus EC_CALL lookupWorldHomeHold(EcNativeBridgeToken nonce,const EcWorldHomeJournalQuery* query,
                                                 EcWorldHomeJournalResult* out) noexcept {
        return call([&](Impl& self)->EcStatus {
            const auto bridge=self.bridge(nonce);
            if(bridge!=EC_OK)return bridge;
            if(!self.worldHomeHoldAvailable())return EC_UNSUPPORTED;
            if(!valid(query)||!valid(out)||zero(query->player_id)||!query->session_generation||
               !equal(query->world_instance,self.worldHomeHoldWorld))return EC_INVALID_ARGUMENT;
            Session* session=nullptr;
            const auto checked=self.extract(query->player,session);
            if(checked!=EC_OK)return checked;
            if(session->generation!=query->session_generation||
               !equal(playerId(session->actor.playerId()),query->player_id))return EC_REVOKED;
            const auto [result,scope]=self.core->worldHomeJournal(session->actor,id(query->world_instance),
                zero(query->order_id)?std::string{}:id(query->order_id));
            if(result!=Status::Ok)return status(result);
            auto check=dto<EcWorldHomeHoldRequest>();
            check.action=EC_WORLD_HOME_READ;
            check.player=query->player;
            check.session_generation=query->session_generation;
            check.player_id=query->player_id;
            check.world_instance=query->world_instance;
            check.order_id=parseId(scope.order);
            check.home_revision=parseId(scope.revision);
            check.slot=scope.slot;check.x=scope.x;check.y=scope.y;check.z=scope.z;
            auto answer=dto<EcWorldHomeJournalResult>();
            answer.receipt=dto<EcWorldHomeHoldResult>();
            const auto confirmed=applyWorldHomeHold(nonce,&check,&answer.receipt);
            if(confirmed!=EC_OK)return confirmed;
            answer.slot=check.slot;answer.x=check.x;answer.y=check.y;answer.z=check.z;
            *out=answer;
            return EC_OK;
        });
    }
    static EcStatus EC_CALL applyWorldDeathFare(EcNativeBridgeToken nonce,const EcWorldDeathFareRequest* request,
                                                EcWorldDeathFareResult* out) noexcept {
        return call([&](Impl& self)->EcStatus {
            const auto bridge=self.bridge(nonce);
            if(bridge!=EC_OK)return bridge;
            if(!self.worldDeathFareAvailable())return EC_UNSUPPORTED;
            if(!valid(request)||!valid(out)||request->reserved||request->reserved2||request->dimension!=0||
               request->died_at_unix_ms<=0||
               zero(request->world_instance)||zero(request->order_id)||zero(request->original_death)||
               !request->session_generation||request->action<EC_WORLD_DEATH_READ||
               request->action>EC_WORLD_DEATH_RELEASE)
                return EC_INVALID_ARGUMENT;
            if(!equal(request->world_instance,self.worldDeathFareWorld))return EC_DENIED;
            const bool capture=request->action==EC_WORLD_DEATH_CAPTURE;
            const bool needsProof=request->action==EC_WORLD_DEATH_HOLD||request->action==EC_WORLD_DEATH_BEGIN||capture;
            const unsigned exact=needsProof?EC_WORLD_DEATH_EXACT_DEATH:0u;
            const unsigned required=exact|(capture?EC_WORLD_DEATH_OBSERVED_ARRIVAL:0u);
            if(request->proof_flags!=required||
               (capture?(zero(request->attempt_id)||zero(request->arrival_observation)):
                        (!zero(request->attempt_id)||!zero(request->arrival_observation))))
                return EC_INVALID_ARGUMENT;
            Session* session=nullptr;
            const auto checked=self.extract(request->player,session);
            if(checked!=EC_OK)return checked;
            if(session->generation!=request->session_generation||
               !equal(playerId(session->actor.playerId()),request->player_id))return EC_REVOKED;
            static_assert(static_cast<unsigned>(WorldDeathFareAction::Release)==EC_WORLD_DEATH_RELEASE);
            static_assert(static_cast<unsigned>(WorldDeathFareState::Released)==EC_WORLD_DEATH_RELEASED);
            const WorldDeathFareIntent scope{id(request->order_id),id(request->world_instance),id(request->original_death),
                id(EcId128{self.epoch,0}),capture?id(request->attempt_id):std::string{},
                capture?id(request->arrival_observation):std::string{},session->generation,self.now(),
                self.worldDeathEpochStart,request->died_at_unix_ms,request->x,request->y,request->z};
            const auto proof=self.core->worldDeathFare(session->actor,static_cast<WorldDeathFareAction>(request->action),scope);
            if(proof.coolingDown)return EC_LIMIT_EXCEEDED;
            if(proof.status!=Status::Ok)return status(proof.status);
            if(proof.openedAt<=0||proof.changedAt<proof.openedAt)return EC_STORAGE_FAILURE;
            const auto tx=[](std::string_view value)->std::optional<EcReceiptId> {
                if(value.size()!=35||!value.starts_with("tx_"))return {};
                const auto result=parseId(value.substr(3));
                if(zero(result)||value.substr(3)!=id(result))return {};
                return result;
            };
            const auto hold=tx(proof.holdTx);
            if(!hold)return EC_STORAGE_FAILURE;
            auto result=dto<EcWorldDeathFareResult>();
            result.player_id=request->player_id;
            result.world_instance=request->world_instance;
            result.order_id=request->order_id;
            result.original_death=request->original_death;
            result.died_at_unix_ms=request->died_at_unix_ms;
            result.state=static_cast<uint32_t>(proof.state);
            result.hold_receipt=*hold;
            result.opened_at_unix_ms=static_cast<uint64_t>(proof.openedAt);
            result.changed_at_unix_ms=static_cast<uint64_t>(proof.changedAt);
            if(!proof.attempt.empty()) {
                result.attempt_id=parseId(proof.attempt);
                if(zero(result.attempt_id)||id(result.attempt_id)!=proof.attempt)return EC_STORAGE_FAILURE;
            }
            if(!proof.arrival.empty()) {
                result.arrival_observation=parseId(proof.arrival);
                if(zero(result.arrival_observation)||id(result.arrival_observation)!=proof.arrival)return EC_STORAGE_FAILURE;
            }
            if(proof.state==WorldDeathFareState::Held||proof.state==WorldDeathFareState::Begun)
                result.held_minor=worldDeathFareMinor;
            else if(proof.state==WorldDeathFareState::Captured) result.captured_minor=worldDeathFareMinor;
            else if(proof.state==WorldDeathFareState::Released) {
                const auto release=tx(proof.releaseTx);
                if(!release)return EC_STORAGE_FAILURE;
                result.release_receipt=*release;
            } else return EC_STORAGE_FAILURE;
            if(proof.fresh) {
                if(request->action!=EC_WORLD_DEATH_BEGIN||proof.state!=WorldDeathFareState::Begun||
                   zero(result.attempt_id))return EC_STORAGE_FAILURE;
                result.flags=EC_WORLD_DEATH_FRESH_ATTEMPT;
            }
            *out=result;
            return EC_OK;
        });
    }
    static EcStatus EC_CALL lookupWorldDeathFare(EcNativeBridgeToken nonce,const EcWorldDeathFareJournalQuery* query,
                                                 EcWorldDeathFareJournalResult* out) noexcept {
        return call([&](Impl& self)->EcStatus {
            const auto bridge=self.bridge(nonce);
            if(bridge!=EC_OK)return bridge;
            if(!self.worldDeathFareAvailable())return EC_UNSUPPORTED;
            if(!valid(query)||!valid(out)||zero(query->player_id)||!query->session_generation||
               !equal(query->world_instance,self.worldDeathFareWorld))return EC_INVALID_ARGUMENT;
            Session* session=nullptr;
            const auto checked=self.extract(query->player,session);
            if(checked!=EC_OK)return checked;
            if(session->generation!=query->session_generation||
               !equal(playerId(session->actor.playerId()),query->player_id))return EC_REVOKED;
            const auto [result,scope]=self.core->worldDeathFareJournal(session->actor,id(query->world_instance),
                zero(query->order_id)?std::string{}:id(query->order_id));
            if(result!=Status::Ok)return status(result);
            auto check=dto<EcWorldDeathFareRequest>();
            check.action=EC_WORLD_DEATH_READ;
            check.player=query->player;
            check.session_generation=query->session_generation;
            check.player_id=query->player_id;
            check.world_instance=query->world_instance;
            check.order_id=parseId(scope.order);
            check.original_death=parseId(scope.death);
            check.died_at_unix_ms=scope.diedAt;check.x=scope.x;check.y=scope.y;check.z=scope.z;
            auto answer=dto<EcWorldDeathFareJournalResult>();
            answer.receipt=dto<EcWorldDeathFareResult>();
            const auto confirmed=applyWorldDeathFare(nonce,&check,&answer.receipt);
            if(confirmed!=EC_OK)return confirmed;
            answer.x=check.x;answer.y=check.y;answer.z=check.z;
            *out=answer;
            return EC_OK;
        });
    }
#include "WorldRemoteFare.inc"
    static EcStatus EC_CALL applyWorldRoamFare(EcNativeBridgeToken nonce,const EcWorldRoamFareRequest* request,
                                                EcWorldRoamFareResult* out) noexcept {
        return call([&](Impl& self)->EcStatus {
            const auto bridge=self.bridge(nonce);
            if(bridge!=EC_OK)return bridge;
            if(!self.worldRoamFareAvailable())return EC_UNSUPPORTED;
            if(!valid(request)||!valid(out)||request->reserved||request->reserved2||request->dimension!=0||
               zero(request->world_instance)||zero(request->order_id)||zero(request->draw_id)||
               !request->session_generation||request->action<EC_WORLD_ROAM_READ||
               request->action>EC_WORLD_ROAM_RELEASE)
                return EC_INVALID_ARGUMENT;
            if(!equal(request->world_instance,self.worldRoamFareWorld))return EC_DENIED;
            const bool capture=request->action==EC_WORLD_ROAM_CAPTURE;
            const bool needsProof=request->action==EC_WORLD_ROAM_HOLD||request->action==EC_WORLD_ROAM_BEGIN||capture;
            const unsigned exact=needsProof?EC_WORLD_ROAM_EXACT_DRAW:0u;
            const unsigned required=exact|(capture?EC_WORLD_ROAM_OBSERVED_ARRIVAL:0u);
            if(request->proof_flags!=required||
               (capture?(zero(request->attempt_id)||zero(request->arrival_observation)):
                        (!zero(request->attempt_id)||!zero(request->arrival_observation))))
                return EC_INVALID_ARGUMENT;
            Session* session=nullptr;
            const auto checked=self.extract(request->player,session);
            if(checked!=EC_OK)return checked;
            if(session->generation!=request->session_generation||
               !equal(playerId(session->actor.playerId()),request->player_id))return EC_REVOKED;
            static_assert(static_cast<unsigned>(WorldRoamFareAction::Release)==EC_WORLD_ROAM_RELEASE);
            static_assert(static_cast<unsigned>(WorldRoamFareState::Released)==EC_WORLD_ROAM_RELEASED);
            const WorldRoamFareIntent scope{id(request->order_id),id(request->world_instance),id(request->draw_id),
                id(EcId128{self.epoch,0}),capture?id(request->attempt_id):std::string{},
                capture?id(request->arrival_observation):std::string{},session->generation,self.now(),
                self.worldRoamEpochStart,request->anchor_x,request->anchor_z,request->x,request->y,request->z};
            const auto proof=self.core->worldRoamFare(session->actor,static_cast<WorldRoamFareAction>(request->action),scope);
            if(proof.coolingDown)return EC_LIMIT_EXCEEDED;
            if(proof.status!=Status::Ok)return status(proof.status);
            if(proof.openedAt<=0||proof.changedAt<proof.openedAt)return EC_STORAGE_FAILURE;
            const auto tx=[](std::string_view value)->std::optional<EcReceiptId> {
                if(value.size()!=35||!value.starts_with("tx_"))return {};
                const auto result=parseId(value.substr(3));
                if(zero(result)||value.substr(3)!=id(result))return {};
                return result;
            };
            const auto hold=tx(proof.holdTx);
            if(!hold)return EC_STORAGE_FAILURE;
            auto result=dto<EcWorldRoamFareResult>();
            result.player_id=request->player_id;
            result.world_instance=request->world_instance;
            result.order_id=request->order_id;
            result.draw_id=request->draw_id;
            result.anchor_x=request->anchor_x;result.anchor_z=request->anchor_z;
            result.state=static_cast<uint32_t>(proof.state);
            result.hold_receipt=*hold;
            result.opened_at_unix_ms=static_cast<uint64_t>(proof.openedAt);
            result.changed_at_unix_ms=static_cast<uint64_t>(proof.changedAt);
            if(!proof.attempt.empty()) {
                result.attempt_id=parseId(proof.attempt);
                if(zero(result.attempt_id)||id(result.attempt_id)!=proof.attempt)return EC_STORAGE_FAILURE;
            }
            if(!proof.arrival.empty()) {
                result.arrival_observation=parseId(proof.arrival);
                if(zero(result.arrival_observation)||id(result.arrival_observation)!=proof.arrival)return EC_STORAGE_FAILURE;
            }
            if(proof.state==WorldRoamFareState::Held||proof.state==WorldRoamFareState::Begun)
                result.held_minor=worldRoamFareMinor;
            else if(proof.state==WorldRoamFareState::Captured) result.captured_minor=worldRoamFareMinor;
            else if(proof.state==WorldRoamFareState::Released) {
                const auto release=tx(proof.releaseTx);
                if(!release)return EC_STORAGE_FAILURE;
                result.release_receipt=*release;
            } else return EC_STORAGE_FAILURE;
            if(proof.fresh) {
                if(request->action!=EC_WORLD_ROAM_BEGIN||proof.state!=WorldRoamFareState::Begun||
                   zero(result.attempt_id))return EC_STORAGE_FAILURE;
                result.flags=EC_WORLD_ROAM_FRESH_ATTEMPT;
            }
            *out=result;
            return EC_OK;
        });
    }
    static EcStatus EC_CALL lookupWorldRoamFare(EcNativeBridgeToken nonce,const EcWorldRoamFareJournalQuery* query,
                                                 EcWorldRoamFareJournalResult* out) noexcept {
        return call([&](Impl& self)->EcStatus {
            const auto bridge=self.bridge(nonce);
            if(bridge!=EC_OK)return bridge;
            if(!self.worldRoamFareAvailable())return EC_UNSUPPORTED;
            if(!valid(query)||!valid(out)||zero(query->player_id)||!query->session_generation||
               !equal(query->world_instance,self.worldRoamFareWorld))return EC_INVALID_ARGUMENT;
            Session* session=nullptr;
            const auto checked=self.extract(query->player,session);
            if(checked!=EC_OK)return checked;
            if(session->generation!=query->session_generation||
               !equal(playerId(session->actor.playerId()),query->player_id))return EC_REVOKED;
            const auto [result,scope]=self.core->worldRoamFareJournal(session->actor,id(query->world_instance),
                zero(query->order_id)?std::string{}:id(query->order_id));
            if(result!=Status::Ok)return status(result);
            auto check=dto<EcWorldRoamFareRequest>();
            check.action=EC_WORLD_ROAM_READ;
            check.player=query->player;
            check.session_generation=query->session_generation;
            check.player_id=query->player_id;
            check.world_instance=query->world_instance;
            check.order_id=parseId(scope.order);
            check.draw_id=parseId(scope.draw);
            check.anchor_x=scope.anchorX;check.anchor_z=scope.anchorZ;check.x=scope.x;check.y=scope.y;check.z=scope.z;
            auto answer=dto<EcWorldRoamFareJournalResult>();
            answer.receipt=dto<EcWorldRoamFareResult>();
            const auto confirmed=applyWorldRoamFare(nonce,&check,&answer.receipt);
            if(confirmed!=EC_OK)return confirmed;
            answer.x=check.x;answer.y=check.y;answer.z=check.z;
            *out=answer;
            return EC_OK;
        });
    }
    static EcStatus EC_CALL applyWorldPairFare(EcNativeBridgeToken nonce,const EcWorldPairFareRequest* request,
                                                EcWorldPairFareResult* out) noexcept {
        return call([&](Impl& self)->EcStatus {
            const auto bridge=self.bridge(nonce);
            if(bridge!=EC_OK)return bridge;
            if(!self.worldPairFareAvailable())return EC_UNSUPPORTED;
            if(!valid(request)||!valid(out)||request->reserved||request->reserved2||request->dimension!=0||
               zero(request->world_instance)||zero(request->order_id)||zero(request->invitation_id)||
               zero(request->peer_id)||equal(request->peer_id,request->player_id)||!request->peer_session||
               !request->session_generation||request->action<EC_WORLD_PAIR_READ||
               request->action>EC_WORLD_PAIR_RELEASE)
                return EC_INVALID_ARGUMENT;
            if(!equal(request->world_instance,self.worldPairFareWorld))return EC_DENIED;
            const bool capture=request->action==EC_WORLD_PAIR_CAPTURE;
            const bool needsProof=request->action==EC_WORLD_PAIR_HOLD||request->action==EC_WORLD_PAIR_BEGIN||capture;
            const unsigned exact=needsProof?EC_WORLD_PAIR_EXACT_INVITATION:0u;
            const unsigned required=exact|(capture?EC_WORLD_PAIR_OBSERVED_ARRIVAL:0u);
            if(request->proof_flags!=required||
               (capture?(zero(request->attempt_id)||zero(request->arrival_observation)):
                        (!zero(request->attempt_id)||!zero(request->arrival_observation))))
                return EC_INVALID_ARGUMENT;
            Session* session=nullptr;
            const auto checked=self.extract(request->player,session);
            if(checked!=EC_OK)return checked;
            if(session->generation!=request->session_generation||
               !equal(playerId(session->actor.playerId()),request->player_id))return EC_REVOKED;
            if(needsProof) {
                Session* peer=nullptr;
                const auto checkedPeer=self.extract(request->peer,peer);
                if(checkedPeer!=EC_OK)return checkedPeer;
                if(peer->generation!=request->peer_session ||
                   !equal(playerId(peer->actor.playerId()),request->peer_id))return EC_REVOKED;
            }
            static_assert(static_cast<unsigned>(WorldPairFareAction::Release)==EC_WORLD_PAIR_RELEASE);
            static_assert(static_cast<unsigned>(WorldPairFareState::Released)==EC_WORLD_PAIR_RELEASED);
            const WorldPairFareIntent scope{id(request->order_id),id(request->world_instance),id(request->invitation_id),id(request->peer_id),
                id(EcId128{self.epoch,0}),capture?id(request->attempt_id):std::string{},
                capture?id(request->arrival_observation):std::string{},session->generation,request->peer_session,self.now(),
                request->x,request->y,request->z};
            const auto proof=self.core->worldPairFare(session->actor,static_cast<WorldPairFareAction>(request->action),scope);
            if(proof.status!=Status::Ok)return status(proof.status);
            if(proof.openedAt<=0||proof.changedAt<proof.openedAt)return EC_STORAGE_FAILURE;
            const auto tx=[](std::string_view value)->std::optional<EcReceiptId> {
                if(value.size()!=35||!value.starts_with("tx_"))return {};
                const auto result=parseId(value.substr(3));
                if(zero(result)||value.substr(3)!=id(result))return {};
                return result;
            };
            const auto hold=tx(proof.holdTx);
            if(!hold)return EC_STORAGE_FAILURE;
            auto result=dto<EcWorldPairFareResult>();
            result.player_id=request->player_id;
            result.world_instance=request->world_instance;
            result.order_id=request->order_id;
            result.invitation_id=request->invitation_id;
            result.peer_id=request->peer_id;result.peer_session=request->peer_session;
            result.state=static_cast<uint32_t>(proof.state);
            result.hold_receipt=*hold;
            result.opened_at_unix_ms=static_cast<uint64_t>(proof.openedAt);
            result.changed_at_unix_ms=static_cast<uint64_t>(proof.changedAt);
            if(!proof.attempt.empty()) {
                result.attempt_id=parseId(proof.attempt);
                if(zero(result.attempt_id)||id(result.attempt_id)!=proof.attempt)return EC_STORAGE_FAILURE;
            }
            if(!proof.arrival.empty()) {
                result.arrival_observation=parseId(proof.arrival);
                if(zero(result.arrival_observation)||id(result.arrival_observation)!=proof.arrival)return EC_STORAGE_FAILURE;
            }
            if(proof.state==WorldPairFareState::Held||proof.state==WorldPairFareState::Begun)
                result.held_minor=worldPairFareMinor;
            else if(proof.state==WorldPairFareState::Captured) result.captured_minor=worldPairFareMinor;
            else if(proof.state==WorldPairFareState::Released) {
                const auto release=tx(proof.releaseTx);
                if(!release)return EC_STORAGE_FAILURE;
                result.release_receipt=*release;
            } else return EC_STORAGE_FAILURE;
            if(proof.fresh) {
                if(request->action!=EC_WORLD_PAIR_BEGIN||proof.state!=WorldPairFareState::Begun||
                   zero(result.attempt_id))return EC_STORAGE_FAILURE;
                result.flags=EC_WORLD_PAIR_FRESH_ATTEMPT;
            }
            *out=result;
            return EC_OK;
        });
    }
    static EcStatus EC_CALL lookupWorldPairFare(EcNativeBridgeToken nonce,const EcWorldPairFareJournalQuery* query,
                                                 EcWorldPairFareJournalResult* out) noexcept {
        return call([&](Impl& self)->EcStatus {
            const auto bridge=self.bridge(nonce);
            if(bridge!=EC_OK)return bridge;
            if(!self.worldPairFareAvailable())return EC_UNSUPPORTED;
            if(!valid(query)||!valid(out)||zero(query->player_id)||!query->session_generation||
               !equal(query->world_instance,self.worldPairFareWorld))return EC_INVALID_ARGUMENT;
            Session* session=nullptr;
            const auto checked=self.extract(query->player,session);
            if(checked!=EC_OK)return checked;
            if(session->generation!=query->session_generation||
               !equal(playerId(session->actor.playerId()),query->player_id))return EC_REVOKED;
            const auto [result,scope]=self.core->worldPairFareJournal(session->actor,id(query->world_instance),
                zero(query->order_id)?std::string{}:id(query->order_id));
            if(result!=Status::Ok)return status(result);
            auto check=dto<EcWorldPairFareRequest>();
            check.action=EC_WORLD_PAIR_READ;
            check.player=query->player;
            check.session_generation=query->session_generation;
            check.player_id=query->player_id;
            check.world_instance=query->world_instance;
            check.order_id=parseId(scope.order);
            check.invitation_id=parseId(scope.invite);
            check.peer_id=parseId(scope.peer);check.peer_session=scope.peerSession;check.x=scope.x;check.y=scope.y;check.z=scope.z;
            auto answer=dto<EcWorldPairFareJournalResult>();
            answer.receipt=dto<EcWorldPairFareResult>();
            const auto confirmed=applyWorldPairFare(nonce,&check,&answer.receipt);
            if(confirmed!=EC_OK)return confirmed;
            answer.x=check.x;answer.y=check.y;answer.z=check.z;
            *out=answer;
            return EC_OK;
        });
    }
    static EcStatus EC_CALL applyWorldLandFare(EcNativeBridgeToken nonce,const EcExpansionFareRequest* q,
                                               EcExpansionFareProof* out) noexcept {
        return call([&](Impl& self)->EcStatus {
            const auto allowed=self.bridge(nonce);
            if(allowed!=EC_OK)return allowed;
            if(!self.worldLandFareAvailable())return EC_UNSUPPORTED;
            if(!valid(q)||!valid(out)||q->reserved||!q->session||zero(q->owner)||
               q->action<EC_EXPANSION_READ||q->action>EC_EXPANSION_CLOSE||
               !equal(q->save,self.worldLandFareWorld))return EC_INVALID_ARGUMENT;
            Session* session=nullptr;
            const auto checked=self.extract(q->player,session);
            if(checked!=EC_OK)return checked;
            if(session->generation!=q->session||!equal(playerId(session->actor.playerId()),q->owner))return EC_REVOKED;
            WorldLandFareIntent desired;
            const bool read=q->action==EC_EXPANSION_READ;
            if(read) {
                const auto [statusCode,stored]=self.core->worldLandFareJournal(session->actor,id(q->save),
                    zero(q->order)?std::string{}:id(q->order));
                if(statusCode!=Status::Ok)return status(statusCode);
                desired=stored;
            } else {
                const auto& world=q->world;
                const auto& t=world.original;const auto& g=t.geometry;
                if(!valid(&world)||world.reserved||!valid(&g)||g.reserved||g.dimension!=0||g.land_id<=0||
                   zero(q->order)||!equal(q->order,t.order)||!equal(q->owner,g.owner)||!equal(q->save,g.world_instance)||
                   zero(t.base_revision)||zero(g.original_claim)||zero(q->order)||
                   !zero(world.cancel_proof)||!zero(world.capture_proof))return EC_INVALID_ARGUMENT;
                const bool exactStep=(g.width==32&&g.next_width==48&&g.reputation_threshold==100&&g.price_minor==80000)||
                    (g.width==48&&g.next_width==64&&g.reputation_threshold==300&&g.price_minor==200000)||
                    (g.width==64&&g.next_width==96&&g.reputation_threshold==800&&g.price_minor==500000);
                if(!exactStep||g.center_x < -1048573||g.center_x>1048573||g.center_z < -1048573||g.center_z>1048573||
                   g.x0!=g.center_x-static_cast<int>(g.width)/2||g.z0!=g.center_z-static_cast<int>(g.width)/2||
                   g.next_x0!=g.center_x-static_cast<int>(g.next_width)/2||
                   g.next_z0!=g.center_z-static_cast<int>(g.next_width)/2)return EC_DENIED;
                const bool commit=q->action==EC_EXPANSION_CAPTURE;
                if(commit?(world.state!=EW_EXPANSION_APPLIED||zero(world.hold)||zero(world.attempt)||
                           !equal(world.actual_world_revision,q->order)):
                          (world.state!=EW_EXPANSION_RESERVED||!zero(world.hold)||!zero(world.attempt)||
                           !zero(world.actual_world_revision)))return EC_DENIED;
                desired={id(q->order),id(q->save),id(g.original_claim),id(t.base_revision),{},
                    commit?id(world.attempt):std::string{},commit?id(world.actual_world_revision):std::string{},
                    q->session,g.land_id,g.center_x,g.center_z,g.width,g.next_width};
                if(commit) {
                    auto query=desired;query.attempt.clear();query.worldReceipt.clear();
                    query.epoch=id(EcId128{self.epoch,0});
                    const auto prior=self.core->worldLandFare(session->actor,WorldLandFareAction::Read,query);
                    if(prior.status!=Status::Ok)return status(prior.status);
                    const auto hold=id(world.hold);
                    if(prior.holdTx!="tx_"+hold||prior.attempt!=desired.attempt)return EC_CONFLICT;
                }
            }
            desired.epoch=id(EcId128{self.epoch,0});
            desired.session=q->session;
            const auto stage=static_cast<WorldLandFareAction>(q->action);
            const auto reply=self.core->worldLandFare(session->actor,stage,desired);
            if(reply.status!=Status::Ok)return status(reply.status);
            const auto receipt=[](std::string_view s,bool prefixed=false)->EcId128 {
                if(s.empty())return {};
                if(prefixed){if(!s.starts_with("tx_"))throw std::runtime_error("invalid land hold receipt");s.remove_prefix(3);}
                const auto k=parseId(s);
                if(zero(k)||id(k)!=s)throw std::runtime_error("invalid land expansion receipt");
                return k;
            };
            auto result=dto<EcExpansionFareProof>();
            result.state=static_cast<uint32_t>(reply.state);
            auto& t=result.original;
            t.order=receipt(desired.order);t.base_revision=receipt(desired.revision);
            auto& g=t.geometry;
            g=dto<EwLandExpansionCandidate>();g.owner=q->owner;g.world_instance=q->save;
            g.original_claim=receipt(desired.first);g.land_id=desired.land;g.width=desired.oldWidth;
            g.next_width=desired.newWidth;g.price_minor=reply.price;
            g.reputation_threshold=g.width==32?100:g.width==48?300:800;
            g.center_x=desired.centerX;g.center_z=desired.centerZ;
            g.x0=g.center_x-static_cast<int>(g.width)/2;g.z0=g.center_z-static_cast<int>(g.width)/2;
            g.next_x0=g.center_x-static_cast<int>(g.next_width)/2;g.next_z0=g.center_z-static_cast<int>(g.next_width)/2;
            result.hold=receipt(reply.holdTx,true);result.attempt=receipt(reply.attempt);
            result.world_receipt=receipt(reply.worldReceipt);result.terminal_proof=receipt(reply.finalKey);
            *out=result;return EC_OK;
        });
    }
    static EcStatus EC_CALL applyStarterSilver(EcNativeBridgeToken nonce,
        const EcStarterSilverRequest* request,EcStarterSilverResult* out) noexcept {
        return call([&](Impl& self)->EcStatus {
            const auto allowed=self.bridge(nonce);
            if(allowed!=EC_OK)return allowed;
            if(!self.starterSilverAvailable())return EC_UNSUPPORTED;
            if(!valid(request)||!valid(out)||!valid(&request->query)||!request->session_generation)
                return EC_INVALID_ARGUMENT;
            const auto& q=request->query;
            if(q.reserved||q.plan_version!=1||(q.action!=EC_STARTER_SILVER_READ&&q.action!=EC_STARTER_SILVER_SETTLE)||
               zero(q.player_id)||zero(q.world_instance)||zero(q.claim_id))return EC_INVALID_ARGUMENT;
            if(!equal(q.world_instance,self.lifeStarterWorld))return EC_DENIED;
            Session* session=nullptr;
            const auto checked=self.extract(request->player,session);
            if(checked!=EC_OK)return checked;
            if(session->generation!=request->session_generation||
               !equal(playerId(session->actor.playerId()),q.player_id))return EC_REVOKED;
            const StarterSilverIntent frozen{id(q.world_instance),id(q.claim_id)};
            const auto proof=q.action==EC_STARTER_SILVER_READ?self.core->readStarterSilver(session->actor,frozen):
                                                            self.core->settleStarterSilver(session->actor,frozen);
            if(proof.status!=Status::Ok)return status(proof.status);
            if(proof.committedAt<=0||proof.transactionId.size()!=35||!proof.transactionId.starts_with("tx_"))
                return EC_STORAGE_FAILURE;
            auto result=dto<EcStarterSilverResult>();
            result.receipt_id=parseId(std::string_view(proof.transactionId).substr(3));
            if(zero(result.receipt_id)||proof.transactionId!="tx_"+id(result.receipt_id))return EC_STORAGE_FAILURE;
            result.player_id=playerId(session->actor.playerId());
            result.world_instance=q.world_instance;result.claim_id=q.claim_id;
            result.completed_at_unix_ms=static_cast<uint64_t>(proof.committedAt);
            result.plan_version=q.plan_version;result.coin_minor=30000;
            if(proof.replayed)result.flags=EC_P2_SUBMISSION_REPLAYED;
            *out=result;
            return EC_OK;
        });
    }
    static EcStatus EC_CALL checkinLedger(EcNativeBridgeToken nonce,
        const EcNativeLifeCheckinLedgerRequest* request,EcNativeLifeCheckinLedgerResult* out) noexcept {
        return call([&](Impl& self)->EcStatus {
            const auto access=self.bridge(nonce);
            if(access!=EC_OK)return access;
            if(!self.lifeCheckinLedgerAvailable())return EC_UNSUPPORTED;
            if(!valid(request)||!valid(out)||request->reserved||
               (request->action!=EC_NATIVE_LIFE_CHECKIN_LEDGER_READ&&
                request->action!=EC_NATIVE_LIFE_CHECKIN_LEDGER_SETTLE)||
               zero(request->player_id)||zero(request->world_instance)||zero(request->claim_id)||
               !request->session_generation)return EC_INVALID_ARGUMENT;
            if(!equal(request->world_instance,self.lifeCheckinWorld))return EC_DENIED;
            Session* session=nullptr;
            const auto checked=self.extract(request->player,session);
            if(checked!=EC_OK)return checked;
            if(session->generation!=request->session_generation||
               !equal(playerId(session->actor.playerId()),request->player_id))return EC_REVOKED;
            const LifeCheckinLedgerIntent frozen{id(request->world_instance),id(request->claim_id),
                request->service_day,request->base_coin_minor,request->extra_coin_minor,
                request->reputation,request->plan_version};
            if(request->action==EC_NATIVE_LIFE_CHECKIN_LEDGER_SETTLE) {
                constexpr uint64_t shift=14400000,day=86400000;
                const auto at=wall();
                if(at>static_cast<uint64_t>(INT64_MAX)-shift||request->service_day<0)
                    return EC_INVALID_ARGUMENT;
                if((at+shift)/day!=static_cast<uint64_t>(request->service_day))return EC_EXPIRED;
            }
            const auto proof=request->action==EC_NATIVE_LIFE_CHECKIN_LEDGER_READ
                ?self.core->readLifeCheckinLedger(session->actor,frozen)
                :self.core->settleLifeCheckinLedger(session->actor,frozen);
            if(proof.status!=Status::Ok)return status(proof.status);
            if(proof.transactionId.size()!=35||!proof.transactionId.starts_with("tx_")||proof.committedAt<=0)
                return EC_STORAGE_FAILURE;
            auto result=dto<EcNativeLifeCheckinLedgerResult>();
            result.receipt_id=parseId(std::string_view(proof.transactionId).substr(3));
            if(zero(result.receipt_id)||proof.transactionId!="tx_"+id(result.receipt_id))return EC_STORAGE_FAILURE;
            result.player_id=playerId(session->actor.playerId());
            result.world_instance=request->world_instance;result.claim_id=request->claim_id;
            result.completed_at_unix_ms=static_cast<uint64_t>(proof.committedAt);
            result.service_day=frozen.serviceDay;result.plan_version=frozen.planVersion;
            result.base_coin_minor=frozen.baseCoinMinor;result.extra_coin_minor=frozen.extraCoinMinor;
            result.reputation=frozen.reputation;
            if(proof.replayed)result.flags=EC_P2_SUBMISSION_REPLAYED;
            *out=result;
            return EC_OK;
        });
    }
#endif
    static EcStatus EC_CALL bindModule(EcNativeBridgeToken nonce,const EcNativeModuleBindingRequest* request,EcNativeModuleBindingResult* out)noexcept{return call([&](Impl& self)->EcStatus{auto code=self.bridge(nonce);if(code!=EC_OK)return code;if(!valid(request)||!valid(out)||request->flags||request->reserved0||request->reserved1||(request->approved_module_capabilities&~EC_MODULE_CAP_ALL)||(request->approved_permissions&~EC_P2_PERMISSION_ALL)||!request->module_generation||!request->budget_period_ms||request->money_limit_per_request<0||request->reputation_limit_per_request<0||request->money_budget_per_period<0||request->reputation_budget_per_period<0)return EC_INVALID_ARGUMENT;auto module=text(request->module_id,64);if(!module||!moduleName(*module))return EC_INVALID_ARGUMENT;auto policy=self.policies.find(*module);if(policy==self.policies.end())return EC_DENIED;auto caps=policy->second&request->approved_module_capabilities;if(!caps)return EC_DENIED;if(self.bindings.size()>=128)return EC_LIMIT_EXCEEDED;if(self.generations[*module]>=request->module_generation)return EC_CONFLICT;auto key=self.createBinding(*module,request->module_generation,caps,request->approved_permissions,std::min<INT64>(request->money_limit_per_request,1000000),std::min<INT64>(request->reputation_limit_per_request,10000),std::min<INT64>(request->money_budget_per_period,6000000),std::min<INT64>(request->reputation_budget_per_period,60000),std::max<std::uint64_t>(request->budget_period_ms,60000));self.generations[*module]=request->module_generation;auto& b=*self.bindings.at(key);*out=dto<EcNativeModuleBindingResult>();out->scoped_api=&b.table;out->table_size=sizeof(b.table);out->caller_context=b.table.caller_context;out->caller_generation=b.generation;out->instance_epoch=self.epoch;return EC_OK;});}
    static EcStatus EC_CALL revokeModule(EcNativeBridgeToken nonce,const EcNativeModuleRevokeRequest* request)noexcept{return call([&](Impl& self)->EcStatus{auto code=self.bridge(nonce,true);if(code!=EC_OK)return code;if(!valid(request)||request->reserved||!text(request->reason,256))return EC_INVALID_ARGUMENT;auto binding=self.bindings.find(id(request->caller_context));if(binding==self.bindings.end())return EC_NOT_FOUND;if(binding->second->generation!=request->caller_generation)return EC_CONFLICT;if(self.activeCallbacks)return EC_CONFLICT;binding->second->active=false;auto key=binding->first;std::erase_if(self.routes,[&](const auto& row){return row.second.binding==key;});std::erase_if(self.invocations,[&](const auto& row){return row.second.binding==key;});std::erase_if(self.deliveries,[&](const auto& row){auto consumer=self.consumers.find(row.second.consumer);return consumer==self.consumers.end()||consumer->second.binding==key;});std::erase_if(self.consumers,[&](const auto& row){return row.second.binding==key;});std::erase_if(self.capabilities,[&](const auto& row){return row.second.binding==key;});return EC_OK;});}
    static EcStatus EC_CALL readFirstJoin(EcNativeBridgeToken nonce,const EcFirstJoinQuery* request,
                                           EcFirstJoinFact* out) noexcept {
        return call([&](Impl& self)->EcStatus {
            const auto allowed=self.bridge(nonce);
            if(allowed!=EC_OK)return allowed;
            if(!valid(request)||!valid(out)||request->reserved||!request->session_generation||zero(request->player_id))
                return EC_INVALID_ARGUMENT;
            Session* session=nullptr;
            const auto checked=self.extract(request->player,session);
            if(checked!=EC_OK)return checked;
            const auto player=playerId(session->actor.playerId());
            if(session->generation!=request->session_generation||!equal(player,request->player_id))return EC_REVOKED;
            const auto fact=self.core->firstJoinOrigin(session->actor);
            if(fact.status!=Status::Ok)return status(fact.status);
            auto result=dto<EcFirstJoinFact>();
            result.player_id=player;
            result.session_generation=session->generation;
            result.first_seen_unix_ms=fact.firstSeen;
            *out=result;
            return EC_OK;
        });
    }
    static EcStatus EC_CALL authenticate(EcNativeBridgeToken nonce,const EcNativePlayerIdentity* request,EcNativeJoinResult* out)noexcept{return call([&](Impl& self)->EcStatus{auto code=self.bridge(nonce);if(code!=EC_OK)return code;if(!valid(request)||!valid(out)||request->is_fully_authenticated!=1||request->is_simulated||!request->trusted_xuid||zero(request->trusted_uuid)||!equal(request->trusted_uuid,request->client_uuid))return EC_DENIED;auto display=text(request->display_name,128);if(!display)return EC_INVALID_UTF8;auto result=self.core->ensurePlayer({uuid(request->trusted_uuid),std::to_string(request->trusted_xuid),*display});if(result.status!=Status::Ok||!result.actor)return status(result.status);auto found=self.sessions.find(result.actor->uuid());if(found==self.sessions.end()){if(self.sessions.size()>=4096)return EC_LIMIT_EXCEEDED;found=self.sessions.emplace(result.actor->uuid(),Session{*result.actor,1,true}).first;}else{if(found->second.generation==UINT64_MAX)return EC_LIMIT_EXCEEDED;++found->second.generation;found->second.actor=*result.actor;found->second.online=true;}*out=dto<EcNativeJoinResult>();out->player_id=playerId(result.actor->playerId());out->session_token=randomId();out->identity_revision=result.actor->identityVersion();out->role_revision=self.core->permissionRevision(result.actor->uuid()).value_or(0);out->session_generation=found->second.generation;out->created=result.created;return EC_OK;});}
    static EcStatus EC_CALL disconnect(EcNativeBridgeToken nonce,const EcNativeDisconnectRequest* request)noexcept{return call([&](Impl& self)->EcStatus{auto code=self.bridge(nonce);if(code!=EC_OK)return code;if(!valid(request)||request->reserved||zero(request->client_uuid))return EC_INVALID_ARGUMENT;auto found=self.sessions.find(uuid(request->client_uuid));if(found==self.sessions.end())return EC_NOT_FOUND;if(request->expected_session_generation&&request->expected_session_generation!=found->second.generation)return EC_CONFLICT;found->second.online=false;return EC_OK;});}
    PlayerResult select(std::string_view selector,const Session& caller){if(selector=="self")return core->player(caller.actor.playerId());if(selector.starts_with("player_"))return core->player(selector);return core->findPlayerByDisplayName(selector);}
    bool readTarget(const Session& actor,const PlayerSnapshot& target){return actor.actor.uuid()==target.uuid||core->hasRole(actor.actor,Role::Owner)||core->hasRole(actor.actor,Role::Admin);}
    EcPhase2MutationRequest actionRequest(Session& session,EcRequestId requestId,std::uint32_t operation,std::uint32_t which,const PlayerSnapshot& target,const PlayerSnapshot* recipient,std::int64_t amount,std::uint64_t roleMask,std::string_view key,std::string_view reason){
        EcPhase2MutationRequest request{};request.meta.struct_size=sizeof(request);request.meta.struct_version=1;
        request.meta.request_id=requestId;request.meta.idempotency_key=keyId(key);request.target=playerId(target.playerId);
        if(recipient)request.recipient=playerId(recipient->playerId);request.operation=operation;request.asset=which;request.minor_units=amount;request.role_mask=roleMask;request.reason={reason.data(),static_cast<uint32_t>(reason.size()),0};
        if(nativeBinding.empty())return request;request.meta.caller_context=bindings.at(nativeBinding)->table.caller_context;
        request.meta.capability=parseId(issue(session,nativeBinding,operation,which,target.uuid,recipient?recipient->uuid:"",amount,roleMask));return request;
    }
    Cached result(EcStatus code,std::string content,uint32_t flags=0,EcNativePendingAction action={}){auto reply=dto<EcNativeReply>();reply.result=code;reply.flags=flags;reply.pending_action=action;return {{},std::move(content),reply,now()+300000,{},0,0};}
    Cached rejectedSelector(const EcNativeCommandRequest& request,const Session& actor,std::string_view operation,std::string_view selector,std::string_view kind,std::string_view value,std::string_view key,std::string_view reason,Status resultCode){
        std::int64_t amount=0;std::from_chars(value.data(),value.data()+value.size(),amount);if(amount==INT64_MIN)amount=0;
        std::uint32_t op=operation=="role"?(value=="on"?EC_P2_OP_ROLE_GRANT:EC_P2_OP_ROLE_REVOKE):operation=="transfer"?EC_P2_OP_TRANSFER:amount<0?EC_P2_OP_ASSET_DEDUCT:EC_P2_OP_ASSET_ADD;
        std::uint32_t which=operation=="role"?EC_P2_ASSET_NONE:kind=="reputation"?EC_P2_ASSET_REPUTATION:EC_P2_ASSET_MONEY;auto selectedRole=role(kind);auto roleMask=operation=="role"&&selectedRole?UINT64_C(1)<<static_cast<unsigned>(*selectedRole):0;
        auto payload=Json{{"operation",op},{"asset",which},{"minorUnits",amount<0?-amount:amount},{"roleMask",roleMask},{"target",id({})},{"recipient",id({})},{"expectedRevision",0},{"targetSelector",selector},{"reason",reason}}.dump();
        DomainRequestMetadata meta{"core",std::string(operation),id(request.request_id),core->permissionRevision(actor.actor.uuid()).value_or(0),payload};
        auto receipt=core->recordRejectedRequest(actor.actor,{},operation,payload,reason,id(keyId(key)),resultCode,meta);
        return result(status(receipt.status),receipt.receipt.empty()?"Player selector missing or ambiguous":receipt.receipt);
    }
    Cached transferAlerts(const EcNativeCommandRequest& request,bool history=false,std::int64_t before=INT64_MAX) {
        if(!developmentAvailable() || !devValidation || !validatedAssets ||
           (history && !validationTransferIncidents))
            return result(EC_UNSUPPORTED,"转账预警仅在资产隔离验证模式可用；历史需单独启用");
        Session* session=nullptr;
        if(request.origin==EC_NATIVE_ORIGIN_PLAYER) {
            const auto code=extract(request.player,session);
            if(code!=EC_OK || !session)return result(code==EC_OK?EC_DENIED:code,"需要实时认证的玩家会话");
        } else if(request.origin!=EC_NATIVE_ORIGIN_SERVER_CONSOLE) {
            return result(EC_DENIED,"仅支持服主、Core 管理员或专用服务器控制台");
        }
        constexpr auto flags=EC_NATIVE_REPLY_DEVELOPMENT_ONLY;
        const auto* actor=session?&session->actor:nullptr;
        if(history) {
            const auto page=core->transferFrequencyHistory(actor,before);
            if(page.status==Status::PermissionDenied)
                return result(EC_DENIED,"需要服主或 Core 管理员权限",flags);
            if(page.status!=Status::Ok)
                return result(status(page.status),"无法核验预警历史，不代表没有预警",flags);
            Json rows=Json::array();
            for(const auto& incident:page.incidents)
                rows.push_back(Json{{"incidentId",incident.id},{"playerId",incident.playerId},
                                    {"fromExclusiveUnixMs",incident.fromExclusive},{"throughInclusiveUnixMs",incident.crossedAt},
                                    {"committedTransfers",transferAlertThreshold+1},
                                    {"acknowledged",incident.acknowledgedAt>0},
                                    {"acknowledgedAtUnixMs",incident.acknowledgedAt},
                                    {"outboundHoldActive",incident.holdActive},
                                    {"giftFundingHoldScoped",incident.giftFundingScoped},
                                    {"giftFundingHoldActive",incident.giftFundingHoldActive},
                                    {"holdStartedAtUnixMs",incident.holdStartedAt},{"holdExpiresAtUnixMs",incident.holdExpiresAt},
                                    {"holdEndedAtUnixMs",incident.holdEndedAt}});
            return result(EC_OK,Json{{"type","transfer_frequency_incidents"},{"incidents",std::move(rows)},
                                     {"nextBefore",page.nextBefore},{"status","recorded_history_only"}}.dump(),flags);
        }
        const auto page=core->transferFrequencyAlerts(actor);
        if(page.status==Status::PermissionDenied)
            return result(EC_DENIED,"需要服主或 Core 管理员权限",flags);
        if(page.status==Status::Busy)
            return result(EC_NOT_READY,"本次账本检查未完成，无法判断是否有预警",flags);
        if(page.status!=Status::Ok)
            return result(status(page.status),"本次账本无法核验",flags);
        Json rows=Json::array();
        for(const auto& alert:page.alerts)
            rows.push_back(Json{{"playerId",alert.playerId},{"committedTransfers",alert.committedTransfers}});
        return result(EC_OK,Json{{"type","transfer_frequency_alerts"},
                                 {"fromExclusiveUnixMs",page.fromExclusive},
                                 {"throughInclusiveUnixMs",page.throughInclusive},
                                 {"thresholdExclusive",transferAlertThreshold},
                                 {"alerts",std::move(rows)},{"more",page.more},
                                 {"status","review_only"}}.dump(),flags);
    }
    Cached nativeAssetAudit(const EcNativeCommandRequest& request,std::istringstream& input) {
        constexpr auto flags=EC_NATIVE_REPLY_DEVELOPMENT_ONLY;
        if(!developmentAvailable())return result(EC_UNSUPPORTED,"此入口仅核对 Core 隔离验证资产原账",flags);
        if(request.origin!=EC_NATIVE_ORIGIN_PLAYER)
            return result(EC_DENIED,"私有原账仅供当前认证服主，控制台不代查",flags);
        Session* session=nullptr;
        const auto code=extract(request.player,session);
        if(code!=EC_OK||!session)return result(code==EC_OK?EC_DENIED:code,"需要实时认证的服主会话",flags);
        std::int64_t before=INT64_MAX;
        std::string cursor,extra;
        if(input>>cursor){
            const auto* end=cursor.data()+cursor.size();
            const auto parsed=std::from_chars(cursor.data(),end,before);
            if(cursor.empty()||cursor.front()<'1'||cursor.front()>'9'||parsed.ec!=std::errc{}||
               parsed.ptr!=end||before<=0||input>>extra)
                return result(EC_INVALID_ARGUMENT,"asset-audit [更早审计游标]",flags);
        }
        const auto page=core->nativeAssetAudit(session->actor,before);
        if(page.status==Status::PermissionDenied)return result(EC_DENIED,"需要当前服主权限",flags);
        if(page.status!=Status::Ok)return result(status(page.status),"无法核对实际变更原账，不代表没有变更",flags);
        Json rows=Json::array();
        for(const auto& row:page.rows)rows.push_back(Json{{"auditId",row.id},{"committedAtUnixMs",row.committedAt},
            {"actor",row.actor},{"target",row.target},{"roleAtCommit",row.role},{"identityRevision",row.identityRevision},
            {"permissionRevision",row.permissionRevision},{"source",row.source},{"action",row.action},{"asset",row.asset},
            {"beforeMinor",std::to_string(row.beforeMinor)},{"deltaMinor",std::to_string(row.deltaMinor)},
            {"afterMinor",std::to_string(row.afterMinor)},{"reason",row.reason},{"reasonSha256",row.reasonHash},
            {"originalRequestId",row.requestId},{"originalRequestSha256",row.requestHash},{"transactionId",row.transactionId}});
        // Escape supplied text as ASCII JSON, never interpreting reason text
        // as Bedrock color controls, bidi formatting, or command content.
        return result(EC_OK,Json{{"type","actual_native_asset_audit"},{"rows",std::move(rows)},
            {"nextBefore",page.nextBefore},{"coverage","signed_native_adjustments_only"}}.dump(-1,' ',true),flags);
    }
    Cached rapidGainAlerts(const EcNativeCommandRequest& request,std::istringstream& input) {
        constexpr auto flags=EC_NATIVE_REPLY_DEVELOPMENT_ONLY;
        if(!developmentAvailable()||!devValidation||!validatedAssets||!validationRapidCoinGain)
            return result(EC_UNSUPPORTED,"快速入账预警需单独启用隔离验证策略",flags);
        if(request.origin!=EC_NATIVE_ORIGIN_PLAYER)
            return result(EC_DENIED,"需真实在线的服主或 Core 管理员；控制台只接收匿名提醒",flags);
        Session* session=nullptr;
        const auto code=extract(request.player,session);
        if(code!=EC_OK||!session)return result(code==EC_OK?EC_DENIED:code,"需要实时认证的玩家会话",flags);
        std::int64_t before=INT64_MAX;
        std::string cursor,extra;
        if(input>>cursor){
            const auto* end=cursor.data()+cursor.size();
            const auto parsed=std::from_chars(cursor.data(),end,before);
            if(cursor.empty()||cursor.front()<'1'||cursor.front()>'9'||parsed.ec!=std::errc{}||
               parsed.ptr!=end||before<=0||input>>extra)
                return result(EC_INVALID_ARGUMENT,"rapid-gain-incidents [更早事件游标]",flags);
        }
        const auto page=core->rapidGainHistory(session->actor,before);
        if(page.status==Status::PermissionDenied)return result(EC_DENIED,"需要当前服主或 Core 管理员权限",flags);
        if(page.status!=Status::Ok)return result(status(page.status),"无法核验预警历史，不代表没有异常",flags);
        Json rows=Json::array();
        for(const auto& incident:page.incidents){
            const auto total=static_cast<std::uint64_t>(incident.priorMinor)+
                static_cast<std::uint64_t>(incident.triggerMinor);
            rows.push_back(Json{{"incidentId",incident.id},{"playerId",incident.playerId},
                {"triggerWallUnixMs",incident.triggerWallMs},{"source",incident.source},
                {"observedFromExclusiveMs",incident.fromExclusiveMs},
                {"observedThroughInclusiveMs",incident.throughInclusiveMs},
                {"eligibleTotalMinor",std::to_string(total)}});
        }
        return result(EC_OK,Json{{"type","rapid_peer_coin_gain_incidents"},{"incidents",std::move(rows)},
            {"nextBefore",page.nextBefore},{"thresholdExclusiveMinor",rapidGainThresholdMinor},
            {"windowMs",transferAlertWindowMs},{"currentEpochWarming",page.warming},
            {"coverage","observed_peer_credits_only"},{"status","recorded_history_only"}}.dump(),flags);
    }
    Cached manageTransferAlert(const EcNativeCommandRequest& request,std::istringstream& input,bool release) {
        constexpr auto flags=EC_NATIVE_REPLY_DEVELOPMENT_ONLY;
        if(!developmentAvailable()||!devValidation||!validatedAssets||!validationTransferIncidents)
            return result(EC_UNSUPPORTED,"只有启用隔离转账预警时才能签收或解除暂停");
        if(request.origin!=EC_NATIVE_ORIGIN_PLAYER)
            return result(EC_DENIED,"需要真实在线的服主或 Core 管理员；控制台只能查看",flags);
        Session* session=nullptr;
        const auto checked=extract(request.player,session);
        if(checked!=EC_OK||!session)
            return result(checked==EC_OK?EC_DENIED:checked,"需要实时认证的玩家会话",flags);
        std::string selector,reason;
        std::int64_t incidentId{};
        if(!(input>>selector)||selector.front()<'1'||selector.front()>'9')
            return result(EC_INVALID_ARGUMENT,release?"用法：transfer-incident-release <原预警编号> <说明>":
                                                      "用法：transfer-incident-ack <预警编号> <说明>",flags);
        const auto* end=selector.data()+selector.size();
        const auto parsed=std::from_chars(selector.data(),end,incidentId);
        std::getline(input,reason);
        if(!reason.empty()&&reason.front()==' ')reason.erase(0,1);
        if(parsed.ec!=std::errc{}||parsed.ptr!=end||incidentId<=0||reason.empty()||reason.size()>256)
            return result(EC_INVALID_ARGUMENT,"请填写准确预警编号和不超过 256 字节的说明",flags);
        if(release){
            const auto outcome=core->releaseTransferHold(session->actor,incidentId,id(request.request_id),reason);
            if(outcome.status==Status::PermissionDenied)
                return result(EC_DENIED,"需要当前服主或 Core 管理员权限",flags);
            if(outcome.status==Status::NotFound)
                return result(EC_NOT_FOUND,"该原预警没有转账暂停记录",flags);
            if(outcome.status!=Status::Ok)
                return result(status(outcome.status),"无法确认解除或改写原记录，请查看原预警",flags);
            return result(EC_OK,Json{{"type","transfer_outbound_hold_ended"},{"incidentId",outcome.incidentId},
                                     {"endedAtUnixMs",outcome.endedAt},{"replay",outcome.replayed},
                                     {"giftFundingHoldScoped",outcome.giftFundingScoped},
                                     {"status",outcome.expired?"expired":"released"}}.dump(),flags);
        }
        const auto ack=core->acknowledgeTransferIncident(session->actor,incidentId,id(request.request_id),reason);
        if(ack.status==Status::PermissionDenied)
            return result(EC_DENIED,"需要当前服主或 Core 管理员权限",flags);
        if(ack.status==Status::NotFound)
            return result(EC_NOT_FOUND,"找不到该原始转账预警",flags);
        if(ack.status==Status::Conflict)
            return result(EC_CONFLICT,"无法改写原签收或当前时序不符，请重新查看原预警",flags);
        if(ack.status!=Status::Ok)
            return result(status(ack.status),"没有可核验的签收确认，请查看原预警后再判断",flags);
        return result(EC_OK,Json{{"type","transfer_incident_acknowledgement"},{"incidentId",ack.incidentId},
                                 {"acknowledgedAtUnixMs",ack.acknowledgedAt},
                                 {"replay",ack.replayed},{"status","acknowledged_not_sanctioned"}}.dump(),flags);
    }
    Cached execute(const EcNativeCommandRequest& request,std::string_view commandText){
        std::istringstream command{std::string(commandText)};std::string op;command>>op;
        if(op=="status"||op=="selfcheck"){std::string extra;if(command>>extra)return result(EC_INVALID_ARGUMENT,"Unexpected diagnostic arguments");return result(EC_OK,diagnostics());}
        if(!core)return result(EC_UNSUPPORTED,"Core health-only mode: private Owner configuration required");
        if(op=="asset-audit")return nativeAssetAudit(request,command);
        if(op=="rapid-gain-incidents")return rapidGainAlerts(request,command);
        if(op=="transfer-alerts") {
            std::string extra;
            if(command>>extra)return result(EC_INVALID_ARGUMENT,"transfer-alerts 不接受参数");
            // Console only reads the aggregate; it cannot act as a player or acquire a grant.
            return transferAlerts(request);
        }
        if(op=="transfer-incident-ack"||op=="transfer-incident-release")
            return manageTransferAlert(request,command,op=="transfer-incident-release");
        if(op=="transfer-incidents") {
            std::int64_t before=INT64_MAX;
            std::string cursor,extra;
            if(command>>cursor) {
                const auto* end=cursor.data()+cursor.size();
                const auto parsed=std::from_chars(cursor.data(),end,before);
                if(parsed.ec!=std::errc{}||parsed.ptr!=end||before<=0||command>>extra)
                    return result(EC_INVALID_ARGUMENT,"transfer-incidents [更早事件游标]");
            }
            return transferAlerts(request,true,before);
        }
        if(request.origin!=EC_NATIVE_ORIGIN_PLAYER)return result(EC_DENIED,"Server console cannot mint a player or Owner actor");
        Session* session=nullptr;auto code=extract(request.player,session);if(code!=EC_OK){audit(code,nullptr,"core",op,"");return result(code,"Authenticated live player session required");}
        if(op=="invoke"){
            std::string module,route,args;if(!(command>>module>>route)||!moduleName(module)||!moduleName(route))return result(EC_INVALID_ARGUMENT,"invoke module route arguments");
            std::getline(command,args);if(!args.empty()&&args.front()==' ')args.erase(0,1);if(!textValid(args,1800,true))return result(EC_INVALID_UTF8,"Invalid invocation arguments");
            auto b=std::find_if(bindings.begin(),bindings.end(),[&](const auto& row){return row.second->active&&row.second->module==module;});if(b==bindings.end())return result(EC_NOT_FOUND,"Module route is unavailable");
            auto key=b->first+"/"+route;auto registered=routes.find(key);if(registered==routes.end())return result(EC_NOT_FOUND,"Module route is unavailable");
            if(activeCallbacks>=16||invocations.size()>=128||now()>UINT64_MAX-60000)return result(EC_LIMIT_EXCEEDED,"Invocation capacity reached");
            auto snapshot=registered->second;auto token=randomId();auto issued=now();auto revision=core->permissionRevision(session->actor.uuid()).value_or(0);
            invocations.emplace(id(token),Invocation{b->first,session->actor.uuid(),session->actor.identityVersion(),revision,session->generation,b->second->generation,issued,issued+60000,snapshot.operations,developmentAvailable(),id(request.request_id),route,args});
            ++registered->second.active;++activeCallbacks;
            struct Cleanup{Impl& self;std::string key,token;~Cleanup(){self.invocations.erase(token);auto route=self.routes.find(key);if(route!=self.routes.end()&&route->second.active)--route->second.active;--self.activeCallbacks;}} cleanup{*this,key,id(token)};
            auto invocation=dto<EcPhase2Invocation>();invocation.invocation=token;invocation.caller_context=b->second->table.caller_context;invocation.subject=playerId(session->actor.playerId());invocation.request_id=request.request_id;invocation.identity_revision=session->actor.identityVersion();invocation.permission_revision=revision;invocation.session_generation=session->generation;invocation.module_generation=b->second->generation;invocation.issued_at_steady_ms=issued;invocation.expires_at_steady_ms=issued+60000;invocation.arguments={args.data(),static_cast<uint32_t>(args.size()),0};if(developmentAvailable())invocation.flags=EC_P2_INVOCATION_DEVELOPMENT_ONLY;
            std::array<char,16384> output{};EcUtf8Buffer reply{output.data(),static_cast<uint32_t>(output.size()),0};
            code=snapshot.callback(snapshot.user,&invocation,&reply);
            if(code<EC_OK||code>EC_INTERNAL_ERROR||reply.data!=output.data()||reply.capacity!=output.size()||reply.required>output.size())return result(EC_INVALID_ARGUMENT,"Invalid module callback reply");
            if(!reply.required)return result(code,"Module callback completed");
            if(output[reply.required-1]||!textValid({output.data(),reply.required-1},output.size()-1,true))return result(EC_INVALID_UTF8,"Invalid module callback text");
            return result(code,{output.data(),reply.required-1},developmentAvailable()?EC_NATIVE_REPLY_DEVELOPMENT_ONLY:0);
        }
        if(nativeBinding.empty())return result(EC_DENIED,"Core native module capability policy denied");
        auto& binding=*bindings.at(nativeBinding);
        if(op=="reputation-board"){
            std::string extra;
            if(command>>extra)return result(EC_INVALID_ARGUMENT,"江湖榜不接受查询对象");
            if(!(binding.caps&EC_MODULE_CAP_PLAYER_READ)||
               !(binding.permissions&permissionBit(EC_P2_OP_IDENTITY_READ)))
                return result(EC_DENIED,"江湖榜暂不可用");
            const auto leaders=core->reputationLeaders(session->actor);
            if(leaders.status!=Status::Ok)return result(status(leaders.status),"江湖榜暂不可用");
            std::string board="江湖榜 · 按江湖声望";
            for(std::size_t rank=0;rank<leaders.names.size();++rank)
                board+=" ｜ "+std::to_string(rank+1)+". "+leaders.names[rank];
            if(leaders.names.empty())board+=" ｜ 暂无上榜玩家";
            board+=" ｜ 我的排名："+(leaders.ownRank?std::to_string(*leaders.ownRank):std::string("未上榜"));
            return result(EC_OK,board);
        }
        if(op=="identity"){
            std::string selector,extra;if(!(command>>selector)||command>>extra)return result(EC_INVALID_ARGUMENT,"identity self|player_id");auto target=select(selector,*session);if(!target.player)return result(status(target.status),"Player selector missing or ambiguous");if(!readTarget(*session,*target.player))return result(EC_DENIED,"Identity target scope denied");
            EcPhase2QueryRequest query{};query.meta.struct_size=sizeof(query);query.meta.struct_version=1;query.meta.caller_context=binding.table.caller_context;query.meta.capability=parseId(issue(*session,nativeBinding,EC_P2_OP_IDENTITY_READ,0,target.player->uuid,"",0,0));query.target=playerId(target.player->playerId);
            auto snapshot=dto<EcPhase2IdentitySnapshot>();std::array<char,129> display{};EcUtf8Buffer name{display.data(),static_cast<uint32_t>(display.size()),0};code=identity(query,snapshot,&name);if(code!=EC_OK)return result(code,"Identity scope denied");
            return result(EC_OK,Json{{"playerId",target.player->playerId},{"name",display.data()},{"identityVersion",snapshot.identity_revision},{"permissionRevision",snapshot.role_revision},{"sessionGeneration",snapshot.session_generation}}.dump());
        }
        if(op=="roles"){
            std::string selector,extra;if(!(command>>selector)||selector!="self"||command>>extra)return result(EC_INVALID_ARGUMENT,"roles self");if(!(binding.caps&EC_MODULE_CAP_PLAYER_READ))return result(EC_DENIED,"Module role-read capability denied");Json roles=Json::array();for(unsigned i=0;i<13;++i)if(core->hasRole(session->actor,static_cast<Role>(i)))roles.push_back(name(static_cast<Role>(i)));return result(EC_OK,Json{{"roles",roles},{"permissionRevision",core->permissionRevision(session->actor.uuid()).value_or(0)}}.dump());
        }
        if(op=="balance"){
            std::string selector,kind,extra;if(!(command>>selector>>kind)||command>>extra||(kind!="money"&&kind!="reputation"))return result(EC_INVALID_ARGUMENT,"balance self|player_id money|reputation");auto target=select(selector,*session);if(!target.player)return result(status(target.status),"Player selector missing or ambiguous");if(!readTarget(*session,*target.player)&&!core->hasRole(session->actor,Role::EconomyManager))return result(EC_DENIED,"Balance target scope denied");auto which=kind=="money"?EC_P2_ASSET_MONEY:EC_P2_ASSET_REPUTATION;
            EcPhase2AssetRequest query{};query.meta.struct_size=sizeof(query);query.meta.struct_version=1;query.meta.caller_context=binding.table.caller_context;query.meta.capability=parseId(issue(*session,nativeBinding,EC_P2_OP_ASSET_READ,which,target.player->uuid,"",0,0));query.target=playerId(target.player->playerId);query.asset=which;Capability* cap=nullptr;Binding* approved=nullptr;Session* subject=nullptr;code=authorize(query.meta,sizeof(query),EC_P2_OP_ASSET_READ,which,target.player->uuid,"",0,0,cap,approved,subject);if(code!=EC_OK)return result(code,"Balance scope denied");auto value=core->balance(target.player->uuid,asset(which));return result(status(value.status),Json{{"playerId",target.player->playerId},{"asset",kind},{"minorUnits",value.amount},{"revision",value.revision}}.dump());
        }
        if(op=="permission"){
            std::string selector,action,extra;if(!(command>>selector>>action)||selector!="self"||command>>extra)return result(EC_INVALID_ARGUMENT,"permission self money.adjust|money.transfer|reputation.adjust|role.manage");if(!(binding.caps&EC_MODULE_CAP_PERMISSION_CHECK))return result(EC_DENIED,"Module permission-check capability denied");Permission permission;
            if(action=="money.adjust")permission=Permission::MoneyAdjust;else if(action=="money.transfer")permission=Permission::MoneyTransfer;else if(action=="reputation.adjust")permission=Permission::ReputationAdjust;else if(action=="role.manage")permission=Permission::RoleManage;else return result(EC_INVALID_ARGUMENT,"Unknown permission action");bool allowed=core->hasPermission(session->actor,permission);return result(allowed?EC_OK:EC_DENIED,Json{{"allowed",allowed},{"action",action},{"permissionRevision",core->permissionRevision(session->actor.uuid()).value_or(0)}}.dump());
        }
        if(op=="receipt"){
            std::string key,extra;if(!(command>>key)||command>>extra||!textValid(key,160))return result(EC_INVALID_ARGUMENT,"receipt key");if(!(binding.caps&EC_MODULE_CAP_AUDIT))return result(EC_DENIED,"Module receipt capability denied");DomainRequestMetadata metadata;metadata.moduleId="core";auto receipt=core->receipt(session->actor,id(keyId(key)),metadata);return result(status(receipt.status),receipt.receipt.empty()?"Receipt not found":receipt.receipt);
        }
#ifdef ETERNAL_CORE_VALIDATION_BUILD
        if(op=="authority-test"){
            std::string extra;if(command>>extra)return result(EC_INVALID_ARGUMENT,"authority-test");if(!developmentAvailable())return result(EC_UNSUPPORTED,"Development validation is disabled");if(pending.size()>=256)return result(EC_LIMIT_EXCEEDED,"Pending action limit reached");auto target=core->player(session->actor.playerId());if(!target.player)return result(EC_NOT_FOUND,"Player missing");
            const std::string reason="Native permission diagnostic test";auto requestDto=actionRequest(*session,request.request_id,EC_P2_OP_ASSET_ADD,EC_P2_ASSET_MONEY,*target.player,nullptr,100,0,"form_"+id(request.request_id),reason);requestDto.meta.expected_revision=core->balance(session->actor.uuid()).revision;capabilities.at(id(requestDto.meta.capability)).expectedRevision=requestDto.meta.expected_revision;
            Capability* cap=nullptr;Binding* b=nullptr;Session* subject=nullptr;code=authorize(requestDto.meta,sizeof(requestDto),requestDto.operation,requestDto.asset,target.player->uuid,"",requestDto.minor_units,0,cap,b,subject);
            if(code!=EC_OK){audit(code,session,"core","authority-test",session->actor.uuid());return result(code,"MoneyAdjust permission diagnostic denied");}
            auto token=randomId();Pending action{requestDto,reason,session->actor.uuid(),now()+60000,session->actor,binding.module,cap->roleRevision,requestDto.meta.expected_revision};action.request.reason={};pending.emplace(id(token),std::move(action));
            return result(EC_OK,Json{{"title","权限验证"},{"content","点击后再次验证当前身份、职业权限和账户版本。测试增加 1 两；60 秒内有效。"},{"buttons",Json::array({"执行测试","取消"})}}.dump(),EC_NATIVE_REPLY_SIMPLE_FORM|EC_NATIVE_REPLY_DEVELOPMENT_ONLY,token);
        }
        if(op!="role"&&op!="asset"&&op!="transfer")return result(EC_INVALID_ARGUMENT,"Unknown Core native command");
        std::string selector,kind,value,key,reason;if(op=="transfer"){if(!(command>>selector>>value>>key))return result(EC_INVALID_ARGUMENT,"transfer recipient positive_minor_units key reason");}else if(!(command>>selector>>kind>>value>>key))return result(EC_INVALID_ARGUMENT,op=="role"?"role target role on|off key reason":"asset target money|reputation signed_minor_units key reason");
        std::getline(command,reason);if(!reason.empty()&&reason.front()==' ')reason.erase(0,1);if(!textValid(reason,256)||!textValid(key,160))return result(EC_INVALID_UTF8,"Valid reason and idempotency key required");auto target=select(selector,*session);if(!target.player)return rejectedSelector(request,*session,op,selector,kind,value,key,reason,target.status);
        std::uint32_t which=0,operation=0;std::int64_t amount=0;std::uint64_t roleMask=0;std::optional<PlayerSnapshot> recipient;
        if(op=="role"){auto selected=role(kind);if(!selected||(value!="on"&&value!="off"))return result(EC_INVALID_ARGUMENT,"Unknown role or enabled state");operation=value=="on"?EC_P2_OP_ROLE_GRANT:EC_P2_OP_ROLE_REVOKE;roleMask=UINT64_C(1)<<static_cast<unsigned>(*selected);}
        else{auto end=std::from_chars(value.data(),value.data()+value.size(),amount);if(end.ec!=std::errc{}||end.ptr!=value.data()+value.size()||!amount||amount==INT64_MIN)return result(EC_INVALID_ARGUMENT,"Invalid integer amount");if(op=="transfer"){if(amount<0)return result(EC_INVALID_ARGUMENT,"Transfer amount must be positive");which=EC_P2_ASSET_MONEY;operation=EC_P2_OP_TRANSFER;recipient=*target.player;target=core->player(session->actor.playerId());}else{if(kind!="money"&&kind!="reputation")return result(EC_INVALID_ARGUMENT,"Unknown asset");which=kind=="money"?EC_P2_ASSET_MONEY:EC_P2_ASSET_REPUTATION;operation=amount<0?EC_P2_OP_ASSET_DEDUCT:EC_P2_OP_ASSET_ADD;if(amount<0)amount=-amount;}}
        auto requestDto=actionRequest(*session,request.request_id,operation,which,*target.player,recipient?&*recipient:nullptr,amount,roleMask,key,reason);auto answer=mutate(requestDto,true,code,
            op=="asset"?NativeAssetAuditOrigin::ManualCommand:NativeAssetAuditOrigin::None);
        if(operation==EC_P2_OP_TRANSFER&&answer.error=="Outgoing transfers temporarily held")
            return result(code,"新的对外转账暂时暂停，未扣款。",EC_NATIVE_REPLY_DEVELOPMENT_ONLY);
        return result(code,answer.receipt.empty()?"Core request rejected":answer.receipt,which?EC_NATIVE_REPLY_DEVELOPMENT_ONLY:0);
#else
        return result(EC_INVALID_ARGUMENT,"Unknown Core native command");
#endif
    }
    EcStatus deliver(const Cached& value,EcNativeReply* reply,EcUtf8Buffer* out){*reply=value.reply;auto code=buffer(out,value.content);return code==EC_OK?value.reply.result:code;}
    std::string cacheBucket(const EcNativePlayerIdentity& player,bool form,std::uint64_t& generation,std::uint64_t& revision){
        if(!core)return "player:"+uuid(player.client_uuid);Session* actor=nullptr;if(extract(player,actor)!=EC_OK)return {};
        generation=actor->generation;revision=core->permissionRevision(actor->actor.uuid()).value_or(0);
        return (core->hasRole(actor->actor,Role::Owner)?"owner:":form?"form:":"player:")+actor->actor.uuid();
    }
    EcStatus cachedReply(EcRequestId requestId,std::string fingerprint,std::string bucket,std::uint64_t generation,std::uint64_t revision,EcNativeReply* reply,EcUtf8Buffer* out,const std::function<Cached()>& run){
        auto key=id(requestId);auto previous=cache.find(key);if(previous!=cache.end()){if(previous->second.expires>=now()){if(previous->second.fingerprint!=fingerprint||previous->second.bucket!=bucket)return deliver(result(EC_CONFLICT,"Native request ID belongs to different input"),reply,out);if(previous->second.session!=generation||previous->second.roleRevision!=revision)return deliver(result(EC_REVOKED,"Native reply identity or permission binding revoked"),reply,out);return deliver(previous->second,reply,out);}cache.erase(previous);}
        purge();auto category=bucket.substr(0,bucket.find(':'));std::size_t perActor=category=="owner"?48:category=="console"?16:category=="form"?4:16;std::size_t total=category=="owner"?48:category=="console"?16:category=="form"?64:128;
        std::size_t actorCount=0,categoryCount=0;for(const auto& row:cache){if(row.second.bucket==bucket)++actorCount;if(row.second.bucket.starts_with(category+":"))++categoryCount;}
        if(actorCount>=perActor||categoryCount>=total||cache.size()>=256)return deliver(result(EC_LIMIT_EXCEEDED,"Native reply quota reached"),reply,out);
        auto value=run();value.fingerprint=std::move(fingerprint);value.bucket=std::move(bucket);value.session=generation;value.roleRevision=revision;
        if(core&&value.bucket!="console:server"){auto pos=value.bucket.find(':');if(pos!=std::string::npos)value.roleRevision=core->permissionRevision(value.bucket.substr(pos+1)).value_or(revision);}
        auto inserted=cache.emplace(key,std::move(value));return deliver(inserted.first->second,reply,out);
    }
    Result rejectPending(const Pending& action,EcStatus code){
        if(!action.attributedActor)return {Status::PermissionDenied,{},false,{}};
        DomainRequestMetadata meta{action.module,operationName(action.request.operation),id(action.request.meta.request_id),action.roleRevision,canonical(action.request,action.reason).dump()};
        auto target=core->player(playerKey(action.request.target));
        return core->recordRejectedRequest(*action.attributedActor,target.player?target.player->uuid:playerKey(action.request.target),meta.action,meta.canonicalRequestPayload,action.reason,id(action.request.meta.idempotency_key),denialStatus(code),meta);
    }
    static Json identityFingerprint(const EcNativePlayerIdentity& player){return Json{{"trustedUUID",uuid(player.trusted_uuid)},{"clientUUID",uuid(player.client_uuid)},{"xuid",player.trusted_xuid},{"name",player.display_name.data?std::string(player.display_name.data,player.display_name.length):""},{"authenticated",player.is_fully_authenticated},{"simulated",player.is_simulated},{"size",player.struct_size},{"version",player.struct_version}};}
    static EcStatus EC_CALL command(EcNativeBridgeToken nonce,const EcNativeCommandRequest* request,EcNativeReply* reply,EcUtf8Buffer* out)noexcept{return call([&](Impl& self)->EcStatus{auto code=self.bridge(nonce);if(code!=EC_OK&&code!=EC_UNSUPPORTED)return code;if(!valid(request)||!valid(reply)||!out||request->flags||request->reserved||zero(request->request_id)||(request->origin!=EC_NATIVE_ORIGIN_PLAYER&&request->origin!=EC_NATIVE_ORIGIN_SERVER_CONSOLE))return EC_INVALID_ARGUMENT;auto commandText=text(request->command_text,2048);if(!commandText)return EC_INVALID_UTF8;
        if(request->origin==EC_NATIVE_ORIGIN_SERVER_CONSOLE){auto& p=request->player;if(p.struct_size||p.struct_version||!zero(p.trusted_uuid)||!zero(p.client_uuid)||p.trusted_xuid||p.display_name.data||p.display_name.length||p.display_name.reserved||p.is_fully_authenticated||p.is_simulated)return EC_DENIED;}else if(!valid(&request->player)||!text(request->player.display_name,128))return EC_INVALID_ARGUMENT;
        std::uint64_t generation=0,revision=0;auto bucket=request->origin==EC_NATIVE_ORIGIN_SERVER_CONSOLE?std::string("console:server"):self.cacheBucket(request->player,false,generation,revision);if(bucket.empty())return EC_DENIED;
        auto fingerprint=Json{{"kind","command"},{"origin",request->origin},{"player",identityFingerprint(request->player)},{"text",*commandText}}.dump();return self.cachedReply(request->request_id,std::move(fingerprint),std::move(bucket),generation,revision,reply,out,[&]{return self.execute(*request,*commandText);});});}
    static EcStatus EC_CALL complete(EcNativeBridgeToken nonce,const EcNativeActionCompletionRequest* request,EcNativeReply* reply,EcUtf8Buffer* out)noexcept{
#ifndef ETERNAL_CORE_VALIDATION_BUILD
        (void)request;(void)reply;(void)out;return call([&](Impl& self)->EcStatus{auto code=self.bridge(nonce);return code==EC_OK?EC_UNSUPPORTED:code;});
#else
        return call([&](Impl& self)->EcStatus{auto code=self.bridge(nonce);if(code!=EC_OK)return code;if(!valid(request)||!valid(reply)||!out||zero(request->request_id)||zero(request->pending_action)||request->reserved0||request->reserved1||request->selected_button< -1||request->selected_button>1||!valid(&request->player)||!text(request->player.display_name,128))return EC_INVALID_ARGUMENT;
        std::uint64_t generation=0,revision=0;auto bucket=self.cacheBucket(request->player,true,generation,revision);if(bucket.empty())return EC_DENIED;
        auto fingerprint=Json{{"kind","completion"},{"player",identityFingerprint(request->player)},{"action",id(request->pending_action)},{"button",request->selected_button}}.dump();return self.cachedReply(request->request_id,std::move(fingerprint),std::move(bucket),generation,revision,reply,out,[&]{
            auto found=self.pending.find(id(request->pending_action));if(found==self.pending.end())return self.result(EC_REVOKED,"Pending action revoked or consumed");Session* actor=nullptr;auto verified=self.extract(request->player,actor);if(verified!=EC_OK||actor->actor.uuid()!=found->second.actorUuid){self.audit(EC_DENIED,actor,"core","form.complete",found->second.actorUuid);return self.result(EC_DENIED,"Form subject does not match authenticated player");}
            auto action=std::move(found->second);self.pending.erase(found);if(request->selected_button!=0){self.capabilities.erase(id(action.request.meta.capability));return self.result(EC_OK,"Diagnostic action cancelled");}
            if(action.expires<=self.now()){auto receipt=self.rejectPending(action,EC_EXPIRED);self.capabilities.erase(id(action.request.meta.capability));return self.result(EC_EXPIRED,receipt.receipt.empty()?"Pending action expired":receipt.receipt,EC_NATIVE_REPLY_DEVELOPMENT_ONLY);}
            auto account=self.core->balance(action.actorUuid,asset(action.request.asset));if(account.status!=Status::Ok||account.revision!=action.accountRevision){auto receipt=self.rejectPending(action,EC_CONFLICT);self.capabilities.erase(id(action.request.meta.capability));return self.result(EC_CONFLICT,receipt.receipt.empty()?"Pending account revision changed":receipt.receipt,EC_NATIVE_REPLY_DEVELOPMENT_ONLY);}
            action.request.reason={action.reason.data(),static_cast<uint32_t>(action.reason.size()),0};auto result=self.mutate(action.request,true,verified,NativeAssetAuditOrigin::ConfirmedDiagnostic);if(verified!=EC_OK&&result.receipt.empty())result=self.rejectPending(action,verified);self.capabilities.erase(id(action.request.meta.capability));return self.result(verified,result.receipt.empty()?"Diagnostic action rejected":result.receipt,EC_NATIVE_REPLY_DEVELOPMENT_ONLY);
        });});
#endif
    }
    static EcStatus EC_CALL tick(EcNativeBridgeToken nonce,std::uint64_t)noexcept{return call([&](Impl& self)->EcStatus{auto code=self.bridge(nonce);if(code!=EC_OK)return code;if(self.noticePolled&&self.now()-self.lastNoticePoll<1000)return EC_OK;self.noticePolled=true;self.lastNoticePoll=self.now();self.purge();
        if(self.validationTransferIncidents&&self.host.log) {
            if(const auto batch=self.core->reserveTransferIncidentNotices();batch && *batch) {
                // No accounts/transactions in the general log. Reserve once
                // before emission; it is not a guarantee of console receipt.
                constexpr std::string_view message="Core transfer frequency incident recorded; authorized operators can use transfer-incidents";
                self.host.log(self.host.instance,EM_LOG_WARNING,{message.data(),static_cast<uint32_t>(message.size()),0});
            }
        }
        if(self.validationRapidCoinGain&&self.host.log){
            if(const auto batch=self.core->reserveRapidGainNotices();batch&&*batch){
                constexpr std::string_view notice="Core rapid peer coin gain recorded; authorized staff: rapid-gain-incidents";
                self.host.log(self.host.instance,EM_LOG_WARNING,{notice.data(),static_cast<uint32_t>(notice.size()),0});
            }
        }
        const auto holdSweep=self.validationTransferIncidents?status(self.core->expireTransferHolds(8)):EC_OK;
        const auto giftSweep=self.giftEscrowAvailable()?status(self.core->expireGifts(8)):EC_OK;
        // A malformed gift is fail-closed but must not stop unrelated outbox work.
        if(!self.host.publish_event)return EC_UNSUPPORTED;for(const auto& row:self.core->outboxFor("core.notice",100)){auto notice=dto<EcPhase2OutboxNotice>();notice.event_cursor=static_cast<uint64_t>(row.id);notice.instance_epoch=self.epoch;const std::string topic=EC_PHASE2_OUTBOX_TOPIC;EmEvent event{sizeof(event),1,{topic.data(),static_cast<uint32_t>(topic.size()),0},&notice,sizeof(notice),1,0};auto sent=self.host.publish_event(self.host.instance,&event);
            // Publishing is not an acknowledgement or delivery guarantee.
            auto retry=std::min<int64_t>(60000,INT64_C(1000)<<std::min<std::uint64_t>(row.retryCount,6));auto saved=self.core->recordOutboxAttempt("core.notice",row.id,sent==EM_OK?"Published advisory notice; consumer acknowledgement pending":"Host event publication failed",retry);if(saved!=Status::Ok)return status(saved);}
        return giftSweep!=EC_OK?giftSweep:holdSweep;});}
};

Runtime::Runtime(std::filesystem::path config,std::filesystem::path data,TestClock clock):impl_(std::make_unique<Impl>(std::move(config),std::move(data),std::move(clock))){}
Runtime::~Runtime(){impl_->disable();}
bool Runtime::load(){return impl_->load();}
EmStatus Runtime::enable(const EmHostContext& host){try{return impl_->enable(host);}catch(...){impl_->disable();return EM_INTERNAL_ERROR;}}
EmStatus Runtime::disable()noexcept{return impl_->disable();}
const EternalCorePhase2Api* Runtime::phase2Api()const noexcept{return &impl_->shared;}
const EcNativeIngressApi* Runtime::nativeApi()const noexcept{return &impl_->ingress;}
const EcAcquisitionEarningApi* Runtime::acquisitionApi()const noexcept {
    return impl_->acquisitionEarningApi.execute?&impl_->acquisitionEarningApi:nullptr;
}
const EcMaintenanceApi* Runtime::maintenanceApi() const noexcept {
    return impl_->core && impl_->maintenance.check_staff ? &impl_->maintenance : nullptr;
}
const EcFirstJoinApi* Runtime::firstJoinApi()const noexcept {
    return impl_->core&&impl_->firstJoin.read?&impl_->firstJoin:nullptr;
}
const EcWorldDeathFareApi* Runtime::worldDeathFareApi()const noexcept {
    return impl_->worldDeathFareApi.apply?&impl_->worldDeathFareApi:nullptr;
}
const EcWorldRoamFareApi* Runtime::worldRoamFareApi()const noexcept {
    return impl_->worldRoamFareApi.apply?&impl_->worldRoamFareApi:nullptr;
}
const EcWorldRemoteFareApi* Runtime::worldRemoteFareApi()const noexcept {
    return impl_->enabled&&impl_->worldRemoteFareApi.apply?&impl_->worldRemoteFareApi:nullptr;
}
const EcWorldPairFareApi* Runtime::worldPairFareApi()const noexcept {
    return impl_->worldPairFareApi.apply?&impl_->worldPairFareApi:nullptr;
}
const EcExpansionFareApi* Runtime::worldLandFareApi()const noexcept {
    return impl_->worldLandFareApi.operate?&impl_->worldLandFareApi:nullptr;
}

const EcWorldHomeHoldApi* Runtime::worldHomeHoldApi()const noexcept {
    return impl_->worldHomeHoldApi.apply?&impl_->worldHomeHoldApi:nullptr;
}
const EcCommissionXpPermitApi* Runtime::commissionXpPermitApi()const noexcept {
    return impl_->commissionXpPermitApi.apply?&impl_->commissionXpPermitApi:nullptr;
}
const EcAuthorizedRewardLedgerApi* Runtime::authorizedRewardLedgerApi()const noexcept {
    return impl_->authorizedRewardLedger.apply?&impl_->authorizedRewardLedger:nullptr;
}
const EcFenghuaApi* Runtime::fenghuaApi()const noexcept {
    return impl_->fenghuaApi.apply?&impl_->fenghuaApi:nullptr;
}
const EcPaidTitleApi* Runtime::paidTitleApi()const noexcept {
    return impl_->paidTitleApi.apply?&impl_->paidTitleApi:nullptr;
}
const EcStreakPackageXpPermitApi* Runtime::streakPackageXpPermitApi()const noexcept {
    return impl_->streakPackageXpPermitApi.apply?&impl_->streakPackageXpPermitApi:nullptr;
}
const EcStreakPackageXpReadyApi* Runtime::streakPackageXpReadyApi()const noexcept {
    return impl_->streakPackageXpReadyApi.check?&impl_->streakPackageXpReadyApi:nullptr;
}
const EcStreak15ReadyApi* Runtime::streak15ReadyApi()const noexcept {
    return impl_->streak15ReadyApi.check?&impl_->streak15ReadyApi:nullptr;
}
const EcStreak15XpPermitApi* Runtime::streak15XpPermitApi()const noexcept {
    return impl_->streak15XpPermitApi.apply?&impl_->streak15XpPermitApi:nullptr;
}
const EcStreakPackageWalletApi* Runtime::streakPackageWalletApi()const noexcept {
    return impl_->streakPackageWalletApi.apply?&impl_->streakPackageWalletApi:nullptr;
}
const EcStreak15WalletApi* Runtime::streak15WalletApi()const noexcept {
    return impl_->streak15WalletApi.apply?&impl_->streak15WalletApi:nullptr;
}
const EcMakeupWalletApi* Runtime::makeupWalletApi()const noexcept {
    return impl_->makeupWalletApi.apply?&impl_->makeupWalletApi:nullptr;
}
const EcMakeupFeeApi* Runtime::makeupFeeApi()const noexcept {
    return impl_->makeupFeeApi.apply?&impl_->makeupFeeApi:nullptr;
}
const EcMakeupXpPermitApi* Runtime::makeupXpPermitApi()const noexcept {
    return impl_->makeupXpPermitApi.apply&&impl_->makeupFeeApi.apply?&impl_->makeupXpPermitApi:nullptr;
}
const EcStarterSilverApi* Runtime::starterSilverApi()const noexcept {
    return impl_->lifeStarterSilver.apply?&impl_->lifeStarterSilver:nullptr;
}
const EcNativeLifeCheckinLedgerApi* Runtime::lifeCheckinLedgerApi()const noexcept {
    return impl_->lifeCheckinLedger.checkin_ledger?&impl_->lifeCheckinLedger:nullptr;
}
std::string Runtime::diagnostics()const{return impl_->diagnostics();}
const std::string& Runtime::error()const noexcept{return impl_->failure;}
#ifdef ETERNAL_CORE_RUNTIME_TESTING
EcStatus Runtime::testEnableFeatures(std::uint64_t mask){auto code=impl_->gate();if(code!=EC_OK)return code;if(!impl_->core||mask&~EC_P2_FEATURE_ALL)return EC_INVALID_ARGUMENT;impl_->testFeatures=mask;return EC_OK;}
EcStatus Runtime::testIssueCapability(const EcNativePlayerIdentity& player,const EcPhase2MutationRequest& scope,EcCapability& token){
    auto code=impl_->gate();if(code!=EC_OK)return code;if(!impl_->core)return EC_UNSUPPORTED;Impl::Session* actor=nullptr;code=impl_->extract(player,actor);if(code!=EC_OK)return code;
    auto binding=impl_->bindings.find(id(scope.meta.caller_context));if(binding==impl_->bindings.end()||!binding->second->active)return EC_DENIED;
    if(!permissionBit(scope.operation))return EC_INVALID_ARGUMENT;auto target=impl_->core->player(playerKey(scope.target));if(!target.player)return EC_NOT_FOUND;
    auto recipient=zero(scope.recipient)?PlayerResult{}:impl_->core->player(playerKey(scope.recipient));if(!zero(scope.recipient)&&!recipient.player)return EC_NOT_FOUND;
    token=parseId(impl_->issue(*actor,binding->first,scope.operation,scope.asset,target.player->uuid,recipient.player?recipient.player->uuid:"",scope.minor_units,scope.role_mask));impl_->capabilities.at(id(token)).expectedRevision=scope.meta.expected_revision;return EC_OK;
}
#endif
}
