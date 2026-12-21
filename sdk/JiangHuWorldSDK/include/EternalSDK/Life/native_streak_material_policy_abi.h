#pragma once
#include "EternalSDK/Core/phase2_abi.h"

#define EL_STREAK_MATERIAL_ORIGINAL_SERVICE "life.native.streak-material-original.v1"
#define EC_STREAK_MATERIAL_POLICY_SERVICE "commerce.native.streak-material-policy.v1"
#define EC_STREAK_MATERIAL_POLICY_VERSION 1u
#define EC_STREAK_MATERIAL_POLICY_MAJOR 1u
#define EC_STREAK_MATERIAL_POLICY_MINOR 0u
#define EC_STREAK_MATERIAL_MAX_STACKS 4u
#define EC_STREAK_MATERIAL_MAX_PAGES 8u
#define EC_STREAK_MATERIAL_PAGE_BYTES 240u

enum {
    EL_STREAK_MATERIAL_ORDINARY=1,EL_STREAK_MATERIAL_MAKEUP=2,
    EC_STREAK_MATERIAL_BASIC_SUPPLY=1,EC_STREAK_MATERIAL_BETTER_SUPPLY=2,
    EC_STREAK_MATERIAL_MONTHLY_COLLECTIBLE=3
};

/* Trusted Host read-only types. An original is an actual persisted Life
 * entitlement with checked source closures, never permission to mint a parcel.
 * The Commerce result is current policy, not a frozen delivery or payout. */
#pragma pack(push,8)
typedef struct ElStreakMaterialQuery {
    uint32_t struct_size,struct_version,tier,reserved;
    EcPlayerId player_id;
    EcId128 world_instance;
    int64_t calendar_month;
} ElStreakMaterialQuery;
typedef struct ElStreakMaterialOriginal {
    uint32_t struct_size,struct_version,tier,origin_kind;
    EcPlayerId player_id;
    EcId128 world_instance,origin_id;
    int64_t calendar_month,trigger_day,earned_at_unix_ms;
    uint32_t parcel_kind,reserved;
} ElStreakMaterialOriginal;
typedef struct ElStreakMaterialOriginalApi {
    uint32_t struct_size,struct_version,api_major,api_minor;
    EcStatus (EC_CALL *read)(const ElStreakMaterialQuery*,ElStreakMaterialOriginal*) EC_NOEXCEPT;
} ElStreakMaterialOriginalApi;

/* Only the exact v1 finite vanilla plain-stack allowlist is used for 3/7.
 * The 30-day title/author/pages describe a literal collectible, not raw NBT.
 * UTF-8 fields are NUL-terminated and zero-padded. Hashes use raw 64 ASCII
 * lowercase hex bytes. expected_digest pins original_policy_digest; all-NUL selects current. */
typedef struct EcStreakMaterialStack {
    uint32_t quantity,reserved;
    char item[32];
} EcStreakMaterialStack;
typedef struct EcStreakMaterialPolicyQuery {
    uint32_t struct_size,struct_version;
    ElStreakMaterialOriginal original;
    char expected_digest[64];
} EcStreakMaterialPolicyQuery;
typedef struct EcStreakMaterialPolicyProof {
    uint32_t struct_size,struct_version,stack_count,page_count;
    ElStreakMaterialOriginal original;
    int64_t revision,approved_at_unix_ms;
    EcStreakMaterialStack stacks[EC_STREAK_MATERIAL_MAX_STACKS];
    char collectible_item[32],collectible_title[32],collectible_author[65];
    char pages[EC_STREAK_MATERIAL_MAX_PAGES][EC_STREAK_MATERIAL_PAGE_BYTES+1];
    char policy_digest[64],assessment_digest[64],original_policy_digest[64];
} EcStreakMaterialPolicyProof;
typedef struct EcStreakMaterialPolicyApi {
    uint32_t struct_size,struct_version,api_major,api_minor;
    EcStatus (EC_CALL *read)(const EcStreakMaterialPolicyQuery*,EcStreakMaterialPolicyProof*) EC_NOEXCEPT;
} EcStreakMaterialPolicyApi;
#pragma pack(pop)
