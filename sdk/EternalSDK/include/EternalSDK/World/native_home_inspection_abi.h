#ifndef ETERNALSDK_NATIVE_HOME_INSPECTION_ABI_H
#define ETERNALSDK_NATIVE_HOME_INSPECTION_ABI_H
#include "EternalSDK/World/native_world_abi.h"

#define EW_HOME_INSPECTION_SERVICE "world.native.home-inspection"
#define EW_HOME_INSPECTION_MAJOR UINT32_C(1)
#define EW_HOME_INSPECTION_MINOR UINT32_C(0)
#define EW_HOME_INSPECTION_VERSION UINT32_C(1)

#ifdef __cplusplus
extern "C" {
#endif
#pragma pack(push,8)
/* Trusted Host game-thread check only, not discoverable by modules.
 * The actor is a currently authenticated Core identity, not a client field.
 * A successful lookup returns a private candidate ONLY for live inspection.
 * It is not authorization to travel, load chunks, pay, or disclose location. */
typedef struct EwPrivateHomeQuery {
    uint32_t struct_size, struct_version;
    EcPlayerId actor;
    EcId128 world_instance;
    EcRequestId expected_revision;
    uint32_t slot, reserved;
} EwPrivateHomeQuery;

typedef struct EwPrivateHomeLocation {
    uint32_t struct_size, struct_version;
    EwBlock candidate;
    uint64_t reserved;
} EwPrivateHomeLocation;

typedef EcStatus (EC_CALL *EwResolvePrivateHomeFn)(const EwPrivateHomeQuery*,EwPrivateHomeLocation*) EC_NOEXCEPT;
typedef struct EwHomeInspectionApi {
    uint32_t struct_size, struct_version, api_major, api_minor;
    EwResolvePrivateHomeFn resolve;
} EwHomeInspectionApi;
#pragma pack(pop)
EC_STATIC_ASSERT(sizeof(EwPrivateHomeQuery)==64, "private home query layout");
EC_STATIC_ASSERT(sizeof(EwPrivateHomeLocation)==48, "private home location layout");
EC_STATIC_ASSERT(sizeof(EwHomeInspectionApi)==24, "private home inspection API layout");
#ifdef __cplusplus
}
#endif
#endif
