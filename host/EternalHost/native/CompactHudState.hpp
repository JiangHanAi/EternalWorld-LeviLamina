#pragma once
#include <chrono>
#include <cstdint>
#include <string_view>

namespace eternal::adapter::personal_hud {
using HudClock=std::chrono::steady_clock;
enum class CheckinSignal { Unknown, Unrequested, Pending, Settled };
struct CompactReading {
    CheckinSignal signal{CheckinSignal::Unknown};
    std::int64_t day{-1};
    HudClock::time_point sampled{};
};
inline constexpr auto compactCadence=std::chrono::milliseconds(2400);
inline constexpr auto compactMaxAge=std::chrono::seconds(30);
constexpr std::string_view compactCaption(CompactReading read,std::int64_t currentDay,HudClock::time_point now) noexcept {
    if (currentDay<0 || read.day!=currentDay || now<read.sampled || now-read.sampled>=compactMaxAge)
        return "签到待核对";
    switch(read.signal) {
    case CheckinSignal::Unrequested: return "签到未登记";
    case CheckinSignal::Pending: return "签到奖励待结算";
    case CheckinSignal::Settled: return "签到已结算";
    default: return "签到待核对";
    }
}
}
