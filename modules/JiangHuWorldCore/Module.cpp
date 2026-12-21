#include "EternalSDK/Module/module_abi.h"
#include "EternalSDK/abi.h"
#include "api/ApiService.hpp"
#include "runtime/Runtime.hpp"
#include <memory>
#ifdef ETERNAL_CORE_RUNTIME_TESTING
#error Private Runtime test hooks must never be compiled into a module DLL
#endif

#ifdef ETERNAL_CORE_VALIDATION_BUILD
extern "C" EM_EXPORT uint32_t EM_CALL EternalCore_ValidationBuildMarker() noexcept { return 1; }
#endif

namespace {
constexpr EmUtf8View view(const char* data, uint32_t length) { return {data, length, 0}; }
constexpr char coreName[] = "JiangHuWorldCore";
const EmModuleDescriptor descriptor{
    .struct_size = sizeof(EmModuleDescriptor),
    .struct_version = EM_STRUCT_VERSION,
    .id = view("core", 4),
    .display_name = view(coreName, sizeof(coreName) - 1),
    .version = {0, 1, 0, 0},
    .abi_major = EM_ABI_MAJOR,
    .abi_minor = EM_ABI_MINOR,
    .required_host_capabilities = EM_HOST_LOGGING | EM_HOST_SERVICES | EM_HOST_EVENTS,
    .provided_capabilities = EC_MODULE_CAP_ALL,
    .dependencies = nullptr,
    .dependency_count = 0,
    .flags = 0,
};
EmHostContext host{};
bool loaded = false;
bool enabled = false;
std::unique_ptr<eternal::core::runtime::Runtime> runtime;
std::filesystem::path path(EmUtf8View value) {
    return std::filesystem::u8path(std::string(value.data, value.length));
}
}

extern "C" EM_EXPORT const EmModuleDescriptor* EM_CALL EternalModule_GetDescriptor() noexcept {
    return &descriptor;
}

extern "C" EM_EXPORT EmStatus EM_CALL EternalModule_Load(const EmHostContext* context) noexcept {
    try {
        if (loaded) return EM_CONFLICT;
        if (!context || context->struct_size < sizeof(EmHostContext)
            || context->struct_version != EM_STRUCT_VERSION || context->abi_major != EM_ABI_MAJOR
            || context->abi_minor < EM_ABI_MINOR) return EM_ABI_MISMATCH;
        if ((context->capabilities & descriptor.required_host_capabilities) != descriptor.required_host_capabilities
            || !context->log || !context->publish_service || !context->publish_event || !context->instance
            || !context->config_directory.data || !context->data_directory.data) return EM_UNSUPPORTED;
        eternal::native::setLifecycle(EC_LIFECYCLE_STARTING);
        if (!eternal::native::apiSelfcheck()) return EM_INTERNAL_ERROR;
        host = *context;
        runtime = std::make_unique<eternal::core::runtime::Runtime>(path(host.config_directory), path(host.data_directory));
        if (!runtime->load()) {
            const auto& error = runtime->error();
            host.log(host.instance, EM_LOG_ERROR, view(error.data(), static_cast<uint32_t>(error.size())));
            runtime.reset(); host = {}; return EM_INTERNAL_ERROR;
        }
        loaded = true;
        host.log(host.instance, EM_LOG_INFO, view("Core API 1.0 loaded; asset capabilities remain disabled", 55));
        return EM_OK;
    } catch (...) { return EM_INTERNAL_ERROR; }
}

extern "C" EM_EXPORT EmStatus EM_CALL EternalModule_Enable() noexcept {
    try {
        if (!loaded) return EM_NOT_READY;
        if (enabled) return EM_CONFLICT;
        if (!runtime || runtime->enable(host) != EM_OK) return EM_INTERNAL_ERROR;
        const auto* api = EternalCore_QueryApi(EC_API_MAJOR, EC_API_MINOR);
        if (!api) return EM_INTERNAL_ERROR;
        const EmServiceOffer offer{
            sizeof(EmServiceOffer), EM_STRUCT_VERSION, view(EM_CORE_SERVICE_ID, sizeof(EM_CORE_SERVICE_ID)-1),
            EC_API_MAJOR, EC_API_MINOR, 0, api, sizeof(EternalCoreApi), 0,
        };
        const auto result = host.publish_service(host.instance, &offer);
        if (result != EM_OK) { runtime->disable(); return result; }
        const EmServiceOffer phase2{
            sizeof(EmServiceOffer), EM_STRUCT_VERSION, view(EC_PHASE2_SERVICE_ID, sizeof(EC_PHASE2_SERVICE_ID)-1),
            EC_PHASE2_API_MAJOR, EC_PHASE2_API_MINOR, EC_MODULE_CAP_ALL, runtime->phase2Api(), sizeof(EternalCorePhase2Api), 0,
        };
        const auto publicResult = host.publish_service(host.instance, &phase2);
        if (publicResult != EM_OK) { runtime->disable(); return publicResult; }
        const EmServiceOffer ingress{
            sizeof(EmServiceOffer), EM_STRUCT_VERSION, view(EC_NATIVE_INGRESS_SERVICE_ID, sizeof(EC_NATIVE_INGRESS_SERVICE_ID)-1),
            EC_NATIVE_INGRESS_MAJOR, EC_NATIVE_INGRESS_MINOR, 0, runtime->nativeApi(), sizeof(EcNativeIngressApi), 0,
        };
        const auto nativeResult = host.publish_service(host.instance, &ingress);
        if (nativeResult != EM_OK) { runtime->disable(); return nativeResult; }
        if (const auto* staff=runtime->maintenanceApi()) {
            const EmServiceOffer maintenance{sizeof(maintenance), EM_STRUCT_VERSION,
                view(EC_MAINTENANCE_SERVICE, sizeof(EC_MAINTENANCE_SERVICE)-1),
                EC_MAINTENANCE_MAJOR, EC_MAINTENANCE_MINOR, 0, staff, sizeof(*staff), 0};
            if (const auto status=host.publish_service(host.instance,&maintenance); status!=EM_OK) {
                runtime->disable();
                return status;
            }
        }
        if (const auto* firstJoin=runtime->firstJoinApi()) {
            const EmServiceOffer joinOffer{sizeof(EmServiceOffer),EM_STRUCT_VERSION,
                view(EC_FIRST_JOIN_SERVICE,sizeof(EC_FIRST_JOIN_SERVICE)-1),
                EC_FIRST_JOIN_MAJOR,EC_FIRST_JOIN_MINOR,0,firstJoin,sizeof(*firstJoin),0};
            if(const auto status=host.publish_service(host.instance,&joinOffer);status!=EM_OK) {
                runtime->disable();return status;
            }
        }
#ifdef ETERNAL_CORE_VALIDATION_BUILD
        if (const auto* home=runtime->worldHomeHoldApi()) {
            const EmServiceOffer offerHome{sizeof(EmServiceOffer),EM_STRUCT_VERSION,
                view(EC_WORLD_HOME_HOLD_SERVICE,sizeof(EC_WORLD_HOME_HOLD_SERVICE)-1),
                EC_WORLD_HOME_HOLD_MAJOR,EC_WORLD_HOME_HOLD_MINOR,0,home,sizeof(*home),0};
            if(const auto status=host.publish_service(host.instance,&offerHome);status!=EM_OK) {
                runtime->disable();return status;
            }
        }
        if (const auto* deathFare=runtime->worldDeathFareApi()) {
            const EmServiceOffer offerDeathFare{sizeof(EmServiceOffer),EM_STRUCT_VERSION,
                view(EC_WORLD_DEATH_HOLD_SERVICE,sizeof(EC_WORLD_DEATH_HOLD_SERVICE)-1),
                EC_WORLD_DEATH_HOLD_MAJOR,EC_WORLD_DEATH_HOLD_MINOR,0,deathFare,sizeof(*deathFare),0};
            if(const auto status=host.publish_service(host.instance,&offerDeathFare);status!=EM_OK) {
                runtime->disable();return status;
            }
        }
        if (const auto* roamFare=runtime->worldRoamFareApi()) {
            const EmServiceOffer offerRoamFare{sizeof(EmServiceOffer),EM_STRUCT_VERSION,
                view(EC_WORLD_ROAM_HOLD_SERVICE,sizeof(EC_WORLD_ROAM_HOLD_SERVICE)-1),
                EC_WORLD_ROAM_HOLD_MAJOR,EC_WORLD_ROAM_HOLD_MINOR,0,roamFare,sizeof(*roamFare),0};
            if(const auto status=host.publish_service(host.instance,&offerRoamFare);status!=EM_OK) {
                runtime->disable();return status;
            }
        }
        if (const auto* landFare=runtime->worldLandFareApi()) {
            const EmServiceOffer offerLandFare{sizeof(EmServiceOffer),EM_STRUCT_VERSION,
                view(EC_EXPANSION_FARE_SERVICE,sizeof(EC_EXPANSION_FARE_SERVICE)-1),
                EC_EXPANSION_FARE_MAJOR,EC_EXPANSION_FARE_MINOR,0,landFare,sizeof(*landFare),0};
            if (const auto status=host.publish_service(host.instance,&offerLandFare);status!=EM_OK) {
                runtime->disable();return status;
            }
        }
        if(const auto* remote=runtime->worldRemoteFareApi()){
            const EmServiceOffer offer{sizeof(EmServiceOffer),EM_STRUCT_VERSION,
                view(EC_WORLD_REMOTE_FARE_SERVICE,sizeof(EC_WORLD_REMOTE_FARE_SERVICE)-1),
                EC_WORLD_REMOTE_FARE_MAJOR,EC_WORLD_REMOTE_FARE_MINOR,0,remote,sizeof(*remote),0};
            if(const auto status=host.publish_service(host.instance,&offer);status!=EM_OK){
                runtime->disable();return status;
            }
        }
        if (const auto* pairFare=runtime->worldPairFareApi()) {
            const EmServiceOffer offerPairFare{sizeof(EmServiceOffer),EM_STRUCT_VERSION,
                view(EC_WORLD_PAIR_HOLD_SERVICE,sizeof(EC_WORLD_PAIR_HOLD_SERVICE)-1),
                EC_WORLD_PAIR_HOLD_MAJOR,EC_WORLD_PAIR_HOLD_MINOR,0,pairFare,sizeof(*pairFare),0};
            if(const auto status=host.publish_service(host.instance,&offerPairFare);status!=EM_OK) {
                runtime->disable();return status;
            }
        }
        if(const auto* acquisition=runtime->acquisitionApi()){
            const EmServiceOffer offerAcquisition{sizeof(EmServiceOffer),EM_STRUCT_VERSION,
                view(EC_ACQUISITION_EARNING_SERVICE,sizeof(EC_ACQUISITION_EARNING_SERVICE)-1),
                EC_ACQUISITION_PAYOUT_MAJOR,EC_ACQUISITION_PAYOUT_MINOR,0,acquisition,sizeof(*acquisition),0};
            if(const auto status=host.publish_service(host.instance,&offerAcquisition);status!=EM_OK) {
                runtime->disable();return status;
            }
        }
        if(const auto* xp=runtime->commissionXpPermitApi()){
            const EmServiceOffer offerXp{sizeof(EmServiceOffer),EM_STRUCT_VERSION,
                view(EC_COMMISSION_XP_PERMIT_SERVICE,sizeof(EC_COMMISSION_XP_PERMIT_SERVICE)-1),
                EC_COMMISSION_XP_PERMIT_MAJOR,EC_COMMISSION_XP_PERMIT_MINOR,0,xp,sizeof(*xp),0};
            if(const auto status=host.publish_service(host.instance,&offerXp);status!=EM_OK) {
                runtime->disable();return status;
            }
        }
        if(const auto* cosmetics=runtime->fenghuaApi()){
            const EmServiceOffer offer{sizeof(EmServiceOffer),EM_STRUCT_VERSION,
                view(EC_FENGHUA_SERVICE,sizeof(EC_FENGHUA_SERVICE)-1),
                EC_FENGHUA_MAJOR,EC_FENGHUA_MINOR,0,cosmetics,sizeof(*cosmetics),0};
            if(const auto status=host.publish_service(host.instance,&offer);status!=EM_OK) {
                runtime->disable();return status;
            }
        }
        if(const auto* titles=runtime->paidTitleApi()){
            const EmServiceOffer offer{sizeof(EmServiceOffer),EM_STRUCT_VERSION,
                view(EC_PAID_TITLE_SERVICE,sizeof(EC_PAID_TITLE_SERVICE)-1),
                EC_PAID_TITLE_MAJOR,EC_PAID_TITLE_MINOR,0,titles,sizeof(*titles),0};
            if(const auto status=host.publish_service(host.instance,&offer);status!=EM_OK) {
                runtime->disable();return status;
            }
        }
        if(const auto* xp=runtime->streakPackageXpPermitApi()){
            const EmServiceOffer offer{sizeof(EmServiceOffer),EM_STRUCT_VERSION,
                view(EC_STREAK_PACKAGE_XP_PERMIT_SERVICE,sizeof(EC_STREAK_PACKAGE_XP_PERMIT_SERVICE)-1),
                EC_STREAK_PACKAGE_MAJOR,EC_STREAK_PACKAGE_MINOR,0,xp,sizeof(*xp),0};
            if(const auto status=host.publish_service(host.instance,&offer);status!=EM_OK) {
                runtime->disable();return status;
            }
        }
        if(const auto* ready=runtime->streakPackageXpReadyApi()){
            const EmServiceOffer offer{sizeof(EmServiceOffer),EM_STRUCT_VERSION,
                view(EC_STREAK_PACKAGE_XP_READY_SERVICE,sizeof(EC_STREAK_PACKAGE_XP_READY_SERVICE)-1),
                EC_STREAK_PACKAGE_MAJOR,EC_STREAK_PACKAGE_MINOR,0,ready,sizeof(*ready),0};
            if(const auto status=host.publish_service(host.instance,&offer);status!=EM_OK) {
                runtime->disable();return status;
            }
        }
        if(const auto* ready=runtime->streak15ReadyApi()){
            const EmServiceOffer offer{sizeof(EmServiceOffer),EM_STRUCT_VERSION,
                view(EC_STREAK15_READY_SERVICE,sizeof(EC_STREAK15_READY_SERVICE)-1),
                EC_STREAK15_MAJOR,EC_STREAK15_MINOR,0,ready,sizeof(*ready),0};
            if(const auto status=host.publish_service(host.instance,&offer);status!=EM_OK) {
                runtime->disable();return status;
            }
        }
        if(const auto* xp=runtime->streak15XpPermitApi()){
            const EmServiceOffer offer{sizeof(EmServiceOffer),EM_STRUCT_VERSION,
                view(EC_STREAK15_XP_PERMIT_SERVICE,sizeof(EC_STREAK15_XP_PERMIT_SERVICE)-1),
                EC_STREAK15_MAJOR,EC_STREAK15_MINOR,0,xp,sizeof(*xp),0};
            if(const auto status=host.publish_service(host.instance,&offer);status!=EM_OK) {
                runtime->disable();return status;
            }
        }
        if(const auto* wallet=runtime->streakPackageWalletApi()){
            const EmServiceOffer offer{sizeof(EmServiceOffer),EM_STRUCT_VERSION,
                view(EC_STREAK_PACKAGE_WALLET_SERVICE,sizeof(EC_STREAK_PACKAGE_WALLET_SERVICE)-1),
                EC_STREAK_PACKAGE_MAJOR,EC_STREAK_PACKAGE_MINOR,0,wallet,sizeof(*wallet),0};
            if(const auto status=host.publish_service(host.instance,&offer);status!=EM_OK) {
                runtime->disable();return status;
            }
        }
        if(const auto* wallet=runtime->streak15WalletApi()){
            const EmServiceOffer offer{sizeof(EmServiceOffer),EM_STRUCT_VERSION,
                view(EC_STREAK15_WALLET_SERVICE,sizeof(EC_STREAK15_WALLET_SERVICE)-1),
                EC_STREAK15_MAJOR,EC_STREAK15_MINOR,0,wallet,sizeof(*wallet),0};
            if(const auto status=host.publish_service(host.instance,&offer);status!=EM_OK) {
                runtime->disable();return status;
            }
        }
        if(const auto* wallet=runtime->makeupWalletApi()){
            const EmServiceOffer offerWallet{sizeof(EmServiceOffer),EM_STRUCT_VERSION,
                view(EC_MAKEUP_WALLET_SERVICE,sizeof(EC_MAKEUP_WALLET_SERVICE)-1),
                EC_MAKEUP_WALLET_MAJOR,EC_MAKEUP_WALLET_MINOR,0,wallet,sizeof(*wallet),0};
            if(const auto status=host.publish_service(host.instance,&offerWallet);status!=EM_OK) {
                runtime->disable();return status;
            }
        }
        if(const auto* fee=runtime->makeupFeeApi()){
            const EmServiceOffer offerFee{sizeof(EmServiceOffer),EM_STRUCT_VERSION,
                view(EC_MAKEUP_FEE_SERVICE,sizeof(EC_MAKEUP_FEE_SERVICE)-1),
                EC_MAKEUP_FEE_MAJOR,EC_MAKEUP_FEE_MINOR,0,fee,sizeof(*fee),0};
            if(const auto status=host.publish_service(host.instance,&offerFee);status!=EM_OK) {
                runtime->disable();return status;
            }
        }
        if(const auto* makeupXp=runtime->makeupXpPermitApi()){
            const EmServiceOffer offer{sizeof(EmServiceOffer),EM_STRUCT_VERSION,
                view(EC_MAKEUP_XP_PERMIT_SERVICE,sizeof(EC_MAKEUP_XP_PERMIT_SERVICE)-1),
                EC_MAKEUP_XP_PERMIT_MAJOR,EC_MAKEUP_XP_PERMIT_MINOR,0,makeupXp,sizeof(*makeupXp),0};
            if(const auto status=host.publish_service(host.instance,&offer);status!=EM_OK){
                runtime->disable();return status;
            }
        }
        if (const auto* rewards=runtime->authorizedRewardLedgerApi()) {
            const EmServiceOffer offerRewards{sizeof(EmServiceOffer),EM_STRUCT_VERSION,
                view(EC_AUTHORIZED_REWARD_LEDGER_SERVICE,sizeof(EC_AUTHORIZED_REWARD_LEDGER_SERVICE)-1),
                EC_AUTHORIZED_REWARD_LEDGER_MAJOR,EC_AUTHORIZED_REWARD_LEDGER_MINOR,0,rewards,sizeof(*rewards),0};
            if(const auto status=host.publish_service(host.instance,&offerRewards);status!=EM_OK) {
                runtime->disable();return status;
            }
        }
        if (const auto* starter=runtime->starterSilverApi()) {
            const EmServiceOffer offerStarter{sizeof(EmServiceOffer),EM_STRUCT_VERSION,
                view(EC_STARTER_SILVER_SERVICE,sizeof(EC_STARTER_SILVER_SERVICE)-1),
                EC_STARTER_SILVER_MAJOR,EC_STARTER_SILVER_MINOR,0,starter,sizeof(*starter),0};
            if(const auto status=host.publish_service(host.instance,&offerStarter);status!=EM_OK) {
                runtime->disable();return status;
            }
        }
        if (const auto* ledger = runtime->lifeCheckinLedgerApi()) {
            const EmServiceOffer offerLedger{
                sizeof(EmServiceOffer), EM_STRUCT_VERSION,
                view(EC_NATIVE_LIFE_CHECKIN_LEDGER_SERVICE_ID,sizeof(EC_NATIVE_LIFE_CHECKIN_LEDGER_SERVICE_ID)-1),
                EC_NATIVE_LIFE_CHECKIN_LEDGER_MAJOR,EC_NATIVE_LIFE_CHECKIN_LEDGER_MINOR,0,
                ledger,sizeof(*ledger),0};
            const auto ledgerResult = host.publish_service(host.instance,&offerLedger);
            if (ledgerResult != EM_OK) { runtime->disable(); return ledgerResult; }
        }
#endif
        eternal::native::setLifecycle(EC_LIFECYCLE_READY);
        enabled = true;
        return EM_OK;
    } catch (...) { return EM_INTERNAL_ERROR; }
}

extern "C" EM_EXPORT EmStatus EM_CALL EternalModule_Disable() noexcept {
    try {
        // Revoke every public method before Host removes this provider's registry entry.
        if (runtime) {
            const auto result = runtime->disable();
            if (result != EM_OK) return result;
        }
        eternal::native::setLifecycle(EC_LIFECYCLE_DRAINING);
        enabled = false;
        eternal::native::setLifecycle(EC_LIFECYCLE_STOPPED);
        return EM_OK;
    } catch (...) { return EM_INTERNAL_ERROR; }
}

extern "C" EM_EXPORT EmStatus EM_CALL EternalModule_Unload() noexcept {
    if (enabled) return EM_CONFLICT;
    loaded = false;
    runtime.reset();
    host = {};
    return EM_OK;
}
