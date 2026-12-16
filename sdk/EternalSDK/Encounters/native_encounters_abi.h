#ifndef ETERNAL_ENCOUNTERS_NATIVE_ABI_H
#define ETERNAL_ENCOUNTERS_NATIVE_ABI_H
#include "../Core/phase2_abi.h"
#include "../Life/native_commission_abi.h"

#ifdef __cplusplus
extern "C" {
#endif
/* Trusted Host controller only; Host MUST deny the encounters.native.* namespace
 * to ordinary module contexts. Not callable from a user command. Observations MUST
 * originate from actual BDS entity and authenticated-hostile damage/death evidence. */
#define EE_NATIVE_SERVICE_ID "encounters.native.ingress.v1"
#define EE_NATIVE_ISOLATED_SPAWN_SERVICE_ID "encounters.native.isolated-spawn.v1"
#define EE_NATIVE_OPERATOR_SERVICE_ID "encounters.native.operator.v1"
#define EE_NATIVE_SCOPED_ROUND_SERVICE_ID "encounters.native.scoped-round.v1"
#define EE_NATIVE_COMMISSION_SERVICE_ID "encounters.native.commission-handoff.v1"
#define EE_NATIVE_PAYOUT_SERVICE_ID "encounters.native.reward-payout.v1"
#define EE_NATIVE_ITEM_PAYOUT_SERVICE_ID "encounters.native.reward-item-payout.v1"
#define EE_NATIVE_SPAWN_HEALTH_SERVICE_ID "encounters.native.spawn-health.v1"
#define EE_NATIVE_SPAWN_SHAPE_SERVICE_ID "encounters.native.spawn-shape.v1"
#define EE_NATIVE_MAJOR UINT32_C(1)
#define EE_NATIVE_MINOR UINT32_C(0)
#define EE_NATIVE_VERSION UINT32_C(1)
#define EE_NATIVE_MAX_HITS UINT32_C(256)
enum { EE_NATIVE_DIRECT=1, EE_NATIVE_OWNED_PROJECTILE=2, EE_NATIVE_KILLED=1, EE_NATIVE_ABORTED=2 };
#pragma pack(push,8)
typedef struct EeNativeSpawn {
    uint32_t struct_size,struct_version;
    EcId128 round_key,spawn_key; /* Durable unique per spawn; never a recyclable engine handle. */
    EcUtf8View template_key,entity_type; /* Caller-owned bytes until enqueue returns. */
    int64_t template_revision,observed_at_unix_ms;
    uint64_t reserved;
} EeNativeSpawn;
typedef struct EeNativeHit {
    EcId128 event_key;
    EcPlayerId player; /* From the actually responsible authenticated participant. */
    int64_t observed_at_unix_ms,damage_milli; /* Actual positive applied damage, not nominal. */
    uint32_t source,reserved;
} EeNativeHit;
typedef struct EeNativeHitBatch {
    uint32_t struct_size,struct_version;
    EcId128 round_key;
    const EeNativeHit* hits;
    uint32_t hit_count,reserved;
} EeNativeHitBatch;
typedef struct EeNativeTerminal {
    uint32_t struct_size,struct_version;
    EcId128 round_key,event_key,fatal_hit;
    int64_t observed_at_unix_ms;
    uint32_t state,reserved; /* Use Aborted with zero fatal_hit for unattributed/despawned. */
} EeNativeTerminal;
/* Native calls are Host game-thread only. EC_PENDING means queued, not committed.
 * Queue copies payloads. Poll the ticket; tickets are not durable and eventually
 * evict. On unknown result retry the identical facts with their original IDs.
 * Order spawn before validated hits, then terminal after all prior hit commits.
 * Stop attribution on exhausted queue / missing or conflicting evidence. */
typedef EcStatus (EC_CALL *EeSpawnFn)(const EeNativeSpawn*,uint64_t* work) EC_NOEXCEPT;
typedef EcStatus (EC_CALL *EeHitsFn)(const EeNativeHitBatch*,uint64_t* work) EC_NOEXCEPT;
typedef EcStatus (EC_CALL *EeFinishFn)(const EeNativeTerminal*,uint64_t* work) EC_NOEXCEPT;
typedef EcStatus (EC_CALL *EePollFn)(uint64_t work,EcStatus* result) EC_NOEXCEPT;
typedef struct EeNativeApi {
    uint32_t struct_size,struct_version,api_major,api_minor;
    EeSpawnFn spawn;
    EeHitsFn hits;
    EeFinishFn finish;
    EePollFn poll;
} EeNativeApi;
/* Distinct Host-only table; the ingress prefix stays unchanged.
 * reserve returns fresh EC_OK through ingress.poll at most once per run.
 * An unknown/rejected reservation never permits an engine effect. bind must
 * forward only a verified newly created entity and the identical lease tuple. */
typedef struct EeNativeIsolatedSpawnApi {
    uint32_t struct_size,struct_version,api_major,api_minor;
    EeSpawnFn reserve;
    EeSpawnFn bind;
} EeNativeIsolatedSpawnApi;
/* Private console audit and verified same-run operator halt. No actor names,
 * access tokens, damage, player proofs or asset balances are exposed. */
enum { EE_AUDIT_RESERVED_UNBOUND=1, EE_AUDIT_ACTIVE=2, EE_AUDIT_KILLED=3,
       EE_AUDIT_ABORTED=4, EE_AUDIT_OPERATOR_ABORTED=5, EE_AUDIT_OPERATOR_CLOSED_UNMONITORED=6 };
typedef struct EeNativeAuditRequest {
    uint32_t struct_size,struct_version;
    EcId128 round_key;
} EeNativeAuditRequest;
typedef struct EeNativeAudit {
    uint32_t struct_size,struct_version,state,entity_type_length;
    int64_t reserved_at_unix_ms,started_at_unix_ms,ended_at_unix_ms,template_revision;
    char entity_type[64];
} EeNativeAudit;
typedef struct EeNativeOperatorAbort {
    EeNativeTerminal event;
    EcId128 expected_spawn_key;
} EeNativeOperatorAbort;
typedef EcStatus (EC_CALL *EeAuditFn)(const EeNativeAuditRequest*,EeNativeAudit*) EC_NOEXCEPT;
typedef EcStatus (EC_CALL *EeOperatorAbortFn)(const EeNativeOperatorAbort*,uint64_t* work) EC_NOEXCEPT;
typedef struct EeNativeOperatorApi {
    uint32_t struct_size,struct_version,api_major,api_minor;
    EeAuditFn audit;
    EeOperatorAbortFn abort;
} EeNativeOperatorApi;
/* New registration must bind the exact verified isolated save in the same
 * transaction as the round. Existing rows never acquire a guessed binding.
 * Submit the close only from the dedicated console when this Host no longer
 * has a live monitor for the selected round; it has no engine/asset effect. */
typedef struct EeNativeScopedRound {
    EeNativeSpawn instance;
    EcId128 world_instance;
    EcUtf8View canonical_storage;
} EeNativeScopedRound;
typedef struct EeNativeCloseUnmonitored {
    EeNativeScopedRound selection;
    EcId128 terminal_key;
} EeNativeCloseUnmonitored;
typedef EcStatus (EC_CALL *EeScopedSpawnFn)(const EeNativeScopedRound*,uint64_t*) EC_NOEXCEPT;
typedef EcStatus (EC_CALL *EeCloseUnmonitoredFn)(const EeNativeCloseUnmonitored*,uint64_t*) EC_NOEXCEPT;
typedef struct EeNativeScopedRoundApi {
    uint32_t struct_size,struct_version,api_major,api_minor;
    EeScopedSpawnFn observe;
    EeScopedSpawnFn bind_reserved;
    EeCloseUnmonitoredFn close_unmonitored;
} EeNativeScopedRoundApi;
/* Only for an explicitly configured isolated console spawn. Reserve pins the
 * requested pair and save atomically, with engine identity fields zero. Bind
 * requires a new hostile engine actor and its exact post-write health reads.
 * No legacy bind may bypass a configured reservation. */
typedef struct EeNativeHealthSpawn {
    EeNativeScopedRound scoped;
    int64_t current_hp,maximum_hp,actor_unique_id;
    uint64_t actor_runtime_id;
} EeNativeHealthSpawn;
typedef struct EeNativeHealthAudit {
    uint32_t struct_size,struct_version;
    int64_t requested_current,requested_maximum,verified_at_unix_ms;
} EeNativeHealthAudit;
typedef EcStatus (EC_CALL *EeHealthSpawnFn)(const EeNativeHealthSpawn*,uint64_t*) EC_NOEXCEPT;
typedef EcStatus (EC_CALL *EeReadHealthAuditFn)(const EeNativeAuditRequest*,EeNativeHealthAudit*) EC_NOEXCEPT;
typedef struct EeNativeSpawnHealthApi {
    uint32_t struct_size,struct_version,api_major,api_minor;
    EeHealthSpawnFn reserve,bind;
    EeReadHealthAuditFn audit;
} EeNativeSpawnHealthApi;
/* Native collision size only (not appearance). A shaped round must also
 * carry its approved Health plan. Both readbacks bind the same actual mob. */
typedef struct EeNativeShapeSpawn {
    EeNativeHealthSpawn health;
    int64_t width_sixteenths,height_sixteenths;
} EeNativeShapeSpawn;
typedef struct EeNativeShapeAudit {
    uint32_t struct_size,struct_version;
    int64_t requested_width,requested_height,verified_at_unix_ms;
} EeNativeShapeAudit;
typedef EcStatus (EC_CALL *EeShapeSpawnFn)(const EeNativeShapeSpawn*,uint64_t*) EC_NOEXCEPT;
typedef EcStatus (EC_CALL *EeReadShapeAuditFn)(const EeNativeAuditRequest*,EeNativeShapeAudit*) EC_NOEXCEPT;
typedef struct EeNativeSpawnShapeApi {
    uint32_t struct_size,struct_version,api_major,api_minor;
    EeShapeSpawnFn reserve,bind;
    EeReadShapeAuditFn audit;
} EeNativeSpawnShapeApi;
/* Private kill/commission handoff: proof and terminal are one durable write.
 * Reads disclose a strictly scoped transfer only to the Host, never a player. */
typedef struct EeNativeCommissionTerminal {
    EeNativeTerminal event;
    ElEncounterCommissionFact fact;
} EeNativeCommissionTerminal;
typedef struct EeNativeCommissionLookup {
    uint32_t struct_size,struct_version;
    EcId128 round_key,world_instance;
    EcUtf8View canonical_storage;
} EeNativeCommissionLookup;
typedef EcStatus (EC_CALL *EeCommissionFinishFn)(const EeNativeCommissionTerminal*,uint64_t*) EC_NOEXCEPT;
typedef EcStatus (EC_CALL *EeCommissionReadFn)(const EeNativeCommissionLookup*,ElEncounterCommissionFact*) EC_NOEXCEPT;
typedef struct EeNativeCommissionApi {
    uint32_t struct_size,struct_version,api_major,api_minor;
    EeCommissionFinishFn finish;
    EeCommissionReadFn read;
} EeNativeCommissionApi;
/* Host only, authenticated own claimant and original isolated save.
 * Lock is irrevocable once opened: read, write and receipt linkage live
 * in two private stores. A missing receipt never unlocks original approval. */
enum { EE_PAYOUT_INSPECT=1, EE_PAYOUT_LOCK=2, EE_PAYOUT_LINK=3 };
enum { EE_PAYOUT_UNPOSTED=1, EE_PAYOUT_LOCKED=3, EE_PAYOUT_POSTED=4 };
typedef struct EeNativePayoutRequest {
    uint32_t struct_size,struct_version,action,reserved;
    EcPlayerId claimant;
    EcId128 round_key,world_instance,claim_ref,expected_order,core_order,core_receipt;
    EcUtf8View canonical_storage;
    int64_t observed_at_unix_ms,coin_minor,reputation;
} EeNativePayoutRequest;
typedef struct EeNativePayout {
    uint32_t struct_size,struct_version,state,template_key_length;
    EcId128 plan_key,order_key,core_order,core_receipt;
    int64_t template_revision,coin_minor,reputation,locked_at_unix_ms,posted_at_unix_ms;
    char template_key[64];
    uint32_t requires_item,reserved;
} EeNativePayout;
typedef EcStatus (EC_CALL *EePayoutDispatchFn)(const EeNativePayoutRequest*,EeNativePayout*) EC_NOEXCEPT;
typedef struct EeNativePayoutApi {
    uint32_t struct_size,struct_version,api_major,api_minor;
    EePayoutDispatchFn dispatch;
} EeNativePayoutApi;
enum { EE_ITEM_INSPECT=1, EE_ITEM_BIND=2, EE_ITEM_LOCK=3, EE_ITEM_LINK=4 };
typedef struct EeNativeItemRequest {
    EeNativePayoutRequest scope;
    int64_t delivery_id,attempt;
    uint32_t slot,reserved;
    char before_hash[64],after_hash[64],proof_digest[64];
} EeNativeItemRequest;
typedef struct EeNativeItemPayout {
    uint32_t struct_size,struct_version,state,requires_wallet;
    EcId128 plan_key,order_key,approval_key,core_receipt;
    int64_t template_revision,quantity,delivery_id,locked_at_unix_ms;
    char template_key[65],item_key[65];
} EeNativeItemPayout;
typedef EcStatus (EC_CALL *EeItemPayoutFn)(const EeNativeItemRequest*,EeNativeItemPayout*) EC_NOEXCEPT;
typedef struct EeNativeItemPayoutApi {
    uint32_t struct_size,struct_version,api_major,api_minor;
    EeItemPayoutFn dispatch;
} EeNativeItemPayoutApi;
#pragma pack(pop)
EC_STATIC_ASSERT(sizeof(EeNativeSpawn)==96, "Boss spawn layout");
EC_STATIC_ASSERT(sizeof(EeNativeHit)==56, "Boss hit layout");
EC_STATIC_ASSERT(sizeof(EeNativeHitBatch)==40, "Boss batch layout");
EC_STATIC_ASSERT(sizeof(EeNativeTerminal)==72, "Boss terminal layout");
EC_STATIC_ASSERT(sizeof(EeNativeApi)==48, "Boss Host API layout");
EC_STATIC_ASSERT(sizeof(EeNativeAuditRequest)==24, "Boss operator audit request");
EC_STATIC_ASSERT(sizeof(EeNativeAudit)==112, "Boss operator audit view");
EC_STATIC_ASSERT(sizeof(EeNativeOperatorAbort)==88, "Boss operator abort request");
EC_STATIC_ASSERT(sizeof(EeNativeOperatorApi)==32, "Boss operator audit table");
EC_STATIC_ASSERT(sizeof(EeNativeIsolatedSpawnApi)==32, "Isolated Boss spawn Host API layout");
EC_STATIC_ASSERT(sizeof(EeNativeScopedRound)==128, "Boss scoped round layout");
EC_STATIC_ASSERT(sizeof(EeNativeCloseUnmonitored)==144, "Boss close unmonitored layout");
EC_STATIC_ASSERT(sizeof(EeNativeScopedRoundApi)==40, "Boss scoped round service layout");
EC_STATIC_ASSERT(sizeof(EeNativeHealthSpawn)==160, "Boss health spawn layout");
EC_STATIC_ASSERT(sizeof(EeNativeHealthAudit)==32, "Boss health audit layout");
EC_STATIC_ASSERT(sizeof(EeNativeSpawnHealthApi)==40, "Boss health spawn service layout");
EC_STATIC_ASSERT(sizeof(EeNativeShapeSpawn)==176, "Boss native shape request layout");
EC_STATIC_ASSERT(sizeof(EeNativeShapeAudit)==32, "Boss shape audit layout");
EC_STATIC_ASSERT(sizeof(EeNativeSpawnShapeApi)==40, "Boss shape service layout");
EC_STATIC_ASSERT(sizeof(EeNativeCommissionTerminal)==2840, "Boss typed commission terminal");
EC_STATIC_ASSERT(sizeof(EeNativeCommissionLookup)==56, "Boss commission read scope");
EC_STATIC_ASSERT(sizeof(EeNativeCommissionApi)==32, "Boss commission service layout");
EC_STATIC_ASSERT(sizeof(EeNativePayoutRequest)==168, "Boss payout request layout");
EC_STATIC_ASSERT(sizeof(EeNativePayout)==192, "Boss payout projection layout");
EC_STATIC_ASSERT(sizeof(EeNativeItemRequest)==384, "Boss item payout request layout");
EC_STATIC_ASSERT(sizeof(EeNativeItemPayout)==248, "Boss item payout projection layout");
EC_STATIC_ASSERT(sizeof(EeNativePayoutApi)==24, "Boss payout service layout");
#ifdef __cplusplus
}
#endif
#endif
