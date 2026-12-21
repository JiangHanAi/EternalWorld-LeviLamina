#pragma once
#include "EternalSDK/Core/native_makeup_fee_abi.h"

#define EL_MAKEUP_START_SERVICE "life.native.makeup-start.v1"
#define EL_MAKEUP_START_VERSION 1u
#define EL_MAKEUP_START_MAJOR 1u
#define EL_MAKEUP_START_MINOR 0u
enum {EL_MAKEUP_START_READ=0,EL_MAKEUP_START_STAGE=1,EL_MAKEUP_START_FRESH=1};

/* Trusted isolated Host only. STAGE accepts an exact Core READY result and
 * the caller already checked all other legs. It consumes one launch attempt;
 * no response, restart, READ or replay grants a new launch. Never a receipt. */
#pragma pack(push,8)
typedef struct ElHistoricalMakeupStartRequest {
    uint32_t struct_size,struct_version,action,reserved;
    ElHistoricalMakeupOriginal original;
    EcMakeupFeeResult readiness;
} ElHistoricalMakeupStartRequest;
typedef struct ElHistoricalMakeupStartResult {
    uint32_t struct_size,struct_version,flags,reserved;
    EcPlayerId player_id;
    EcId128 world_instance,reservation_id,start_id;
    int64_t missed_day,charged_day,fee_minor,staged_at_unix_ms;
} ElHistoricalMakeupStartResult;
typedef struct ElMakeupStartApi {
    uint32_t struct_size,struct_version,api_major,api_minor;
    EcStatus (EC_CALL *apply)(const ElHistoricalMakeupStartRequest*,ElHistoricalMakeupStartResult*) EC_NOEXCEPT;
} ElMakeupStartApi;
#pragma pack(pop)
