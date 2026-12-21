#pragma once
#include "EternalSDK/Core/phase2_abi.h"

#define EC_COMMERCE_INVENTORY_SERVICE "commerce.native.inventory"
#define EC_COMMERCE_INVENTORY_MAJOR 1u
#define EC_COMMERCE_INVENTORY_MINOR 3u
#define EC_COMMERCE_INVENTORY_BASE_MINOR 1u
#define EC_COMMERCE_INVENTORY_MAX_NBT 1048576u
#define EC_COMMERCE_INVENTORY_UNCHANGED 0u
#define EC_COMMERCE_INVENTORY_APPLIED 1u
#define EC_COMMERCE_INVENTORY_UNKNOWN 2u

/* APPLIED means a ready preflight (apply=0) or an observed live mutation
 * (apply=1). It does not prove the player save reached durable storage.
 * UNCHANGED guarantees this callback did not mutate inventory. All other
 * outcomes require review. EC_PENDING leaves a durable intent and MUST NOT
 * be treated as a completed deposit/claim or as authorization to re-apply.
 * Pending intake may provide a reference in the output buffer, not a receipt.
 *
 * Trusted Host only. Caller identity must come from a live authenticated game
 * connection accepted by Core. The game callback and its views are borrowed
 * only for this call; the module records durable intent before invoking it. */
typedef uint32_t (EC_CALL *EcCommerceApplyStack)(
    void*, uint32_t apply, EcUtf8View item, EcUtf8View nbt) EC_NOEXCEPT;
typedef EcStatus (EC_CALL *EcCommerceTakeStack)(
    EcPlayerId, EcRequestId, uint32_t slot, uint32_t stack_count, EcUtf8View item, EcUtf8View nbt,
    EcUtf8View display, EcCommerceApplyStack, void*, EcUtf8Buffer*) EC_NOEXCEPT;
typedef EcStatus (EC_CALL *EcCommerceClaimStack)(
    EcPlayerId, uint64_t delivery_id, EcCommerceApplyStack, void*) EC_NOEXCEPT;

/* The confirmed form may only act on the exact pending attempt it observed.
 * This uses the same custody checks and engine callback as claim, not a second
 * delivery path. A changed attempt never triggers another engine mutation. */
typedef EcStatus (EC_CALL *EcCommerceClaimIfAttempt)(
    EcPlayerId, uint64_t delivery_id, uint64_t expected_attempt, EcCommerceApplyStack, void*) EC_NOEXCEPT;

/* Validation-only slot corroboration, not an engine save result. The Host
 * pins the empty slot and canonical expected after-stack in a borrowed plan.
 * Its mutation callback must recheck that exact plan and never pick another slot.
 * UINT64_MAX means no UI-specified attempt; Commerce still compares preflight's current attempt. */
typedef struct EcCommerceClaimPlan {
    uint32_t struct_size,slot;
    EcUtf8View expected_after; /* Canonical bds-le1 stack bytes, borrowed during synchronous call. */
    uint64_t reserved;
} EcCommerceClaimPlan;
typedef uint32_t (EC_CALL *EcCommercePrepareClaim)(void*, EcUtf8View item, EcUtf8View nbt,
                                                  EcCommerceClaimPlan*) EC_NOEXCEPT;
typedef EcStatus (EC_CALL *EcCommerceClaimWithPlan)(
    EcPlayerId, uint64_t delivery_id, uint64_t expected_attempt_or_max, EcCommercePrepareClaim,
    EcCommerceApplyStack, void*) EC_NOEXCEPT;

typedef struct EcCommerceInventoryApi {
    uint32_t struct_size;
    uint32_t api_major;
    uint32_t api_minor;
    uint32_t reserved;
    EcCommerceTakeStack take;
    EcCommerceClaimStack claim;
    EcCommerceClaimIfAttempt claim_if_attempt;
    EcCommerceClaimWithPlan claim_with_plan;
} EcCommerceInventoryApi;
#define EC_COMMERCE_INVENTORY_V1_1_SIZE offsetof(EcCommerceInventoryApi,claim_if_attempt)
#define EC_COMMERCE_INVENTORY_V1_2_SIZE offsetof(EcCommerceInventoryApi,claim_with_plan)
EC_STATIC_ASSERT(EC_COMMERCE_INVENTORY_V1_1_SIZE==32, "Commerce inventory v1.1 prefix preserved");
EC_STATIC_ASSERT(EC_COMMERCE_INVENTORY_V1_2_SIZE==40, "Commerce inventory v1.2 prefix preserved");
EC_STATIC_ASSERT(sizeof(EcCommerceClaimPlan)==32, "Commerce native claim plan layout");
