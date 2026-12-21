#pragma once
#include <string_view>

namespace eternal::adapter::harvest {
// All accepted blocks use Bedrock's integer growth state. Unknown states
// and stems are never inferred from loot, item identifiers or block age.
inline constexpr bool eligible(std::string_view type,int growth,bool moreCrops) noexcept {
    return growth==7 && (type=="minecraft:wheat" || (moreCrops &&
        (type=="minecraft:carrots" || type=="minecraft:potatoes" || type=="minecraft:beetroot")));
}
}
