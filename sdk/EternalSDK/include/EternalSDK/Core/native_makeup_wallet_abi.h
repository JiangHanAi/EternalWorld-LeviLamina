#pragma once
#include "EternalSDK/Life/native_makeup_draw_abi.h"

#define EC_MAKEUP_WALLET_SERVICE "core.native.makeup-wallet.v1"
#define EC_MAKEUP_WALLET_VERSION 1u
#define EC_MAKEUP_WALLET_MAJOR 1u
#define EC_MAKEUP_WALLET_MINOR 0u

enum {
    EC_MAKEUP_WALLET_READ=0,
    EC_MAKEUP_WALLET_SETTLE=1,
    EC_MAKEUP_WALLET_POSTED=1,
    EC_MAKEUP_WALLET_ORIGINAL=2
};
/* Isolated authenticated Host only. Verify the exact immutable Life 022
 * original, committed Core 014 fee and Life 025 read-only draw. Values in
 * draw are for comparison, never a caller-defined award. A success proves
 * only the silver + reputation legs, not XP, pickup, streak or completion. */
#pragma pack(push,8)
typedef struct EcMakeupWalletRequest {
    uint32_t struct_size,struct_version,action,reserved;
    EcNativePlayerIdentity player;
    uint64_t session_generation;
    ElHistoricalMakeupOriginal original;
    EcMakeupFeeResult fee;
    ElHistoricalMakeupDrawResult draw;
} EcMakeupWalletRequest;
typedef struct EcMakeupWalletResult {
    uint32_t struct_size,struct_version,flags,reserved;
    EcPlayerId player_id;
    EcId128 world_instance,reservation_id,fee_order_id,fee_receipt_id,order_id,receipt_id;
    int64_t missed_day,charged_day,fee_committed_at_unix_ms,source_frozen_at_unix_ms,committed_at_unix_ms;
    int64_t coin_minor,reputation,coin_after,reputation_after;
} EcMakeupWalletResult;
typedef EcStatus (EC_CALL *EcApplyMakeupWallet)(EcNativeBridgeToken,const EcMakeupWalletRequest*,
    EcMakeupWalletResult*) EC_NOEXCEPT;
typedef struct EcMakeupWalletApi {
    uint32_t struct_size,struct_version,api_major,api_minor;
    EcApplyMakeupWallet apply;
} EcMakeupWalletApi;
#pragma pack(pop)
