#pragma once
#include <array>
#include <string_view>

namespace eternal::sdk {
// Immutable ordinary v1 distribution: separate uniform base, XP, and one
// uniformly chosen branch; count is uniform inside that branch. Updating the
// regular distribution requires a new version, not editing these facts.
struct CheckinV1Drop { std::string_view id; int min,max; };
inline constexpr std::array checkinV1Drops{
    CheckinV1Drop{"minecraft:bread",3,6},CheckinV1Drop{"minecraft:cooked_beef",2,4},
    CheckinV1Drop{"minecraft:torch",8,16},CheckinV1Drop{"minecraft:arrow",8,16},
    CheckinV1Drop{"minecraft:iron_ingot",1,3},CheckinV1Drop{"",50,100},
    CheckinV1Drop{"healing_potion",1,1},CheckinV1Drop{"night_vision_potion",1,1},
    CheckinV1Drop{"minecraft:paper",4,8},CheckinV1Drop{"minecraft:emerald",1,2},
};
inline constexpr int checkinV1BaseMin=80,checkinV1BaseMax=160;
inline constexpr int checkinV1XpMin=60,checkinV1XpMax=120,checkinV1Reputation=10;
} // namespace eternal::sdk
