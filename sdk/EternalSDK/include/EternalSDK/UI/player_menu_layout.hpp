#pragma once
#include <array>
#include <cstddef>
#include <optional>
#include <string_view>

namespace eternal::ui::player_menu {
enum class Route { Checkin, Archive, Bank, Bounties, Station, Market, Shop, Orders, EventPass, Handbook, Reputation, Fenghua, Compact };
struct Entry { Route route; const char* title; std::string_view module, id; };
inline constexpr std::array entries{
    Entry{Route::Checkin,"今日签到 · 奖励与连签","life","checkin"}, Entry{Route::Archive,"我的江湖档案","life","archive"},
    Entry{Route::Bank,"江湖钱庄","commerce","bank"}, Entry{Route::Bounties,"悬赏堂","content","bounties"},
    Entry{Route::Station,"公共驿站 · 免费地标","world","station"}, Entry{Route::Market,"江湖集市","commerce","market"},
    Entry{Route::Shop,"大侠商铺","commerce","shop"}, Entry{Route::Orders,"我的订单与包裹","commerce","orders"},
    Entry{Route::EventPass,"活动报名券","content","event-pass"}, Entry{Route::Handbook,"江湖手册与公告","content","handbook"},
    Entry{Route::Reputation,"江湖名望堂","core","reputation"}, Entry{Route::Fenghua,"风华阁","world","fenghua"},
    Entry{Route::Compact,"个人轻量浮条","presentation","compact"},
};
using Order=std::array<std::size_t,entries.size()>;
constexpr Order defaultOrder() noexcept {
    Order result{};
    for(std::size_t i=0;i<result.size();++i)result[i]=i;
    return result;
}
// Pin today's check-in; prioritize known shortcuts, then append every unlisted route.
// The config cannot remove buttons, introduce commands, or grant access.
template<class Keys>
constexpr std::optional<Order> prioritize(const Keys& keys) noexcept {
    if(keys.size()>=entries.size())return {};
    Order order{};std::array<bool,entries.size()> used{};
    std::size_t next=1;used[0]=true;
    for(const auto& key:keys){
        std::size_t i=1;
        while(i<entries.size() && entries[i].id!=key)++i;
        if(i==entries.size() || used[i])return {};
        order[next++]=i;used[i]=true;
    }
    for(std::size_t i=1;i<entries.size();++i)if(!used[i])order[next++]=i;
    return order;
}
} // namespace eternal::ui::player_menu
