#pragma once
#include "EternalSDK/Core/commerce_inventory_abi.h"

#define EL_CHECKIN_MATERIAL_SERVICE "life.native.checkin-material.v1"
#define EC_CHECKIN_MATERIAL_SERVICE "commerce.native.checkin-material.v1"
#define EL_CHECKIN_MATERIAL_VERSION 1u
#define EL_CHECKIN_MATERIAL_MAJOR 1u
#define EL_CHECKIN_MATERIAL_MINOR 0u
/* Two trusted Host-only same-save services. Life selects the exact frozen v1
 * standard material; Host has independently read the authoritative Core
 * ledger original. Item codes 1–7 keep their original semantics. Codes 8
 * (standard healing) and 9 (standard night vision) each represent one
 * drinkable vanilla stack with a distinct pinned engine auxiliary value.
 * The client supplies neither an item nor a raw stack, aux, or command. */
typedef struct ElCheckinMaterial {
    uint32_t struct_size,struct_version;
    EcPlayerId player_id;
    EcId128 world_instance,claim_id,core_receipt;
    int64_t day,original_id,expected_attempt;
    uint32_t item_code,count;
} ElCheckinMaterial;
/* With original_id=0 resolve exact scope. Positive original_id binds or
 * verifies the original and must match the same persisted Life freeze. */
typedef EcStatus (EC_CALL *ElCheckinMaterialBind)(ElCheckinMaterial*) EC_NOEXCEPT;
typedef EcStatus (EC_CALL *EcCheckinMaterialReserve)(const ElCheckinMaterial*,int64_t*) EC_NOEXCEPT;
typedef EcStatus (EC_CALL *EcCheckinMaterialPickup)(const ElCheckinMaterial*,EcCommercePrepareClaim,
    EcCommerceApplyStack,void*) EC_NOEXCEPT;
typedef struct ElCheckinMaterialApi {
    uint32_t struct_size,struct_version,api_major,api_minor;
    ElCheckinMaterialBind bind;
} ElCheckinMaterialApi;
typedef struct EcCheckinMaterialApi {
    uint32_t struct_size,struct_version,api_major,api_minor;
    EcCheckinMaterialReserve reserve;
    EcCheckinMaterialPickup pickup;
} EcCheckinMaterialApi;
