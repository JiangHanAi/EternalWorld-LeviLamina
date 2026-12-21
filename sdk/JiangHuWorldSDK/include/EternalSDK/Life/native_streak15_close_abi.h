#pragma once
#include "EternalSDK/Life/native_streak15_xp_abi.h"

#define EC_STREAK15_READY_SERVICE "core.native.streak15-ready.v1"
#define EL_STREAK15_CLOSE_SERVICE "life.native.streak15-close.v1"

enum {
    EL_STREAK15_STATE=0, EL_STREAK15_START=1, EL_STREAK15_VERIFY=2, EL_STREAK15_CLOSE=3,
    EL_STREAK15_STARTED=1, EL_STREAK15_NEW_START=2, EL_STREAK15_CLOSED=4, EL_STREAK15_NEW_CLOSE=8
};

#pragma pack(push,8)
/* Private read only. Not a reservation, approval token, ledger receipt, or XP permit. */
typedef struct EcStreak15ReadyRequest {
    uint32_t struct_size,struct_version;
    EcNativePlayerIdentity player;
    uint64_t session_generation;
    ElStreak15Original original;
    int64_t before_xp;
} EcStreak15ReadyRequest;
typedef struct EcStreak15ReadyResult {
    uint32_t struct_size,struct_version;
    ElStreak15Original original;
    int64_t before_xp,checked_at_unix_ms;
} EcStreak15ReadyResult;
typedef EcStatus (EC_CALL *EcCheckStreak15Ready)(EcNativeBridgeToken,const EcStreak15ReadyRequest*,
                                                 EcStreak15ReadyResult*) EC_NOEXCEPT;
typedef struct EcStreak15ReadyApi {
    uint32_t struct_size,struct_version,api_major,api_minor;
    EcCheckStreak15Ready check;
} EcStreak15ReadyApi;

/* State is an immutable journal read. Start burns one explicit confirmation,
 * without issuing assets. Verify/Close require freshly read live provider
 * proofs for both original legs. Close writes only a terminal receipt. */
typedef struct ElStreak15LifecycleRequest {
    uint32_t struct_size,struct_version,action,reserved;
    ElStreak15Original original;
    EcStreak15WalletResult wallet;
    ElStreak15XpProgress xp;
    EcId128 confirmation_ticket;
    uint64_t core_epoch,session_generation;
    int64_t before_xp;
} ElStreak15LifecycleRequest;
typedef struct ElStreak15LifecycleResult {
    uint32_t struct_size,struct_version,flags,reserved;
    EcPlayerId player_id;
    EcId128 world_instance,origin_id,confirmation_ticket,completion_id;
    int64_t calendar_month,started_at_unix_ms,closed_at_unix_ms;
} ElStreak15LifecycleResult;
typedef EcStatus (EC_CALL *ElApplyStreak15Lifecycle)(const ElStreak15LifecycleRequest*,
    ElStreak15LifecycleResult*) EC_NOEXCEPT;
typedef struct ElStreak15LifecycleApi {
    uint32_t struct_size,struct_version,api_major,api_minor;
    ElApplyStreak15Lifecycle apply;
} ElStreak15LifecycleApi;
#pragma pack(pop)
EC_STATIC_ASSERT(sizeof(EcStreak15ReadyResult)==136,"Core streak15 preflight");
EC_STATIC_ASSERT(sizeof(ElStreak15LifecycleRequest)==464,"Life streak15 lifecycle request");
EC_STATIC_ASSERT(sizeof(ElStreak15LifecycleResult)==120,"Life streak15 lifecycle result");
