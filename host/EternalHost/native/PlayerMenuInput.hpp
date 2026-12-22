#pragma once
#include "EternalSDK/UI/player_menu_layout.hpp"
#include <chrono>
#include <cstdint>
#include <string_view>

namespace eternal::adapter::player_menu {
using ui::player_menu::Route;
using ui::player_menu::entries;
// Only ordinary, unmodified vanilla clocks may select the public shortcut.
// An approved or malformed admin seal is never interpreted as a player item.
constexpr bool plainClock(std::string_view type, unsigned count, unsigned aux, bool hasData) {
    return type=="minecraft:clock" && count>0 && count<=64 && aux==0 && !hasData;
}
constexpr bool surface(bool sneaking,std::string_view name) {
    return sneaking && (name=="minecraft:stone" || name=="minecraft:cobblestone");
}
// Per authenticated session. Aliases and both real gestures use one gate;
// cancellation releases the window; an expired/replaced ticket cannot release its successor.
struct Gate {
    using Clock=std::chrono::steady_clock;
    using Time=Clock::time_point;
    std::uint64_t current{};
    bool showing{};
    Time until{}, after{};
    enum class State { Ready, Open, Cooling };
    State state(Time now) const noexcept {
        if (showing && now<until) return State::Open;
        return now<after ? State::Cooling : State::Ready;
    }
    bool ready(Time now) const noexcept {return state(now)==State::Ready;}
    std::uint64_t open(Time now) noexcept {
        if (!ready(now)) return 0;
        return issue(now);
    }
    // An explicit Back action may return immediately. Only the active child can rotate
    // its own ticket; repeated, timed-out, and superseded form callbacks fail closed.
    std::uint64_t fromChild(std::uint64_t ticket,Time now) noexcept {
        if(showing || !accepts(ticket,now))return 0;
        return issue(now);
    }
private:
    std::uint64_t issue(Time now) noexcept {
        if (++current==0) ++current;
        showing=true;
        until=now+std::chrono::minutes(2);
        after=now+std::chrono::milliseconds(700);
        return current;
    }
public:
    bool accepts(std::uint64_t ticket,Time now) const noexcept {
        return ticket && ticket==current && now<until;
    }
    bool close(std::uint64_t ticket) noexcept {
        if (!ticket || ticket!=current || !showing) return false;
        showing=false; return true;
    }
};
}
