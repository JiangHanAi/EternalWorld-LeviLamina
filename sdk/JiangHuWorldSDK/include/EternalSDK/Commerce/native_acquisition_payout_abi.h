#pragma once
#include "EternalSDK/Core/native_ingress_abi.h"
#include "EternalSDK/Core/commerce_inventory_abi.h"

#define EC_ACQUISITION_INTAKE_SERVICE "commerce.native.acquisition-intake.v1"
#define EC_ACQUISITION_EARNING_SERVICE "core.native.acquisition-earning.v1"
#define EC_ACQUISITION_APPROVAL_SERVICE "commerce.native.acquisition-approval.v1"
#define EC_ACQUISITION_PAYOUT_VERSION 1u
#define EC_ACQUISITION_PAYOUT_MAJOR 1u
#define EC_ACQUISITION_PAYOUT_MINOR 0u

enum {
    EC_ACQUISITION_READ = 0,
    EC_ACQUISITION_BEGIN = 1,
    EC_ACQUISITION_FINISH = 2,
    EC_ACQUISITION_STAGED = 1,
    EC_ACQUISITION_RECORDED = 2
};
/* Host only. All fields derive from private Commerce rows and exact saved-inventory
 * review, never from client-supplied amount, quantity, reviewer or evidence.
 * Char fields must be NUL-terminated and their padding must be zero. */
typedef struct EcAcquisitionOrigin {
    EcId128 world, seller, quote, custody, approval;
    int64_t order_id, quantity, amount_minor, quoted_at_ms, approved_at_ms;
    char item[64], seal[65];
} EcAcquisitionOrigin;
typedef struct EcAcquisitionEarnRequest {
    uint32_t struct_size, struct_version, action, reserved;
    EcNativePlayerIdentity player;
    uint64_t session_generation;
    EcAcquisitionOrigin origin;
    EcId128 original_attempt; /* zero only for no-original READ before staging */
    int64_t staged_at_ms;
} EcAcquisitionEarnRequest;
typedef struct EcAcquisitionEarnReply {
    uint32_t struct_size, struct_version;
    EcAcquisitionOrigin origin;
    EcId128 original_attempt, receipt;
    int64_t staged_at_ms, completed_at_ms;
} EcAcquisitionEarnReply;
typedef struct EcAcquisitionApprovalRequest {
    uint32_t struct_size, struct_version, action, reserved;
    EcId128 world, player, attempted_request;
    int64_t order_id;
} EcAcquisitionApprovalRequest;
typedef struct EcAcquisitionApprovalReply {
    uint32_t struct_size, struct_version, flags, reserved;
    EcAcquisitionOrigin origin;
    EcId128 original_attempt, receipt;
    int64_t staged_at_ms, completed_at_ms;
} EcAcquisitionApprovalReply;
typedef struct EcAcquisitionEarningApi {
    uint32_t struct_size, struct_version, api_major, api_minor;
    EcStatus (EC_CALL *execute)(EcNativeBridgeToken,const EcAcquisitionEarnRequest*,
                               EcAcquisitionEarnReply*) EC_NOEXCEPT;
} EcAcquisitionEarningApi;
typedef struct EcAcquisitionApprovalApi {
    uint32_t struct_size, struct_version, api_major, api_minor;
    EcStatus (EC_CALL *execute)(const EcAcquisitionApprovalRequest*,const EcAcquisitionEarnReply*,
                               EcAcquisitionApprovalReply*) EC_NOEXCEPT;
} EcAcquisitionApprovalApi;
/* Intakes are bound to a verified isolated save in the same durable commit
 * that precedes the first engine callback. Legacy custody take remains unbound. */
typedef struct EcAcquisitionIntakeApi {
    uint32_t struct_size, struct_version, api_major, api_minor;
    EcStatus (EC_CALL *take)(EcId128 world,EcPlayerId,EcRequestId,uint32_t slot,uint32_t count,
        EcUtf8View item,EcUtf8View nbt,EcUtf8View display,EcCommerceApplyStack,void*,EcUtf8Buffer*) EC_NOEXCEPT;
} EcAcquisitionIntakeApi;
