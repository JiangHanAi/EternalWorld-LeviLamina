#ifndef ETERNALSDK_NATIVE_WORLD_ROAM_FARE_ABI_H
#define ETERNALSDK_NATIVE_WORLD_ROAM_FARE_ABI_H
#include "native_ingress_abi.h"

#ifdef __cplusplus
extern "C" {
#endif

// A trusted, isolated Host bridge only. Neither module discovery nor generic
// wallet operations can use this service. Fare is always 6000 coin minor.
// BEGIN authorizes a native call only on a fresh durable transition. CAPTURE
// must carry the same attempt and a Host-issued actual arrival observation;
// never turn a timeout, return value or admin assertion into this evidence.
#define EC_WORLD_ROAM_HOLD_SERVICE "core.native.world-roam-fare.v1"
#define EC_WORLD_ROAM_HOLD_VERSION UINT32_C(1)
#define EC_WORLD_ROAM_HOLD_MAJOR UINT32_C(1)
#define EC_WORLD_ROAM_HOLD_MINOR UINT32_C(0)
enum { EC_WORLD_ROAM_READ=1, EC_WORLD_ROAM_HOLD, EC_WORLD_ROAM_BEGIN,
       EC_WORLD_ROAM_CAPTURE, EC_WORLD_ROAM_RELEASE };
enum { EC_WORLD_ROAM_HELD=1, EC_WORLD_ROAM_BEGUN, EC_WORLD_ROAM_CAPTURED, EC_WORLD_ROAM_RELEASED };
enum { EC_WORLD_ROAM_EXACT_DRAW=1, EC_WORLD_ROAM_OBSERVED_ARRIVAL=2 };
enum { EC_WORLD_ROAM_FRESH_ATTEMPT=1 };
/* EC_LIMIT_EXCEEDED on a new hold can mean the Core's real 300-second gate.
 * Time bases come from Core only, not an ABI request field. */

#pragma pack(push,8)
typedef struct EcWorldRoamFareRequest {
    uint32_t struct_size,struct_version,action,proof_flags;
    EcNativePlayerIdentity player;
    uint64_t session_generation;
    EcPlayerId player_id;
    EcId128 world_instance,order_id,draw_id,attempt_id,arrival_observation;
    uint32_t reserved,reserved2;
    int32_t dimension,x,y,z;
    int32_t anchor_x,anchor_z; // Shared spawn of the currently bound Overworld.
} EcWorldRoamFareRequest;
typedef struct EcWorldRoamFareResult {
    uint32_t struct_size,struct_version,state,flags;
    EcPlayerId player_id;
    EcId128 world_instance,order_id,draw_id,attempt_id,arrival_observation;
    EcReceiptId hold_receipt,release_receipt;
    uint64_t opened_at_unix_ms,changed_at_unix_ms;
    int32_t anchor_x,anchor_z;
    int64_t held_minor,captured_minor;
} EcWorldRoamFareResult;
typedef EcStatus (EC_CALL *EcWorldRoamFareApply)(EcNativeBridgeToken,
    const EcWorldRoamFareRequest*,EcWorldRoamFareResult*) EC_NOEXCEPT;
/* A zero order finds only the caller's single unresolved original in this
 * verified save. An exact order can also show a terminal receipt. The
 * destination returned for matching/release never goes to player output. */
typedef struct EcWorldRoamFareJournalQuery {
    uint32_t struct_size,struct_version;
    EcNativePlayerIdentity player;
    uint64_t session_generation;
    EcPlayerId player_id;
    EcId128 world_instance,order_id;
} EcWorldRoamFareJournalQuery;
typedef struct EcWorldRoamFareJournalResult {
    uint32_t struct_size,struct_version;
    EcWorldRoamFareResult receipt;
    uint32_t reserved,reserved2;
    int32_t dimension,x,y,z;
} EcWorldRoamFareJournalResult;
typedef EcStatus (EC_CALL *EcWorldRoamFareJournalLookup)(EcNativeBridgeToken,
    const EcWorldRoamFareJournalQuery*,EcWorldRoamFareJournalResult*) EC_NOEXCEPT;
typedef struct EcWorldRoamFareApi {
    uint32_t struct_size,struct_version,api_major,api_minor;
    EcWorldRoamFareApply apply;
    EcWorldRoamFareJournalLookup lookup;
} EcWorldRoamFareApi;
#pragma pack(pop)
EC_STATIC_ASSERT(sizeof(EcWorldRoamFareJournalQuery)==136,"world roam journal request layout");
EC_STATIC_ASSERT(sizeof(EcWorldRoamFareJournalResult)==216,"world roam journal result layout");
EC_STATIC_ASSERT(sizeof(EcWorldRoamFareApi)==32,"world roam hold API layout");
EC_STATIC_ASSERT(sizeof(EcWorldRoamFareRequest)==224,"world roam hold request layout");
EC_STATIC_ASSERT(sizeof(EcWorldRoamFareResult)==184,"world roam hold result layout");

#ifdef __cplusplus
}
#endif
#endif
