#pragma once
#include "EternalSDK/Core/native_ingress_abi.h"

#define EL_STREAK15_ORIGINAL_SERVICE "life.native.streak15-original.v1"
#define EC_STREAK15_WALLET_SERVICE "core.native.streak15-wallet.v1"
#define EC_STREAK15_VERSION 1u
#define EC_STREAK15_MAJOR 1u
#define EC_STREAK15_MINOR 0u
#define EC_STREAK15_TIER 15u
#define EC_STREAK15_STANDARD_COIN INT64_C(60000)
#define EC_STREAK15_REPUTATION INT64_C(50)
#define EC_STREAK15_XP INT64_C(500)

enum {
    EL_STREAK15_ORDINARY=1,
    EL_STREAK15_MAKEUP=2,
    EC_STREAK15_READ=0,
    EC_STREAK15_SETTLE=1,
    EC_STREAK15_POSTED=1,
    EC_STREAK15_ORIGINAL=2
};
/* Internal Host only. This Life proof is exactly the verified original
 * for one 15-day, no-material milestone, never an asset mutation request. */
#pragma pack(push,8)
typedef struct ElStreak15Query {
    uint32_t struct_size,struct_version;
    EcPlayerId player_id;
    EcId128 world_instance;
    int64_t calendar_month;
} ElStreak15Query;
typedef struct ElStreak15Original {
    uint32_t struct_size,struct_version,origin_kind,tier;
    EcPlayerId player_id;
    EcId128 world_instance,origin_id;
    int64_t calendar_month,trigger_day,earned_at_unix_ms,coin_minor,reputation,xp;
} ElStreak15Original;
typedef EcStatus (EC_CALL *ElReadStreak15)(const ElStreak15Query*,ElStreak15Original*) EC_NOEXCEPT;
typedef struct ElStreak15OriginalApi {
    uint32_t struct_size,struct_version,api_major,api_minor;
    ElReadStreak15 read;
} ElStreak15OriginalApi;

/* Never authorizes items, a native XP write or whole-milestone settlement. */
typedef struct EcStreak15WalletRequest {
    uint32_t struct_size,struct_version,action,reserved;
    EcNativePlayerIdentity player;
    uint64_t session_generation;
    ElStreak15Original original;
} EcStreak15WalletRequest;
typedef struct EcStreak15WalletResult {
    uint32_t struct_size,struct_version,flags,reserved;
    ElStreak15Original original;
    EcId128 order_id,receipt_id;
    int64_t committed_at_unix_ms,coin_after,reputation_after;
} EcStreak15WalletResult;
typedef EcStatus (EC_CALL *EcApplyStreak15Wallet)(EcNativeBridgeToken,const EcStreak15WalletRequest*,
                                                  EcStreak15WalletResult*) EC_NOEXCEPT;
typedef struct EcStreak15WalletApi {
    uint32_t struct_size,struct_version,api_major,api_minor;
    EcApplyStreak15Wallet apply;
} EcStreak15WalletApi;
#pragma pack(pop)
EC_STATIC_ASSERT(sizeof(ElStreak15Query)==48,"Life streak15 query");
EC_STATIC_ASSERT(sizeof(ElStreak15Original)==112,"Life streak15 original");
EC_STATIC_ASSERT(sizeof(ElStreak15OriginalApi)==24,"Life streak15 original interface");
EC_STATIC_ASSERT(sizeof(EcStreak15WalletResult)==184,"Core streak15 wallet result");
EC_STATIC_ASSERT(sizeof(EcStreak15WalletApi)==24,"Core streak15 wallet interface");
