#pragma once
#include "EternalSDK/Core/native_paid_title_abi.h"

#define EL_PAID_TITLE_EQUIPMENT_SERVICE "life.native.paid-title-equipment.v1"
#define EL_PAID_TITLE_EQUIPMENT_VERSION 1u
#define EL_PAID_TITLE_EQUIPMENT_MAJOR 1u
#define EL_PAID_TITLE_EQUIPMENT_MINOR 0u

/* Private Host-only equipment mutation. Accepts only the exact ORIGINAL
 * Core receipt just re-read by the trusted Host for the current connection.
 * Cannot buy, mint, sell, move assets or expose another user's purchases. */
#pragma pack(push,8)
typedef EcStatus (EC_CALL *ElEquipPaidTitle)(const EcPaidTitleOriginal*) EC_NOEXCEPT;
typedef struct ElPaidTitleEquipmentApi {
    uint32_t struct_size,struct_version,api_major,api_minor;
    ElEquipPaidTitle equip;
} ElPaidTitleEquipmentApi;
#pragma pack(pop)
