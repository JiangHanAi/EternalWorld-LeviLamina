#pragma once
#include <array>
#include <cstdint>
#include <string_view>

namespace eternal::presentation::fenghua {
struct Style {std::uint32_t id;std::string_view key,name,effect;};
inline constexpr std::array styles{
    Style{1,"sakura","落樱","eternalworld:trail_sakura"},
    Style{2,"breeze","清风","eternalworld:trail_breeze"},
    Style{3,"frost","寒霜","eternalworld:trail_frost"},
    Style{4,"ember","星火","eternalworld:trail_ember"},
    Style{5,"ink","墨韵","eternalworld:trail_ink"},
    Style{6,"gold","金芒","eternalworld:trail_gold"}
};
inline constexpr std::array<std::int64_t,5> priceMinor{100000,200000,400000,800000,1500000};
constexpr auto style(std::uint32_t id) noexcept -> const Style* {
    return id>=1&&id<=styles.size()?&styles[id-1]:nullptr;
}
constexpr auto fee(std::uint32_t tier) noexcept -> std::int64_t {
    return tier>=1&&tier<=priceMinor.size()?priceMinor[tier-1]:0;
}
}
