#pragma once
#include "EternalSDK/Core/phase2_abi.h"
#include <filesystem>
#include <optional>

class Player;
class ItemStack;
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
