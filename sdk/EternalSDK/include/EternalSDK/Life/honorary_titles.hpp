#pragma once

#include <cstdint>
#include <string_view>

namespace eternal::life::honorary {
enum class Title : std::uint32_t { Default=0, Streak=1, Lifetime=2 };
inline constexpr std::int64_t streakTarget=30;
inline constexpr std::int64_t lifetimeTarget=100;
constexpr std::uint32_t bit(Title id) noexcept {
    switch (id) {
    case Title::Streak:return 1;
    case Title::Lifetime:return 2;
    default:return 0;
    }
}
constexpr std::string_view name(Title id) noexcept {
    switch (id) {
    case Title::Default:return "初入江湖";
    case Title::Streak:return "风雨无阻";
    case Title::Lifetime:return "百日故人";
    }
    return {};
}
constexpr std::string_view key(Title id) noexcept {
    switch (id) {
    case Title::Default:return "default";
    case Title::Streak:return "streak";
    case Title::Lifetime:return "lifetime";
    }
    return {};
}
} // namespace eternal::life::honorary
