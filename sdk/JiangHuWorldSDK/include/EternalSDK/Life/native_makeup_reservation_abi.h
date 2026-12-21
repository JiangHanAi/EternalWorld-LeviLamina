#pragma once
#include "EternalSDK/Core/phase2_abi.h"

#define EC_MAKEUP_APPROVAL_SERVICE "commerce.native.makeup-approval.v1"
#define EL_MAKEUP_RESERVATION_SERVICE "life.native.makeup-reservation.v1"
#define EL_MAKEUP_RESERVATION_VERSION 1u
#define EL_MAKEUP_RESERVATION_MAJOR 1u
#define EL_MAKEUP_RESERVATION_MINOR 0u
/* Host-only. Exact approval can reserve a historical request, never debit,
 * draw a reward, or write an ordinary/historical checkin. Hashes are exact
 * 64 lowercase hexadecimal bytes without a terminator. */
#pragma pack(push,8)
typedef struct EcMakeupReservationApproval {
    uint32_t struct_size,struct_version;
    EcId128 world_instance;
    int64_t review_id,approved_at,execution_day,first_day,end_day,fee_minor,expected_upper_numerator;
    char scope_digest[64],system_snapshot[64],assessment_hash[64];
} EcMakeupReservationApproval;
typedef struct ElHistoricalMakeupRequest {
    uint32_t struct_size,struct_version;
    EcPlayerId player_id;
    EcId128 world_instance;
    int64_t missed_day;
    EcMakeupReservationApproval approval;
} ElHistoricalMakeupRequest;
typedef struct ElHistoricalMakeupResult {
    uint32_t struct_size,struct_version;
    EcId128 reservation_id;
    int64_t missed_day,execution_day,calendar_month,reserved_at_unix_ms;
    uint32_t created,reserved;
} ElHistoricalMakeupResult;
typedef EcStatus (EC_CALL *EcReadMakeupApproval)(EcId128 world,EcMakeupReservationApproval*) EC_NOEXCEPT;
typedef EcStatus (EC_CALL *ElReserveHistoricalMakeup)(const ElHistoricalMakeupRequest*,ElHistoricalMakeupResult*) EC_NOEXCEPT;
typedef struct EcMakeupApprovalApi {
    uint32_t struct_size,struct_version,api_major,api_minor;
    EcReadMakeupApproval read;
} EcMakeupApprovalApi;
typedef struct ElMakeupReservationApi {
    uint32_t struct_size,struct_version,api_major,api_minor;
    ElReserveHistoricalMakeup reserve;
} ElMakeupReservationApi;
#pragma pack(pop)
