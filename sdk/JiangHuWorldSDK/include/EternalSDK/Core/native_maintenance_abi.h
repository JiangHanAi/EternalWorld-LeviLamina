#pragma once
#include "EternalSDK/Core/native_ingress_abi.h"
#define EC_MAINTENANCE_SERVICE "core.native.maintenance.v1"
#define EC_MAINTENANCE_MAJOR 1u
#define EC_MAINTENANCE_MINOR 0u
#define EC_MAINTENANCE_VERSION 1u

// Trusted Host only, after full platform authentication and local policy checks.
// EC_OK permits continuing the normal connection flow. No session is minted.
#ifdef __cplusplus
extern "C" {
#endif
#pragma pack(push, 8)
typedef EcStatus (EC_CALL *EcMaintenanceCheck)(EcNativeBridgeToken, uint64_t trusted_xuid) EC_NOEXCEPT;
typedef struct EcMaintenanceApi {
    uint32_t struct_size, struct_version, api_major, api_minor;
    EcMaintenanceCheck check_staff;
} EcMaintenanceApi;
#pragma pack(pop)
EC_STATIC_ASSERT(sizeof(EcMaintenanceApi)==24, "maintenance table layout");
#ifdef __cplusplus
}
#endif
