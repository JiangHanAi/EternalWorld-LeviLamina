#ifndef ETERNALSDK_NATIVE_LIFE_STARTER_SILVER_ABI_H
#define ETERNALSDK_NATIVE_LIFE_STARTER_SILVER_ABI_H
#include "native_ingress_abi.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Two Host-only services: Life verifies the frozen plan; Core independently verifies
 * the live session and isolated world, and commits only the fixed coin leg.
 * No supplied amounts, inventory or generic asset operations. */
#define EC_STARTER_SILVER_SERVICE "core.native.life-starter-silver.v1"
#define EL_STARTER_SILVER_SERVICE "life.native.starter-silver.v1"
#define EC_STARTER_SILVER_VERSION UINT32_C(1)
#define EC_STARTER_SILVER_MAJOR UINT32_C(1)
#define EC_STARTER_SILVER_MINOR UINT32_C(0)
enum { EC_STARTER_SILVER_READ=1, EC_STARTER_SILVER_SETTLE=2 };
enum { EL_STARTER_SILVER_INSPECT=1, EL_STARTER_SILVER_FIND_BOUND=2, EL_STARTER_SILVER_BIND=3, EL_STARTER_SILVER_LINK=4 };

#pragma pack(push,8)
typedef struct EcStarterSilverQuery {
    uint32_t struct_size,struct_version;
    EcPlayerId player_id;
    EcId128 world_instance,claim_id;
    uint32_t plan_version,action;
    uint64_t reserved;
} EcStarterSilverQuery;

typedef struct EcStarterSilverRequest {
    uint32_t struct_size,struct_version;
    EcStarterSilverQuery query;
    EcNativePlayerIdentity player;
    uint64_t session_generation;
} EcStarterSilverRequest;

typedef struct EcStarterSilverResult {
    uint32_t struct_size,struct_version;
    EcPlayerId player_id;
    EcId128 world_instance,claim_id;
    EcReceiptId receipt_id;
    uint64_t completed_at_unix_ms;
    int64_t coin_minor; /* Must be exactly 30000 from Core's committed original. */
    uint32_t plan_version,flags;
    uint64_t reserved;
} EcStarterSilverResult;

typedef EcStatus (EC_CALL *EcStarterSilverApply)(EcNativeBridgeToken,
    const EcStarterSilverRequest*,EcStarterSilverResult*) EC_NOEXCEPT;
typedef EcStatus (EC_CALL *ElStarterSilverVerify)(const EcStarterSilverQuery*,const EcStarterSilverResult*,
    uint32_t* linked) EC_NOEXCEPT;
typedef struct EcStarterSilverApi {
    uint32_t struct_size,struct_version,api_major,api_minor;
    EcStarterSilverApply apply;
} EcStarterSilverApi;
typedef struct ElStarterSilverApi {
    uint32_t struct_size,struct_version,api_major,api_minor;
    ElStarterSilverVerify verify;
} ElStarterSilverApi;
#pragma pack(pop)

#ifdef __cplusplus
}
#endif
#endif
