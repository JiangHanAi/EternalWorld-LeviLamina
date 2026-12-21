#pragma once
#include <array>
#include <cstdint>
#include <string_view>

namespace eternal::life::paid_titles {
// Protocol v1: IDs, minimum reputation and prices are immutable for old
// purchases. New products must use new IDs/version, never reinterpret these.
struct Rank {std::uint32_t id;std::string_view name;std::int64_t reputation,coinMinor;};
inline constexpr std::array catalog{
    Rank{1,"江湖新秀",100,30000}, Rank{2,"小有名气",300,80000},
    Rank{3,"一方侠客",800,200000}, Rank{4,"名动江湖",1500,500000},
    Rank{5,"江湖名宿",3000,1000000}, Rank{6,"名满天下",5000,2000000},
};
constexpr const Rank* find(std::uint32_t id) noexcept {
    return id>=1 && id<=catalog.size()?&catalog[id-1]:nullptr;
}
}
