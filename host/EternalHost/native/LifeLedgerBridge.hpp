#pragma once
#include "runtime/Host.hpp"
#include "EternalSDK/Core/native_ingress_abi.h"
#include "EternalSDK/Core/commerce_inventory_abi.h"
#include "EternalSDK/Life/native_checkin_xp_abi.h"
#include <cstdint>
#include <filesystem>
#include <string_view>

class Level;
namespace eternal::adapter::life_ledger {
EcStatus pickupStarterItem(eternal::host::Host&,const std::filesystem::path&,Level&,EcPlayerId,
                           std::string_view claim,std::uint32_t line,std::int64_t attempt,
                           EcCommercePrepareClaim,EcCommerceApplyStack,void*) noexcept;
EcStatus finalizeCheckin(eternal::host::Host&,const std::filesystem::path&,Level&,const EcNativeIngressApi&,
                         const EcNativePlayerIdentity&,EcPlayerId,std::uint64_t,std::string_view,std::int64_t& day) noexcept;
EcStatus claimCheckinMaterial(eternal::host::Host&,const std::filesystem::path&,Level&,const EcNativeIngressApi&,
    const EcNativePlayerIdentity&,EcPlayerId,std::uint64_t,std::string_view,std::int64_t,EcCommercePrepareClaim,
    EcCommerceApplyStack,void*,std::int64_t& day,std::int64_t& original) noexcept;
EcStatus claimCheckinXp(eternal::host::Host&,const std::filesystem::path&,Level&,const EcNativeIngressApi&,
                        const EcNativePlayerIdentity&,EcPlayerId,std::uint64_t,std::string_view,
                        std::int64_t,ElCheckinXpLiveApply,void*) noexcept;
enum class Outcome { Invalid, Disabled, NoMatch, Unconfirmed, Linked, OriginalNeedsLink };
Outcome applyStarterSilver(eternal::host::Host&,const std::filesystem::path&,Level&,const EcNativeIngressApi&,
                           const EcNativePlayerIdentity&,EcPlayerId,std::uint64_t,std::string_view,bool) noexcept;
Outcome apply(eternal::host::Host&,const std::filesystem::path&,Level&,const EcNativeIngressApi&,
              const EcNativePlayerIdentity&,EcPlayerId,std::uint64_t,std::string_view) noexcept;
}
