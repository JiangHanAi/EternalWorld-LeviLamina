#pragma once
#include "runtime/Host.hpp"
#include "EternalSDK/Core/native_ingress_abi.h"
#include <cstdint>
#include <filesystem>
#include <string_view>

class Level;
namespace eternal::adapter::life_ledger {
enum class Outcome { Invalid, Disabled, NoMatch, Unconfirmed, Linked, OriginalNeedsLink };
Outcome apply(eternal::host::Host&,const std::filesystem::path&,Level&,const EcNativeIngressApi&,
              const EcNativePlayerIdentity&,EcPlayerId,std::uint64_t,std::string_view) noexcept;
}
