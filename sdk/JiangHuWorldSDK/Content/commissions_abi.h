#ifndef ETERNAL_COMMISSIONS_ABI_H
#define ETERNAL_COMMISSIONS_ABI_H
#include "content_abi.h"

#ifdef __cplusplus
extern "C" {
#endif

#define ETERNAL_COMMISSIONS_SERVICE_ID "EternalContent.Commissions"
#define ETERNAL_COMMISSIONS_API_MAJOR UINT32_C(1)
#define ETERNAL_COMMISSIONS_API_MINOR UINT32_C(0)
#define ETERNAL_COMMISSION_DAILY UINT32_C(1)
#define ETERNAL_COMMISSION_WEEKLY UINT32_C(2)
#define ETERNAL_COMMISSION_EVENT UINT32_C(3)
#define ETERNAL_COMMISSION_NATURAL_LOG_BROKEN UINT32_C(1)
#define ETERNAL_COMMISSION_NATURAL_IRON_ORE_MINED UINT32_C(2)
#define ETERNAL_COMMISSION_HOSTILE_MOB_DEFEATED UINT32_C(3)
#define ETERNAL_COMMISSION_OVERWORLD_DISTANCE_TRAVELLED UINT32_C(4)
#define ETERNAL_COMMISSION_MATURE_CROP_HARVESTED UINT32_C(5)

/* Game thread only; caller-owned results. Active reads use provider wall time
 * and half-open [start,end); exact-version reads are for existing version-bound
 * progress and do not prove that a definition is active or authorize progress.
 * Neither API accepts, attributes or counts events or authorizes rewards. */
#pragma pack(push, 8)
typedef struct EwCommissionDefinition {
    EwContentSummary content;
    uint32_t period, event_kind;
    uint64_t goal, starts_at_unix_ms, ends_at_unix_ms;
} EwCommissionDefinition;
typedef EmStatus (EM_CALL *EwCommissionReadActiveFn)(EmUtf8View key,
    EwCommissionDefinition* out) EM_NOEXCEPT;
typedef EmStatus (EM_CALL *EwCommissionListActiveFn)(uint32_t period, EmUtf8View after_key,
    EwCommissionDefinition* rows, uint32_t capacity, uint32_t* count) EM_NOEXCEPT;
typedef EmStatus (EM_CALL *EwCommissionReadReleasedFn)(EmUtf8View key, uint64_t version,
    EwCommissionDefinition* out) EM_NOEXCEPT;
typedef struct EternalCommissionsApi {
    uint32_t struct_size, struct_version, api_major, api_minor;
    EwCommissionReadActiveFn read_active;
    EwCommissionListActiveFn list_active;
    EwCommissionReadReleasedFn read_released;
} EternalCommissionsApi;
#pragma pack(pop)

#ifdef __cplusplus
}
static_assert(sizeof(EwCommissionDefinition)==224 && sizeof(EternalCommissionsApi)==40);
#else
_Static_assert(sizeof(EwCommissionDefinition)==224 && sizeof(EternalCommissionsApi)==40,
               "Commissions x64 ABI");
#endif
#endif
