#ifndef ETERNAL_LIFE_NATIVE_CHECKIN_LEDGER_ABI_H
#define ETERNAL_LIFE_NATIVE_CHECKIN_LEDGER_ABI_H
#include "../Core/phase2_abi.h"
#ifdef __cplusplus
extern "C" {
#endif

/* Trusted Host only. A claim ID is only a selector, not a bearer credential.
 * Host owns the isolated-world and authenticated session check. Life gives no
 * ledger authority and never changes checkins.settledAt through this table. */
#define EL_NATIVE_CHECKIN_LEDGER_SERVICE "life.native.checkin-ledger.v1"
#define EL_NATIVE_CHECKIN_LEDGER_MAJOR UINT32_C(1)
#define EL_NATIVE_CHECKIN_LEDGER_MINOR UINT32_C(0)
#define EL_NATIVE_CHECKIN_LEDGER_VERSION UINT32_C(1)
#define EL_NATIVE_CHECKIN_LEDGER_FIND_BOUND UINT32_C(1)
#define EL_NATIVE_CHECKIN_LEDGER_BIND_TODAY UINT32_C(2)
#define EL_NATIVE_CHECKIN_LEDGER_PREVIEW_TODAY UINT32_C(3)
#pragma pack(push,8)
typedef struct ElNativeCheckinLedgerQuery {
    uint32_t struct_size,struct_version;
    EcId128 world_instance,player_id,claim_id;
    uint32_t action,reserved;
} ElNativeCheckinLedgerQuery;
typedef struct ElNativeCheckinLedgerPlan {
    uint32_t struct_size,struct_version;
    EcId128 world_instance,player_id,claim_id;
    int64_t service_day,base_coin_minor,extra_coin_minor,reputation;
    uint32_t plan_version,reserved;
} ElNativeCheckinLedgerPlan;
typedef struct ElNativeCheckinLedgerProof {
    uint32_t struct_size,struct_version;
    ElNativeCheckinLedgerPlan plan;
    EcReceiptId core_receipt;
    uint64_t completed_at_unix_ms;
} ElNativeCheckinLedgerProof;
typedef EcStatus(EC_CALL* ElNativeCheckinLedgerLookupFn)(const ElNativeCheckinLedgerQuery*,ElNativeCheckinLedgerPlan*) EC_NOEXCEPT;
typedef EcStatus(EC_CALL* ElNativeCheckinLedgerLinkFn)(const ElNativeCheckinLedgerProof*) EC_NOEXCEPT;
typedef struct ElNativeCheckinLedgerApi {
    uint32_t struct_size,struct_version,api_major,api_minor;
    ElNativeCheckinLedgerLookupFn lookup;
    ElNativeCheckinLedgerLinkFn link_original;
} ElNativeCheckinLedgerApi;
#pragma pack(pop)
EC_STATIC_ASSERT(sizeof(ElNativeCheckinLedgerQuery)==64,"Life native ledger query");
EC_STATIC_ASSERT(sizeof(ElNativeCheckinLedgerPlan)==96,"Life native ledger plan");
EC_STATIC_ASSERT(sizeof(ElNativeCheckinLedgerProof)==128,"Life native ledger proof");
EC_STATIC_ASSERT(sizeof(ElNativeCheckinLedgerApi)==32,"Life native ledger API");
#ifdef __cplusplus
}
#endif
#endif
