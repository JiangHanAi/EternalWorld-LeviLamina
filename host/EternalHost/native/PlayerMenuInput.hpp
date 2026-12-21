#pragma once
#include <array>
#include <chrono>
#include <cstdint>
#include <string_view>

namespace eternal::adapter::player_menu {
enum class Route { Checkin, Archive, Bank, Bounties, Station, Market, Shop, Handbook, Reputation, Fenghua };
struct Entry { Route route; const char* title; };
inline constexpr std::array entries{
    Entry{Route::Checkin,"今日签到 · 奖励与连签"}, Entry{Route::Archive,"我的江湖档案"},
    Entry{Route::Bank,"江湖钱庄"}, Entry{Route::Bounties,"悬赏堂"},
    Entry{Route::Station,"公共驿站 · 免费地标"}, Entry{Route::Market,"江湖集市"},
    Entry{Route::Shop,"大侠商铺"}, Entry{Route::Handbook,"江湖手册与公告"},
    Entry{Route::Reputation,"江湖名望堂"}, Entry{Route::Fenghua,"风华阁"},
};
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
    bool ready(Time now) const noexcept {return (!showing || now>=until) && now>=after;}
    std::uint64_t open(Time now) noexcept {
        if (!ready(now)) return 0;
        if (++current==0) ++current;
        showing=true;
        until=now+std::chrono::minutes(2);
        after=now+std::chrono::milliseconds(700);
        return current;
    }
    bool accepts(std::uint64_t ticket,Time now) const noexcept {
        return ticket && ticket==current && now<until;
    }
    bool close(std::uint64_t ticket) noexcept {
        if (!ticket || ticket!=current || !showing) return false;
        showing=false; return true;
    }
};
}
