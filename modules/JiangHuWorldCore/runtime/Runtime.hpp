#pragma once
#include "EternalSDK/Commerce/native_acquisition_payout_abi.h"
#include "EternalSDK/Core/native_ingress_abi.h"
#include "EternalSDK/Core/native_maintenance_abi.h"
#include "EternalSDK/Core/native_world_home_hold_abi.h"
#include "EternalSDK/Core/native_world_death_fare_abi.h"
#include "EternalSDK/Core/native_world_roam_fare_abi.h"
#include "EternalSDK/Core/native_world_remote_fare_abi.h"
#include "EternalSDK/Core/native_world_pair_fare_abi.h"
#include "EternalSDK/Core/native_land_expansion_fare_abi.h"
#include "EternalSDK/Core/native_authorized_reward_ledger_abi.h"
#include "EternalSDK/Core/native_commission_xp_permit_abi.h"
#include "EternalSDK/Core/native_first_join_abi.h"
#include "EternalSDK/Core/native_life_checkin_ledger_abi.h"
#include "EternalSDK/Core/native_life_starter_silver_abi.h"
#include "EternalSDK/Core/native_makeup_fee_abi.h"
#include "EternalSDK/Core/native_makeup_wallet_abi.h"
#include "EternalSDK/Life/native_streak15_close_abi.h"
#include "EternalSDK/Life/native_streak_package_xp_abi.h"
#include "EternalSDK/Core/native_paid_title_abi.h"
#include "EternalSDK/Core/native_fenghua_abi.h"
#include "EternalSDK/Core/native_makeup_xp_permit_abi.h"
#include "EternalSDK/Module/module_abi.h"
#include <filesystem>
#include <functional>
#include <memory>
#include <string>

namespace eternal::core::runtime {
class Runtime final {
public:
    // Test-only C++ injection. Production uses steady_clock, never JSON wall time.
    using TestClock=std::function<std::uint64_t()>;
    Runtime(std::filesystem::path configDirectory,std::filesystem::path dataDirectory,TestClock clock={});
    ~Runtime();
    Runtime(const Runtime&)=delete;
    Runtime& operator=(const Runtime&)=delete;
    bool load();
    EmStatus enable(const EmHostContext&);
    // Terminal shutdown has no engine calls; Host must already prove quiescence.
    EmStatus disable() noexcept;
    const EternalCorePhase2Api* phase2Api()const noexcept;
    const EcNativeIngressApi* nativeApi()const noexcept;
    const EcMaintenanceApi* maintenanceApi() const noexcept;
    const EcAcquisitionEarningApi* acquisitionApi()const noexcept;
    const EcFirstJoinApi* firstJoinApi()const noexcept;
    const EcNativeLifeCheckinLedgerApi* lifeCheckinLedgerApi()const noexcept;
    const EcMakeupFeeApi* makeupFeeApi()const noexcept;
    const EcMakeupWalletApi* makeupWalletApi()const noexcept;
    const EcStreakPackageWalletApi* streakPackageWalletApi()const noexcept;
    const EcStreak15WalletApi* streak15WalletApi()const noexcept;
    const EcStreak15XpPermitApi* streak15XpPermitApi()const noexcept;
    const EcStreak15ReadyApi* streak15ReadyApi()const noexcept;
    const EcStreakPackageXpPermitApi* streakPackageXpPermitApi()const noexcept;
    const EcStreakPackageXpReadyApi* streakPackageXpReadyApi()const noexcept;
    const EcPaidTitleApi* paidTitleApi()const noexcept;
    const EcFenghuaApi* fenghuaApi()const noexcept;
    const EcMakeupXpPermitApi* makeupXpPermitApi()const noexcept;
    const EcStarterSilverApi* starterSilverApi()const noexcept;
    const EcAuthorizedRewardLedgerApi* authorizedRewardLedgerApi()const noexcept;
    const EcCommissionXpPermitApi* commissionXpPermitApi()const noexcept;
    const EcWorldHomeHoldApi* worldHomeHoldApi()const noexcept;
    const EcWorldDeathFareApi* worldDeathFareApi()const noexcept;
    const EcWorldRoamFareApi* worldRoamFareApi()const noexcept;
    const EcWorldRemoteFareApi* worldRemoteFareApi()const noexcept;
    const EcWorldPairFareApi* worldPairFareApi()const noexcept;
    const EcExpansionFareApi* worldLandFareApi()const noexcept;
    std::string diagnostics()const;
    const std::string& error()const noexcept;
#ifdef ETERNAL_CORE_RUNTIME_TESTING
    // Synthetic test binary only. Never defined in the production Core target.
    EcStatus testEnableFeatures(std::uint64_t mask);
    EcStatus testIssueCapability(const EcNativePlayerIdentity&,const EcPhase2MutationRequest& scope,EcCapability&);
#endif
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
