#pragma once
#include "EternalSDK/Core/native_ingress_abi.h"
#include "EternalSDK/Life/native_makeup_original_abi.h"

#define EC_MAKEUP_FEE_SERVICE "core.native.makeup-fee.v1"
#define EC_MAKEUP_FEE_VERSION 1u
#define EC_MAKEUP_FEE_MAJOR 1u
#define EC_MAKEUP_FEE_MINOR 0u
#define EC_MAKEUP_FEE_MINOR_UNITS INT64_C(15000)

enum {
    EC_MAKEUP_FEE_READ=0,
    EC_MAKEUP_FEE_DEBIT=1,
    EC_MAKEUP_FEE_POSTED=1,
    EC_MAKEUP_FEE_ORIGINAL=2
};
/* Trusted isolated Host only. Life 022 supplies the exact immutable original.
 * Only DEBIT needs a fresh Commerce same-review approval for this service day.
 * READ must send an all-zero current_approval and never moves assets. A success
 * is one real fixed coin debit, not authority to award/re-draw any reward. */
#pragma pack(push,8)
typedef struct EcMakeupFeeRequest {
    uint32_t struct_size,struct_version,action,reserved;
    EcNativePlayerIdentity player;
    uint64_t session_generation;
    int64_t commerce_verified_at_unix_ms;
    ElHistoricalMakeupOriginal original;
    EcMakeupReservationApproval current_approval;
} EcMakeupFeeRequest;
typedef struct EcMakeupFeeResult {
    uint32_t struct_size,struct_version,flags,reserved;
    EcPlayerId player_id;
    EcId128 world_instance,reservation_id,order_id,receipt_id;
    int64_t missed_day,charged_day,fee_minor,coin_after,committed_at_unix_ms;
} EcMakeupFeeResult;
typedef EcStatus (EC_CALL *EcApplyMakeupFee)(EcNativeBridgeToken,const EcMakeupFeeRequest*,
    EcMakeupFeeResult*) EC_NOEXCEPT;
typedef struct EcMakeupFeeApi {
    uint32_t struct_size,struct_version,api_major,api_minor;
    EcApplyMakeupFee apply;
} EcMakeupFeeApi;
#pragma pack(pop)
