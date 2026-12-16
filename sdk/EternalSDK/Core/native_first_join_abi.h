#ifndef ETERNALSDK_NATIVE_FIRST_JOIN_ABI_H
#define ETERNALSDK_NATIVE_FIRST_JOIN_ABI_H

#include "native_ingress_abi.h"
#ifdef __cplusplus
extern "C" {
#endif

/* Only the trusted engine Host, never module/command callers. Retrieve a real
 * Core account creation fact for the current authenticated connection.
 * No asset grant, no import, no recovery hint derived from client input. */
#define EC_FIRST_JOIN_SERVICE "core.native.first-join.v1"
#define EL_FIRST_JOIN_SERVICE "life.native.first-join.v1"
#define EC_FIRST_JOIN_MAJOR UINT32_C(1)
#define EC_FIRST_JOIN_MINOR UINT32_C(0)
#define EC_FIRST_JOIN_VERSION UINT32_C(1)
#pragma pack(push,8)
typedef struct EcFirstJoinQuery {
    uint32_t struct_size,struct_version;
    EcNativePlayerIdentity player;
    EcPlayerId player_id;
    uint64_t session_generation;
    uint64_t reserved;
} EcFirstJoinQuery;

typedef struct EcFirstJoinFact {
    uint32_t struct_size,struct_version;
    EcPlayerId player_id;
    uint64_t session_generation;
    int64_t first_seen_unix_ms;
    uint64_t reserved;
} EcFirstJoinFact;

typedef EcStatus (EC_CALL *EcFirstJoinRead)(EcNativeBridgeToken,const EcFirstJoinQuery*,EcFirstJoinFact*) EC_NOEXCEPT;
typedef EcStatus (EC_CALL *ElFirstJoinApply)(const EcFirstJoinFact*) EC_NOEXCEPT;
typedef struct EcFirstJoinApi {
    uint32_t struct_size,struct_version,api_major,api_minor;
    EcFirstJoinRead read;
} EcFirstJoinApi;
typedef struct ElFirstJoinApi {
    uint32_t struct_size,struct_version,api_major,api_minor;
    ElFirstJoinApply apply;
} ElFirstJoinApi;
#pragma pack(pop)
EC_STATIC_ASSERT(sizeof(EcFirstJoinFact)==48,"First join fact layout");
#ifdef __cplusplus
}
#endif
#endif
