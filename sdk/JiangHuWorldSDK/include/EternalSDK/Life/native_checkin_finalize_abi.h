#pragma once
#include "EternalSDK/Life/native_checkin_material_proof_abi.h"

#define EL_CHECKIN_FINALIZE_SERVICE "life.native.checkin-finalize.v1"
#define EL_CHECKIN_FINALIZE_VERSION 1u
#define EL_CHECKIN_FINALIZE_MAJOR 1u
#define EL_CHECKIN_FINALIZE_MINOR 0u

/* Host-only closure: independently re-read the actual Core original and,
 * where required, the exact saved Commerce proof in the same authenticated,
 * isolated use. No rewards, repair, refund or item acquisition in this ABI.
 * A null material proof is accepted only for an explicitly itemless freeze. */
#pragma pack(push,8)
typedef struct ElCheckinFinalizeQuery {
    uint32_t struct_size,struct_version;
    EcPlayerId player_id;
    EcId128 world_instance,claim_id;
    uint64_t reserved;
} ElCheckinFinalizeQuery;

typedef struct ElCheckinFinalizePlan {
    uint32_t struct_size,struct_version;
    EcPlayerId player_id;
    EcId128 world_instance,claim_id,core_receipt;
    int64_t day,core_committed_at,material_id,finalized_at;
    uint32_t item_code,count;
} ElCheckinFinalizePlan;
typedef EcStatus (EC_CALL *ElCheckinFinalizePreview)(const ElCheckinFinalizeQuery*,ElCheckinFinalizePlan*) EC_NOEXCEPT;
typedef EcStatus (EC_CALL *ElCheckinFinalizeCommit)(const ElCheckinFinalizeQuery*,EcId128 proven_core_receipt,
    const EcCheckinMaterialProof*,int64_t* day) EC_NOEXCEPT;
typedef struct ElCheckinFinalizeApi {
    uint32_t struct_size,struct_version,api_major,api_minor;
    ElCheckinFinalizePreview preview;
    ElCheckinFinalizeCommit commit;
} ElCheckinFinalizeApi;
#pragma pack(pop)
