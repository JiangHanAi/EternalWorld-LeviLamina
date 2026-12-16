#ifndef ETERNALSDK_NATIVE_LIFE_CHECKIN_LEDGER_ABI_H
#define ETERNALSDK_NATIVE_LIFE_CHECKIN_LEDGER_ABI_H

#include "native_ingress_abi.h"

/* Host-controller-only service, isolated validation build and explicitly
 * selected world. Use the live Core ingress nonce; never disclose it to a
 * module, script, or form. Host must select the unique immutable Life
 * check-in claim and its exact ledger leg; command text may select a claim
 * but must never supply identity, world, type, day or amounts. Logical
 * trust boundary, not a sandbox for untrusted BDS DLLs. */
#define EC_NATIVE_LIFE_CHECKIN_LEDGER_SERVICE_ID "core.native.life-checkin-ledger.v1"
#define EC_NATIVE_LIFE_CHECKIN_LEDGER_MAJOR UINT32_C(1)
#define EC_NATIVE_LIFE_CHECKIN_LEDGER_MINOR UINT32_C(0)
#define EC_NATIVE_LIFE_CHECKIN_LEDGER_VERSION UINT32_C(1)
enum { EC_NATIVE_LIFE_CHECKIN_LEDGER_READ=1, EC_NATIVE_LIFE_CHECKIN_LEDGER_SETTLE=2 };

#ifdef __cplusplus
extern "C" {
#endif
#pragma pack(push,8)
typedef struct EcNativeLifeCheckinLedgerRequest {
    uint32_t struct_size,struct_version;
    EcNativePlayerIdentity player;
    EcPlayerId player_id;
    EcId128 world_instance,claim_id;
    uint64_t session_generation;
    int64_t service_day,base_coin_minor,extra_coin_minor,reputation;
    uint32_t plan_version,action;
    uint64_t reserved;
} EcNativeLifeCheckinLedgerRequest;

typedef struct EcNativeLifeCheckinLedgerResult {
    uint32_t struct_size,struct_version;
    EcPlayerId player_id;
    EcId128 world_instance,claim_id;
    EcReceiptId receipt_id;
    uint64_t completed_at_unix_ms;
    int64_t service_day,base_coin_minor,extra_coin_minor,reputation;
    uint32_t plan_version,flags;
    uint64_t reserved;
} EcNativeLifeCheckinLedgerResult;

/* EC_OK only after Core positively validates the exact durable committed
 * combined coin+reputation leg. Read is always side-effect-free; NOT_FOUND on
 * read means no authoritative receipt, not a denial or instruction to pay.
 * Settle is same-day only for the existing frozen tuple. This grants no
 * general money, reputation, XP, item or role capability to any caller. */
typedef EcStatus (EC_CALL *EcNativeLifeCheckinLedgerFn)(EcNativeBridgeToken,
    const EcNativeLifeCheckinLedgerRequest*,EcNativeLifeCheckinLedgerResult*) EC_NOEXCEPT;

typedef struct EcNativeLifeCheckinLedgerApi {
    uint32_t struct_size,struct_version,api_major,api_minor;
    EcNativeLifeCheckinLedgerFn checkin_ledger;
} EcNativeLifeCheckinLedgerApi;
#pragma pack(pop)
EC_STATIC_ASSERT(sizeof(EcNativeLifeCheckinLedgerRequest)==184, "Life ledger request layout");
EC_STATIC_ASSERT(sizeof(EcNativeLifeCheckinLedgerResult)==128, "Life ledger result layout");
EC_STATIC_ASSERT(sizeof(EcNativeLifeCheckinLedgerApi)==24, "Life ledger service layout");
#ifdef __cplusplus
}
#endif

#endif
