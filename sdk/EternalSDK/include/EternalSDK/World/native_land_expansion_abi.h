#ifndef ETERNALSDK_NATIVE_LAND_EXPANSION_ABI_H
#define ETERNALSDK_NATIVE_LAND_EXPANSION_ABI_H
#include "native_world_abi.h"

#ifdef __cplusplus
extern "C" {
#endif

#define EW_LAND_EXPANSION_SERVICE "world.native.land-expansion-inspection"
#define EW_LAND_EXPANSION_VERSION UINT32_C(1)
#define EW_LAND_EXPANSION_MAJOR UINT32_C(1)
#define EW_LAND_EXPANSION_MINOR UINT32_C(0)

#pragma pack(push,8)
/* Host game thread only. The owner and current feet come from the same live
 * authenticated actor. Client-supplied parcel IDs and coordinates are absent. */
typedef struct EwLandExpansionQuery {
    uint32_t struct_size,struct_version;
    EcPlayerId actor;
    EwBlock at;
} EwLandExpansionQuery;
/* Original claim event + exact current bounds/step identify this snapshot.
 * No candidate ID, permission to pay, reservation or geometry mutation. */
typedef struct EwLandExpansionCandidate {
    uint32_t struct_size,struct_version;
    EcPlayerId owner;
    EcRequestId original_claim;
    EcId128 world_instance;
    int64_t land_id,reputation_threshold,price_minor;
    int32_t dimension,center_x,center_z,x0,z0,next_x0,next_z0;
    uint32_t width,next_width,reserved;
} EwLandExpansionCandidate;
typedef EcStatus (EC_CALL *EwInspectExpansion)(const EwLandExpansionQuery*,EwLandExpansionCandidate*) EC_NOEXCEPT;
typedef struct EwLandExpansionApi {
    uint32_t struct_size,struct_version,api_major,api_minor;
    EwInspectExpansion inspect;
} EwLandExpansionApi;
#pragma pack(pop)
EC_STATIC_ASSERT(sizeof(EwLandExpansionQuery)==56,"land expansion query layout");
EC_STATIC_ASSERT(sizeof(EwLandExpansionCandidate)==120,"land expansion candidate layout");
EC_STATIC_ASSERT(sizeof(EwLandExpansionApi)==24,"land expansion API layout");

#ifdef __cplusplus
}
#endif
#endif
