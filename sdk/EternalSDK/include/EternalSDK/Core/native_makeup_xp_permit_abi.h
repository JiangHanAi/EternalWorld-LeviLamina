#pragma once

#include "EternalSDK/Life/native_makeup_draw_abi.h"

#define EC_MAKEUP_XP_PERMIT_SERVICE "core.native.makeup-xp-permit.v1"
#define EC_MAKEUP_XP_PERMIT_VERSION 1u
#define EC_MAKEUP_XP_PERMIT_MAJOR 1u
#define EC_MAKEUP_XP_PERMIT_MINOR 0u

enum {
    EC_MAKEUP_XP_PERMIT_READ=0,
    EC_MAKEUP_XP_PERMIT_ADMIT=1,
    EC_MAKEUP_XP_PERMIT_FRESH=1,
    EC_MAKEUP_XP_PERMIT_ORIGINAL=2
};

/* Authenticated isolated Host only. One actor, one paid historical day, one
 * immutable attempt. READ and replayed ADMIT never authorize a native call.
 * No extra fee, wallet movement, or XP mutation is performed by Core itself. */
#pragma pack(push,8)
typedef struct EcMakeupXpPermitRequest {
    uint32_t struct_size,struct_version,action,reserved;
    EcNativePlayerIdentity player;
    uint64_t session_generation;
    ElHistoricalMakeupOriginal original;
    ElHistoricalMakeupDrawResult draw;
    EcId128 attempt_id;
    int64_t before_xp,staged_at_unix_ms;
} EcMakeupXpPermitRequest;
typedef struct EcMakeupXpPermitResult {
    uint32_t struct_size,struct_version,flags,reserved;
    EcPlayerId player_id;
    EcId128 world_instance,reservation_id,fee_receipt_id,attempt_id,permit_id;
    int64_t missed_day,before_xp,xp,staged_at_unix_ms,issued_at_unix_ms,expires_at_unix_ms;
} EcMakeupXpPermitResult;
typedef EcStatus (EC_CALL *EcApplyMakeupXpPermit)(EcNativeBridgeToken,const EcMakeupXpPermitRequest*,
    EcMakeupXpPermitResult*) EC_NOEXCEPT;
typedef struct EcMakeupXpPermitApi {
    uint32_t struct_size,struct_version,api_major,api_minor;
    EcApplyMakeupXpPermit apply;
} EcMakeupXpPermitApi;
#pragma pack(pop)
