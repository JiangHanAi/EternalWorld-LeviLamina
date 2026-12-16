#pragma once
#include "EternalSDK/Core/commerce_inventory_abi.h"

#define EC_ENCOUNTER_ITEMS_SERVICE "commerce.native.encounter-items.v1"
#define EC_ENCOUNTER_ITEMS_VERSION 1u
#define EC_ENCOUNTER_ITEMS_MAJOR 1u
#define EC_ENCOUNTER_ITEMS_MINOR 0u
#define EC_ENCOUNTER_ITEM_REQUIRES_WALLET 1u

/* Host-only isolated adapter. Host revalidates the real claimant's current
 * approved round, private save, wallet result (if any) and original parcel.
 * Reserve is inert and requires a zero core_receipt. For mixed rewards only
 * pickup or read_saved accepts the exact nonzero original Core receipt. */
#pragma pack(push,8)
typedef struct EcEncounterItemsRoute {
    uint32_t struct_size,struct_version;
    EcPlayerId player_id;
    EcId128 world_instance,round_id,plan_id,preparation_id,approval_id,core_receipt;
    int64_t template_revision,original_id,expected_attempt;
    uint32_t count,flags;
    char template_key[65],item_key[65]; /* canonical NUL-terminated, zero-filled tail */
} EcEncounterItemsRoute;

typedef struct EcEncounterItemProof {
    uint32_t struct_size,struct_version;
    EcEncounterItemsRoute route;
    uint64_t reviewed_at_unix_ms;
    uint32_t slot,reserved;
    char before_hash[64],after_hash[64],proof_digest[64];
} EcEncounterItemProof;
typedef EcStatus (EC_CALL *EcEncounterItemsReserve)(const EcEncounterItemsRoute*,int64_t*) EC_NOEXCEPT;
typedef EcStatus (EC_CALL *EcEncounterItemsPickup)(const EcEncounterItemsRoute*,EcCommercePrepareClaim,
    EcCommerceApplyStack,void*) EC_NOEXCEPT;
typedef EcStatus (EC_CALL *EcEncounterItemsReadSaved)(const EcEncounterItemsRoute*,EcEncounterItemProof*) EC_NOEXCEPT;
typedef struct EcEncounterItemsApi {
    uint32_t struct_size,struct_version,api_major,api_minor;
    EcEncounterItemsReserve reserve;
    EcEncounterItemsPickup pickup;
    EcEncounterItemsReadSaved read_saved;
} EcEncounterItemsApi;
#pragma pack(pop)
