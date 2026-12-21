#ifndef ETERNAL_COMMISSION_REWARDS_ABI_H
#define ETERNAL_COMMISSION_REWARDS_ABI_H
#include "content_abi.h"

#ifdef __cplusplus
extern "C" {
#endif

#define ETERNAL_COMMISSION_REWARDS_SERVICE_ID "EternalContent.CommissionRewards"
#define ETERNAL_COMMISSION_REWARDS_API_MAJOR UINT32_C(1)
#define ETERNAL_COMMISSION_REWARDS_API_MINOR UINT32_C(0)
#define ETERNAL_COMMISSION_REWARD_MAX_COIN_MINOR UINT64_C(1000000)
#define ETERNAL_COMMISSION_REWARD_MAX_XP UINT64_C(2147483647)
#define ETERNAL_COMMISSION_REWARD_MAX_REPUTATION UINT64_C(10000)

/* Exact historically published terms, not settlement authority. Read on the
 * game thread. EM_NOT_FOUND covers absent terms and unpublished revisions.
 * Success neither proves the definition is active nor proves player progress,
 * eligibility, delivery, budget approval or the right to issue assets.
 * Terms with zero for every leg are absent, never a default reward. */
#pragma pack(push, 8)
typedef struct EwCommissionRewardTerms {
    uint64_t version, coin_minor, xp, reputation;
    char key[ETERNAL_CONTENT_KEY_CAP];
    uint8_t reserved[7];
} EwCommissionRewardTerms;
typedef EmStatus (EM_CALL *EwCommissionReadRewardTermsFn)(EmUtf8View key,
    uint64_t version,EwCommissionRewardTerms* out) EM_NOEXCEPT;
typedef struct EternalCommissionRewardsApi {
    uint32_t struct_size, struct_version, api_major, api_minor;
    EwCommissionReadRewardTermsFn read_released_terms;
} EternalCommissionRewardsApi;
#pragma pack(pop)

#ifdef __cplusplus
}
static_assert(sizeof(EwCommissionRewardTerms)==88 && sizeof(EternalCommissionRewardsApi)==24);
#else
_Static_assert(sizeof(EwCommissionRewardTerms)==88 && sizeof(EternalCommissionRewardsApi)==24,
               "Commission rewards x64 ABI");
#endif
#endif
