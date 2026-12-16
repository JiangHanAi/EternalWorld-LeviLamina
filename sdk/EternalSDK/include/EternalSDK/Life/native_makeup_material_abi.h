#pragma once
#include "EternalSDK/Life/native_makeup_draw_abi.h"
#include "EternalSDK/Core/commerce_inventory_abi.h"

#define EC_MAKEUP_MATERIAL_SERVICE "commerce.native.makeup-material.v1"
#define EL_MAKEUP_MATERIAL_LINK_SERVICE "life.native.makeup-material-link.v1"
#define EC_MAKEUP_MATERIAL_VERSION 1u
#define EC_MAKEUP_MATERIAL_MAJOR 1u
#define EC_MAKEUP_MATERIAL_MINOR 0u

enum {
    EL_MAKEUP_MATERIAL_LOOKUP=0,
    EL_MAKEUP_MATERIAL_BIND=1,
    EL_MAKEUP_MATERIAL_ADMIT=2,
    EL_MAKEUP_MATERIAL_FRESH_ADMISSION=1,
    EC_MAKEUP_MATERIAL_EMPTY=1,
    EC_MAKEUP_MATERIAL_SAVED=2
};
/* Trusted isolated Host only. All original fields must be read from Core and
 * Life in the same authenticated live session. Only the newly created Life
 * admission may be consumed by the inventory callback; looking it up is read
 * only. ID=0 is canonical only for an as-yet-unbound or signed no-item draw. */
#pragma pack(push,8)
typedef struct EcMakeupMaterialRoute {
    uint32_t struct_size,struct_version,mode,reserved;
    EcMakeupFeeResult original_fee;
    ElHistoricalMakeupDrawResult original_draw;
    int64_t original_id,expected_attempt,admitted_at_ms;
    EcId128 admission_id;
} EcMakeupMaterialRoute;
typedef struct ElMakeupMaterialLink {
    uint32_t struct_size,struct_version,flags,reserved;
    int64_t original_id,admitted_at_ms;
    EcId128 admission_id;
} ElMakeupMaterialLink;
typedef struct EcMakeupMaterialProof {
    uint32_t struct_size,struct_version,flags,slot;
    int64_t original_id,attempt,reviewed_at_ms;
    EcId128 admission_id;
    char before_hash[64],after_hash[64],proof_digest[64];
} EcMakeupMaterialProof;
typedef struct ElMakeupMaterialLinkApi {
    uint32_t struct_size,struct_version,api_major,api_minor;
    EcStatus (EC_CALL *apply)(const EcMakeupMaterialRoute*,ElMakeupMaterialLink*) EC_NOEXCEPT;
} ElMakeupMaterialLinkApi;
typedef struct EcMakeupMaterialApi {
    uint32_t struct_size,struct_version,api_major,api_minor;
    EcStatus (EC_CALL *reserve)(const EcMakeupMaterialRoute*,int64_t*) EC_NOEXCEPT;
    EcStatus (EC_CALL *pickup)(const EcMakeupMaterialRoute*,EcCommercePrepareClaim,EcCommerceApplyStack,void*) EC_NOEXCEPT;
    EcStatus (EC_CALL *read_saved)(const EcMakeupMaterialRoute*,EcMakeupMaterialProof*) EC_NOEXCEPT;
} EcMakeupMaterialApi;
#pragma pack(pop)
