#pragma once
#include "EternalSDK/Core/native_ingress_abi.h"

#define EC_PAID_TITLE_SERVICE "core.native.paid-title.v1"
#define EC_PAID_TITLE_VERSION 1u
#define EC_PAID_TITLE_MAJOR 1u
#define EC_PAID_TITLE_MINOR 0u

enum {
    EC_PAID_TITLE_READ=0, EC_PAID_TITLE_BUY=1,
    EC_PAID_TITLE_ORIGINAL=1, EC_PAID_TITLE_POSTED=2
};
/* Trusted isolated Host only. No caller amount, arbitrary wallet endpoint,
 * account alias, supplied proof/order or selectable fee policy. */
#pragma pack(push,8)
typedef struct EcPaidTitleRequest {
    uint32_t struct_size,struct_version,action,rank;
    EcNativePlayerIdentity player;
    EcPlayerId player_id;
    EcId128 world_instance;
    uint64_t session_generation;
} EcPaidTitleRequest;
typedef struct EcPaidTitleOriginal {
    uint32_t struct_size,struct_version,flags,rank;
    EcPlayerId player_id;
    EcId128 world_instance,order_id,receipt_id;
    int64_t reputation_required,coin_minor,committed_at_unix_ms;
} EcPaidTitleOriginal;
typedef EcStatus (EC_CALL *EcApplyPaidTitle)(EcNativeBridgeToken,const EcPaidTitleRequest*,
    EcPaidTitleOriginal*) EC_NOEXCEPT;
typedef struct EcPaidTitleApi {
    uint32_t struct_size,struct_version,api_major,api_minor;
    EcApplyPaidTitle apply;
} EcPaidTitleApi;
#pragma pack(pop)
