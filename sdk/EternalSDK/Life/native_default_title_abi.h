#ifndef ETERNAL_LIFE_NATIVE_DEFAULT_TITLE_ABI_H
#define ETERNAL_LIFE_NATIVE_DEFAULT_TITLE_ABI_H
#include "../Core/phase2_abi.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Private Host-only check of the canonical free baseline entitlement.
 * The caller must independently bind the ID to the viewer's current verified
 * connection. This is not evidence of paid ownership or equipped status. */
#define EL_DEFAULT_TITLE_SERVICE "life.native.default-title.v1"
#define EL_DEFAULT_TITLE_MAJOR UINT32_C(1)
#define EL_DEFAULT_TITLE_MINOR UINT32_C(0)
#define EL_DEFAULT_TITLE_VERSION UINT32_C(1)
#pragma pack(push,8)
typedef struct ElDefaultTitle {
    uint32_t struct_size, struct_version;
    char name[96]; /* NUL-terminated UTF-8; no formatting codes */
} ElDefaultTitle;
typedef EcStatus (EC_CALL *ElReadDefaultTitle)(EcPlayerId, ElDefaultTitle*) EC_NOEXCEPT;
typedef struct ElDefaultTitleApi {
    uint32_t struct_size, struct_version, api_major, api_minor;
    ElReadDefaultTitle read;
} ElDefaultTitleApi;
#pragma pack(pop)
EC_STATIC_ASSERT(sizeof(ElDefaultTitle)==104,"Life default title layout");
EC_STATIC_ASSERT(sizeof(ElDefaultTitleApi)==24,"Life default title API layout");
#ifdef __cplusplus
}
#endif
#endif
