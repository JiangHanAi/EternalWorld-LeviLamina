#pragma once
#include "EternalSDK/Life/native_checkin_material_abi.h"

#define EC_CHECKIN_MATERIAL_PROOF_SERVICE "commerce.native.checkin-material-proof.v1"
#define EC_CHECKIN_MATERIAL_PROOF_VERSION 1u
#define EC_CHECKIN_MATERIAL_PROOF_MAJOR 1u
#define EC_CHECKIN_MATERIAL_PROOF_MINOR 0u

/* Trusted Host-only read. Submit the exact frozen route with original_id>0.
 * expected_attempt=0 resolves the final saved attempt; a positive value pins
 * it. No inventory callback is run and the request cannot change storage.
 * EC_OK requires final independent saved-inventory Owner review plus the
 * sealed attempt/slot plan; neither a live write nor a pending row is proof.
 * All hashes are exactly 64 lowercase ASCII hex bytes without a terminator. */
typedef struct EcCheckinMaterialProof {
    uint32_t struct_size,struct_version;
    ElCheckinMaterial route;
    uint64_t reviewed_at_unix_ms;
    uint32_t slot,reserved;
    char before_hash[64],after_hash[64],proof_digest[64];
} EcCheckinMaterialProof;
typedef EcStatus (EC_CALL *EcCheckinMaterialReadProof)(const ElCheckinMaterial*,
    EcCheckinMaterialProof*) EC_NOEXCEPT;
typedef struct EcCheckinMaterialProofApi {
    uint32_t struct_size,struct_version,api_major,api_minor;
    EcCheckinMaterialReadProof read;
} EcCheckinMaterialProofApi;
