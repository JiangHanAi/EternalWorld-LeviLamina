#pragma once

#include "EternalSDK/Core/native_makeup_xp_permit_abi.h"

#define EL_MAKEUP_XP_SERVICE "life.native.makeup-xp.v1"
#define EL_MAKEUP_XP_VERSION 1u
#define EL_MAKEUP_XP_MAJOR 1u
#define EL_MAKEUP_XP_MINOR 0u

enum {EL_MAKEUP_XP_READ=0,EL_MAKEUP_XP_STAGE=1};
/* Trusted Host goes through existing Core-authenticated live player and exact
 * save scope. Before/after are actual vanilla total XP, not level numbers.
 * Replays return only the old status; an absent proof is not evidence that a
 * prior native call did not happen. */
#pragma pack(push,8)
typedef struct ElHistoricalMakeupXpRequest {
    uint32_t struct_size,struct_version,action,reserved;
    ElHistoricalMakeupDrawResult draw;
    int64_t before_xp;
} ElHistoricalMakeupXpRequest;
typedef struct ElHistoricalMakeupXpResult {
    uint32_t struct_size,struct_version,created,verified;
    EcId128 attempt_id;
    int64_t before_xp,xp,staged_at_unix_ms,exact_live_at_unix_ms,reviewed_at_unix_ms;
} ElHistoricalMakeupXpResult;
typedef EcStatus (EC_CALL *ElLookupHistoricalMakeupXp)(const ElHistoricalMakeupXpRequest*,
    ElHistoricalMakeupXpResult*) EC_NOEXCEPT;
typedef int64_t (EC_CALL *ElHistoricalMakeupXpApply)(void*,int64_t before_xp,int64_t xp) EC_NOEXCEPT;
typedef EcStatus (EC_CALL *ElIssueHistoricalMakeupXp)(const ElHistoricalMakeupDrawResult*,
    const EcMakeupXpPermitResult*,ElHistoricalMakeupXpApply,void*) EC_NOEXCEPT;
typedef struct ElMakeupXpApi {
    uint32_t struct_size,struct_version,api_major,api_minor;
    ElLookupHistoricalMakeupXp lookup;
    ElIssueHistoricalMakeupXp issue;
} ElMakeupXpApi;
#pragma pack(pop)
