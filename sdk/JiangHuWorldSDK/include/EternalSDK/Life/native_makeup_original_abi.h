#pragma once
#include "EternalSDK/Life/native_makeup_reservation_abi.h"

#define EL_MAKEUP_ORIGINAL_SERVICE "life.native.makeup-original.v1"
#define EL_MAKEUP_ORIGINAL_VERSION 1u
#define EL_MAKEUP_ORIGINAL_MAJOR 1u
#define EL_MAKEUP_ORIGINAL_MINOR 0u

/* The immutable Life 022 original, never a payment or a reward plan.
 * ordinary_conflict is current state, not part of the original: it blocks
 * a new charge but must not conceal recovery of an already posted ledger. */
#pragma pack(push,8)
typedef struct ElHistoricalMakeupOriginal {
    uint32_t struct_size,struct_version;
    EcPlayerId player_id;
    EcId128 world_instance,reservation_id;
    int64_t missed_day,reserved_at_unix_ms;
    uint32_t plan_version,ordinary_conflict;
    EcMakeupReservationApproval original_approval;
} ElHistoricalMakeupOriginal;
typedef EcStatus (EC_CALL *ElReadHistoricalMakeupOriginal)(EcPlayerId,EcId128,int64_t,
    ElHistoricalMakeupOriginal*) EC_NOEXCEPT;
typedef struct ElMakeupOriginalApi {
    uint32_t struct_size,struct_version,api_major,api_minor;
    ElReadHistoricalMakeupOriginal read;
} ElMakeupOriginalApi;
#pragma pack(pop)
