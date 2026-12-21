#pragma once
#include "EternalSDK/Core/phase2_abi.h"

#define EC_NATIVE_CONSIGNMENT_EXPIRY_SERVICE "commerce.native.consignment-expiry.v1"
#define EC_NATIVE_CONSIGNMENT_EXPIRY_VERSION 1u
#define EC_NATIVE_CONSIGNMENT_EXPIRY_MAJOR 1u
#define EC_NATIVE_CONSIGNMENT_EXPIRY_MINOR 0u

/* Trusted isolated Host game-thread timer only. The caller supplies no expiry,
 * player, payload, timestamp, or amount. This queues one original saved
 * custody parcel per proved expired listing; it never calls the game inventory. */
typedef struct EcNativeConsignmentExpiryApi {
    uint32_t struct_size,struct_version,api_major,api_minor;
    EcStatus (EC_CALL *sweep)(EcId128 verified_world) EC_NOEXCEPT;
} EcNativeConsignmentExpiryApi;
