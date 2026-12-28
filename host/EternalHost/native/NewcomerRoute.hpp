#pragma once
#include "PlayerMenuInput.hpp"
#include <array>
#include <optional>

namespace eternal::adapter::newcomer {
using player_menu::Route;
inline constexpr std::array steps{Route::Handbook,Route::Archive,Route::Checkin,Route::Station,Route::Bounties};
inline constexpr std::array titles{"① 读江湖手册","② 办理新手行囊","③ 核对今日签到","④ 探访免费驿站","⑤ 第一条委托"};
// Navigation notes only. They belong to LLAdapter::Session and disappear on disconnect.
// No field in this object represents eligibility, a completed task, or a reward.
struct Notes {
    std::array<bool,steps.size()> opened{};
    bool atLandmark{};
    std::size_t next() const noexcept {
        for(std::size_t i=0;i<opened.size();++i) if(!opened[i]) return i;
        return opened.size();
    }
};
struct Slot {
    enum Kind { Business,Guide,Home,Close } kind;
    std::size_t index{};
};
struct Layout {
    std::array<Slot,player_menu::entries.size()+2> slots{};
    std::size_t count{};
    constexpr void add(Slot s){slots[count++]=s;}
    constexpr std::optional<Slot> at(int i) const {
        if(i<0 || static_cast<std::size_t>(i)>=count) return {};
        return slots[static_cast<std::size_t>(i)];
    }
};
constexpr Layout layout(bool guide,const ui::player_menu::Order& order){
    Layout out{};
    if(guide){
        for(auto step:steps)
            for(std::size_t i=0;i<player_menu::entries.size();++i)
                if(step==player_menu::entries[i].route){out.add({Slot::Business,i});break;}
        out.add({Slot::Home});
    }else{
        for(auto i:order){
            out.add({Slot::Business,i});
            if(player_menu::entries[i].route==Route::Checkin)out.add({Slot::Guide});
        }
    }
    out.add({Slot::Close});
    return out;
}
static_assert(layout(true,ui::player_menu::defaultOrder()).count==steps.size()+2);
constexpr std::size_t stepIndex(Route route){
    for(std::size_t i=0;i<steps.size();++i)if(steps[i]==route)return i;
    return steps.size();
}
}
