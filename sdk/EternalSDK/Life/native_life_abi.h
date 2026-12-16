#ifndef ETERNAL_LIFE_NATIVE_ABI_H
#define ETERNAL_LIFE_NATIVE_ABI_H
#include "../Core/phase2_abi.h"

#ifdef __cplusplus
extern "C" {
#endif
/* Host-controller-only service. Never query it through an EmHostContext.
 * Forward only the stable ID and created bit from a successful authenticated
 * Core join. This callback does NOT grant coin, XP, items, or a role. */
#define EL_NATIVE_SERVICE_ID "life.native.ingress.v1"
#define EL_NATIVE_MAJOR UINT32_C(1)
#define EL_NATIVE_MINOR UINT32_C(0)
#define EL_NATIVE_VERSION UINT32_C(1)
#pragma pack(push,8)
typedef struct ElNativeJoin {
    uint32_t struct_size, struct_version;
    EcPlayerId player_id;
    uint32_t created, reserved;
} ElNativeJoin;
typedef EcStatus (EC_CALL *ElNativeJoinFn)(const ElNativeJoin*) EC_NOEXCEPT;
typedef struct ElNativeApi {
    uint32_t struct_size, struct_version, api_major, api_minor;
    ElNativeJoinFn on_authenticated_join;
} ElNativeApi;
#pragma pack(pop)
EC_STATIC_ASSERT(sizeof(ElNativeJoin)==32, "Life join layout");
EC_STATIC_ASSERT(sizeof(ElNativeApi)==24, "Life private API layout");
#ifdef __cplusplus
}
#endif
#endif
