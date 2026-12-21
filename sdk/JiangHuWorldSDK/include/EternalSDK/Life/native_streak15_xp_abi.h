#pragma once
#include "EternalSDK/Life/native_streak15_abi.h"

#define EL_STREAK15_XP_SERVICE "life.native.streak15-xp.v1"
#define EC_STREAK15_XP_PERMIT_SERVICE "core.native.streak15-xp-permit.v1"
#define EC_STREAK15_XP_LEASE_MS INT64_C(15000)
enum {
    EL_STREAK15_XP_READ=0, EL_STREAK15_XP_STAGE=1,
    EL_STREAK15_XP_CREATED=1, EL_STREAK15_XP_VERIFIED=2,
    EC_STREAK15_XP_READ=0, EC_STREAK15_XP_ADMIT=1,
    EC_STREAK15_XP_FRESH=1, EC_STREAK15_XP_ORIGINAL=2
};
/* Trusted Host only. A fresh durable lease is permission for a single
 * synchronous native write, not experience credited or saved. */
#pragma pack(push,8)
typedef struct ElStreak15XpStage {
    uint32_t struct_size,struct_version,reserved0,reserved1;
    EcId128 attempt_id;
    uint64_t core_epoch,session_generation;
    int64_t before_xp,staged_at_unix_ms;
} ElStreak15XpStage;
typedef struct EcStreak15XpPermitRequest {
    uint32_t struct_size,struct_version,action,reserved;
    EcNativePlayerIdentity player;
    uint64_t session_generation;
    EcStreak15WalletResult wallet;
    ElStreak15XpStage stage;
} EcStreak15XpPermitRequest;
typedef struct EcStreak15XpPermit {
    uint32_t struct_size,struct_version,flags,reserved;
    ElStreak15XpStage stage;
    EcId128 permit_id,player_id,world_instance,origin_id,wallet_order,wallet_receipt;
    int64_t calendar_month,issued_at_unix_ms,expires_at_unix_ms,xp;
} EcStreak15XpPermit;
typedef EcStatus (EC_CALL *EcApplyStreak15XpPermit)(EcNativeBridgeToken,const EcStreak15XpPermitRequest*,
    EcStreak15XpPermit*) EC_NOEXCEPT;
typedef struct EcStreak15XpPermitApi {
    uint32_t struct_size,struct_version,api_major,api_minor;
    EcApplyStreak15XpPermit apply;
} EcStreak15XpPermitApi;

typedef struct ElStreak15XpRequest {
    uint32_t struct_size,struct_version,action,reserved;
    EcStreak15WalletResult wallet;
    uint64_t core_epoch,session_generation;
    int64_t before_xp;
} ElStreak15XpRequest;
typedef struct ElStreak15XpProgress {
    uint32_t struct_size,struct_version,flags,reserved;
    ElStreak15XpStage stage;
    EcId128 permit_id;
    int64_t observed_at_unix_ms,reviewed_at_unix_ms;
} ElStreak15XpProgress;
typedef EcStatus (EC_CALL *ElReadOrStageStreak15Xp)(const ElStreak15XpRequest*,
    ElStreak15XpProgress*) EC_NOEXCEPT;
typedef EcStatus (EC_CALL *ElPinStreak15Xp)(const EcStreak15WalletResult*,const EcStreak15XpPermit*) EC_NOEXCEPT;
typedef EcStatus (EC_CALL *ElObserveStreak15Xp)(const EcStreak15WalletResult*,const EcStreak15XpPermit*,
    int64_t) EC_NOEXCEPT;
typedef struct ElStreak15XpApi {
    uint32_t struct_size,struct_version,api_major,api_minor;
    ElReadOrStageStreak15Xp stage;
    ElPinStreak15Xp pin;
    ElObserveStreak15Xp observe;
} ElStreak15XpApi;
#pragma pack(pop)
EC_STATIC_ASSERT(sizeof(ElStreak15XpStage)==64,"Life 15-day XP stage");
EC_STATIC_ASSERT(sizeof(EcStreak15XpPermit)==208,"Core 15-day XP permit");
EC_STATIC_ASSERT(sizeof(ElStreak15XpRequest)==224,"Life 15-day XP request");
EC_STATIC_ASSERT(sizeof(ElStreak15XpProgress)==112,"Life 15-day XP progress");
EC_STATIC_ASSERT(sizeof(ElStreak15XpApi)==40,"Life 15-day XP interface");
