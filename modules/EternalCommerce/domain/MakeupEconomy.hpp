#pragma once
#include "EternalSDK/Life/checkin_economy.hpp"
#include "Sha256.hpp"
#include <algorithm>
#include <array>
#include <charconv>
#include <cstdint>
#include <istream>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>

namespace eternal::commerce {
inline constexpr std::int64_t makeupFixedFeeMinor=15000;
inline constexpr auto makeupBranchCount=eternal::sdk::checkinV1Drops.size();
inline constexpr auto makeupCoinBranches=std::count_if(eternal::sdk::checkinV1Drops.begin(),
    eternal::sdk::checkinV1Drops.end(),[](auto item){return item.id.empty();});
static_assert(makeupBranchCount==10&&makeupCoinBranches==1);

// Each row is a conservative system-liquidable upper bound for a whole
// maximum-size draw, accounting for aggregation and recipe conversion,
// rounding all proceeds UP. A zero must be explicit and independently audited.
struct MakeupEconomyPolicy {
    std::string world,systemSnapshot,proofHash;
    std::int64_t firstDay{},endDay{}; // Execution service days, half-open.
    std::array<std::int64_t,makeupBranchCount> branchMinor{};
    bool operator==(const MakeupEconomyPolicy&) const = default;
};
inline bool makeupHex(std::string_view text,std::size_t size) {
    return text.size()==size && text.find_first_not_of("0123456789abcdef")==text.npos &&
        text.find_first_not_of('0')!=text.npos;
}
inline bool makeupNumber(std::string_view text,std::int64_t& value) {
    if(text.empty()||(text.size()>1&&text.front()=='0')||
       text.find_first_not_of("0123456789")!=text.npos)return false;
    const auto end=std::from_chars(text.data(),text.data()+text.size(),value);
    return end.ec==std::errc{}&&end.ptr==text.data()+text.size();
}
inline constexpr std::int64_t makeupOrdinaryCashNumerator() {
    // This is the expected-cash numerator over ten equally likely branches;
    // all fiat amounts are integral minor units and pool midpoints are exact.
    std::int64_t result=static_cast<std::int64_t>(makeupBranchCount)*50*
        (eternal::sdk::checkinV1BaseMin+eternal::sdk::checkinV1BaseMax);
    for(const auto& drop:eternal::sdk::checkinV1Drops)
        if(drop.id.empty())result+=50*(drop.min+drop.max);
    return result;
}
static_assert(makeupOrdinaryCashNumerator()==127500);
inline std::optional<std::int64_t> makeupExpectedUpperNumerator(const MakeupEconomyPolicy& rule) {
    if(!makeupHex(rule.world,32)||!makeupHex(rule.systemSnapshot,64)||!makeupHex(rule.proofHash,64)||
       rule.firstDay<0||rule.endDay<=rule.firstDay||rule.endDay>2932896||rule.endDay-rule.firstDay>31)
        return {};
    auto total=makeupOrdinaryCashNumerator();
    for(std::size_t i=0;i<makeupBranchCount;++i){
        const auto ceiling=rule.branchMinor[i];
        const auto& drop=eternal::sdk::checkinV1Drops[i];
        if(ceiling<0||ceiling>=makeupFixedFeeMinor||(drop.id.empty()&&ceiling!=0))return {};
        // Direct acquisition alone can pay 3500 minor per eight ingots;
        // three ingots may be aggregated across days, so round up 3500*3/8.
        if(drop.id=="minecraft:iron_ingot"&&ceiling<(3500LL*drop.max+7)/8)return {};
        if(!drop.id.empty())total+=ceiling;
    }
    if(total>=static_cast<std::int64_t>(makeupBranchCount)*makeupFixedFeeMinor)return {};
    return total;
}
inline std::string makeupEconomyCanonical(const MakeupEconomyPolicy& rule) {
    std::string value="makeup-economy-audit-v1";
    const auto add=[&](std::string_view field){
        value+=':';value+=std::to_string(field.size());value+=':';value+=field;
    };
    add(rule.world);add(rule.systemSnapshot);add(rule.proofHash);
    add(std::to_string(rule.firstDay));add(std::to_string(rule.endDay));add(std::to_string(makeupFixedFeeMinor));
    add(std::to_string(eternal::sdk::checkinV1BaseMin));add(std::to_string(eternal::sdk::checkinV1BaseMax));
    add(std::to_string(eternal::sdk::checkinV1XpMin));add(std::to_string(eternal::sdk::checkinV1XpMax));
    add(std::to_string(eternal::sdk::checkinV1Reputation));
    for(std::size_t i=0;i<makeupBranchCount;++i){
        const auto& drop=eternal::sdk::checkinV1Drops[i];
        add(drop.id);add(std::to_string(drop.min));add(std::to_string(drop.max));add(std::to_string(rule.branchMinor[i]));
    }
    return value;
}
inline std::optional<MakeupEconomyPolicy> loadMakeupEconomy(std::istream& input) {
    std::string line;
    if(!std::getline(input,line)||line.size()>320)return {};
    std::istringstream header(line);
    std::string version,first,end,extra;
    MakeupEconomyPolicy rule;
    if(!(header>>version>>rule.world>>first>>end>>rule.systemSnapshot>>rule.proofHash)||
       header>>extra||version!="v1"||!makeupNumber(first,rule.firstDay)||!makeupNumber(end,rule.endDay))return {};
    std::array<bool,makeupBranchCount> seen{};
    for(std::size_t row=0;row<makeupBranchCount-makeupCoinBranches;++row){
        if(!std::getline(input,line)||line.size()>150)return {};
        std::istringstream data(line);
        std::string item,amount;
        if(!(data>>item>>amount)||data>>extra)return {};
        const auto found=std::find_if(eternal::sdk::checkinV1Drops.begin(),eternal::sdk::checkinV1Drops.end(),
            [&](const auto& entry){return !entry.id.empty()&&entry.id==item;});
        if(found==eternal::sdk::checkinV1Drops.end())return {};
        const auto slot=static_cast<std::size_t>(found-eternal::sdk::checkinV1Drops.begin());
        if(seen[slot]||!makeupNumber(amount,rule.branchMinor[slot]))return {};
        seen[slot]=true;
    }
    if(std::getline(input,line)||input.bad()||!input.eof()||!makeupExpectedUpperNumerator(rule))return {};
    return rule;
}
} // namespace eternal::commerce
