#ifndef ETERNALSDK_NATIVE_DEATH_RETURN_ABI_H
#define ETERNALSDK_NATIVE_DEATH_RETURN_ABI_H
#include "EternalSDK/World/native_world_abi.h"

#define EW_DEATH_RETURN_SERVICE "world.native.death-return"
#define EW_DEATH_RETURN_VERSION UINT32_C(1)
#define EW_DEATH_RETURN_MAJOR UINT32_C(1)
#define EW_DEATH_RETURN_MINOR UINT32_C(0)

#ifdef __cplusplus
extern "C" {
#endif
#pragma pack(push,8)
/* Host-only read of the authenticated caller's latest original observation.
 * Supply expected_death on recheck: any newer/ambiguous record must deny, not
 * substitute a different location. Candidate is NOT a move, permit or quote. */
typedef struct EwDeathReturnQuery {
    uint32_t struct_size,struct_version;
    EcPlayerId actor;
    EcId128 world_instance;
    EcRequestId expected_death;
    uint64_t reserved;
} EwDeathReturnQuery;
typedef struct EwDeathReturnCandidate {
    uint32_t struct_size,struct_version;
    EwBlock at;
    EcPlayerId actor;
    EcRequestId original_death;
    int64_t observed_at_unix_ms;
    uint64_t reserved;
} EwDeathReturnCandidate;
typedef EcStatus (EC_CALL *EwResolveDeathReturnFn)(const EwDeathReturnQuery*,EwDeathReturnCandidate*) EC_NOEXCEPT;
typedef struct EwDeathReturnApi {
    uint32_t struct_size,struct_version,api_major,api_minor;
    EwResolveDeathReturnFn resolve;
} EwDeathReturnApi;
#pragma pack(pop)
EC_STATIC_ASSERT(sizeof(EwDeathReturnQuery)==64,"death return query layout");
EC_STATIC_ASSERT(sizeof(EwDeathReturnCandidate)==88,"death return candidate layout");
EC_STATIC_ASSERT(sizeof(EwDeathReturnApi)==24,"death return native API layout");
#ifdef __cplusplus
}
#endif
#endif
