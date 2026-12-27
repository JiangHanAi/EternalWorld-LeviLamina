#pragma once
#include "EternalSDK/Core/commerce_inventory_abi.h"

/* Host-only, synchronous and isolated. Never accept IDs, counts or NBT from a player.
 * 1 = bread x8, 2 = torches x16, 3 = wooden sword, 4 = leather boots.
 * There is no coin or protected handbook operation in this API. */
#define EL_STARTER_ITEMS_SERVICE "life.native.starter-items"
#define EC_STARTER_ITEMS_SERVICE "commerce.native.starter-items"
#define EL_STARTER_ITEMS_VERSION 1u
#define EL_STARTER_ITEMS_MAJOR 1u
#define EL_STARTER_ITEMS_MINOR 0u

typedef struct ElStarterItemRequest {
    uint32_t struct_size, struct_version;
    EcId128 world_instance;
    EcPlayerId player_id;
    EcId128 claim_id;
    uint32_t line, plan_version;
    int64_t delivery_id; /* 0 = resolve; otherwise ONLY this original may be used */
    int64_t expected_attempt;
} ElStarterItemRequest;
typedef EcStatus (EC_CALL *ElStarterItemLookup)(const ElStarterItemRequest*,int64_t* original_id) EC_NOEXCEPT;
typedef EcStatus (EC_CALL *EcStarterItemPickup)(const ElStarterItemRequest*,EcCommercePrepareClaim,
                                              EcCommerceApplyStack,void*) EC_NOEXCEPT;
typedef struct ElStarterItemsApi {
    uint32_t struct_size, struct_version, api_major, api_minor;
    ElStarterItemLookup bind;
} ElStarterItemsApi;
typedef struct EcStarterItemsApi {
    uint32_t struct_size, struct_version, api_major, api_minor;
    ElStarterItemLookup reserve;
    EcStarterItemPickup pickup;
} EcStarterItemsApi;

// Independent Host-only validation service. Pre-stage every still-unattempted
// original parcel and exact empty-slot hash in one durable SQLite transaction.
// A live apply (including a partial one) never proves the saved result.
#define EC_STARTER_BATCH_SERVICE "commerce.native.starter-batch.v1"
#define EC_STARTER_BATCH_VERSION 1u
#define EC_STARTER_BATCH_MAJOR 1u
#define EC_STARTER_BATCH_MINOR 0u
#define EC_STARTER_BATCH_ALL 15u
typedef struct EcStarterBatchRequest {
    uint32_t struct_size,struct_version;
    ElStarterItemRequest lines[4]; // exact original IDs, ordered 1..4, attempt=0
} EcStarterBatchRequest;
typedef struct EcStarterBatchResult {
    uint32_t struct_size,struct_version;
    uint32_t saved_mask,unknown_mask,ready_mask,reviewed_missing_mask;
} EcStarterBatchResult;
typedef uint32_t (EC_CALL *EcStarterBatchPrepare)(void*,uint32_t ready_mask,EcCommerceClaimPlan* four_plans) EC_NOEXCEPT;
typedef uint32_t (EC_CALL *EcStarterBatchApply)(void*,uint32_t staged_mask) EC_NOEXCEPT;
typedef EcStatus (EC_CALL *EcStarterBatchExecute)(const EcStarterBatchRequest*,EcStarterBatchPrepare,
    EcStarterBatchApply,void*,EcStarterBatchResult*) EC_NOEXCEPT;
typedef struct EcStarterBatchApi {
    uint32_t struct_size,struct_version,api_major,api_minor;
    EcStarterBatchExecute execute;
} EcStarterBatchApi;
