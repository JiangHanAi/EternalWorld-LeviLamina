#pragma once
#include "EternalSDK/Core/phase2_abi.h"
#include "EternalSDK/Core/native_commission_xp_permit_abi.h"

#define EL_COMMISSION_XP_SERVICE "life.native.commission-xp.v2"
#define EL_COMMISSION_XP_VERSION 2u
#define EL_COMMISSION_XP_MAJOR 2u
#define EL_COMMISSION_XP_MINOR 0u
/* Trusted isolated Host only; the frozen claim selects the amount. Where
 * coin/reputation is applicable, Host must read/verify the actual Core
 * ledger original first. XP-only claims pass no invented order or receipt. */
#pragma pack(push,8)
typedef struct ElCommissionXpScope {
    uint32_t struct_size,struct_version;
    EcPlayerId player_id;
    EcId128 world_instance,claim_id;
    uint64_t reserved;
} ElCommissionXpScope;
typedef struct ElCommissionXpPlan {
    uint32_t struct_size,struct_version;
    ElCommissionXpScope scope;
    EcId128 core_order,core_receipt;
    int64_t version,coin_minor,reputation,xp,starts_at,ends_at;
    uint32_t period,reserved;
    char definition_key[65]; /* Lowercase published commission key, NUL terminated. */
} ElCommissionXpPlan;
typedef int64_t (EC_CALL *ElCommissionXpLiveApply)(void*,int64_t ends_at,int64_t before,int64_t xp) EC_NOEXCEPT;
typedef EcStatus (EC_CALL *ElCommissionXpPreview)(const ElCommissionXpScope*,ElCommissionXpPlan*) EC_NOEXCEPT;
typedef struct ElCommissionXpStage {
    uint32_t struct_size,struct_version;
    EcId128 attempt_id;
    uint32_t created,verified; /* created=1 only in the call that committed the original stage. */
    uint64_t reserved;
} ElCommissionXpStage;
typedef EcStatus (EC_CALL *ElCommissionXpReserve)(const ElCommissionXpPlan*,int64_t before,
                                                 ElCommissionXpStage*) EC_NOEXCEPT;
typedef EcStatus (EC_CALL *ElCommissionXpIssue)(const ElCommissionXpPlan*,EcId128 attempt,
    const EcCommissionXpPermitResult*,ElCommissionXpLiveApply,void*) EC_NOEXCEPT;
typedef struct ElCommissionXpApi {
    uint32_t struct_size,struct_version,api_major,api_minor;
    ElCommissionXpPreview preview;
    ElCommissionXpReserve stage;
    ElCommissionXpIssue issue;
} ElCommissionXpApi;
#pragma pack(pop)
