#pragma once

#include "EternalSDK/Core/native_makeup_wallet_abi.h"
#include "EternalSDK/Life/native_makeup_xp_abi.h"
#include "EternalSDK/Life/native_makeup_material_abi.h"

#define EL_MAKEUP_CLOSE_SERVICE "life.native.makeup-close.v1"
#define EL_MAKEUP_CLOSE_VERSION 1u
#define EL_MAKEUP_CLOSE_MAJOR 1u
#define EL_MAKEUP_CLOSE_MINOR 0u
enum { EL_MAKEUP_CLOSE_READ=0, EL_MAKEUP_CLOSE_APPLY=1 };

/* Available only to the trusted isolated Host. The Host rereads every proof
 * service in the same authenticated callback, not from text or form data. */
#pragma pack(push,8)
typedef struct ElHistoricalMakeupCloseRequest {
    uint32_t struct_size,struct_version,action,reserved;
    ElHistoricalMakeupDrawResult draw;
    EcMakeupWalletResult wallet;
    ElHistoricalMakeupXpResult xp;
    EcMakeupMaterialProof material;
} ElHistoricalMakeupCloseRequest;
typedef struct ElHistoricalMakeupCloseResult {
    uint32_t struct_size,struct_version,found,created;
    EcId128 reservation_id;
    int64_t missed_day,closed_at_unix_ms;
} ElHistoricalMakeupCloseResult;
typedef struct ElMakeupCloseApi {
    uint32_t struct_size,struct_version,api_major,api_minor;
    EcStatus (EC_CALL *apply)(const ElHistoricalMakeupCloseRequest*,ElHistoricalMakeupCloseResult*) EC_NOEXCEPT;
} ElMakeupCloseApi;
#pragma pack(pop)
