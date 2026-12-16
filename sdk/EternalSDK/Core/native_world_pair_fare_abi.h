#ifndef ETERNALSDK_NATIVE_WORLD_PAIR_FARE_ABI_H
#define ETERNALSDK_NATIVE_WORLD_PAIR_FARE_ABI_H
#include "native_ingress_abi.h"

#ifdef __cplusplus
extern "C" {
#endif

// A trusted, isolated Host bridge only. Neither module discovery nor generic
// wallet operations can use this service. Fare is always 500 coin minor.
// BEGIN authorizes a native call only on a fresh durable transition. CAPTURE
// must carry the same attempt and a Host-issued actual arrival observation;
// never turn a timeout, return value or admin assertion into this evidence.
#define EC_WORLD_PAIR_HOLD_SERVICE "core.native.world-pair-fare.v1"
#define EC_WORLD_PAIR_HOLD_VERSION UINT32_C(1)
#define EC_WORLD_PAIR_HOLD_MAJOR UINT32_C(1)
#define EC_WORLD_PAIR_HOLD_MINOR UINT32_C(0)
enum { EC_WORLD_PAIR_READ=1, EC_WORLD_PAIR_HOLD, EC_WORLD_PAIR_BEGIN,
       EC_WORLD_PAIR_CAPTURE, EC_WORLD_PAIR_RELEASE };
enum { EC_WORLD_PAIR_HELD=1, EC_WORLD_PAIR_BEGUN, EC_WORLD_PAIR_CAPTURED, EC_WORLD_PAIR_RELEASED };
enum { EC_WORLD_PAIR_EXACT_INVITATION=1, EC_WORLD_PAIR_OBSERVED_ARRIVAL=2 };
enum { EC_WORLD_PAIR_FRESH_ATTEMPT=1 };
/* The sender pays. The recipient authenticates all native actions before
 * arrival; an original exact read or unattempted release belongs to the sender. */
#pragma pack(push,8)
typedef struct EcWorldPairFareRequest {
    uint32_t struct_size,struct_version,action,proof_flags;
    EcNativePlayerIdentity player,peer; /* Only sender on READ/RELEASE. */
    uint64_t session_generation,peer_session;
    EcPlayerId player_id,peer_id;
    EcId128 world_instance,order_id,invitation_id,attempt_id,arrival_observation;
    uint32_t reserved,reserved2;
    int32_t dimension,x,y,z;
} EcWorldPairFareRequest;
typedef struct EcWorldPairFareResult {
    uint32_t struct_size,struct_version,state,flags;
    EcPlayerId player_id,peer_id;
    EcId128 world_instance,order_id,invitation_id,attempt_id,arrival_observation;
    uint64_t peer_session;
    EcReceiptId hold_receipt,release_receipt;
    uint64_t opened_at_unix_ms,changed_at_unix_ms;
    int64_t held_minor,captured_minor;
} EcWorldPairFareResult;
typedef EcStatus (EC_CALL *EcWorldPairFareApply)(EcNativeBridgeToken,
    const EcWorldPairFareRequest*,EcWorldPairFareResult*) EC_NOEXCEPT;
/* A zero order finds only the caller's single unresolved original in this
 * verified save. An exact order can also show a terminal receipt. The
 * destination returned for matching/release never goes to player output. */
typedef struct EcWorldPairFareJournalQuery {
    uint32_t struct_size,struct_version;
    EcNativePlayerIdentity player;
    uint64_t session_generation;
    EcPlayerId player_id;
    EcId128 world_instance,order_id;
} EcWorldPairFareJournalQuery;
typedef struct EcWorldPairFareJournalResult {
    uint32_t struct_size,struct_version;
    EcWorldPairFareResult receipt;
    uint32_t reserved,reserved2;
    int32_t dimension,x,y,z;
} EcWorldPairFareJournalResult;
typedef EcStatus (EC_CALL *EcWorldPairFareJournalLookup)(EcNativeBridgeToken,
    const EcWorldPairFareJournalQuery*,EcWorldPairFareJournalResult*) EC_NOEXCEPT;
typedef struct EcWorldPairFareApi {
    uint32_t struct_size,struct_version,api_major,api_minor;
    EcWorldPairFareApply apply;
    EcWorldPairFareJournalLookup lookup;
} EcWorldPairFareApi;
#pragma pack(pop)
EC_STATIC_ASSERT(sizeof(EcWorldPairFareJournalQuery)==136,"world pair journal request layout");
EC_STATIC_ASSERT(sizeof(EcWorldPairFareJournalResult)==232,"world pair journal result layout");
EC_STATIC_ASSERT(sizeof(EcWorldPairFareApi)==32,"world pair hold API layout");
EC_STATIC_ASSERT(sizeof(EcWorldPairFareRequest)==312,"world pair hold request layout");
EC_STATIC_ASSERT(sizeof(EcWorldPairFareResult)==200,"world pair hold result layout");

#ifdef __cplusplus
}
#endif
#endif
