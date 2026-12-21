#pragma once
#include "../runtime/Host.hpp"
#include "EternalSDK/Core/native_maintenance_abi.h"
#include <charconv>
#include <string_view>

namespace eternal::adapter::maintenance {
// No cached grants or function pointers across reconnects, revocations or reloads.
inline bool currentStaff(eternal::host::Host& host, std::string_view xuid) noexcept {
    if (xuid.empty() || xuid.front()=='0') return false;
    uint64_t id{};
    const auto parsed=std::from_chars(xuid.data(),xuid.data()+xuid.size(),id);
    if (parsed.ec!=std::errc{} || parsed.ptr!=xuid.data()+xuid.size() || !id) return false;
    auto dispatch=host.guardTrustedDispatch();
    if (!dispatch) return false;
    const auto lookup=[&](std::string_view key, uint32_t major, uint32_t minor, uint32_t bytes) {
        const EmServiceRequest req{sizeof(req),EM_STRUCT_VERSION,
            {key.data(),static_cast<uint32_t>(key.size()),0},major,minor,0,0};
        EmServiceReference ref{sizeof(ref),EM_STRUCT_VERSION};
        return host.queryService(req,ref)==EM_OK && ref.generation && ref.table_size>=bytes
            ? ref.table : nullptr;
    };
    const auto* api=static_cast<const EcNativeIngressApi*>(lookup(EC_NATIVE_INGRESS_SERVICE_ID,
        EC_NATIVE_INGRESS_MAJOR,EC_NATIVE_INGRESS_MINOR,sizeof(EcNativeIngressApi)));
    const auto* staff=static_cast<const EcMaintenanceApi*>(lookup(EC_MAINTENANCE_SERVICE,
        EC_MAINTENANCE_MAJOR,EC_MAINTENANCE_MINOR,sizeof(EcMaintenanceApi)));
    if (!api || api->struct_size!=sizeof(*api) || api->struct_version!=EC_NATIVE_INGRESS_STRUCT_VERSION ||
        api->api_major!=EC_NATIVE_INGRESS_MAJOR || !api->instance_epoch ||
        !staff || staff->struct_size!=sizeof(*staff) || staff->struct_version!=EC_MAINTENANCE_VERSION ||
        staff->api_major!=EC_MAINTENANCE_MAJOR || !staff->check_staff) return false;
    return staff->check_staff(api->bridge_nonce,id)==EC_OK;
}
}
