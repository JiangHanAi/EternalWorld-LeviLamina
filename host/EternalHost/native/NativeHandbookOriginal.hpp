#pragma once
#include "EternalSDK/Core/phase2_abi.h"
#include <filesystem>
#include <optional>
#include <string>

class Player;
class ItemStack;
namespace eternal::adapter {
// A deny-only transfer rule. A seal is never a positive authentication.
bool restrictedInventoryItem(const ItemStack&) noexcept;
}
namespace eternal::adapter::native_handbook {
struct Original {
    EcId128 world{},claim{},serial{};
};
bool hasSeal(const ItemStack&) noexcept;
// Reads exact actual selected compass and only the present owner's one private
// artifact. Never writes, loads items, moves inventory or changes protections.
std::optional<Original> read(const std::filesystem::path&,Player&,EcPlayerId,EcId128 world,
                             const ItemStack* gesture=nullptr) noexcept;
}

namespace eternal::adapter::native_management_clock {
struct Original { EcId128 world{},approval{},serial{}; std::string evidenceHash; };
bool hasSeal(const ItemStack&) noexcept;
// Present owner and isolated save must match the live native stack and
// the private reviewed issue/reload evidence. Does not write any item flags.
std::optional<Original> read(const std::filesystem::path&,Player&,EcPlayerId,
                             const ItemStack* gesture=nullptr) noexcept;
}
