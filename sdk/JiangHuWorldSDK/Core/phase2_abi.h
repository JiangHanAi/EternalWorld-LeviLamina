#ifndef ETERNALSDK_PHASE2_ABI_H
#define ETERNALSDK_PHASE2_ABI_H

#include "core_abi.h"

/* Independent 1.8 service; the complete 1.1 through 1.7 prefixes are unchanged. Never replace or extend the stored 1.0 table in
 * place. Its complete 96-byte prefix and all original DTO layouts remain fixed.
 * Caller/context/capability values are Core-issued opaque, unpredictable IDs.
 * No public function issues trusted player identity, module scope or Owner.
 * 1.2 authorization accepts only an active Core-issued native invocation.
 * A registered module ID, native OP, a role snapshot or a supplied XUID grants
 * nothing. Core validates live context, capability, player session/role versions,
 * operation/target/asset/amount scope, budgets, expiry and revocation on every call.
 */
#define EC_PHASE2_SERVICE_ID "EternalCore.Phase2Api"
#define EC_PHASE2_API_MAJOR UINT32_C(1)
#define EC_PHASE2_API_MINOR UINT32_C(8)
#define EC_PHASE2_CLIENT_MIN_MINOR UINT32_C(3)
#define EC_PHASE2_STRUCT_VERSION UINT32_C(1)
#define EC_PHASE2_API_V1_1_SIZE UINT32_C(240)
#define EC_PHASE2_API_V1_2_SIZE UINT32_C(264)
#define EC_PHASE2_API_V1_3_SIZE UINT32_C(296)
#define EC_PHASE2_API_V1_4_SIZE UINT32_C(312)
#define EC_PHASE2_API_V1_5_SIZE UINT32_C(320)
#define EC_PHASE2_API_V1_6_SIZE UINT32_C(328)
#define EC_PHASE2_API_V1_7_SIZE UINT32_C(336)
#define EC_PHASE2_API_V1_8_SIZE UINT32_C(344)
#define EC_PHASE2_BANK_PAGE_SIZE UINT32_C(10)
#define EC_PHASE2_PRODUCTION_FEATURES UINT64_C(0)
#define EC_PHASE2_OUTBOX_TOPIC "core.outbox.changed"
/* Optional Commerce money transfer withholding. Both invocation authorization and
 * mutation carry reserved[0]=positive tax, reserved[1]=this tag. minor_units is
 * the gross debit. Zero both words for ordinary transfers. Older Core rejects
 * nonzero reserved words; never fall back to an untaxed submission. */
#define EC_P2_TRANSFER_WITHHOLD_V1 UINT64_C(0x4557544158000001)
/* Synchronous Content command authorization only. Use permission-check operation,
 * own subject as target, zero asset/role/amount and reserved[0]. Core checks
 * ContentManage against the current authenticated subject. No feature-bit
 * change, mutation permission or scoped role disclosure. Older Core rejects. */
#define EC_P2_CONTENT_MANAGE_V1 UINT64_C(0x4557434e00000001)
#define EC_PHASE2_MAX_NAME_UTF8_BYTES UINT32_C(128)
#define EC_PHASE2_MAX_OUTBOX_PAGE UINT32_C(100)

#define EC_P2_FEATURE_IDENTITY (UINT64_C(1)<<0)
#define EC_P2_FEATURE_ROLES (UINT64_C(1)<<1)
#define EC_P2_FEATURE_PERMISSIONS (UINT64_C(1)<<2)
#define EC_P2_FEATURE_ASSET_READ (UINT64_C(1)<<3)
#define EC_P2_FEATURE_ASSET_MUTATION (UINT64_C(1)<<4)
#define EC_P2_FEATURE_RECEIPTS (UINT64_C(1)<<5)
#define EC_P2_FEATURE_OUTBOX (UINT64_C(1)<<6)
#define EC_P2_FEATURE_OUTBOX_CONSUMERS (UINT64_C(1)<<7)
#define EC_P2_FEATURE_COIN_GIFT_ESCROW (UINT64_C(1)<<8)
#define EC_P2_FEATURE_SYSTEM_MARKET_DEBIT (UINT64_C(1)<<9)
#define EC_P2_FEATURE_ALL UINT64_C(1023)

#define EC_P2_ROLE_BUILD (UINT64_C(1)<<0)
#define EC_P2_ROLE_ECONOMY (UINT64_C(1)<<1)
#define EC_P2_ROLE_LAW (UINT64_C(1)<<2)
#define EC_P2_ROLE_CONTENT (UINT64_C(1)<<3)
#define EC_P2_ROLE_RESOURCES (UINT64_C(1)<<4)
#define EC_P2_ROLE_OPERATIONS (UINT64_C(1)<<5)
#define EC_P2_ROLE_OWNER (UINT64_C(1)<<6)
#define EC_P2_ROLE_ADMINISTRATOR (UINT64_C(1)<<7)
#define EC_P2_ROLE_CONTENT_MANAGER (UINT64_C(1)<<8)
#define EC_P2_ROLE_ECONOMY_MANAGER (UINT64_C(1)<<9)
#define EC_P2_ROLE_BUILDER (UINT64_C(1)<<10)
#define EC_P2_ROLE_MODERATOR (UINT64_C(1)<<11)
#define EC_P2_ROLE_PLAYER (UINT64_C(1)<<12)
#define EC_P2_ROLE_ALL UINT64_C(8191)
#define EC_P2_ROLE_MUTABLE_ALL UINT64_C(4031)

/* Host-approved module capabilities are a separate, intersecting boundary.
 * They never substitute for player authorization, request scope or budgets. */
#define EC_MODULE_CAP_PLAYER_READ (UINT64_C(1)<<0)
#define EC_MODULE_CAP_PERMISSION_CHECK (UINT64_C(1)<<1)
#define EC_MODULE_CAP_MONEY (UINT64_C(1)<<2)
#define EC_MODULE_CAP_REPUTATION (UINT64_C(1)<<3)
#define EC_MODULE_CAP_AUDIT (UINT64_C(1)<<4)
#define EC_MODULE_CAP_EVENTS (UINT64_C(1)<<5)
#define EC_MODULE_CAP_ALL UINT64_C(63)
#define EC_MODULE_CAP_PLAYER_READ_NAME "core.player.read.v1"
#define EC_MODULE_CAP_PERMISSION_CHECK_NAME "core.permission.check.v1"
#define EC_MODULE_CAP_MONEY_NAME "core.transaction.money.v1"
#define EC_MODULE_CAP_REPUTATION_NAME "core.transaction.reputation.v1"
#define EC_MODULE_CAP_AUDIT_NAME "core.audit.write.v1"
#define EC_MODULE_CAP_EVENTS_NAME "core.events.v1"

enum {
    EC_P2_OP_IDENTITY_READ=1, EC_P2_OP_ROLE_READ=2,
    EC_P2_OP_PERMISSION_CHECK=3, EC_P2_OP_ASSET_READ=4,
    EC_P2_OP_ASSET_ADD=5, EC_P2_OP_ASSET_DEDUCT=6,
    EC_P2_OP_TRANSFER=7, EC_P2_OP_ROLE_GRANT=8,
    EC_P2_OP_ROLE_REVOKE=9, EC_P2_OP_RECEIPT_READ=10,
    EC_P2_OP_OUTBOX_READ=11,
    EC_P2_ASSET_NONE=0, EC_P2_ASSET_MONEY=1, EC_P2_ASSET_REPUTATION=2,
    EC_P2_IDENTITY_ONLINE=1, EC_P2_IDENTITY_OWNER=2,
    EC_P2_IDENTITY_NATIVE_OP=4, EC_P2_IDENTITY_SYNTHETIC=8,
    EC_P2_SUBMISSION_REPLAYED=1,
    EC_P2_OUTBOX_ASSET_CHANGED=1, EC_P2_OUTBOX_ROLE_CHANGED=2
};
/* Permission mask uses bit (operation - 1). Unknown bits must be rejected. */
#define EC_P2_PERMISSION_ALL UINT64_C(2047)
#define EC_P2_ASSET_MASK_MONEY (UINT64_C(1)<<0)
#define EC_P2_ASSET_MASK_REPUTATION (UINT64_C(1)<<1)

#ifdef __cplusplus
extern "C" {
#endif
#pragma pack(push, 8)
typedef EcId128 EcCallerContext;
typedef EcId128 EcPlayerId;
typedef EcId128 EcRequestId;
typedef EcId128 EcInvocationToken;
typedef EcId128 EcConsumerHandle;
typedef EcId128 EcDeliveryToken;
#define EC_P2_INVOCATION_DEVELOPMENT_ONLY UINT32_C(1)
#define EC_P2_CAPABILITY_DEVELOPMENT_ONLY UINT32_C(1)

typedef struct EcPhase2RequestMeta {
    /* When embedded at offset zero, size describes the COMPLETE request, not
     * sizeof(EcPhase2RequestMeta). Each endpoint validates its exact DTO size. */
    uint32_t struct_size;
    uint32_t struct_version;
    EcCallerContext caller_context;
    EcCapability capability;
    EcRequestId request_id;
    EcIdempotencyKey idempotency_key;
    uint64_t expected_revision;
    uint64_t reserved;
} EcPhase2RequestMeta;

/* Read-only requests may leave request/idempotency IDs zero. Mutations require
 * nonzero IDs. Core owns the fixed idempotency namespace, verified actor and
 * registered caller binding; callers cannot select those namespace components.
 * expected_revision=0 means no precondition only when the issued scope allows it.
 */
typedef struct EcPhase2QueryRequest {
    EcPhase2RequestMeta meta;
    EcPlayerId target;
    uint64_t reserved;
} EcPhase2QueryRequest;

typedef struct EcPhase2AssetRequest {
    EcPhase2RequestMeta meta;
    EcPlayerId target;
    uint32_t asset;
    uint32_t reserved0;
    uint64_t reserved1;
} EcPhase2AssetRequest;

typedef struct EcPhase2PermissionRequest {
    EcPhase2RequestMeta meta;
    EcPlayerId subject;
    EcPlayerId target;
    uint32_t operation;
    uint32_t asset;
    int64_t minor_units;
    uint64_t role_mask;
    uint64_t reserved;
} EcPhase2PermissionRequest;

typedef struct EcPhase2MutationRequest {
    EcPhase2RequestMeta meta;
    EcPlayerId target; /* Transfer debit account; must match authorized scope. */
    EcPlayerId recipient; /* Transfer only; zero for other operations. */
    uint32_t operation;
    uint32_t asset;
    int64_t minor_units; /* Positive ADD/DEDUCT/TRANSFER; zero for role changes. */
    uint64_t role_mask; /* Exactly one mutable role bit for GRANT/REVOKE. */
    EcUtf8View reason; /* Required valid UTF-8, 1..256 bytes, no NUL/controls. */
    uint64_t reserved[2];
} EcPhase2MutationRequest;

/* Money uses 100 minor units per liang. Reputation uses indivisible integers,
 * is not money, and cannot be transferred. No Commerce tax rule is defined here.
 * Owner is informational/configured; Player is implicit/read-only. Neither is
 * mutable through this API. Irrelevant fields must be zero. Flags/revisions are information,
 * never bearer grants. PlayerId is persistent Core identity, not an address.
 */
typedef struct EcPhase2IdentitySnapshot {
    uint32_t struct_size;
    uint32_t struct_version;
    EcPlayerId player_id;
    EcUuid uuid; /* Canonical UUID bytes authenticated by the native ingress. */
    uint64_t xuid;
    uint64_t first_seen_unix_ms;
    uint64_t last_seen_unix_ms;
    uint64_t identity_revision;
    uint64_t role_revision;
    uint64_t session_generation;
    uint32_t flags;
    uint32_t reserved0;
    uint64_t reserved1;
} EcPhase2IdentitySnapshot;

typedef struct EcPhase2RoleSnapshot {
    uint32_t struct_size;
    uint32_t struct_version;
    EcPlayerId player_id;
    uint64_t role_mask;
    uint64_t permission_mask;
    uint64_t role_revision;
    uint32_t flags;
    uint32_t reserved0;
    uint64_t reserved1;
} EcPhase2RoleSnapshot;

typedef struct EcPhase2AssetSnapshot {
    uint32_t struct_size;
    uint32_t struct_version;
    EcPlayerId player_id;
    uint32_t asset;
    uint32_t flags;
    int64_t minor_units;
    uint64_t account_revision;
    uint64_t reserved;
} EcPhase2AssetSnapshot;

typedef struct EcPhase2PermissionDecision {
    uint32_t struct_size;
    uint32_t struct_version;
    EcPlayerId subject;
    uint32_t allowed;
    EcStatus result;
    uint64_t role_revision;
    uint64_t identity_revision;
    uint64_t session_generation;
    uint64_t reserved;
} EcPhase2PermissionDecision;

typedef struct EcPhase2FeatureInfo {
    uint32_t struct_size;
    uint32_t struct_version;
    uint64_t enabled; /* Production only; initially zero until real validation. */
    uint64_t implemented;
    uint64_t development_only; /* NOT a grant or a production feature fallback. */
    uint64_t instance_epoch;
    uint32_t lifecycle;
    uint32_t domain_thread_model;
    uint64_t reserved[2];
} EcPhase2FeatureInfo;

typedef struct EcPhase2Submission {
    uint32_t struct_size;
    uint32_t struct_version;
    EcReceiptId receipt_id;
    EcRequestId request_id;
    uint32_t state;
    EcStatus result;
    uint32_t flags;
    uint32_t reserved0;
    uint64_t accepted_at_unix_ms;
    uint64_t reserved1;
} EcPhase2Submission;

/* Isolated, Commerce-only receipt profile: receipt_id is the original
 * Commerce purchase REQUEST/key. Successful results omit balances and are
 * based on the original committed receipt and both coin ledger entries.
 * Unknown tagged requests fail closed on older providers. */
#define EC_P2_RECEIPT_CONSIGNMENT_BUY_V1 UINT64_C(0x4557434f4e535601)
typedef struct EcPhase2ReceiptRequest {
    EcPhase2RequestMeta meta;
    EcReceiptId receipt_id;
    uint64_t reserved;
} EcPhase2ReceiptRequest;

typedef struct EcPhase2Receipt {
    uint32_t struct_size;
    uint32_t struct_version;
    EcReceiptId receipt_id;
    EcRequestId request_id;
    uint32_t state;
    EcStatus result;
    uint32_t operation;
    uint32_t asset;
    EcPlayerId target;
    EcPlayerId recipient;
    int64_t minor_units;
    uint64_t role_mask;
    int64_t target_balance;
    int64_t recipient_balance;
    uint64_t target_revision;
    uint64_t recipient_revision;
    uint64_t ledger_revision;
    uint64_t audit_revision;
    uint64_t completed_at_unix_ms;
    uint32_t flags;
    uint32_t reserved0;
    uint64_t reserved1;
} EcPhase2Receipt;

typedef struct EcPhase2OutboxRequest {
    EcPhase2RequestMeta meta;
    uint64_t after_event_id;
    uint32_t limit; /* 1..100. Core also filters rows by current authorization. */
    uint32_t reserved0;
    uint64_t reserved1;
} EcPhase2OutboxRequest;

typedef struct EcPhase2OutboxEvent {
    uint32_t struct_size;
    uint32_t struct_version;
    uint64_t event_id;
    EcReceiptId receipt_id;
    EcRequestId request_id;
    EcPlayerId target;
    uint32_t asset;
    uint32_t type;
    int64_t authoritative_balance;
    uint64_t account_revision;
    uint64_t occurred_at_unix_ms;
    uint64_t reserved;
} EcPhase2OutboxEvent;

typedef struct EcPhase2OutboxBuffer {
    uint32_t struct_size;
    uint32_t struct_version;
    EcPhase2OutboxEvent* data; /* Caller-owned; Host/Core never free this buffer. */
    uint32_t capacity;
    uint32_t count;
    uint32_t required;
    uint32_t reserved0;
    uint64_t next_event_id;
    uint64_t reserved1;
} EcPhase2OutboxBuffer;

/* Host's general EventBus is not an authorization boundary. Only this minimal
 * notification may be broadcast. Never publish full identities/balances/tokens
 * in it. Authorized consumers query their own pending rows. Publication is never
 * an implicit acknowledgement. Since API 1.3 an
 * operator-approved module consumer may ACK only its Core-issued delivery token.
 */
typedef struct EcPhase2OutboxNotice {
    uint32_t struct_size;
    uint32_t struct_version;
    uint64_t event_cursor;
    uint64_t instance_epoch;
    uint64_t reserved;
} EcPhase2OutboxNotice;

typedef EcStatus (EC_CALL *EcGetPhase2FeaturesFn)(EcPhase2FeatureInfo*) EC_NOEXCEPT;
typedef EcStatus (EC_CALL *EcReadPhase2IdentityFn)(const EcPhase2QueryRequest*, EcPhase2IdentitySnapshot*, EcUtf8Buffer*) EC_NOEXCEPT;
typedef EcStatus (EC_CALL *EcReadPhase2RolesFn)(const EcPhase2QueryRequest*, EcPhase2RoleSnapshot*) EC_NOEXCEPT;
typedef EcStatus (EC_CALL *EcCheckPhase2PermissionFn)(const EcPhase2PermissionRequest*, EcPhase2PermissionDecision*) EC_NOEXCEPT;
typedef EcStatus (EC_CALL *EcReadPhase2AssetFn)(const EcPhase2AssetRequest*, EcPhase2AssetSnapshot*) EC_NOEXCEPT;
typedef EcStatus (EC_CALL *EcSubmitPhase2MutationFn)(const EcPhase2MutationRequest*, EcPhase2Submission*) EC_NOEXCEPT;
typedef EcStatus (EC_CALL *EcPollPhase2ReceiptFn)(const EcPhase2ReceiptRequest*, EcPhase2Receipt*) EC_NOEXCEPT;
typedef EcStatus (EC_CALL *EcReadPhase2OutboxFn)(const EcPhase2OutboxRequest*, EcPhase2OutboxBuffer*) EC_NOEXCEPT;

/* Core-only synchronous dispatch from a genuine authenticated Native invocation.
 * All Invocation values/arguments are borrowed for this callback only. The
 * token stops accepting authorization requests when the callback returns.
 * Issued capabilities may live until their Core expiry/revocation. Neither the
 * informational fields nor development flags are bearer authority by themselves.
 */
typedef struct EcPhase2Invocation {
    uint32_t struct_size,struct_version;
    EcInvocationToken invocation;
    EcCallerContext caller_context;
    EcPlayerId subject;
    EcRequestId request_id;
    uint64_t identity_revision,permission_revision,session_generation;
    uint64_t module_generation,issued_at_steady_ms,expires_at_steady_ms;
    EcUtf8View arguments;
    uint32_t flags,reserved0;
    uint64_t reserved1;
} EcPhase2Invocation;
typedef EcStatus (EC_CALL *EcPhase2CommandCallback)(void* user,const EcPhase2Invocation*,EcUtf8Buffer* reply) EC_NOEXCEPT;
/* reply is caller/Core-owned fixed storage. Callback must not replace its data
 * or capacity, must set required (including NUL) when writing, and must return
 * without throwing. Route removal while its callback is active returns CONFLICT;
 * retry after return before releasing user. Core Disable/revoke during dispatch
 * also refuses cleanup; callbacks may not unload their own image. */
typedef struct EcPhase2CommandRouteRequest {
    uint32_t struct_size,struct_version;
    EcCallerContext caller_context;
    EcUtf8View route_id; /* Lowercase ASCII letters/digits/_/-; 1..64 bytes. */
    uint64_t operation_mask; /* Nonzero subset of operation bits (operation-1). */
    EcPhase2CommandCallback callback;
    void* user; /* Consumer-owned until unregister + all active callbacks return. */
    uint64_t reserved;
} EcPhase2CommandRouteRequest;
typedef struct EcPhase2RouteRemovalRequest {
    uint32_t struct_size,struct_version;
    EcCallerContext caller_context;
    EcUtf8View route_id;
    uint64_t reserved;
} EcPhase2RouteRemovalRequest;
/* No subject/XUID/Owner input: Core resolves the real subject from invocation.
 * Context and token must belong to this exact module generation. Zero revision
 * is permitted only if the Core-issued resulting capability permits it. */
typedef struct EcPhase2InvocationAuthorization {
    uint32_t struct_size,struct_version;
    EcCallerContext caller_context;
    EcInvocationToken invocation;
    EcPlayerId target,recipient;
    uint32_t operation,asset;
    int64_t minor_units;
    uint64_t role_mask,expected_revision;
    uint64_t reserved[2];
} EcPhase2InvocationAuthorization;
typedef struct EcPhase2InvocationGrant {
    uint32_t struct_size,struct_version;
    EcCapability capability;
    EcPlayerId subject;
    uint64_t issued_at_steady_ms,expires_at_steady_ms,caller_generation;
    uint32_t flags,reserved0;
    uint64_t reserved1;
} EcPhase2InvocationGrant;
typedef EcStatus (EC_CALL *EcRegisterCommandRouteFn)(const EcPhase2CommandRouteRequest*) EC_NOEXCEPT;
typedef EcStatus (EC_CALL *EcUnregisterCommandRouteFn)(const EcPhase2RouteRemovalRequest*) EC_NOEXCEPT;
typedef EcStatus (EC_CALL *EcAuthorizeInvocationFn)(const EcPhase2InvocationAuthorization*,EcPhase2InvocationGrant*) EC_NOEXCEPT;

/* Background consumers use an operator-approved module scope, never a claimed
 * player/OP. Core requires both Events and Audit capabilities and binds names
 * internally to the actual module. Consumer/delivery handles are ephemeral;
 * persist only the local consumer key and event IDs used by your own dedup DB.
 * Commit the consumer's effect and dedup record atomically BEFORE ACK. Host
 * notifications are advisory cursor hints, not proof of delivery or an ACK. */
typedef struct EcPhase2ConsumerRegistrationRequest {
    uint32_t struct_size,struct_version;
    EcCallerContext caller_context;
    EcUtf8View local_key; /* Lowercase ASCII letters/digits/_/-; 1..32 bytes. */
    uint64_t reserved;
} EcPhase2ConsumerRegistrationRequest;
typedef struct EcPhase2ConsumerRegistration {
    uint32_t struct_size,struct_version;
    EcConsumerHandle consumer;
    uint64_t caller_generation,instance_epoch;
    uint64_t reserved[2];
} EcPhase2ConsumerRegistration;
typedef struct EcPhase2ConsumerQueryRequest {
    uint32_t struct_size,struct_version;
    EcCallerContext caller_context;
    EcConsumerHandle consumer;
    uint32_t limit,reserved0; /* 1..100; only pending/retry-due events, ID order. */
    uint64_t reserved1;
} EcPhase2ConsumerQueryRequest;
enum {EC_P2_DELIVERY_PENDING=1,EC_P2_DELIVERY_RETRY=2,EC_P2_DELIVERY_OFFLINE=3};
typedef struct EcPhase2ConsumerEvent {
    EcPhase2OutboxEvent event; /* Original event identity + current Core projection. */
    EcDeliveryToken delivery; /* Core-issued, bound to this consumer/event/generation. */
    uint64_t retry_count,next_attempt_at_unix_ms;
    uint32_t delivery_state,reserved;
} EcPhase2ConsumerEvent;
typedef struct EcPhase2ConsumerBuffer {
    uint32_t struct_size,struct_version;
    EcPhase2ConsumerEvent* data; /* Caller-owned; capacity must be <=100. */
    uint32_t capacity,count,required,reserved0;
    uint64_t last_event_id,reserved1;
} EcPhase2ConsumerBuffer;
typedef struct EcPhase2ConsumerEventRequest {
    uint32_t struct_size,struct_version;
    EcCallerContext caller_context;
    EcConsumerHandle consumer;
    EcDeliveryToken delivery;
    uint64_t event_id;
    EcRequestId request_id; /* Nonzero diagnostic attribution; ACK is idempotent. */
    uint64_t reserved;
} EcPhase2ConsumerEventRequest;
typedef struct EcPhase2ConsumerRetryRequest {
    uint32_t struct_size,struct_version;
    EcCallerContext caller_context;
    EcConsumerHandle consumer;
    EcDeliveryToken delivery;
    uint64_t event_id;
    EcRequestId request_id;
    uint64_t delay_ms; /* 0..86400000; persisted wall-clock schedule. */
    EcUtf8View error; /* Required UTF-8 1..512 bytes, no NUL/controls. */
    uint64_t reserved[2];
} EcPhase2ConsumerRetryRequest;
typedef EcStatus (EC_CALL *EcRegisterConsumerFn)(const EcPhase2ConsumerRegistrationRequest*,EcPhase2ConsumerRegistration*) EC_NOEXCEPT;
typedef EcStatus (EC_CALL *EcQueryConsumerFn)(const EcPhase2ConsumerQueryRequest*,EcPhase2ConsumerBuffer*) EC_NOEXCEPT;
typedef EcStatus (EC_CALL *EcAckConsumerEventFn)(const EcPhase2ConsumerEventRequest*) EC_NOEXCEPT;
typedef EcStatus (EC_CALL *EcRetryConsumerEventFn)(const EcPhase2ConsumerRetryRequest*) EC_NOEXCEPT;
typedef struct EternalCorePhase2ApiV1_1 {
    EternalCoreApi v1_0; /* Unmodified 96-byte legacy table, including features=0. */
    uint32_t struct_size;
    uint32_t struct_version;
    uint32_t api_major;
    uint32_t api_minor;
    EcCallerContext caller_context; /* Zero on unbound discovery/diagnostic table. */
    uint64_t caller_generation;
    uint64_t instance_epoch;
    EcGetPhase2FeaturesFn get_phase2_features;
    EcReadPhase2IdentityFn read_identity_v2;
    EcReadPhase2RolesFn read_roles;
    EcCheckPhase2PermissionFn check_permission;
    EcReadPhase2AssetFn read_asset;
    EcSubmitPhase2MutationFn submit_mutation;
    EcPollPhase2ReceiptFn poll_receipt_v2;
    EcReadPhase2OutboxFn read_outbox;
    uint64_t reserved[4];
} EternalCorePhase2ApiV1_1;

typedef struct EternalCorePhase2ApiV1_2 {
    EternalCoreApi v1_0; /* Unmodified 96-byte legacy table, including features=0. */
    uint32_t struct_size;
    uint32_t struct_version;
    uint32_t api_major;
    uint32_t api_minor;
    EcCallerContext caller_context; /* Zero on unbound discovery/diagnostic table. */
    uint64_t caller_generation;
    uint64_t instance_epoch;
    EcGetPhase2FeaturesFn get_phase2_features;
    EcReadPhase2IdentityFn read_identity_v2;
    EcReadPhase2RolesFn read_roles;
    EcCheckPhase2PermissionFn check_permission;
    EcReadPhase2AssetFn read_asset;
    EcSubmitPhase2MutationFn submit_mutation;
    EcPollPhase2ReceiptFn poll_receipt_v2;
    EcReadPhase2OutboxFn read_outbox;
    uint64_t reserved[4];
    EcRegisterCommandRouteFn register_command_route;
    EcUnregisterCommandRouteFn unregister_command_route;
    EcAuthorizeInvocationFn authorize_invocation;
} EternalCorePhase2ApiV1_2;

typedef struct EternalCorePhase2ApiV1_3 {
    EternalCoreApi v1_0; /* Unmodified 96-byte legacy table, including features=0. */
    uint32_t struct_size;
    uint32_t struct_version;
    uint32_t api_major;
    uint32_t api_minor;
    EcCallerContext caller_context; /* Zero on unbound discovery/diagnostic table. */
    uint64_t caller_generation;
    uint64_t instance_epoch;
    EcGetPhase2FeaturesFn get_phase2_features;
    EcReadPhase2IdentityFn read_identity_v2;
    EcReadPhase2RolesFn read_roles;
    EcCheckPhase2PermissionFn check_permission;
    EcReadPhase2AssetFn read_asset;
    EcSubmitPhase2MutationFn submit_mutation;
    EcPollPhase2ReceiptFn poll_receipt_v2;
    EcReadPhase2OutboxFn read_outbox;
    uint64_t reserved[4];
    EcRegisterCommandRouteFn register_command_route;
    EcUnregisterCommandRouteFn unregister_command_route;
    EcAuthorizeInvocationFn authorize_invocation;
    EcRegisterConsumerFn register_consumer;
    EcQueryConsumerFn query_consumer;
    EcAckConsumerEventFn ack_consumer_event;
    EcRetryConsumerEventFn retry_consumer_event;
} EternalCorePhase2ApiV1_3;

/* 1.4 read-only bank projections. Both use an ASSET_READ grant for the
 * authenticated subject's own MONEY account. No arbitrary account lookup,
 * balances of other players, UUIDs, peer data, transaction IDs or reasons.
 * Leader names require player-read scope as well. Count is at most 10.
 * Caller owns the complete fixed-size output, including the UTF-8 bytes. */
typedef struct EcPhase2CoinLeader {
    uint32_t name_length; /* 1..128 bytes, not NUL terminated. */
    char name[EC_PHASE2_MAX_NAME_UTF8_BYTES];
} EcPhase2CoinLeader;
typedef struct EcPhase2CoinLeaders {
    uint32_t struct_size,struct_version,count,reserved;
    EcPhase2CoinLeader rows[EC_PHASE2_BANK_PAGE_SIZE]; /* Coin DESC; names can repeat. */
} EcPhase2CoinLeaders;
typedef struct EcPhase2CoinEntry {
    int64_t created_at_unix_ms,delta,balance_after; /* Signed minor units. */
} EcPhase2CoinEntry;
typedef struct EcPhase2CoinLedger {
    uint32_t struct_size,struct_version,count,reserved;
    EcPhase2CoinEntry rows[EC_PHASE2_BANK_PAGE_SIZE]; /* Most recent committed entries first. */
} EcPhase2CoinLedger;
typedef EcStatus (EC_CALL *EcReadPhase2CoinLeadersFn)(const EcPhase2AssetRequest*,EcPhase2CoinLeaders*) EC_NOEXCEPT;
typedef EcStatus (EC_CALL *EcReadPhase2CoinLedgerFn)(const EcPhase2AssetRequest*,EcPhase2CoinLedger*) EC_NOEXCEPT;
/* 1.5: executes the exact Commerce gift/gift-claim arguments captured by
 * Core from the authenticated live invocation. No generic debit, credit,
 * wallet recipient, amount, synthetic invocation or forced expiry input. */
typedef struct EcPhase2CoinGiftRequest {
    uint32_t struct_size,struct_version;
    EcCallerContext caller_context;
    EcInvocationToken invocation;
    uint64_t reserved;
} EcPhase2CoinGiftRequest;
typedef struct EcPhase2CoinGiftResult {
    uint32_t struct_size,struct_version;
    EcId128 gift_id;
    EcId128 receipt_id;
    int64_t principal_minor,fee_minor;
    uint64_t expires_at_unix_ms;
    uint32_t flags,reserved;
} EcPhase2CoinGiftResult;
typedef EcStatus (EC_CALL *EcSubmitCoinGiftFn)(const EcPhase2CoinGiftRequest*,EcPhase2CoinGiftResult*) EC_NOEXCEPT;
/* 1.6 validates a particular native Commerce market-buy invocation. Core
 * reads the confirmed SKU, quantity and positive total from its own ticket.
 * This only debits the current authenticated buyer; there is no recipient,
 * price override or manual debit capability in this interface. Commerce
 * must first verify and persist its operator-reviewed offer. */
typedef struct EcPhase2MarketDebitRequest {
    uint32_t struct_size,struct_version;
    EcCallerContext caller_context;
    EcInvocationToken invocation;
    uint64_t reserved;
} EcPhase2MarketDebitRequest;
typedef struct EcPhase2MarketDebitResult {
    uint32_t struct_size,struct_version;
    EcId128 receipt_id;
    int64_t minor_units;
    uint32_t flags,reserved;
} EcPhase2MarketDebitResult;
typedef EcStatus (EC_CALL *EcSubmitMarketDebitFn)(const EcPhase2MarketDebitRequest*,EcPhase2MarketDebitResult*) EC_NOEXCEPT;
/* 1.7 reads only the original transaction for a live Commerce "market receipt
 * <orderId>", "market recover <orderId>" or "market close-rejected <orderId>"
 * invocation. The Core ticket supplies the account and order. This function
 * does not perform recovery or record any closure.
 * The expected quote data are checked against that exact stored request; they
 * cannot authorize a mutation. EC_NOT_FOUND means no transaction on that key;
 * EC_OK returns a durable COMMITTED or REJECTED result, never a queued receipt. */
typedef struct EcPhase2MarketReceiptRequest {
    uint32_t struct_size,struct_version;
    EcCallerContext caller_context;
    EcInvocationToken invocation;
    EcUtf8View expected_item;
    int64_t expected_quantity,expected_total_minor;
    uint64_t reserved;
} EcPhase2MarketReceiptRequest;
typedef struct EcPhase2MarketReceiptResult {
    uint32_t struct_size,struct_version;
    EcReceiptId receipt_id;
    int64_t minor_units; /* Actual deduction magnitude; zero for REJECTED. */
    uint32_t state;
    EcStatus result; /* EC_OK for committed, original Core rejection otherwise. */
} EcPhase2MarketReceiptResult;
typedef EcStatus (EC_CALL *EcReadMarketDebitReceiptFn)(const EcPhase2MarketReceiptRequest*,EcPhase2MarketReceiptResult*) EC_NOEXCEPT;
/* Existing durable acquisition key namespace: high word tag, low word order ID.
 * This value predates the 1.8 reader; never substitute it for legacy order keys. */
#define EC_PHASE2_ACQUISITION_KEY_DOMAIN UINT64_C(0x4557414351563101)
/* 1.8: limited proof of an existing positive Commerce acquisition credit.
 * Explicit close-rejected invocations in newer providers may instead verify
 * the original overflow refusal; only that command uses minor_units=0.
 * The authenticated Owner's current Commerce invocation supplies the order and
 * original actor scope. Expected seller and amount only compare against the stored
 * request and ledger; no exposed target balance, replay or money authorization.
 * The Commerce approval mode is retained in Commerce, not in the historical credit.
 * A missing, rejected, legacy, or inconsistent record is not committed proof. */
typedef struct EcPhase2AcquisitionReceiptRequest {
    uint32_t struct_size,struct_version;
    EcCallerContext caller_context;
    EcInvocationToken invocation;
    EcPlayerId expected_seller;
    int64_t expected_minor_units;
    uint64_t reserved;
} EcPhase2AcquisitionReceiptRequest;
typedef struct EcPhase2AcquisitionReceiptResult {
    uint32_t struct_size,struct_version;
    EcReceiptId receipt_id;
    EcId128 original_request_id;
    uint64_t completed_at_unix_ms;
    int64_t minor_units;
} EcPhase2AcquisitionReceiptResult;
typedef EcStatus (EC_CALL *EcReadAcquisitionCreditFn)(const EcPhase2AcquisitionReceiptRequest*,
    EcPhase2AcquisitionReceiptResult*) EC_NOEXCEPT;
typedef struct EternalCorePhase2Api {
    EternalCoreApi v1_0; /* Unmodified 96-byte legacy table, including features=0. */
    uint32_t struct_size;
    uint32_t struct_version;
    uint32_t api_major;
    uint32_t api_minor;
    EcCallerContext caller_context; /* Zero on unbound discovery/diagnostic table. */
    uint64_t caller_generation;
    uint64_t instance_epoch;
    EcGetPhase2FeaturesFn get_phase2_features;
    EcReadPhase2IdentityFn read_identity_v2;
    EcReadPhase2RolesFn read_roles;
    EcCheckPhase2PermissionFn check_permission;
    EcReadPhase2AssetFn read_asset;
    EcSubmitPhase2MutationFn submit_mutation;
    EcPollPhase2ReceiptFn poll_receipt_v2;
    EcReadPhase2OutboxFn read_outbox;
    uint64_t reserved[4];
    EcRegisterCommandRouteFn register_command_route;
    EcUnregisterCommandRouteFn unregister_command_route;
    EcAuthorizeInvocationFn authorize_invocation;
    EcRegisterConsumerFn register_consumer;
    EcQueryConsumerFn query_consumer;
    EcAckConsumerEventFn ack_consumer_event;
    EcRetryConsumerEventFn retry_consumer_event;
    EcReadPhase2CoinLeadersFn read_coin_leaders;
    EcReadPhase2CoinLedgerFn read_coin_ledger;
    EcSubmitCoinGiftFn submit_coin_gift;
    EcSubmitMarketDebitFn submit_market_debit;
    EcReadMarketDebitReceiptFn read_market_debit_receipt;
    EcReadAcquisitionCreditFn read_acquisition_credit;
} EternalCorePhase2Api;

/* Core owns a scoped table until that module binding is revoked/disabled or Core
 * disables. The consumer must discard the pointer and tokens on Disable and
 * rediscover after Enable. Never save pointers in persistent data. A shared
 * table/caller string cannot create a scoped binding. Native private ingress
 * plus the Host's authenticated Node query path must establish it first.
 */
#pragma pack(pop)
EC_STATIC_ASSERT(sizeof(EcPhase2RequestMeta)==88, "Phase2 metadata layout");
EC_STATIC_ASSERT(sizeof(EcPhase2QueryRequest)==112, "Phase2 query layout");
EC_STATIC_ASSERT(sizeof(EcPhase2AssetRequest)==120, "Phase2 asset request layout");
EC_STATIC_ASSERT(sizeof(EcPhase2PermissionRequest)==152, "Phase2 permission request layout");
EC_STATIC_ASSERT(sizeof(EcPhase2MutationRequest)==176, "Phase2 mutation layout");
EC_STATIC_ASSERT(sizeof(EcPhase2IdentitySnapshot)==104, "Phase2 identity layout");
EC_STATIC_ASSERT(sizeof(EcPhase2RoleSnapshot)==64, "Phase2 roles layout");
EC_STATIC_ASSERT(sizeof(EcPhase2AssetSnapshot)==56, "Phase2 asset snapshot layout");
EC_STATIC_ASSERT(sizeof(EcPhase2PermissionDecision)==64, "Phase2 permission decision layout");
EC_STATIC_ASSERT(sizeof(EcPhase2FeatureInfo)==64, "Phase2 feature layout");
EC_STATIC_ASSERT(sizeof(EcPhase2Submission)==72, "Phase2 submission layout");
EC_STATIC_ASSERT(sizeof(EcPhase2ReceiptRequest)==112, "Phase2 receipt request layout");
EC_STATIC_ASSERT(sizeof(EcPhase2Receipt)==176, "Phase2 receipt layout");
EC_STATIC_ASSERT(sizeof(EcPhase2OutboxRequest)==112, "Phase2 outbox request layout");
EC_STATIC_ASSERT(sizeof(EcPhase2OutboxEvent)==104, "Phase2 outbox event layout");
EC_STATIC_ASSERT(sizeof(EcPhase2OutboxBuffer)==48, "Phase2 outbox buffer layout");
EC_STATIC_ASSERT(sizeof(EcPhase2OutboxNotice)==32, "Phase2 outbox notice layout");
EC_STATIC_ASSERT(sizeof(EternalCorePhase2ApiV1_1)==240, "Phase2 1.1 prefix layout");
EC_STATIC_ASSERT(sizeof(EternalCorePhase2ApiV1_2)==264, "Phase2 1.2 prefix layout");
EC_STATIC_ASSERT(sizeof(EternalCorePhase2ApiV1_3)==296, "Phase2 1.3 prefix layout");
EC_STATIC_ASSERT(sizeof(EternalCorePhase2Api)==EC_PHASE2_API_V1_8_SIZE, "Phase2 1.8 independent table layout");
EC_STATIC_ASSERT(offsetof(EternalCorePhase2Api,read_acquisition_credit)==EC_PHASE2_API_V1_7_SIZE, "Phase2 1.7 prefix unchanged");
EC_STATIC_ASSERT(sizeof(EcPhase2AcquisitionReceiptRequest)==72, "Acquisition receipt request");
EC_STATIC_ASSERT(sizeof(EcPhase2AcquisitionReceiptResult)==56, "Acquisition receipt result");
EC_STATIC_ASSERT(offsetof(EternalCorePhase2Api,read_market_debit_receipt)==EC_PHASE2_API_V1_6_SIZE, "Phase2 1.7 appends after full 1.6 prefix");
EC_STATIC_ASSERT(sizeof(EcPhase2MarketReceiptRequest)==80, "System market receipt request");
EC_STATIC_ASSERT(sizeof(EcPhase2MarketReceiptResult)==40, "System market receipt result");
EC_STATIC_ASSERT(offsetof(EternalCorePhase2Api,submit_coin_gift)==312, "Phase2 1.5 appends after full 1.4 prefix");
EC_STATIC_ASSERT(offsetof(EternalCorePhase2Api,submit_market_debit)==320, "Phase2 1.6 appends after full 1.5 prefix");
EC_STATIC_ASSERT(sizeof(EcPhase2MarketDebitRequest)==48, "System market debit request");
EC_STATIC_ASSERT(sizeof(EcPhase2MarketDebitResult)==40, "System market debit result");
EC_STATIC_ASSERT(sizeof(EcPhase2CoinGiftRequest)==48, "Coin gift request");
EC_STATIC_ASSERT(sizeof(EcPhase2CoinGiftResult)==72, "Coin gift result");
EC_STATIC_ASSERT(offsetof(EternalCorePhase2Api,read_coin_leaders)==296, "Phase2 1.4 appends after full 1.3 prefix");
EC_STATIC_ASSERT(sizeof(EcPhase2CoinLeaders)==1336, "Bank leader names layout");
EC_STATIC_ASSERT(sizeof(EcPhase2CoinLedger)==256, "Bank self ledger layout");
EC_STATIC_ASSERT(offsetof(EternalCorePhase2Api,register_consumer)==264, "Phase2 1.3 appends after full 1.2 prefix");
EC_STATIC_ASSERT(sizeof(EcPhase2ConsumerRegistrationRequest)==48, "Consumer registration request");
EC_STATIC_ASSERT(sizeof(EcPhase2ConsumerRegistration)==56, "Consumer registration result");
EC_STATIC_ASSERT(sizeof(EcPhase2ConsumerQueryRequest)==56, "Consumer query request");
EC_STATIC_ASSERT(sizeof(EcPhase2ConsumerEvent)==144, "Consumer event layout");
EC_STATIC_ASSERT(sizeof(EcPhase2ConsumerBuffer)==48, "Consumer buffer layout");
EC_STATIC_ASSERT(sizeof(EcPhase2ConsumerEventRequest)==88, "Consumer ACK request");
EC_STATIC_ASSERT(sizeof(EcPhase2ConsumerRetryRequest)==120, "Consumer retry request");
EC_STATIC_ASSERT(offsetof(EternalCorePhase2Api,register_command_route)==240, "Phase2 1.2 appends after full 1.1 prefix");
EC_STATIC_ASSERT(sizeof(EcPhase2Invocation)==152, "Invocation layout");
EC_STATIC_ASSERT(sizeof(EcPhase2CommandRouteRequest)==72, "Command route layout");
EC_STATIC_ASSERT(sizeof(EcPhase2RouteRemovalRequest)==48, "Route removal layout");
EC_STATIC_ASSERT(sizeof(EcPhase2InvocationAuthorization)==120, "Invocation authorization layout");
EC_STATIC_ASSERT(sizeof(EcPhase2InvocationGrant)==80, "Invocation grant layout");
EC_STATIC_ASSERT(offsetof(EternalCorePhase2Api,struct_size)==96, "Legacy prefix stays 96 bytes");
EC_STATIC_ASSERT(offsetof(EternalCorePhase2Api,get_phase2_features)==144, "Phase2 first method offset");
#ifdef __cplusplus
}
#endif
#endif
