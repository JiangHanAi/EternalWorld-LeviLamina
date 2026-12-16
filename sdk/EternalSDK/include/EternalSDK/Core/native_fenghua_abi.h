#pragma once
#include "EternalSDK/Core/native_ingress_abi.h"

#define EC_FENGHUA_SERVICE "core.native.fenghua.v1"
#define EC_FENGHUA_VERSION 1u
#define EC_FENGHUA_MAJOR 1u
#define EC_FENGHUA_MINOR 0u
enum {
    EC_FENGHUA_READ=0, EC_FENGHUA_BUY=1, EC_FENGHUA_EQUIP=2, EC_FENGHUA_OFF=3, EC_FENGHUA_ACTIVE=4,
    EC_FENGHUA_ORIGINAL=1, EC_FENGHUA_POSTED=2, EC_FENGHUA_INACTIVE=3
};
/* Host-only, isolated account cosmetics. Style/tier select one immutable
 * product. Cannot name another account, change the amount or supply a receipt.
 * ACTIVE/OFF require style=tier=0. EQUIP does not charge; BUY does not equip. */
#pragma pack(push,8)
typedef struct EcFenghuaRequest {
    uint32_t struct_size,struct_version,action,style,tier,reserved;
    EcNativePlayerIdentity player;
    EcPlayerId player_id;
    EcId128 world_instance;
    uint64_t session_generation;
} EcFenghuaRequest;
typedef struct EcFenghuaOriginal {
    uint32_t struct_size,struct_version,flags,style,tier,reserved;
    EcPlayerId player_id;
    EcId128 world_instance,order_id,receipt_id;
    int64_t coin_minor,committed_at_unix_ms;
} EcFenghuaOriginal;
typedef EcStatus (EC_CALL *EcApplyFenghua)(EcNativeBridgeToken,const EcFenghuaRequest*,EcFenghuaOriginal*) EC_NOEXCEPT;
typedef struct EcFenghuaApi {
    uint32_t struct_size,struct_version,api_major,api_minor;
    EcApplyFenghua apply;
} EcFenghuaApi;
#pragma pack(pop)
