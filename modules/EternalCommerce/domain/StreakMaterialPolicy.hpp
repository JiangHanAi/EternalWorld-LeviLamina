#pragma once
#include "EternalSDK/Life/streak_material_policy.hpp"
#include "Sha256.hpp"
#include <algorithm>
#include <array>
#include <charconv>
#include <optional>
#include <string>
#include <string_view>

namespace eternal::commerce {
struct StreakMaterialLine {std::string item;std::uint32_t quantity{};};
struct StreakMaterialPolicy {
    std::string world,assessment,digest,author;
    std::int64_t month{},revision{};
    std::uint32_t tier{},stackCount{},pageCount{};
    std::array<StreakMaterialLine,EC_STREAK_MATERIAL_MAX_STACKS> stacks{};
    std::array<std::string,EC_STREAK_MATERIAL_MAX_PAGES> pages{};
};
struct StreakMaterialApproval {std::int64_t at{};std::string digest;};
namespace streak_material {
inline constexpr std::size_t maximumFile=4096;
// Syntax accepts only the shared finite vanilla allowlist; never commands,
// custom items, modifiers, enchantments, entities or raw native NBT.
inline bool positive(std::string_view text,std::int64_t& value) noexcept {
    if(text.empty()||text.front()<'1'||text.front()>'9')return false;
    const auto result=std::from_chars(text.data(),text.data()+text.size(),value);
    return result.ec==std::errc{}&&result.ptr==text.data()+text.size()&&value>0;
}
template<std::size_t N>
bool fields(std::string_view row,std::array<std::string_view,N>& out) noexcept {
    for(std::size_t i=0;i<out.size();++i){
        const auto split=row.find(' ');
        if((i+1==out.size())!=(split==row.npos))return false;
        out[i]=row.substr(0,split);
        if(out[i].empty())return false;
        if(split!=row.npos)row.remove_prefix(split+1);
    }
    return true;
}
inline std::string_view line(std::string_view& source) {
    const auto end=source.find('\n');
    auto result=source.substr(0,end);
    source=end==source.npos?std::string_view{}:source.substr(end+1);
    if(result.ends_with('\r'))result.remove_suffix(1);
    return result;
}
inline bool plain(std::string_view value,std::size_t bound) noexcept {
    if(value.empty()||value.size()>bound||value.front()==' '||value.back()==' ')return false;
    for(std::size_t i=0;i<value.size();) {
        const auto byte=static_cast<unsigned char>(value[i++]);
        if(byte>=32&&byte<=126)continue;
        std::uint32_t cp{};unsigned need{};
        if(byte>=0xc2&&byte<=0xdf){cp=byte&0x1f;need=1;}
        else if(byte>=0xe0&&byte<=0xef){cp=byte&0xf;need=2;}
        else if(byte>=0xf0&&byte<=0xf4){cp=byte&7;need=3;}
        else return false;
        if(need>value.size()-i)return false;
        for(unsigned n=0;n<need;++n){
            const auto c=static_cast<unsigned char>(value[i++]);
            if((c&0xc0)!=0x80)return false;
            cp=(cp<<6)|(c&63);
        }
        constexpr std::uint32_t minimum[]{0,0x80,0x800,0x10000};
        if(cp<minimum[need]||cp>0x10ffff||(cp>=0xd800&&cp<=0xdfff)||(cp>=0x80&&cp<0xa0)||
           cp==0xa7||(cp>=0x200b&&cp<=0x200f)||(cp>=0x2028&&cp<=0x202e)||
           (cp>=0x2060&&cp<=0x206f)||cp==0xfeff)return false;
    }
    return true;
}
inline void field(std::string& into,std::string_view part) {
    into+=':';into+=std::to_string(part.size());into+=':';into+=part;
}
inline std::string terms(const StreakMaterialPolicy& p) {
    std::string out="life-streak-material-candidate-v1";
    field(out,p.world);field(out,std::to_string(p.month));field(out,std::to_string(p.tier));
    field(out,std::to_string(p.revision));field(out,p.assessment);
    if(p.tier==30){
        field(out,eternal::sdk::monthlyStreakBook);field(out,eternal::sdk::monthlyStreakTitle);
        field(out,p.author);field(out,std::to_string(p.pageCount));
        for(std::uint32_t i=0;i<p.pageCount;++i)field(out,p.pages[i]);
    } else {
        field(out,std::to_string(p.stackCount));
        for(std::uint32_t i=0;i<p.stackCount;++i){
            field(out,p.stacks[i].item);field(out,std::to_string(p.stacks[i].quantity));
        }
    }
    return out;
}
}
inline std::optional<StreakMaterialPolicy> parseStreakMaterialPolicy(std::string_view text,std::uint32_t tier) {
    using namespace eternal::sdk;
    using namespace streak_material;
    if(text.empty()||text.size()>maximumFile||!streakMaterialKind(tier))return {};
    StreakMaterialPolicy p;
    std::array<std::string_view,6> header{};
    std::int64_t tierNumber{};
    if(!fields(line(text),header)||header[0]!="v1"||!streakMaterialHex(header[1],32)||
       !positive(header[2],p.month)||!streakMaterialValidMonth(p.month)||!positive(header[3],tierNumber)||
       tierNumber!=tier||!positive(header[4],p.revision)||p.revision>1000000||!streakMaterialHex(header[5],64))return {};
    p.world=header[1];p.tier=tier;p.assessment=header[5];
    if(tier==30){
        if(line(text)!="collectible minecraft:written_book"||line(text)!="title 《江湖月帖》")return {};
        const auto author=line(text);
        if(!author.starts_with("author ")||!plain(author.substr(7),64))return {};
        p.author=author.substr(7);
        while(!text.empty()){
            const auto row=line(text);
            if(p.pageCount>=p.pages.size()||!row.starts_with("page ")||
               !plain(row.substr(5),EC_STREAK_MATERIAL_PAGE_BYTES))return {};
            p.pages[p.pageCount++]=row.substr(5);
        }
        if(!p.pageCount)return {};
    }else{
        while(!text.empty()){
            std::array<std::string_view,3> row{};
            std::int64_t qty{};
            if(p.stackCount>=p.stacks.size()||!fields(line(text),row)||row[0]!="stack"||
               std::find(streakMaterialVanilla.begin(),streakMaterialVanilla.end(),row[1])==streakMaterialVanilla.end()||
               !positive(row[2],qty)||qty>64||
               (p.stackCount&&std::string_view(p.stacks[p.stackCount-1].item)>=row[1]))return {};
            p.stacks[p.stackCount++]={std::string(row[1]),static_cast<std::uint32_t>(qty)};
        }
        if(!p.stackCount)return {};
    }
    p.digest=detail::sha256(terms(p));
    return p;
}
inline std::optional<StreakMaterialApproval> matchStreakMaterialApproval(std::string_view text,
    const StreakMaterialPolicy& p,std::int64_t now) {
    using namespace eternal::sdk;
    using namespace streak_material;
    std::array<std::string_view,8> authority{};
    std::int64_t month{},tier{},revision{},at{};
    if(text.empty()||text.size()>512||!fields(line(text),authority)||!text.empty()||authority[0]!="approve-v1"||
       authority[1]!=p.world||!positive(authority[2],month)||month!=p.month||!positive(authority[3],tier)||
       tier!=p.tier||!positive(authority[4],revision)||revision!=p.revision||
       authority[5]!=p.digest||authority[6]!=p.assessment||!positive(authority[7],at)||at>now||
       streakMaterialMonth(now)!=p.month||streakMaterialMonth(at)!=p.month)return {};
    std::string seal="life-streak-material-private-approval-v1";
    field(seal,p.digest);field(seal,p.assessment);field(seal,std::to_string(at));
    return StreakMaterialApproval{at,detail::sha256(seal)};
}
inline std::string streakMaterialOriginalPolicyDigest(const ElStreakMaterialOriginal& o,
    const StreakMaterialPolicy& p,const StreakMaterialApproval& approval) {
    using namespace eternal::sdk;
    using streak_material::field;
    std::string terms="life-streak-material-current-route-v1";
    field(terms,streakMaterialKey(o.player_id));field(terms,streakMaterialKey(o.world_instance));
    field(terms,streakMaterialKey(o.origin_id));field(terms,std::to_string(o.origin_kind));
    field(terms,std::to_string(o.calendar_month));field(terms,std::to_string(o.tier));
    field(terms,std::to_string(o.trigger_day));field(terms,std::to_string(o.earned_at_unix_ms));
    field(terms,std::to_string(o.parcel_kind));field(terms,p.digest);field(terms,approval.digest);
    return detail::sha256(terms);
}
}
