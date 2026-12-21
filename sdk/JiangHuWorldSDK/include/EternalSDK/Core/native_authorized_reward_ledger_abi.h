#pragma once
#include "EternalSDK/Core/native_ingress_abi.h"

#define EC_AUTHORIZED_REWARD_LEDGER_SERVICE "core.native.authorized-reward-ledger.v1"
#define EC_AUTHORIZED_REWARD_LEDGER_VERSION 1u
#define EC_AUTHORIZED_REWARD_LEDGER_MAJOR 1u
#define EC_AUTHORIZED_REWARD_LEDGER_MINOR 0u

enum {
    EC_AUTHORIZED_REWARD_COMMISSION=1,
    EC_AUTHORIZED_REWARD_ENCOUNTER=2,
    EC_AUTHORIZED_REWARD_READ=0,
    EC_AUTHORIZED_REWARD_SETTLE=1,
    EC_AUTHORIZED_REWARD_REPLAYED=1
};
/* Isolated authenticated Host only. Host obtains the original immutable
 * preparation and verifies its current isolated save independently. Core
 * compares exact private operator policy and derives the original order.
 * Commission: scope_id is zero, pinned UTC window is required.
 * Encounter: scope_id is original round; both UTC window fields are zero.
 * READ cannot mint. For no exact original, EC_NOT_FOUND requires an active
 * matching private rule; unknown/denied states must never justify retry. */
typedef struct EcAuthorizedRewardRequest {
    uint32_t struct_size,struct_version,purpose,action;
    EcNativePlayerIdentity player;
    uint64_t session_generation;
    EcPlayerId player_id;
    EcId128 world_instance,origin_id,authorization_id,scope_id;
    EcUtf8View definition_key;
    int64_t definition_revision,coin_minor,reputation,scope_start_ms,scope_end_ms;
} EcAuthorizedRewardRequest;
typedef struct EcAuthorizedRewardResult {
    uint32_t struct_size,struct_version,purpose,flags;
    EcPlayerId player_id;
    EcId128 world_instance,origin_id,authorization_id,scope_id,order_id,receipt_id;
    int64_t definition_revision,coin_minor,reputation,scope_start_ms,scope_end_ms;
    uint64_t completed_at_unix_ms;
} EcAuthorizedRewardResult;
typedef EcStatus (EC_CALL *EcAuthorizedRewardApply)(EcNativeBridgeToken,const EcAuthorizedRewardRequest*,
    EcAuthorizedRewardResult*) EC_NOEXCEPT;
typedef struct EcAuthorizedRewardLedgerApi {
    uint32_t struct_size,struct_version,api_major,api_minor;
    EcAuthorizedRewardApply apply;
} EcAuthorizedRewardLedgerApi;
