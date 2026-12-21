#pragma once
#include "EternalSDK/Life/checkin_material.hpp"

namespace eternal::sdk {
inline constexpr std::string_view encounterItemPrefix="encounter-v1:";
inline constexpr bool encounterItemAllowed(std::string_view item,std::uint32_t count) {
    if(!count||count>64) return false;
    for(const auto& spec:checkinMaterials)
        if(!spec.aux&&spec.item==item) return true; // Vetted plain vanilla stacks only.
    return false;
}
inline std::optional<std::uint32_t> encounterNativeStack(std::string_view item,std::string_view instruction) {
    if(!instruction.starts_with(encounterItemPrefix)) return {};
    const auto value=instruction.substr(encounterItemPrefix.size());
    if(value.empty()||value.size()>2||value.front()<'1'||value.front()>'9')return {};
    std::uint32_t count{};
    const auto parsed=std::from_chars(value.data(),value.data()+value.size(),count);
    if(parsed.ec!=std::errc{}||parsed.ptr!=value.data()+value.size()||!encounterItemAllowed(item,count))return {};
    return count;
}
}
