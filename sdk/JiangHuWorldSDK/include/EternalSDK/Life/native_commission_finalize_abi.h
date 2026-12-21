#pragma once
#include "EternalSDK/Life/native_commission_reward_abi.h"

#define EL_COMMISSION_FINALIZE_SERVICE "life.native.commission-finalize.v1"
#define EL_COMMISSION_FINALIZE_VERSION 1u
#define EL_COMMISSION_FINALIZE_MAJOR 1u
#define EL_COMMISSION_FINALIZE_MINOR 0u

/* The trusted Host may close an existing, authenticated original only. It
 * freshly reads the actual Core wallet receipt when a wallet leg exists;
 * no zero wallet receipt is accepted for an XP-only claim. Life checks the
 * independently saved XP review internally. No asset is issued by closing. */
typedef struct ElCommissionFinalizeQuery {
    uint32_t struct_size,struct_version;
    EcPlayerId player_id;
    EcId128 world_instance,claim_id;
} ElCommissionFinalizeQuery;
typedef struct ElCommissionFinalization {
    uint32_t struct_size,struct_version;
    EcPlayerId player_id;
    EcId128 world_instance,claim_id,close_id;
    int64_t completed_at_unix_ms,coin_minor,reputation,xp;
} ElCommissionFinalization;
typedef EcStatus (EC_CALL *ElCommissionFinalize)(const ElCommissionFinalizeQuery*,const EcAuthorizedRewardResult*,
    ElCommissionFinalization*) EC_NOEXCEPT;
typedef struct ElCommissionFinalizeApi {
    uint32_t struct_size,struct_version,api_major,api_minor;
    ElCommissionFinalize finalize;
} ElCommissionFinalizeApi;
