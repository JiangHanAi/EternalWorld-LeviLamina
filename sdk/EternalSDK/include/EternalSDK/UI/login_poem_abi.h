#ifndef ETERNAL_LOGIN_POEM_ABI_H
#define ETERNAL_LOGIN_POEM_ABI_H

#include "EternalSDK/Core/phase2_abi.h"
#include "EternalSDK/Module/module_abi.h"

#define EP_LOGIN_POEM_SERVICE "presentation.native.login-poem"
#define EP_LOGIN_POEM_MAJOR UINT32_C(1)
#define EP_LOGIN_POEM_MINOR UINT32_C(1)
#define EP_LOGIN_POEM_CHAT UINT32_C(0)
#define EP_LOGIN_POEM_CENTER UINT32_C(1)
#define EP_LOGIN_POEM_QUIET UINT32_C(2)

#ifdef __cplusplus
extern "C" {
#endif
#pragma pack(push,8)

/* Host-only: the borrowed input must refer to a live, fully authenticated
 * connection whose original initialization subsequently completed. Reserve
 * commits before exposing text and does not retry an existing day. An attempt
 * acknowledges only that the Host invoked the game send API, not delivery. */
typedef struct EpLoginPoemPlayer {
    uint32_t struct_size, struct_version;
    EcPlayerId player;
    uint64_t session_generation;
    uint64_t reserved;
} EpLoginPoemPlayer;
typedef struct EpLoginPoemOutput {
    uint32_t struct_size, struct_version;
    uint64_t service_day;
    uint32_t revision, reserved;
    char line[321], author[61], title[91], color[21]; /* NUL-terminated UTF-8 */
    uint8_t tail_reserved[2];
} EpLoginPoemOutput;

typedef EmStatus (EM_CALL *EpReserveLoginPoem)(const EpLoginPoemPlayer*, EpLoginPoemOutput*) EM_NOEXCEPT;
typedef EmStatus (EM_CALL *EpRecordLoginPoemAttempt)(const EpLoginPoemPlayer*, uint64_t service_day) EM_NOEXCEPT;
/* 1.1 append-only. Only the trusted Host may read or set the current
 * caller's preference; reservation selects the surface before reserving.
 * Quiet returns no content and does not record a delivery attempt. */
typedef EmStatus (EM_CALL *EpReadLoginPoemSurface)(const EpLoginPoemPlayer*,uint32_t*) EM_NOEXCEPT;
typedef EmStatus (EM_CALL *EpSetLoginPoemSurface)(const EpLoginPoemPlayer*,uint32_t) EM_NOEXCEPT;
typedef EmStatus (EM_CALL *EpReserveLoginPoemSurface)(const EpLoginPoemPlayer*,EpLoginPoemOutput*,uint32_t*) EM_NOEXCEPT;
typedef struct EpLoginPoemNativeApi {
    uint32_t struct_size, struct_version, api_major, api_minor;
    EpReserveLoginPoem reserve;
    EpRecordLoginPoemAttempt record_attempt;
    EpReadLoginPoemSurface read_surface;
    EpSetLoginPoemSurface set_surface;
    EpReserveLoginPoemSurface reserve_surface;
} EpLoginPoemNativeApi;

#pragma pack(pop)
#ifdef __cplusplus
}
static_assert(sizeof(EpLoginPoemPlayer)==40 && sizeof(EpLoginPoemOutput)==520 &&
              sizeof(EpLoginPoemNativeApi)==56);
#endif
#endif
