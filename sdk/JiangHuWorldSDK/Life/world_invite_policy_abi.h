#ifndef ETERNAL_LIFE_WORLD_INVITE_POLICY_ABI_H
#define ETERNAL_LIFE_WORLD_INVITE_POLICY_ABI_H
#include "../Core/phase2_abi.h"

#ifdef __cplusplus
extern "C" {
#endif
#define EL_WORLD_INVITE_POLICY_SERVICE "life.world.invite-privacy"
#define EL_WORLD_INVITE_POLICY_MAJOR UINT32_C(1)
#define EL_WORLD_INVITE_POLICY_MINOR UINT32_C(0)
#define EL_WORLD_INVITE_POLICY_STRUCT_VERSION UINT32_C(1)
#pragma pack(push,8)
/* Host registry permit: World with its declared Life dependency. A single
 * pair decision for a synchronous action. No blacklist, direction, name,
 * relationship, online-presence, or profile-existence payload. */
typedef struct ElWorldInvitePair {
    uint32_t struct_size, struct_version;
    EcPlayerId first, second;
} ElWorldInvitePair;
typedef EcStatus (EC_CALL *ElWorldInviteAllowedFn)(const ElWorldInvitePair*) EC_NOEXCEPT;
typedef struct ElWorldInvitePolicy {
    uint32_t struct_size, struct_version, api_major, api_minor;
    ElWorldInviteAllowedFn allowed; /* EC_OK only if allowed; otherwise fail closed. */
} ElWorldInvitePolicy;
#pragma pack(pop)
EC_STATIC_ASSERT(sizeof(ElWorldInvitePair)==40, "Life pair layout");
EC_STATIC_ASSERT(sizeof(ElWorldInvitePolicy)==24, "Life invitation policy layout");
#ifdef __cplusplus
}
#endif
#endif
