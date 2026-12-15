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
typedef EcStatus (EC_CALL *ElBindCommissionWorldFn)(EcId128) EC_NOEXCEPT;
typedef EcStatus (EC_CALL *ElObserveDefeatFn)(const ElVerifiedHostileDefeat*) EC_NOEXCEPT;
typedef EcStatus (EC_CALL *ElFlushDefeatsFn)(void) EC_NOEXCEPT;
typedef struct ElCommissionIngress {
    uint32_t struct_size, struct_version, api_major, api_minor;
    ElBindCommissionWorldFn bind_world;
    ElObserveDefeatFn observe_defeat;
    ElFlushDefeatsFn flush;
} ElCommissionIngress;
#pragma pack(pop)
EC_STATIC_ASSERT(sizeof(ElVerifiedHostileDefeat)==56,"Life defeat observation layout");
EC_STATIC_ASSERT(sizeof(ElCommissionIngress)==40,"Life commission ingress layout");
#ifdef __cplusplus
}
#endif
#endif
