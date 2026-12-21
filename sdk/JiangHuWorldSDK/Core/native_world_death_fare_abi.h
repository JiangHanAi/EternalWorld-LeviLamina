#ifndef ETERNALSDK_NATIVE_WORLD_DEATH_FARE_ABI_H
#define ETERNALSDK_NATIVE_WORLD_DEATH_FARE_ABI_H
#include "native_ingress_abi.h"

#ifdef __cplusplus
extern "C" {
#endif

// A trusted, isolated Host bridge only. Neither module discovery nor generic
// wallet operations can use this service. Fare is always 15000 coin minor.
// BEGIN authorizes a native call only on a fresh durable transition. CAPTURE
// must carry the same attempt and a Host-issued actual arrival observation;
// never turn a timeout, return value or admin assertion into this evidence.
#define EC_WORLD_DEATH_HOLD_SERVICE "core.native.world-death-fare.v1"
#define EC_WORLD_DEATH_HOLD_VERSION UINT32_C(1)
#define EC_WORLD_DEATH_HOLD_MAJOR UINT32_C(1)
#define EC_WORLD_DEATH_HOLD_MINOR UINT32_C(0)
enum { EC_WORLD_DEATH_READ=1, EC_WORLD_DEATH_HOLD, EC_WORLD_DEATH_BEGIN,
       EC_WORLD_DEATH_CAPTURE, EC_WORLD_DEATH_RELEASE };
enum { EC_WORLD_DEATH_HELD=1, EC_WORLD_DEATH_BEGUN, EC_WORLD_DEATH_CAPTURED, EC_WORLD_DEATH_RELEASED };
enum { EC_WORLD_DEATH_EXACT_DEATH=1, EC_WORLD_DEATH_OBSERVED_ARRIVAL=2 };
enum { EC_WORLD_DEATH_FRESH_ATTEMPT=1 };
/* EC_LIMIT_EXCEEDED on a new hold can mean the Core's real 300-second gate.
 * Time bases come from Core only, not an ABI request field. */

#pragma pack(push,8)
typedef struct EcWorldDeathFareRequest {
    uint32_t struct_size,struct_version,action,proof_flags;
    EcNativePlayerIdentity player;
    uint64_t session_generation;
    EcPlayerId player_id;
    EcId128 world_instance,order_id,original_death,attempt_id,arrival_observation;
    uint32_t reserved,reserved2;
    int32_t dimension,x,y,z;
    int64_t died_at_unix_ms; // Original native death time, not a caller estimate.
} EcWorldDeathFareRequest;
typedef struct EcWorldDeathFareResult {
    uint32_t struct_size,struct_version,state,flags;
    EcPlayerId player_id;
    EcId128 world_instance,order_id,original_death,attempt_id,arrival_observation;
    EcReceiptId hold_receipt,release_receipt;
    uint64_t opened_at_unix_ms,changed_at_unix_ms;
    int64_t died_at_unix_ms,held_minor,captured_minor;
} EcWorldDeathFareResult;
typedef EcStatus (EC_CALL *EcWorldDeathFareApply)(EcNativeBridgeToken,
    const EcWorldDeathFareRequest*,EcWorldDeathFareResult*) EC_NOEXCEPT;
/* A zero order finds only the caller's single unresolved original in this
 * verified save. An exact order can also show a terminal receipt. The
 * destination returned for matching/release never goes to player output. */
typedef struct EcWorldDeathFareJournalQuery {
    uint32_t struct_size,struct_version;
    EcNativePlayerIdentity player;
    uint64_t session_generation;
    EcPlayerId player_id;
    EcId128 world_instance,order_id;
} EcWorldDeathFareJournalQuery;
typedef struct EcWorldDeathFareJournalResult {
    uint32_t struct_size,struct_version;
    EcWorldDeathFareResult receipt;
    uint32_t reserved,reserved2;
    int32_t dimension,x,y,z;
} EcWorldDeathFareJournalResult;
typedef EcStatus (EC_CALL *EcWorldDeathFareJournalLookup)(EcNativeBridgeToken,
    const EcWorldDeathFareJournalQuery*,EcWorldDeathFareJournalResult*) EC_NOEXCEPT;
typedef struct EcWorldDeathFareApi {
    uint32_t struct_size,struct_version,api_major,api_minor;
    EcWorldDeathFareApply apply;
    EcWorldDeathFareJournalLookup lookup;
} EcWorldDeathFareApi;
#pragma pack(pop)
EC_STATIC_ASSERT(sizeof(EcWorldDeathFareJournalQuery)==136,"world death return journal request layout");
EC_STATIC_ASSERT(sizeof(EcWorldDeathFareJournalResult)==216,"world death return journal result layout");
EC_STATIC_ASSERT(sizeof(EcWorldDeathFareApi)==32,"world death return hold API layout");
EC_STATIC_ASSERT(sizeof(EcWorldDeathFareRequest)==224,"world death return hold request layout");
EC_STATIC_ASSERT(sizeof(EcWorldDeathFareResult)==184,"world death return hold result layout");

#ifdef __cplusplus
}
#endif
#endif
