#ifndef ETERNALSDK_NATIVE_LAND_EXPANSION_JOURNAL_ABI_H
#define ETERNALSDK_NATIVE_LAND_EXPANSION_JOURNAL_ABI_H
#include "native_land_expansion_abi.h"
#ifdef __cplusplus
extern "C" {
#endif
#define EW_EXPANSION_JOURNAL_SERVICE "world.native.land-expansion-originals"
#define EW_EXPANSION_JOURNAL_VERSION UINT32_C(1)
#define EW_EXPANSION_JOURNAL_MAJOR UINT32_C(1)
#define EW_EXPANSION_JOURNAL_MINOR UINT32_C(0)
enum { EW_EXPANSION_INSPECT=1, EW_EXPANSION_READ, EW_EXPANSION_RESERVE, EW_EXPANSION_ARM,
       EW_EXPANSION_APPLY, EW_EXPANSION_CANCEL, EW_EXPANSION_SETTLE };
enum { EW_EXPANSION_RESERVED=1, EW_EXPANSION_ARMED, EW_EXPANSION_APPLIED, EW_EXPANSION_CANCELLED, EW_EXPANSION_SETTLED };
#pragma pack(push,8)
typedef struct EwExpansionTerms {
    EwLandExpansionCandidate geometry;
    EcRequestId order,base_revision;
} EwExpansionTerms;
typedef struct EwExpansionWorldRequest {
    uint32_t struct_size,struct_version,action,reserved;
    EcPlayerId owner;
    EcId128 save;
    EcRequestId order;
    EwLandExpansionQuery live;
    EwExpansionTerms expected;
    EcRequestId hold,attempt,terminal_proof;
} EwExpansionWorldRequest;
typedef struct EwExpansionWorldProof {
    uint32_t struct_size,struct_version,state,reserved;
    EwExpansionTerms original;
    EcRequestId hold,attempt,cancel_proof,capture_proof,actual_world_revision;
} EwExpansionWorldProof;
typedef EcStatus (EC_CALL *EwExpansionWorldOperation)(const EwExpansionWorldRequest*,EwExpansionWorldProof*) EC_NOEXCEPT;
typedef struct EwExpansionWorldApi {
    uint32_t struct_size,struct_version,api_major,api_minor;
    EwExpansionWorldOperation operate;
} EwExpansionWorldApi;
#pragma pack(pop)
EC_STATIC_ASSERT(sizeof(EwExpansionTerms)==152,"exact expansion terms layout");
EC_STATIC_ASSERT(sizeof(EwExpansionWorldRequest)==320,"expansion World request layout");
EC_STATIC_ASSERT(sizeof(EwExpansionWorldProof)==248,"expansion World response layout");
EC_STATIC_ASSERT(sizeof(EwExpansionWorldApi)==24,"expansion World table layout");
#ifdef __cplusplus
}
#endif
#endif
