#pragma once
#include "EternalSDK/Life/native_streak_material_policy_abi.h"

#define EL_STREAK_PACKAGE_SERVICE "life.native.streak-package.v1"
#define EC_STREAK_PACKAGE_SERVICE "commerce.native.streak-package.v1"
#define EC_STREAK_PACKAGE_VERSION 1u
#define EC_STREAK_PACKAGE_MAJOR 1u
#define EC_STREAK_PACKAGE_MINOR 0u

/* Trust boundary: these are bound-thread Host-only services. A fresh durable
 * stage from BOTH providers, in the same invocation, is necessary to write.
 * An existing stage is never a permit to retry. */
#pragma pack(push,8)
typedef struct EcStreakPackageLine {
    uint32_t slot,reserved;
    EcUtf8View expected_saved_stack;
} EcStreakPackageLine;
typedef struct EcStreakPackageRequest {
    uint32_t struct_size,struct_version;
    ElStreakMaterialOriginal original;
    EcRequestId order_id;
    char original_policy_digest[64];
} EcStreakPackageRequest;
typedef struct EcStreakPackageResult {
    uint32_t struct_size,struct_version,stack_count,saved_count;
    EcRequestId order_id;
    int64_t prepared_at_unix_ms;
    int64_t delivery_ids[EC_STREAK_MATERIAL_MAX_STACKS];
    char original_policy_digest[64],saved_proof_digest[64];
} EcStreakPackageResult;
typedef struct ElStreakPackageApi {
    uint32_t struct_size,struct_version,api_major,api_minor;
    EcStatus (EC_CALL *find)(const ElStreakMaterialOriginal*,EcStreakPackageRequest*) EC_NOEXCEPT;
    EcStatus (EC_CALL *admit_new)(const EcStreakPackageRequest*) EC_NOEXCEPT;
} ElStreakPackageApi;
typedef struct EcStreakPackageApi {
    uint32_t struct_size,struct_version,api_major,api_minor;
    EcStatus (EC_CALL *can_stage)(const EcStreakMaterialPolicyQuery*) EC_NOEXCEPT;
    EcStatus (EC_CALL *lookup)(const EcStreakPackageRequest*,EcStreakPackageResult*) EC_NOEXCEPT;
    EcStatus (EC_CALL *stage_new)(const EcStreakPackageRequest*,const EcStreakPackageLine*,uint32_t,
                                 EcStreakPackageResult*) EC_NOEXCEPT;
} EcStreakPackageApi;
#pragma pack(pop)
