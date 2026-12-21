#pragma once
#include "EternalSDK/Life/native_streak_material_policy_abi.h"
#include <chrono>
#include <array>
#include <cstdint>
#include <string>
#include <string_view>

namespace eternal::sdk {
// Vanilla plain stack types already independently used by check-in delivery.
inline constexpr std::array<std::string_view,7> streakMaterialVanilla{
    "minecraft:arrow","minecraft:bread","minecraft:cooked_beef","minecraft:emerald",
    "minecraft:iron_ingot","minecraft:paper","minecraft:torch"};
inline constexpr std::string_view monthlyStreakBook="minecraft:written_book";
inline constexpr std::string_view monthlyStreakTitle="《江湖月帖》";
inline bool streakMaterialId(EcId128 id) noexcept {return id.low||id.high;}
inline bool streakMaterialSame(EcId128 a,EcId128 b) noexcept {return a.low==b.low&&a.high==b.high;}
inline bool streakMaterialHex(std::string_view text,std::size_t length) noexcept {
    return text.size()==length&&text.find_first_not_of('0')!=text.npos&&
        text.find_first_not_of("0123456789abcdef")==text.npos;
}
inline std::string streakMaterialKey(EcId128 id) {
    constexpr char alphabet[]="0123456789abcdef";
    std::string out(32,'0');
    for(unsigned i=0;i<16;++i) {
        out[i]=alphabet[(id.high>>((15-i)*4))&15];
        out[i+16]=alphabet[(id.low>>((15-i)*4))&15];
    }
    return out;
}
inline constexpr std::uint32_t streakMaterialKind(std::uint32_t tier) noexcept {
    return tier==3?EC_STREAK_MATERIAL_BASIC_SUPPLY:tier==7?EC_STREAK_MATERIAL_BETTER_SUPPLY:
           tier==30?EC_STREAK_MATERIAL_MONTHLY_COLLECTIBLE:0;
}
inline constexpr bool streakMaterialValidMonth(std::int64_t month) noexcept {
    return month>=197001&&month<=999912&&month%100>=1&&month%100<=12;
}
inline std::int64_t streakMaterialMonth(std::int64_t wall) noexcept {
    if(wall<259200000||wall>253402271999999LL)return 0;
    using namespace std::chrono;
    const auto day=floor<days>(sys_time<milliseconds>{milliseconds{wall+28800000}});
    const year_month_day date{day};
    return date.ok()?static_cast<int>(date.year())*100+static_cast<unsigned>(date.month()):0;
}
inline bool streakMaterialOriginalValid(const ElStreakMaterialOriginal& o,std::int64_t now) noexcept {
    return o.struct_size==sizeof(o)&&o.struct_version==EC_STREAK_MATERIAL_POLICY_VERSION&&!o.reserved&&
        streakMaterialKind(o.tier)&&o.parcel_kind==streakMaterialKind(o.tier)&&
        (o.origin_kind==EL_STREAK_MATERIAL_ORDINARY||o.origin_kind==EL_STREAK_MATERIAL_MAKEUP)&&
        streakMaterialId(o.player_id)&&streakMaterialId(o.world_instance)&&streakMaterialId(o.origin_id)&&
        streakMaterialValidMonth(o.calendar_month)&&streakMaterialMonth(o.earned_at_unix_ms)==o.calendar_month&&
        streakMaterialMonth(now)==o.calendar_month&&o.earned_at_unix_ms<=now&&o.trigger_day>=0&&
        o.trigger_day<=(o.earned_at_unix_ms+14400000)/86400000;
}
inline bool sameStreakMaterialOriginal(const ElStreakMaterialOriginal& a,const ElStreakMaterialOriginal& b) noexcept {
    return a.struct_size==b.struct_size&&a.struct_version==b.struct_version&&a.tier==b.tier&&
        a.origin_kind==b.origin_kind&&streakMaterialSame(a.player_id,b.player_id)&&
        streakMaterialSame(a.world_instance,b.world_instance)&&streakMaterialSame(a.origin_id,b.origin_id)&&
        a.calendar_month==b.calendar_month&&a.trigger_day==b.trigger_day&&a.earned_at_unix_ms==b.earned_at_unix_ms&&
        a.parcel_kind==b.parcel_kind&&a.reserved==b.reserved;
}
}
