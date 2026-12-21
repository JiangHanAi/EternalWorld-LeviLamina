#pragma once
#include "EternalSDK/Core/phase2_abi.h"

#define EL_CHECKIN_XP_SERVICE "life.native.checkin-xp.v1"
#define EL_CHECKIN_XP_VERSION 1u
#define EL_CHECKIN_XP_MAJOR 1u
#define EL_CHECKIN_XP_MINOR 0u
/* Trusted Host only, synchronous and bound to the isolated save. The Host
 * must independently reverify the Core coin/reputation original before use.
 * Return from the engine callback is LIVE corroboration, never save evidence. */
typedef struct ElCheckinXpRequest {
    uint32_t struct_size,struct_version;
    EcId128 world_instance;
    EcPlayerId player_id;
    EcId128 claim_id;
    int64_t before_xp;
    uint64_t reserved;
} ElCheckinXpRequest;
typedef int64_t (EC_CALL *ElCheckinXpLiveApply)(void*,int64_t service_day,int64_t before_xp,int64_t amount) EC_NOEXCEPT;
typedef EcStatus (EC_CALL *ElCheckinXpIssue)(const ElCheckinXpRequest*,ElCheckinXpLiveApply,void*) EC_NOEXCEPT;
typedef struct ElCheckinXpApi {
    uint32_t struct_size,struct_version,api_major,api_minor;
    ElCheckinXpIssue issue;
} ElCheckinXpApi;
