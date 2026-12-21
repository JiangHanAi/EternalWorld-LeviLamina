#pragma once
#include "EternalSDK/Life/makeup_date.hpp"
#include <algorithm>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace eternal::adapter::checkin_history {
// Internal, self-scoped, bounded view. No player identifier or operation is accepted on the wire.
struct Entry { std::int64_t day; std::string date, receipt; bool settled; };
using Page=std::vector<Entry>;
inline std::optional<Page> parse(std::string_view text) {
    if(text.size()>768 || !text.starts_with("v1"))return {};
    text.remove_prefix(2);
    Page out;
    while(!text.empty()) {
        constexpr std::size_t width=46; // |YYYY-MM-DD:S:<32 lowercase hex>
        if(text.size()<width || text[0]!='|' || text[11]!=':' || text[13]!=':' ||
           (text[12]!='0' && text[12]!='1') || out.size()>=14)return {};
        const auto label=text.substr(1,10), receipt=text.substr(14,32);
        const auto day=eternal::sdk::makeupDate(label);
        if(!day || *day<=0 || (!out.empty()&&out.back().day<=*day) ||
           receipt.find_first_not_of("0123456789abcdef")!=receipt.npos ||
           receipt.find_first_not_of('0')==receipt.npos ||
           std::any_of(out.begin(),out.end(),[&](const Entry& row){return row.receipt==receipt;}))return {};
        out.push_back({*day,std::string(label),std::string(receipt),text[12]=='1'});
        text.remove_prefix(width);
    }
    return out;
}
inline const Entry* find(const Page& page,std::int64_t day,std::string_view receipt) {
    const auto i=std::find_if(page.begin(),page.end(),[&](const Entry& r){return r.day==day&&r.receipt==receipt;});
    return i==page.end()?nullptr:&*i;
}
} // namespace eternal::adapter::checkin_history
