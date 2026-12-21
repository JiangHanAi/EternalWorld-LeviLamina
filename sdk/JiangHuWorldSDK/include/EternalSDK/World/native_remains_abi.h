#pragma once
#include "EternalSDK/World/native_world_abi.h"
#define EW_REMAINS_SERVICE "world.native.remains.v1"
#define EW_REMAINS_VERSION 1u
#define EW_REMAINS_MAJOR 1u
#define EW_REMAINS_MINOR 0u
#define EW_REMAINS_CAP 512u
#define EW_REMAINS_BATCH 48u
#define EW_REMAINS_BYTES 4096u
#define EW_REMAINS_MS 600000
#ifdef __cplusplus
extern "C" {
#endif
#pragma pack(push,8)
// Host-only evidence for already spawned physical originals. No inventory,
// spawn, payout, lifetime extension, or deletion operation is exposed.
typedef struct EwRemainsOriginal {
    EcPlayerId owner;
    int64_t entity_id, source_id, died_ms;
    int32_t dimension;
    uint32_t length;
    unsigned char nbt[EW_REMAINS_BYTES];
} EwRemainsOriginal;
typedef EcStatus (EC_CALL *EwKeepRemains)(EcId128, const EwRemainsOriginal*, uint32_t) EC_NOEXCEPT;
typedef EcStatus (EC_CALL *EwLoadRemains)(EcId128, EwRemainsOriginal*, uint32_t, uint32_t*) EC_NOEXCEPT;
typedef struct EwRemainsApi {
    uint32_t struct_size, struct_version, api_major, api_minor;
    EwKeepRemains keep;
    EwLoadRemains load;
} EwRemainsApi;
#pragma pack(pop)
EC_STATIC_ASSERT(sizeof(EwRemainsOriginal)==4144, "physical original layout");
EC_STATIC_ASSERT(offsetof(EwRemainsOriginal,nbt)==48, "physical original stack offset");
EC_STATIC_ASSERT(sizeof(EwRemainsApi)==32, "remains table layout");
#ifdef __cplusplus
}
#endif
