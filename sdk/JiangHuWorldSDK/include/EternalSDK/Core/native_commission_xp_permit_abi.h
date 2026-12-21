#pragma once
#include "EternalSDK/Core/native_ingress_abi.h"

#define EC_COMMISSION_XP_PERMIT_SERVICE "core.native.commission-xp-permit.v1"
#define EC_COMMISSION_XP_PERMIT_VERSION 1u
#define EC_COMMISSION_XP_PERMIT_MAJOR 1u
#define EC_COMMISSION_XP_PERMIT_MINOR 0u

enum {
    EC_COMMISSION_XP_PERMIT_READ=0,
    EC_COMMISSION_XP_PERMIT_ADMIT=1,
    EC_COMMISSION_XP_PERMIT_NEW=1,
    EC_COMMISSION_XP_PERMIT_READ_ONLY=2
};
/* Trusted isolated Host only. Pin the exact saved Life intent and live before
 * XP; do not call the engine unless ADMIT returned a fresh, unexpired permit.
 * ADMIT replays never return authority. READ is never an admission, including
 * when an existing permit expired or the original engine result is unknown.
 * Mixed plans need the exact actual Core coin/reputation receipt. For pure XP
 * both amounts and currency_receipt must be zero. This ABI never grants XP
 * itself and never creates a currency receipt or any generic mutation grant. */
typedef struct EcCommissionXpPermitRequest {
    uint32_t struct_size,struct_version,action,reserved;
    EcNativePlayerIdentity player;
    uint64_t session_generation;
    EcPlayerId player_id;
    EcId128 world_instance,origin_id,authorization_id,currency_receipt;
    EcUtf8View definition_key;
    int64_t definition_revision,scope_start_ms,scope_end_ms,xp_amount,before_xp,coin_minor,reputation;
} EcCommissionXpPermitRequest;
typedef struct EcCommissionXpPermitResult {
    uint32_t struct_size,struct_version,flags,reserved;
    EcPlayerId player_id;
    EcId128 world_instance,origin_id,authorization_id,currency_receipt,permit_id;
    int64_t definition_revision,scope_start_ms,scope_end_ms,xp_amount,before_xp,coin_minor,reputation;
    uint64_t issued_at_unix_ms,expires_at_unix_ms;
} EcCommissionXpPermitResult;
typedef EcStatus (EC_CALL *EcCommissionXpPermitApply)(EcNativeBridgeToken,const EcCommissionXpPermitRequest*,
    EcCommissionXpPermitResult*) EC_NOEXCEPT;
typedef struct EcCommissionXpPermitApi {
    uint32_t struct_size,struct_version,api_major,api_minor;
    EcCommissionXpPermitApply apply;
} EcCommissionXpPermitApi;
