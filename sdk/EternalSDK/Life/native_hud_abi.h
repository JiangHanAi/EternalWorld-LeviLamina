#ifndef ETERNAL_LIFE_NATIVE_HUD_ABI_H
#define ETERNAL_LIFE_NATIVE_HUD_ABI_H
#include "../Core/phase2_abi.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Private Host controller only. Supply the current authenticated HUD viewer's
 * own Core ID, never a command parameter. No receipt, balances or payout proof. */
#define EL_HUD_NATIVE_SERVICE "life.native.hud.v1"
#define EL_HUD_NATIVE_MAJOR UINT32_C(1)
#define EL_HUD_NATIVE_MINOR UINT32_C(0)
#define EL_HUD_NATIVE_VERSION UINT32_C(1)

#define EL_HUD_UNREQUESTED UINT32_C(1)
#define EL_HUD_AWAITING_SETTLEMENT UINT32_C(2)
#define EL_HUD_SETTLED UINT32_C(3)
#pragma pack(push,8)
typedef struct ElHudCheckin {
    uint32_t struct_size, struct_version;
    int64_t service_day; /* Shanghai 04:00 boundary, measured in Unix days */
    uint32_t state, reserved;
} ElHudCheckin;
typedef EcStatus (EC_CALL *ElHudTodayFn)(EcPlayerId,ElHudCheckin*) EC_NOEXCEPT;
typedef struct ElHudNative {
    uint32_t struct_size, struct_version, api_major, api_minor;
    ElHudTodayFn today;
} ElHudNative;
#pragma pack(pop)
EC_STATIC_ASSERT(sizeof(ElHudCheckin)==24,"HUD check-in ABI layout");
EC_STATIC_ASSERT(sizeof(ElHudNative)==24,"Life private HUD ABI layout");
#ifdef __cplusplus
}
#endif
#endif
