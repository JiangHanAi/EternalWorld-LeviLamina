#pragma once
#include "EternalSDK/Core/native_makeup_fee_abi.h"

#define EL_MAKEUP_DRAW_SERVICE "life.native.makeup-draw.v1"
#define EL_MAKEUP_DRAW_VERSION 1u
#define EL_MAKEUP_DRAW_MAJOR 1u
#define EL_MAKEUP_DRAW_MINOR 0u

enum {
    EL_MAKEUP_DRAW_READ=0,
    EL_MAKEUP_DRAW_FREEZE=1,
    EL_MAKEUP_DRAW_CREATED=1
};

/* Private Host use only. Both actions require an exact Core ORIGINAL result,
 * read in this authenticated session. READ never writes; FREEZE records just
 * the historical reward source and is not evidence of reward delivery. An
 * empty item_key has item_count=0. Otherwise item_key is the exact v1 pool key,
 * including the original potion variants, never a client or generic item ID. */
#pragma pack(push,8)
typedef struct ElHistoricalMakeupDrawRequest {
    uint32_t struct_size,struct_version,action,reserved;
    EcMakeupFeeResult fee;
} ElHistoricalMakeupDrawRequest;
typedef struct ElHistoricalMakeupDrawResult {
    uint32_t struct_size,struct_version,flags,plan_version;
    EcPlayerId player_id;
    EcId128 world_instance,reservation_id,fee_order_id,fee_receipt_id;
    int64_t missed_day,charged_day,fee_committed_at_unix_ms,frozen_at_unix_ms;
    int64_t base_coin_minor,xp,reputation,extra_coin_minor;
    uint32_t item_count,reserved;
    char item_key[32];
} ElHistoricalMakeupDrawResult;
typedef EcStatus (EC_CALL *ElApplyHistoricalMakeupDraw)(const ElHistoricalMakeupDrawRequest*,
    ElHistoricalMakeupDrawResult*) EC_NOEXCEPT;
typedef struct ElMakeupDrawApi {
    uint32_t struct_size,struct_version,api_major,api_minor;
    ElApplyHistoricalMakeupDraw apply;
} ElMakeupDrawApi;
#pragma pack(pop)
