#pragma once
#include "EternalSDK/Core/phase2_abi.h"

#define EL_ORB_XP_SERVICE "life.native.orb-xp.v1"
#define EL_ORB_XP_VERSION 1u
#define EL_ORB_XP_MAJOR 1u
#define EL_ORB_XP_MINOR 0u
/* Trusted Host observation, never an engine or asset grant. Each fact is
 * one consumed native orb and one observed positive engine XP increment
 * in an uninterrupted real-player session. Buffers are caller-owned. */
#pragma pack(push,8)
typedef struct ElVerifiedOrbXp {
    uint32_t struct_size,struct_version;
    EcPlayerId player_id;
    uint64_t orb_id;
    int64_t observed_at_unix_ms,points;
} ElVerifiedOrbXp;
typedef EcStatus (EC_CALL *ElBindOrbXpWorld)(EcId128) EC_NOEXCEPT;
typedef EcStatus (EC_CALL *ElSubmitOrbXp)(EcId128,const ElVerifiedOrbXp*,uint32_t count,
                                         uint32_t* conflicting) EC_NOEXCEPT;
typedef struct ElOrbXpApi {
    uint32_t struct_size,struct_version,api_major,api_minor;
    ElBindOrbXpWorld bind_world;
    ElSubmitOrbXp submit;
} ElOrbXpApi;
#pragma pack(pop)
