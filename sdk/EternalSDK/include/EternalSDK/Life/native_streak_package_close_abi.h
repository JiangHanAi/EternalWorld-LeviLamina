#pragma once
#include "EternalSDK/Life/native_streak_package_abi.h"
#include "EternalSDK/Life/native_streak_package_xp_abi.h"

#define EL_STREAK_PACKAGE_CLOSE_SERVICE "life.native.streak-package-close.v1"
#define EL_STREAK_PACKAGE_CLOSE_VERSION 1u
#define EL_STREAK_PACKAGE_CLOSE_MAJOR 1u
#define EL_STREAK_PACKAGE_CLOSE_MINOR 0u
enum { EL_STREAK_PACKAGE_LIFECYCLE_READ=0, EL_STREAK_PACKAGE_LIFECYCLE_START=1,
       EL_STREAK_PACKAGE_LIFECYCLE_CLOSE=2 };

#pragma pack(push,8)
/* Only trusted Host calls after checking the same physical world and player.
 * START pins an explicitly confirmed request before any provider is mutated.
 * CLOSE accepts only the three exact provider proofs, never issues assets. */
typedef struct ElStreakPackageLifecycleRequest {
    uint32_t struct_size,struct_version,action,reserved;
    ElStreakMaterialOriginal original;
    EcId128 ticket;
    uint64_t core_epoch,session_generation;
    int64_t before_xp;
    char policy_digest[64];
    EcStreakPackageWalletResult wallet;
    ElStreakPackageXpProgress xp;
    EcStreakPackageResult material;
} ElStreakPackageLifecycleRequest;
typedef struct ElStreakPackageLifecycleResult {
    uint32_t struct_size,struct_version,started,created;
    EcId128 ticket,completion;
    int64_t started_at_unix_ms,closed_at_unix_ms;
    char policy_digest[64];
} ElStreakPackageLifecycleResult;
typedef struct ElStreakPackageLifecycleApi {
    uint32_t struct_size,struct_version,api_major,api_minor;
    EcStatus (EC_CALL *apply)(const ElStreakPackageLifecycleRequest*,ElStreakPackageLifecycleResult*) EC_NOEXCEPT;
} ElStreakPackageLifecycleApi;
#pragma pack(pop)
