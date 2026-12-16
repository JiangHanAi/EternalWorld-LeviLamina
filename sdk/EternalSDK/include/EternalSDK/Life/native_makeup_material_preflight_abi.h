#pragma once
#include "EternalSDK/Life/native_makeup_original_abi.h"
#define EC_MAKEUP_MATERIAL_PREFLIGHT_SERVICE "commerce.native.makeup-material-preflight.v1"
#define EC_MAKEUP_MATERIAL_PREFLIGHT_VERSION 1u
#define EC_MAKEUP_MATERIAL_PREFLIGHT_MAJOR 1u
#define EC_MAKEUP_MATERIAL_PREFLIGHT_MINOR 0u
#define EC_MAKEUP_MATERIAL_PREFLIGHT_ALL 511u
/* Full canonical v1 pool and Commerce policy readiness only, not a parcel
 * or outcome. Host must probe the real registry and candidate empty slot. */
#pragma pack(push,8)
typedef struct EcMakeupMaterialPreflightResult {
    uint32_t struct_size,struct_version,variants,reserved;
    EcMakeupReservationApproval approval;
} EcMakeupMaterialPreflightResult;
typedef struct EcMakeupMaterialPreflightApi {
    uint32_t struct_size,struct_version,api_major,api_minor;
    EcStatus (EC_CALL *read)(const ElHistoricalMakeupOriginal*,EcMakeupMaterialPreflightResult*) EC_NOEXCEPT;
} EcMakeupMaterialPreflightApi;
#pragma pack(pop)
