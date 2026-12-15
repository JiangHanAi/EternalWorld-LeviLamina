#ifndef ETERNALSDK_UI_PRESENTATION_ABI_H
#define ETERNALSDK_UI_PRESENTATION_ABI_H

#include "../Module/module_abi.h"

#define EP_SERVICE_ID "EternalPresentation.Render"
#define EP_API_MAJOR UINT32_C(1)
#define EP_API_MINOR UINT32_C(0)
#define EP_ALL_FIELDS UINT32_C(127)
#define EP_ANIMATIONS UINT32_C(1)

#ifdef __cplusplus
extern "C" {
#endif

enum {
    EP_FIELD_BALANCE=1, EP_FIELD_XP=2, EP_FIELD_REPUTATION=4, EP_FIELD_TITLE=8,
    EP_FIELD_STREAK=16, EP_FIELD_DUEL=32, EP_FIELD_FRIEND_BROADCAST=64
};
enum { EP_HANDBOOK=1, EP_ACTIONBAR=2, EP_WELCOME=3, EP_TAB=4, EP_NAMEPLATE=5 };
enum { EP_PLAYER_HUD_ENABLED=1, EP_PLAYER_HAS_CHECKED_IN=2, EP_PLAYER_IN_DUEL=4, EP_PLAYER_TAB_SUPPORTED=8, EP_PLAYER_CHECKIN_KNOWN=16 };
enum { EP_NOTICE_CHAT=1, EP_NOTICE_CENTER=2, EP_NOTICE_ACTIONBAR=3 };
enum {
    EP_PARTICLE_ON=1, EP_PARTICLE_MOVING=2, EP_PARTICLE_DARK=4,
    EP_PARTICLE_OCCLUDED=8, EP_PARTICLE_VISIBLE=16
};

#pragma pack(push, 8)
/* All JSON output is UTF-8 without protocol markup. Buffer supplied by caller.
 * On EM_LIMIT_EXCEEDED, required reports bytes including the trailing NUL.
 * Zero capacity with NULL data requests sizing. On other errors required is zero.
 */
typedef struct EpJsonBuffer {
    uint32_t struct_size;
    uint32_t struct_version;
    char* data;
    uint32_t capacity;
    uint32_t required;
} EpJsonBuffer;

typedef struct EpFrame {
    uint32_t struct_size;
    uint32_t struct_version;
    uint64_t unix_ms; /* absolute wall clock UTC, not uptime */
    uint32_t flags; /* EP_ANIMATIONS only; unset for reduced motion */
    uint32_t reserved;
} EpFrame;

/* Pure view transform: caller supplies authorized snapshot and HUD preferences.
 * This API does not query or mutate accounts. Never set an available bit unless
 * the source is authoritative. Personal preferences do not hide Handbook facts.
 */
typedef struct EpPlayerView {
    uint32_t struct_size;
    uint32_t struct_version;
    EpFrame time;
    EmUtf8View player;
    EmUtf8View title;
    int64_t balance_minor;
    int64_t experience;
    int64_t reputation;
    uint32_t streak_days;
    uint32_t channel;
    uint32_t available_fields;
    uint32_t visible_fields;
    uint32_t player_flags;
    uint32_t reserved;
} EpPlayerView;

typedef struct EpNotice {
    uint32_t struct_size;
    uint32_t struct_version;
    EpFrame time;
    EmUtf8View text;
    uint32_t channel;
    uint32_t reserved;
} EpNotice;

/* Engine/entitlement verification is the caller's responsibility. This result
 * is only a visual budget, never an equipment or gameplay change. */
typedef struct EpParticleView {
    uint32_t struct_size;
    uint32_t struct_version;
    EpFrame time;
    EmUtf8View style_id;
    uint32_t tier;
    uint32_t tps_times_100;
    uint32_t flags;
    uint32_t remaining_budget;
} EpParticleView;

typedef EmStatus (EM_CALL *EpReadTheme)(EpJsonBuffer*) EM_NOEXCEPT;
typedef EmStatus (EM_CALL *EpReadFrame)(const EpFrame*, EpJsonBuffer*) EM_NOEXCEPT;
typedef EmStatus (EM_CALL *EpRenderPlayer)(const EpPlayerView*, EpJsonBuffer*) EM_NOEXCEPT;
typedef EmStatus (EM_CALL *EpRenderNotice)(const EpNotice*, EpJsonBuffer*) EM_NOEXCEPT;
typedef EmStatus (EM_CALL *EpPlanParticles)(const EpParticleView*, EpJsonBuffer*) EM_NOEXCEPT;

typedef struct EpPresentationApi {
    uint32_t struct_size;
    uint32_t struct_version;
    EpReadTheme theme;
    EpReadFrame motd;
    EpReadFrame poem;
    EpRenderPlayer player;
    EpRenderNotice notice;
    EpPlanParticles particles;
} EpPresentationApi;
#pragma pack(pop)
#ifdef __cplusplus
}
#define EP_LAYOUT_ASSERT static_assert
#else
#define EP_LAYOUT_ASSERT _Static_assert
#endif
EP_LAYOUT_ASSERT(sizeof(EpJsonBuffer) == 24, "Presentation ABI layout");
EP_LAYOUT_ASSERT(sizeof(EpFrame) == 24, "Presentation ABI layout");
EP_LAYOUT_ASSERT(sizeof(EpPlayerView) == 112, "Presentation ABI layout");
EP_LAYOUT_ASSERT(sizeof(EpNotice) == 56, "Presentation ABI layout");
EP_LAYOUT_ASSERT(sizeof(EpParticleView) == 64, "Presentation ABI layout");
EP_LAYOUT_ASSERT(sizeof(EpPresentationApi) == 56, "Presentation ABI layout");
#undef EP_LAYOUT_ASSERT
#endif
