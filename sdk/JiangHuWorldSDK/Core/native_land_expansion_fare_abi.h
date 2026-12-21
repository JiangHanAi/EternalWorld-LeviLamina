#ifndef ETERNALSDK_NATIVE_LAND_EXPANSION_FARE_ABI_H
#define ETERNALSDK_NATIVE_LAND_EXPANSION_FARE_ABI_H
#include "native_ingress_abi.h"
#include "EternalSDK/World/native_land_expansion_journal_abi.h"
#ifdef __cplusplus
extern "C" {
#endif
#define EC_EXPANSION_FARE_SERVICE "core.native.land-expansion-fare"
#define EC_EXPANSION_FARE_VERSION UINT32_C(1)
#define EC_EXPANSION_FARE_MAJOR UINT32_C(1)
#define EC_EXPANSION_FARE_MINOR UINT32_C(0)
enum { EC_EXPANSION_READ=1, EC_EXPANSION_HOLD, EC_EXPANSION_BEGIN, EC_EXPANSION_CAPTURE, EC_EXPANSION_CLOSE };
enum { EC_EXPANSION_HELD=1, EC_EXPANSION_BEGUN, EC_EXPANSION_CAPTURED, EC_EXPANSION_RELEASED, EC_EXPANSION_VOID };
#pragma pack(push,8)
typedef struct EcExpansionFareRequest {
    uint32_t struct_size,struct_version,action,reserved;
    EcNativePlayerIdentity player;
    uint64_t session;
    EcPlayerId owner;
    EcId128 save;
    EcRequestId order;
    /* Only the trusted Host bridge populates and forwards a freshly read World record. */
    EwExpansionWorldProof world;
} EcExpansionFareRequest;
typedef struct EcExpansionFareProof {
    uint32_t struct_size,struct_version,state,reserved;
    EwExpansionTerms original;
    EcRequestId hold,attempt,world_receipt,terminal_proof;
} EcExpansionFareProof;
typedef EcStatus (EC_CALL *EcExpansionFareOperation)(EcNativeBridgeToken,const EcExpansionFareRequest*,EcExpansionFareProof*) EC_NOEXCEPT;
typedef struct EcExpansionFareApi {
    uint32_t struct_size,struct_version,api_major,api_minor;
    EcExpansionFareOperation operate;
} EcExpansionFareApi;
#pragma pack(pop)
EC_STATIC_ASSERT(sizeof(EcExpansionFareRequest)==392,"expansion Core request layout");
EC_STATIC_ASSERT(sizeof(EcExpansionFareProof)==232,"expansion Core response layout");
EC_STATIC_ASSERT(sizeof(EcExpansionFareApi)==24,"expansion Core table layout");
#ifdef __cplusplus
}
#endif
#endif
