#pragma once
#include <array>
#include <cstdint>
#include <string_view>

namespace eternal::sdk {
struct CheckinMaterialSpec {
    std::string_view item;
    std::uint32_t minimum,maximum;
};
// Codes are index+1 and immutable for check-in v1. No potions or fallback item.
// Beef 3–4 is the safe intersection of frozen v1 3–6 and product spec 2–4.
inline constexpr std::array<CheckinMaterialSpec,7> checkinMaterials{{
    {"minecraft:bread",3,6},{"minecraft:cooked_beef",3,4},{"minecraft:torch",8,16},
    {"minecraft:arrow",8,16},{"minecraft:iron_ingot",1,3},{"minecraft:paper",4,8},{"minecraft:emerald",1,2}
}};
constexpr const CheckinMaterialSpec* checkinMaterial(std::uint32_t code,std::uint32_t count) {
    if(!code||code>checkinMaterials.size())return nullptr;
    const auto& spec=checkinMaterials[code-1];
    return count>=spec.minimum&&count<=spec.maximum?&spec:nullptr;
}
}
