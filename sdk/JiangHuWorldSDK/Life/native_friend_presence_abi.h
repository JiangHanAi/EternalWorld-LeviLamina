#ifndef ETERNAL_LIFE_NATIVE_FRIEND_PRESENCE_ABI_H
#define ETERNAL_LIFE_NATIVE_FRIEND_PRESENCE_ABI_H
#include "../Core/phase2_abi.h"

#ifdef __cplusplus
extern "C" {
#endif

#define EL_FRIEND_PRESENCE_NATIVE_SERVICE "life.native.friend-presence.v1"
#define EL_FRIEND_PRESENCE_NATIVE_MAJOR UINT32_C(1)
#define EL_FRIEND_PRESENCE_NATIVE_MINOR UINT32_C(0)
#define EL_FRIEND_PRESENCE_NATIVE_VERSION UINT32_C(1)

/* Trusted Host only. These methods check consent/policy, not engine presence.
 * Host must independently verify both CURRENT fully-authenticated sessions
 * and world membership before sending any prompt. A denied match returns no
 * identity, block direction, consent state, online bit or private metadata. */
#pragma pack(push,8)
typedef EcStatus (EC_CALL *ElPresenceReadyFn)(EcPlayerId) EC_NOEXCEPT;
typedef EcStatus (EC_CALL *ElPresenceMatchFn)(EcPlayerId,EcPlayerId,uint64_t*) EC_NOEXCEPT;
typedef struct ElFriendPresenceNative {
    uint32_t struct_size, struct_version, api_major, api_minor;
    ElPresenceReadyFn may_share;
    ElPresenceMatchFn match;
} ElFriendPresenceNative;
#pragma pack(pop)
EC_STATIC_ASSERT(sizeof(ElFriendPresenceNative)==32,"Life friend presence ABI layout");

#ifdef __cplusplus
}
#endif
#endif
