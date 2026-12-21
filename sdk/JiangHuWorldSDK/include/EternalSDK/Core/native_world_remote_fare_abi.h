#pragma once
#include "EternalSDK/Core/native_ingress_abi.h"
#define EC_WORLD_REMOTE_FARE_SERVICE "core.native.world-remote-fare.v1"
#define EC_WORLD_REMOTE_FARE_VERSION 1u
#define EC_WORLD_REMOTE_FARE_MAJOR 1u
#define EC_WORLD_REMOTE_FARE_MINOR 0u
enum {
    EC_WORLD_REMOTE_QUOTE=0, EC_WORLD_REMOTE_READ=1, EC_WORLD_REMOTE_HOLD=2,
    EC_WORLD_REMOTE_BEGIN=3, EC_WORLD_REMOTE_CAPTURE=4, EC_WORLD_REMOTE_RELEASE=5,
    EC_WORLD_REMOTE_HELD=1, EC_WORLD_REMOTE_BEGUN=2, EC_WORLD_REMOTE_CAPTURED=3, EC_WORLD_REMOTE_RELEASED=4,
    EC_WORLD_REMOTE_FRESH=1, EC_WORLD_REMOTE_EXACT_LANDING=1, EC_WORLD_REMOTE_ARRIVED=2
};
/* Private native Host only. Permission, loaded landing and actual same-player
 * arrival are verified in the engine; Core independently matches its approved
 * key, revision, exact position and fixed fee. READ/RELEASE accept only an order
 * in this player's verified world; after BEGIN there is no automatic refund. */
#pragma pack(push,8)
typedef struct EcWorldRemoteLandmark {
    char key[33];
    uint8_t reserved[7];
    int64_t revision,minor;
    int32_t x,y,z;
    uint32_t dimension;
} EcWorldRemoteLandmark;
typedef struct EcWorldRemoteFareRequest {
    uint32_t struct_size,struct_version,action,proof_flags;
    EcNativePlayerIdentity player;
    uint64_t session_generation;
    EcPlayerId player_id;
    EcId128 world_instance,order_id,attempt_id,arrival_id;
    EcWorldRemoteLandmark approved;
} EcWorldRemoteFareRequest;
typedef struct EcWorldRemoteFareResult {
    uint32_t struct_size,struct_version,state,flags;
    EcPlayerId player_id;
    EcId128 world_instance,order_id,attempt_id,arrival_id,hold_receipt,release_receipt;
    EcWorldRemoteLandmark approved;
    int64_t opened_at_ms,changed_at_ms;
} EcWorldRemoteFareResult;
typedef struct EcWorldRemoteFareApi {
    uint32_t struct_size,struct_version,api_major,api_minor;
    EcStatus (EC_CALL *apply)(EcNativeBridgeToken,const EcWorldRemoteFareRequest*,EcWorldRemoteFareResult*) EC_NOEXCEPT;
} EcWorldRemoteFareApi;
#pragma pack(pop)
