#pragma once

#include "EternalSDK/Life/checkin_economy.hpp"
#include <charconv>
#include <cstdint>
#include <numeric>
#include <optional>
#include <string_view>

namespace eternal::life::detail {
struct MakeupDrawV1 {
    std::int64_t baseCoinMinor{},xp{},reputation{},itemCount{},extraCoinMinor{};
    std::string_view item;
};

// The fee transaction receipt is Core-generated randomblob(16), not the
// deterministic order ID and never a player operand. Once the same receipt
// exists, this decoder always yields the same v1 outcome, even after loss of
// an uncommitted Life transaction. It is neither an RNG reseed nor a fallback
// to a different receipt. Mixed radix preserves independent base, XP, branch,
// and an exactly uniform count *within* the selected branch.
inline std::optional<MakeupDrawV1> decodeOriginalMakeupV1(std::string_view receipt) {
    using namespace eternal::sdk;
    if(receipt.size()!=32||receipt.find_first_not_of("0123456789abcdef")!=receipt.npos||
       receipt=="00000000000000000000000000000000")return {};
    constexpr auto countSlots=[] {
        std::uint64_t slots=1;
        for(const auto& drop:checkinV1Drops)
            slots=std::lcm(slots,static_cast<std::uint64_t>(drop.max-drop.min+1));
        return slots;
    }();
    constexpr std::uint64_t baseSlots=checkinV1BaseMax-checkinV1BaseMin+1;
    constexpr std::uint64_t xpSlots=checkinV1XpMax-checkinV1XpMin+1;
    constexpr auto branches=checkinV1Drops.size();
    constexpr std::uint64_t radix=baseSlots*xpSlots*branches*countSlots;
    static_assert(radix==151194600); // Do not silently edit the immutable decoder/pool v1.
    constexpr auto biasCut=(std::uint64_t{0}-radix)%radix;
    for(unsigned offset=0;offset<32;offset+=16) {
        const auto* first=receipt.data()+offset;
        std::uint64_t sample{};
        const auto parsed=std::from_chars(first,first+16,sample,16);
        if(parsed.ec!=std::errc{}||parsed.ptr!=first+16)return {};
        if(sample<biasCut)continue;
        auto choice=sample%radix;
        const auto base=checkinV1BaseMin+static_cast<std::int64_t>(choice%baseSlots);
        choice/=baseSlots;
        const auto xp=checkinV1XpMin+static_cast<std::int64_t>(choice%xpSlots);
        choice/=xpSlots;
        const auto& branch=checkinV1Drops[choice%branches];
        choice/=branches;
        const auto units=branch.min+static_cast<std::int64_t>(choice%(branch.max-branch.min+1));
        return MakeupDrawV1{100*base,xp,checkinV1Reputation,branch.id.empty()?0:units,
            branch.id.empty()?100*units:0,branch.id};
    }
    // Both fixed halves rejected: stop for review, never charge/retry/reroll.
    return {};
}
} // namespace eternal::life::detail
