#pragma once
#include "EternalSDK/Life/native_streak_material_policy_abi.h"
#include "EternalSDK/Life/native_streak15_xp_abi.h"

#define EC_STREAK_PACKAGE_WALLET_SERVICE "core.native.streak-package-wallet.v1"
#define EC_STREAK_PACKAGE_XP_PERMIT_SERVICE "core.native.streak-package-xp-permit.v1"
#define EC_STREAK_PACKAGE_XP_READY_SERVICE "core.native.streak-package-xp-ready.v1"
#define EL_STREAK_PACKAGE_XP_SERVICE "life.native.streak-package-xp.v1"
#define EC_STREAK_PACKAGE_VERSION 1u
#define EC_STREAK_PACKAGE_MAJOR 1u
#define EC_STREAK_PACKAGE_MINOR 0u
#define EC_STREAK_PACKAGE_XP_LEASE_MS INT64_C(15000)

enum {
    EC_STREAK_PACKAGE_READ=0, EC_STREAK_PACKAGE_SETTLE=1, EC_STREAK_PACKAGE_CHECK=2,
    EC_STREAK_PACKAGE_POSTED=1, EC_STREAK_PACKAGE_ORIGINAL=2, EC_STREAK_PACKAGE_READY=4,
    EC_STREAK_PACKAGE_XP_READ=0, EC_STREAK_PACKAGE_XP_ADMIT=1,
    EC_STREAK_PACKAGE_XP_FRESH=1, EC_STREAK_PACKAGE_XP_ORIGINAL=2,
    EL_STREAK_PACKAGE_XP_READ=0, EL_STREAK_PACKAGE_XP_STAGE=1,
    EL_STREAK_PACKAGE_XP_CREATED=1, EL_STREAK_PACKAGE_XP_VERIFIED=2
};

static inline int64_t ec_streak_package_xp(uint32_t tier) {
    return tier == 3 ? INT64_C(100) : tier == 7 ? INT64_C(250) : tier == 30 ? INT64_C(1000) : INT64_C(0);
}
static inline int64_t ec_streak_package_coin(uint32_t tier, uint32_t origin_kind) {
    if(origin_kind == EL_STREAK_MATERIAL_MAKEUP) return INT64_C(0);
    return tier == 3 ? INT64_C(10000) : tier == 7 ? INT64_C(30000) : tier == 30 ? INT64_C(120000) : INT64_C(0);
}
static inline int64_t ec_streak_package_reputation(uint32_t tier) {
    return tier == 7 ? INT64_C(20) : tier == 30 ? INT64_C(100) : INT64_C(0);
}

/* Trusted Host only. A zero-asset result can be the genuine durable 3-day
 * makeup wallet proof; it never implies a coin or reputation credit.
 * CHECK never creates a receipt, audit row or reserve. Existing exact wallet
 * is ORIGINAL. READY has both IDs and committed_at zero; *_after are only
 * amounts projected from the checked snapshot, never proof of payment. */
#pragma pack(push,8)
typedef struct EcStreakPackageWalletRequest {
    uint32_t struct_size,struct_version,action,reserved;
    EcNativePlayerIdentity player;
    uint64_t session_generation;
    ElStreakMaterialOriginal original;
} EcStreakPackageWalletRequest;
typedef struct EcStreakPackageWalletResult {
    uint32_t struct_size,struct_version,flags,reserved;
    ElStreakMaterialOriginal original;
    EcId128 order_id,receipt_id;
    int64_t committed_at_unix_ms,coin_minor,reputation,coin_after,reputation_after;
} EcStreakPackageWalletResult;
typedef struct EcStreakPackageWalletApi {
    uint32_t struct_size,struct_version,api_major,api_minor;
    EcStatus (EC_CALL *apply)(EcNativeBridgeToken,const EcStreakPackageWalletRequest*,
                              EcStreakPackageWalletResult*) EC_NOEXCEPT;
} EcStreakPackageWalletApi;

/* Read-only preflight, not a wallet receipt or permission to write. */
typedef struct EcStreakPackageXpReadyRequest {
    uint32_t struct_size,struct_version;
    EcNativePlayerIdentity player;
    uint64_t session_generation;
    ElStreakMaterialOriginal original;
    int64_t before_xp;
} EcStreakPackageXpReadyRequest;
typedef struct EcStreakPackageXpReadyResult {
    uint32_t struct_size,struct_version;
    ElStreakMaterialOriginal original;
    int64_t before_xp,xp,checked_at_unix_ms;
} EcStreakPackageXpReadyResult;
typedef struct EcStreakPackageXpReadyApi {
    uint32_t struct_size,struct_version,api_major,api_minor;
    EcStatus (EC_CALL *check)(EcNativeBridgeToken,const EcStreakPackageXpReadyRequest*,
                              EcStreakPackageXpReadyResult*) EC_NOEXCEPT;
} EcStreakPackageXpReadyApi;

/* Common immutable native stage and observation wire; package permit also
 * names its exact 3/7/30 tier. Neither packet proves a saved XP write. */
typedef ElStreak15XpStage ElStreakPackageXpStage;
typedef ElStreak15XpProgress ElStreakPackageXpProgress;
typedef struct EcStreakPackageXpPermitRequest {
    uint32_t struct_size,struct_version,action,reserved;
    EcNativePlayerIdentity player;
    uint64_t session_generation;
    EcStreakPackageWalletResult wallet;
    ElStreakPackageXpStage stage;
} EcStreakPackageXpPermitRequest;
typedef struct EcStreakPackageXpPermit {
    uint32_t struct_size,struct_version,flags,tier;
    ElStreakPackageXpStage stage;
    EcId128 permit_id,player_id,world_instance,origin_id,wallet_order,wallet_receipt;
    int64_t calendar_month,issued_at_unix_ms,expires_at_unix_ms,xp;
} EcStreakPackageXpPermit;
typedef struct EcStreakPackageXpPermitApi {
    uint32_t struct_size,struct_version,api_major,api_minor;
    EcStatus (EC_CALL *apply)(EcNativeBridgeToken,const EcStreakPackageXpPermitRequest*,
                              EcStreakPackageXpPermit*) EC_NOEXCEPT;
} EcStreakPackageXpPermitApi;
typedef struct ElStreakPackageXpRequest {
    uint32_t struct_size,struct_version,action,reserved;
    EcStreakPackageWalletResult wallet;
    uint64_t core_epoch,session_generation;
    int64_t before_xp;
} ElStreakPackageXpRequest;
typedef struct ElStreakPackageXpApi {
    uint32_t struct_size,struct_version,api_major,api_minor;
    EcStatus (EC_CALL *stage)(const ElStreakPackageXpRequest*,ElStreakPackageXpProgress*) EC_NOEXCEPT;
    EcStatus (EC_CALL *pin)(const EcStreakPackageWalletResult*,const EcStreakPackageXpPermit*) EC_NOEXCEPT;
    EcStatus (EC_CALL *observe)(const EcStreakPackageWalletResult*,const EcStreakPackageXpPermit*,int64_t) EC_NOEXCEPT;
    EcStatus (EC_CALL *ready)(const ElStreakMaterialOriginal*,int64_t before_xp) EC_NOEXCEPT;
} ElStreakPackageXpApi;
#pragma pack(pop)
EC_STATIC_ASSERT(sizeof(EcStreakPackageWalletResult)==184,"Core material streak wallet result");
EC_STATIC_ASSERT(sizeof(EcStreakPackageXpPermit)==208,"Core material streak XP permit");
EC_STATIC_ASSERT(sizeof(ElStreakPackageXpRequest)==224,"Life material streak XP request");
EC_STATIC_ASSERT(sizeof(ElStreakPackageXpApi)==48,"Life material streak XP interface");
