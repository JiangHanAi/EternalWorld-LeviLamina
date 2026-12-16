#pragma once
#include <cstdint>
#include <string_view>

namespace eternal::sdk {
struct RecyclePrice {
    std::string_view item, category;
    std::int64_t batch, priceMinor, quota;
};
// v3.3.3 lower end of each reference price range; no player-supplied price.
// Explicit allowlist: aliases share the same category quota.
inline constexpr RecyclePrice recyclePrices[]{
    {"minecraft:wheat","crop",16,800,320},
    {"minecraft:carrot","crop",16,800,320},
    {"minecraft:potato","crop",16,800,320},
    {"minecraft:sugar_cane","crop",16,1000,320},
    {"minecraft:reeds","crop",16,1000,320},
    {"minecraft:oak_log","wood_stone",16,1000,320},
    {"minecraft:spruce_log","wood_stone",16,1000,320},
    {"minecraft:birch_log","wood_stone",16,1000,320},
    {"minecraft:jungle_log","wood_stone",16,1000,320},
    {"minecraft:acacia_log","wood_stone",16,1000,320},
    {"minecraft:dark_oak_log","wood_stone",16,1000,320},
    {"minecraft:cobblestone","wood_stone",64,800,320},
    {"minecraft:iron_ingot","iron_ingot",8,3500,64},
    {"minecraft:rotten_flesh","mob_drops",32,500,160},
    {"minecraft:bone","mob_drops",32,500,160},
    {"minecraft:gunpowder","mob_drops",16,2000,160},
};
inline constexpr const RecyclePrice* recyclePrice(std::string_view id) noexcept {
    for (const auto& price : recyclePrices) if(price.item==id) return &price;
    return nullptr;
}
inline constexpr bool validSingleStackAcquisition(std::string_view item,std::int64_t quantity,
                                                   std::int64_t amount) noexcept {
    const auto* p=recyclePrice(item);
    if(!p||quantity<=0||quantity>64||quantity>p->quota||quantity%p->batch)return false;
    const auto base=quantity/p->batch*p->priceMinor;
    return amount==base||amount==base*80/100; // Exact frozen quote (with/without category decay).
}
inline constexpr std::int64_t acquisitionQuoteDay(std::int64_t t) noexcept {
    return t>0&&t<=253402271999999LL?(t+28800000)/86400000:-1; // Beijing midnight.
}
}
