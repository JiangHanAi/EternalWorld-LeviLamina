#ifndef ETERNAL_LIFE_NATIVE_COMMISSION_ABI_H
#define ETERNAL_LIFE_NATIVE_COMMISSION_ABI_H
#include "../Core/phase2_abi.h"

#ifdef __cplusplus
extern "C" {
#endif

#define EL_COMMISSIONS_NATIVE_SERVICE "life.native.commissions.v1"
#define EL_COMMISSIONS_NATIVE_MAJOR UINT32_C(1)
#define EL_COMMISSIONS_NATIVE_MINOR UINT32_C(0)
#define EL_COMMISSIONS_NATIVE_VERSION UINT32_C(1)
#define EL_MATURE_WHEAT_SERVICE "life.native.mature-wheat.v1"
#define EL_NATURAL_IRON_SERVICE "life.native.natural-iron.v1"
#define EL_WALKING_SERVICE "life.native.overworld-walking.v1"
#define EL_WALK_MAX_STEP_MM UINT32_C(500)
#define EL_WALK_MAX_SLICE_STEPS UINT32_C(20)
#define EL_WALK_MAX_SLICES UINT32_C(256)
#define EL_ENCOUNTER_COMMISSION_SERVICE "life.native.encounter-commission.v1"
#define EL_MAX_ENCOUNTER_COMMISSION_PINS UINT32_C(26)

/* Trusted Host only. The caller verifies the non-player hostile Mob died,
 * that it was targeting the authenticated player, and that the player dealt
 * the direct non-creative final hit. Identity is the live Core PlayerId.
 * world_instance identifies the privately opted-in save and victim_id is the
 * engine persistent actor ID (not a per-connection/runtime ID).
 * No currency, XP, reputation, attack/control effects or loot are granted. */
#pragma pack(push,8)
typedef struct ElVerifiedHostileDefeat {
    uint32_t struct_size, struct_version;
    EcId128 world_instance, player_id;
    uint64_t victim_id;
    int64_t observed_at_unix_ms;
} ElVerifiedHostileDefeat;
/* Establish the opt-in world's scope once per module enable. */
/* A direct accepted SurvivalMode break of loaded Overworld wheat or an
 * independently enabled mature root crop. The v1 wire name stays stable:
 * all feed the same mature-crop-harvested contract and coordinate set, with
 * engine growth state at maturity before and confirmed air immediately after.
 * Only Host invokes this. Coordinates are authoritative, never client input.
 * A coordinate counts once per world/definition/cycle; no asset effects. */
typedef struct ElVerifiedMatureWheat {
    uint32_t struct_size,struct_version;
    EcId128 world_instance,player_id;
    int64_t observed_at_unix_ms;
    int32_t x,y,z;
    uint32_t reserved;
} ElVerifiedMatureWheat;
typedef EcStatus (EC_CALL *ElObserveMatureWheatFn)(const ElVerifiedMatureWheat*) EC_NOEXCEPT;
typedef EcStatus (EC_CALL *ElFlushMatureWheatFn)(void) EC_NOEXCEPT;
typedef struct ElMatureWheatApi {
    uint32_t struct_size,struct_version,api_major,api_minor;
    ElObserveMatureWheatFn observe;
    ElFlushMatureWheatFn flush;
} ElMatureWheatApi;
/* Host observed this exact original from native ore generation through
 * its untouched lifetime and the same player's successful native break. */
typedef struct ElVerifiedNaturalIron {
    uint32_t struct_size,struct_version;
    EcId128 world_instance,player_id;
    int64_t observed_at_unix_ms;
    int32_t x,y,z;
    uint32_t ore_kind; /* 1: iron_ore, 2: deepslate_iron_ore */
} ElVerifiedNaturalIron;
typedef EcStatus (EC_CALL *ElObserveNaturalIronFn)(const ElVerifiedNaturalIron*) EC_NOEXCEPT;
typedef struct ElNaturalIronApi {
    uint32_t struct_size,struct_version,api_major,api_minor;
    ElObserveNaturalIronFn observe;
    ElFlushMatureWheatFn flush;
} ElNaturalIronApi;
/* One short, strictly server-observed Overworld ground travel slice for
 * one real authenticated session. No network position, player command,
 * generic progress update or asset grant. Distances are 1/1000 of a block. */
typedef struct ElVerifiedWalkSlice {
    uint32_t struct_size,struct_version;
    EcId128 world_instance,player_id;
    int64_t first_at_unix_ms,last_at_unix_ms;
    uint32_t milliblocks,steps;
} ElVerifiedWalkSlice;
typedef EcStatus (EC_CALL *ElObserveWalkFn)(const ElVerifiedWalkSlice*,uint32_t) EC_NOEXCEPT;
typedef EcStatus (EC_CALL *ElFlushWalkFn)(void) EC_NOEXCEPT;
typedef struct ElWalkingApi {
    uint32_t struct_size,struct_version,api_major,api_minor;
    ElObserveWalkFn observe;
    ElFlushWalkFn flush;
} ElWalkingApi;
typedef EcStatus (EC_CALL *ElBindCommissionWorldFn)(EcId128) EC_NOEXCEPT;
typedef EcStatus (EC_CALL *ElObserveDefeatFn)(const ElVerifiedHostileDefeat*) EC_NOEXCEPT;
typedef EcStatus (EC_CALL *ElFlushDefeatsFn)(void) EC_NOEXCEPT;
typedef struct ElCommissionIngress {
    uint32_t struct_size, struct_version, api_major, api_minor;
    ElBindCommissionWorldFn bind_world;
    ElObserveDefeatFn observe_defeat;
    ElFlushDefeatsFn flush;
} ElCommissionIngress;
/* Host only: the same verified opted-in save and permanent victim ID as the
 * ordinary observer. Freeze only on a fresh proven death, commit only an exact
 * snapshot durably recovered from the encounter's original terminal write. */
typedef struct ElEncounterCommissionPin {
    uint32_t key_length,period;
    int64_t version,target,starts_at_unix_ms,ends_at_unix_ms;
    char key[64];
} ElEncounterCommissionPin;
typedef struct ElEncounterCommissionFact {
    ElVerifiedHostileDefeat defeat;
    uint32_t pin_count,reserved;
    ElEncounterCommissionPin pins[EL_MAX_ENCOUNTER_COMMISSION_PINS];
} ElEncounterCommissionFact;
typedef EcStatus (EC_CALL *ElFreezeEncounterDefeatFn)(const ElVerifiedHostileDefeat*,ElEncounterCommissionFact*) EC_NOEXCEPT;
typedef EcStatus (EC_CALL *ElCommitEncounterDefeatFn)(const ElEncounterCommissionFact*) EC_NOEXCEPT;
typedef struct ElEncounterCommissionApi {
    uint32_t struct_size,struct_version,api_major,api_minor;
    ElFreezeEncounterDefeatFn freeze;
    ElCommitEncounterDefeatFn commit;
} ElEncounterCommissionApi;
#pragma pack(pop)
EC_STATIC_ASSERT(sizeof(ElVerifiedMatureWheat)==64,"Life mature wheat observation");
EC_STATIC_ASSERT(sizeof(ElMatureWheatApi)==32,"Life mature wheat API");
EC_STATIC_ASSERT(sizeof(ElVerifiedNaturalIron)==64,"Life natural iron observation");
EC_STATIC_ASSERT(sizeof(ElNaturalIronApi)==32,"Life natural iron API");
EC_STATIC_ASSERT(sizeof(ElVerifiedWalkSlice)==64,"Life Overworld walking slice");
EC_STATIC_ASSERT(sizeof(ElWalkingApi)==32,"Life Overworld walking API");
EC_STATIC_ASSERT(sizeof(ElVerifiedHostileDefeat)==56,"Life defeat observation layout");
EC_STATIC_ASSERT(sizeof(ElCommissionIngress)==40,"Life commission ingress layout");
EC_STATIC_ASSERT(sizeof(ElEncounterCommissionPin)==104,"Life encounter commission pin");
EC_STATIC_ASSERT(sizeof(ElEncounterCommissionFact)==2768,"Life encounter commission fact");
EC_STATIC_ASSERT(sizeof(ElEncounterCommissionApi)==32,"Life encounter commission API");
#ifdef __cplusplus
}
#endif
#endif
