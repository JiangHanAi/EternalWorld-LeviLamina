#pragma once
#include "EternalSDK/Core/phase2_abi.h"

#define EL_HANDBOOK_ORIGINAL_SERVICE "life.native.handbook-original.v1"
#define EL_HANDBOOK_ORIGINAL_VERSION 1u
#define EL_HANDBOOK_ORIGINAL_MAJOR 1u
#define EL_HANDBOOK_ORIGINAL_MINOR 0u

/* Trusted Host read only. Checks the exact account-bound starter original,
 * not possession, saved NBT, or permission to issue one. Host proves all
 * physical provenance separately. No IDs or data are returned to players. */
#pragma pack(push,8)
typedef struct ElHandbookOriginalQuery {
    uint32_t struct_size,struct_version,edition,reserved;
    EcPlayerId player_id;
    EcId128 starter_claim_id;
} ElHandbookOriginalQuery;
typedef EcStatus (EC_CALL *ElCheckHandbookOriginal)(const ElHandbookOriginalQuery*) EC_NOEXCEPT;
typedef struct ElHandbookOriginalApi {
    uint32_t struct_size,struct_version,api_major,api_minor;
    ElCheckHandbookOriginal check;
} ElHandbookOriginalApi;
#pragma pack(pop)
