#pragma once

#include <array>
#include <cstdint>
#include <string_view>

namespace eternal::life::honorary {
enum class Title : std::uint32_t { Default=0, Streak=1, Lifetime=2, Commission=3 };
inline constexpr std::int64_t streakTarget=30;
inline constexpr std::int64_t lifetimeTarget=100;
inline constexpr std::int64_t commissionTarget=200;
inline constexpr std::array allTitles{Title::Default,Title::Streak,Title::Lifetime,Title::Commission};
constexpr bool validWire(std::int64_t wire) noexcept {
    return wire>=0 && wire<=static_cast<std::int64_t>(allTitles.back());
}
constexpr std::uint32_t bit(Title id) noexcept {
    switch (id) {
    case Title::Streak:return 1;
    case Title::Lifetime:return 2;
    case Title::Commission:return 4;
    default:return 0;
    }
}
inline constexpr auto allBits=bit(Title::Streak)|bit(Title::Lifetime)|bit(Title::Commission);
constexpr std::string_view name(Title id) noexcept {
    switch (id) {
    case Title::Default:return "初入江湖";
    case Title::Streak:return "风雨无阻";
    case Title::Lifetime:return "百日故人";
    case Title::Commission:return "江湖勤客";
    }
    return {};
}
constexpr std::string_view key(Title id) noexcept {
    switch (id) {
    case Title::Default:return "default";
    case Title::Streak:return "streak";
    case Title::Lifetime:return "lifetime";
    case Title::Commission:return "commission";
    }
    return {};
}
} // namespace eternal::life::honorary
