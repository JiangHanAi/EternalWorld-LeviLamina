#ifndef ETERNALSDK_NATIVE_WORLD_ABI_H
#define ETERNALSDK_NATIVE_WORLD_ABI_H
#include "EternalSDK/Core/phase2_abi.h"

#define EW_NATIVE_SERVICE "world.native.policy"
#define EW_NATIVE_MAJOR UINT32_C(1)
#define EW_NATIVE_MINOR UINT32_C(2) /* compatible baseline requirement */
#define EW_NATIVE_FIRE_PLACEMENT_MINOR UINT32_C(3)
#define EW_NATIVE_STRUCT_VERSION UINT32_C(1)
/* Shared geometry: a first plot is [x-width/2,x+width/2) × [z-width/2,z+width/2).
 * The coordinate guard is not evidence of an administrator-configured border. */
#define EW_FIRST_LAND_WIDTH INT32_C(32)
#define EW_COORDINATE_LIMIT INT32_C(30000000)

#ifdef __cplusplus
extern "C" {
#endif
#pragma pack(push, 8)
/* Trusted Host ingress only, never module discovery or a client packet.
 * Actor and peer are live Core player IDs, not XUIDs, names, or chat arguments.
 * world_instance must be a persistent, nonzero identity for THIS save, not a
 * process ID, session ID, display name, dimension or world seed. Coordinates
 * are integer block coordinates (floor floating-point coordinates first). */
typedef struct EwBlock {
    EcId128 world_instance;
    int32_t dimension, x, y, z;
} EwBlock;

enum {
    EW_OBS_JOIN = 1, EW_OBS_FIRST_LAND = 2, EW_OBS_SET_HOME = 3, EW_OBS_DEATH = 4,
    EW_OBS_SHARE_HOME = 5
};
enum {
    EW_CHECKED_AREA = 1,   /* Entire 32x32 verified inside legal, nonreserved area */
    EW_SAFE_GROUND = 2,    /* Host verified loaded safe footing and headroom */
    EW_SHARE_CONFIRMED = 4 /* Current authenticated owner confirmed exact revision in UI */
};
typedef struct EwObservation {
    uint32_t struct_size, struct_version, operation, flags;
    EcPlayerId actor;
    EcRequestId event_id; /* stable event key; replay identical event, never a player token */
    EwBlock position;
    uint32_t home_slot, reserved;
    int64_t unix_ms; /* captured at event time, including on replay */
    EcRequestId home_revision; /* share only: exact event ID that saved this home */
} EwObservation;

enum {
    EW_BREAK = 1, EW_PLACE, EW_OPEN, EW_TAKE, EW_DOOR, EW_REDSTONE, EW_BED,
    EW_MOVE, EW_TALK_NPC, EW_EXPLOSION, EW_FIRE, EW_PISTON, EW_DUEL,
    EW_LOOT_PICKUP, EW_LOOT_CLEAN, EW_LOOT_DESPAWN,
    EW_BOUND_ITEM_MOVE, EW_BOUND_ITEM_TRANSFER, EW_BOUND_ITEM_DROP, EW_BOUND_ITEM_DEATH,
    /* Additive 1.2 check: World must find no private claim in this exact
     * Overworld landing's 3x3 footprint. Older providers deny unknown actions.
     * It neither certifies ground/loading nor moves a player. Host only. */
    EW_HUB_LANDING,
    /* Additive 1.3: no private claim may intersect a verified native fire
     * placement target. Only at is known; other and player IDs must be zero. */
    EW_FIRE_PLACEMENT,
    /* Additive 1.5: both verified automation endpoints must share a parcel or both be unclaimed. */
    EW_CONTAINER_AUTOMATION
};
enum {
    EW_PRIMARY_SAFE_ZONE = 1, EW_OTHER_SAFE_ZONE = 2, EW_CURRENT_ARENA_EXCEPTION = 4,
    EW_VERIFIED_BOUND_OWNER = 8
};
typedef struct EwPolicyQuery {
    uint32_t struct_size, struct_version, action, flags;
    EcPlayerId actor, peer; /* Fully resolved attacker and victim for indirect damage. */
    EwBlock at, other; /* source and destination for pistons, fire and duels */
    EcRequestId death_event; /* loot only; bind using the trusted death event, never proximity */
    int64_t unix_ms;
} EwPolicyQuery;

enum {
    EW_TRAVEL_INVITE = 1, EW_TRAVEL_ACCEPT, EW_TRAVEL_DECLINE, EW_TRAVEL_MOVED,
    EW_TRAVEL_DISCONNECT, EW_TRAVEL_READY, EW_TRAVEL_CANCEL, EW_TRAVEL_RECHECK
};
/* Legacy 1.0 bit accepted for wire compatibility; never considered proof.
 * New callers pass zero. World checks Life directly in v1.1. */
#define EW_VERIFIED_SOCIAL_ALLOWED UINT32_C(1)
typedef struct EwTravelAction {
    uint32_t struct_size, struct_version, action, flags;
    EcPlayerId actor, peer; /* Sender -> recipient on invite/ready; reversed on reply */
    uint64_t actor_session, peer_session;
    EcRequestId invitation;
} EwTravelAction;
/* A READY success consumes the warmup only. This is NOT a payment receipt, a
 * safe-landing check, or permission to move the player. Invoke MOVED on any
 * coordinate change. World v1.1 checks Life on invite/accept/ready.
 * Host provides the authenticated live IDs and session generations and must
 * call READY on the game thread immediately before the eventual action.
 * v1.2 CANCEL removes one exact ticket with both session generations, in
 * either order, without pretending that an actor moved or disconnected.
 * v1.4 RECHECK tests the same current accepted pair, delay and Life rules
 * without consuming the original. It is not permission to debit or move. */
#define EW_NATIVE_PAIR_RECHECK_MINOR UINT32_C(4)
#define EW_NATIVE_AUTOMATION_MINOR UINT32_C(5)
typedef EcStatus (EC_CALL *EwObserveFn)(const EwObservation*) EC_NOEXCEPT;
typedef EcStatus (EC_CALL *EwCheckFn)(const EwPolicyQuery*) EC_NOEXCEPT;
typedef EcStatus (EC_CALL *EwTravelFn)(const EwTravelAction*) EC_NOEXCEPT;
typedef struct EwNativeApi {
    uint32_t struct_size, struct_version, api_major, api_minor;
    EwObserveFn observe;
    EwCheckFn check; /* EC_OK permits THIS policy only. All other statuses deny. */
    EwTravelFn travel;
} EwNativeApi;
#pragma pack(pop)
EC_STATIC_ASSERT(sizeof(EwBlock)==32, "world coordinate layout");
EC_STATIC_ASSERT(sizeof(EwObservation)==112, "world observation layout");
EC_STATIC_ASSERT(sizeof(EwPolicyQuery)==136, "world policy layout");
EC_STATIC_ASSERT(sizeof(EwTravelAction)==80, "world travel layout");
EC_STATIC_ASSERT(sizeof(EwNativeApi)==40, "world native table layout");
#ifdef __cplusplus
}
#endif
#endif
