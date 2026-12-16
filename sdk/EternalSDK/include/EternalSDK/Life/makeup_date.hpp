#pragma once
#include <chrono>
#include <cstdint>
#include <optional>
#include <string_view>

namespace eternal::sdk {
// Exact UTC+08:00 service-date label; hour-of-day eligibility is verified
// independently against trusted server time and the 04:00 service boundary.
inline std::optional<std::int64_t> makeupDate(std::string_view text) {
    if(text.size()!=10||text[4]!='-'||text[7]!='-')return {};
    for(unsigned i=0;i<10;++i)
        if(i!=4&&i!=7&&(text[i]<'0'||text[i]>'9'))return {};
    const int year=(text[0]-'0')*1000+(text[1]-'0')*100+(text[2]-'0')*10+text[3]-'0';
    const unsigned month=(text[5]-'0')*10+text[6]-'0',day=(text[8]-'0')*10+text[9]-'0';
    using namespace std::chrono;
    const year_month_day date{std::chrono::year{year},std::chrono::month{month},std::chrono::day{day}};
    if(year<1970||!date.ok())return {};
    return sys_days{date}.time_since_epoch().count();
}
}
