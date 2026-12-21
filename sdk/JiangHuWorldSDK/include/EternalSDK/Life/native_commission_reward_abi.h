#pragma once
#include "EternalSDK/Core/native_authorized_reward_ledger_abi.h"

#define EL_COMMISSION_REWARD_SERVICE "life.native.commission-reward.v1"
#define EL_COMMISSION_REWARD_VERSION 1u
#define EL_COMMISSION_REWARD_MAJOR 1u
#define EL_COMMISSION_REWARD_MINOR 0u
#define EL_COMMISSION_REWARD_READ 0u
#define EL_COMMISSION_REWARD_PREPARE 1u

/* Only vetted Host paths. The private claim pins one completed real run to
 * exact released Content terms. The Core receipt permits no other payout. */
typedef struct ElCommissionRewardQuery {
    uint32_t struct_size,struct_version,action,reserved;
    EcPlayerId player_id;
    EcId128 world_instance,claim_id;
    EcUtf8View definition_key;
    int64_t definition_revision;
} ElCommissionRewardQuery;
typedef struct ElCommissionRewardPlan {
    uint32_t struct_size,struct_version;
    EcPlayerId player_id;
    EcId128 world_instance,claim_id;
    char definition_key[49];
    uint8_t reserved[7];
    int64_t definition_revision,scope_start_ms,scope_end_ms,target;
    int64_t coin_minor,reputation,xp,prepared_at_unix_ms;
} ElCommissionRewardPlan;
typedef EcStatus (EC_CALL *ElCommissionResolveReward)(const ElCommissionRewardQuery*,
    ElCommissionRewardPlan*) EC_NOEXCEPT;
typedef EcStatus (EC_CALL *ElCommissionLinkCoreOriginal)(const EcAuthorizedRewardResult*) EC_NOEXCEPT;
typedef struct ElCommissionRewardApi {
    uint32_t struct_size,struct_version,api_major,api_minor;
    ElCommissionResolveReward resolve;
    ElCommissionLinkCoreOriginal link_core_original;
} ElCommissionRewardApi;
