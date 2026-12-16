#ifndef ETERNALSDK_NATIVE_WORLD_HOME_HOLD_ABI_H
#define ETERNALSDK_NATIVE_WORLD_HOME_HOLD_ABI_H
#include "native_ingress_abi.h"

#ifdef __cplusplus
extern "C" {
#endif

// A trusted, isolated Host bridge only. Neither module discovery nor generic
// wallet operations can use this service. Fare is always 500 coin minor.
// BEGIN authorizes a native call only on a fresh durable transition. CAPTURE
// must carry the same attempt and a Host-issued actual arrival observation;
// never turn a timeout, return value or admin assertion into this evidence.
#define EC_WORLD_HOME_HOLD_SERVICE "core.native.world-home-hold.v1"
#define EC_WORLD_HOME_HOLD_VERSION UINT32_C(1)
#define EC_WORLD_HOME_HOLD_MAJOR UINT32_C(1)
#define EC_WORLD_HOME_HOLD_MINOR UINT32_C(1)
enum { EC_WORLD_HOME_READ=1, EC_WORLD_HOME_HOLD, EC_WORLD_HOME_BEGIN,
       EC_WORLD_HOME_CAPTURE, EC_WORLD_HOME_RELEASE };
enum { EC_WORLD_HOME_HELD=1, EC_WORLD_HOME_BEGUN, EC_WORLD_HOME_CAPTURED, EC_WORLD_HOME_RELEASED };
enum { EC_WORLD_HOME_EXACT_ORDINARY=1, EC_WORLD_HOME_OBSERVED_ARRIVAL=2 };
enum { EC_WORLD_HOME_FRESH_ATTEMPT=1 };

#pragma pack(push,8)
typedef struct EcWorldHomeHoldRequest {
    uint32_t struct_size,struct_version,action,proof_flags;
    EcNativePlayerIdentity player;
    uint64_t session_generation;
    EcPlayerId player_id;
    EcId128 world_instance,order_id,home_revision,attempt_id,arrival_observation;
    uint32_t slot,reserved;
    int32_t dimension,x,y,z; // Core accepts only the same preflight Overworld.
} EcWorldHomeHoldRequest;
typedef struct EcWorldHomeHoldResult {
    uint32_t struct_size,struct_version,state,flags;
    EcPlayerId player_id;
    EcId128 world_instance,order_id,home_revision,attempt_id,arrival_observation;
    EcReceiptId hold_receipt,release_receipt;
    uint64_t opened_at_unix_ms,changed_at_unix_ms;
    int64_t held_minor,captured_minor;
} EcWorldHomeHoldResult;
typedef EcStatus (EC_CALL *EcWorldHomeHoldApply)(EcNativeBridgeToken,
    const EcWorldHomeHoldRequest*,EcWorldHomeHoldResult*) EC_NOEXCEPT;
/* A zero order finds only the caller's single unresolved original in this
 * verified save. An exact order can also show a terminal receipt. The
 * destination returned for matching/release never goes to player output. */
typedef struct EcWorldHomeJournalQuery {
    uint32_t struct_size,struct_version;
    EcNativePlayerIdentity player;
    uint64_t session_generation;
    EcPlayerId player_id;
    EcId128 world_instance,order_id;
} EcWorldHomeJournalQuery;
typedef struct EcWorldHomeJournalResult {
    uint32_t struct_size,struct_version;
    EcWorldHomeHoldResult receipt;
    uint32_t slot,reserved;
    int32_t dimension,x,y,z;
} EcWorldHomeJournalResult;
typedef EcStatus (EC_CALL *EcWorldHomeJournalLookup)(EcNativeBridgeToken,
    const EcWorldHomeJournalQuery*,EcWorldHomeJournalResult*) EC_NOEXCEPT;
typedef struct EcWorldHomeHoldApi {
    uint32_t struct_size,struct_version,api_major,api_minor;
    EcWorldHomeHoldApply apply;
    EcWorldHomeJournalLookup lookup;
} EcWorldHomeHoldApi;
#pragma pack(pop)
EC_STATIC_ASSERT(sizeof(EcWorldHomeJournalQuery)==136,"world home journal request layout");
EC_STATIC_ASSERT(sizeof(EcWorldHomeJournalResult)==208,"world home journal result layout");
EC_STATIC_ASSERT(sizeof(EcWorldHomeHoldApi)==32,"world home hold API layout");
EC_STATIC_ASSERT(sizeof(EcWorldHomeHoldRequest)==216,"world home hold request layout");
EC_STATIC_ASSERT(sizeof(EcWorldHomeHoldResult)==176,"world home hold result layout");

#ifdef __cplusplus
}
#endif
#endif
