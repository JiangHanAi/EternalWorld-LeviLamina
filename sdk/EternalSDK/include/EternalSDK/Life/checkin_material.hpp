#pragma once
#include <array>
#include <charconv>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace eternal::sdk {
struct CheckinMaterialSpec {
    std::string_view item; // Original v1 frozen key, never remapped in Life.
    std::uint32_t minimum,maximum;
    std::string_view nativeItem{};
    int aux{};
    constexpr std::string_view stackItem() const {return nativeItem.empty()?item:nativeItem;}
};
inline constexpr std::uint32_t checkinHealingCode=8,checkinNightVisionCode=9;
inline constexpr std::string_view checkinMaterialPrefix="checkin-v1:";
// Codes are index+1 and immutable for check-in v1. The two potions have
// distinct codes and explicitly scoped vanilla aux; there is no fallback.
inline constexpr std::array<CheckinMaterialSpec,checkinNightVisionCode> checkinMaterials{{
    {"minecraft:bread",3,6},{"minecraft:cooked_beef",2,4},{"minecraft:torch",8,16},
    {"minecraft:arrow",8,16},{"minecraft:iron_ingot",1,3},{"minecraft:paper",4,8},{"minecraft:emerald",1,2},
    {"healing_potion",1,1,"minecraft:potion",21},{"night_vision_potion",1,1,"minecraft:potion",5}
}};
constexpr const CheckinMaterialSpec* checkinMaterial(std::uint32_t code,std::uint32_t count) {
    if(!code||code>checkinMaterials.size())return nullptr;
    const auto& spec=checkinMaterials[code-1];
    return count>=spec.minimum&&count<=spec.maximum?&spec:nullptr;
}
inline std::string checkinStackInstruction(std::uint32_t code,std::uint32_t count) {
    const auto* spec=checkinMaterial(code,count);
    if (!spec) return {};
    auto result=std::string(checkinMaterialPrefix)+std::to_string(count);
    // Preserve the original wire bytes and evidence hashes for codes 1–7.
    if (spec->aux) result+=":"+std::to_string(code);
    return result;
}
struct CheckinNativeStack {std::uint32_t code,count;int aux;};
inline std::optional<CheckinNativeStack> checkinNativeStack(std::string_view item,std::string_view instruction) {
    if (!instruction.starts_with(checkinMaterialPrefix)) return {};
    const auto fields=instruction.substr(checkinMaterialPrefix.size());
    const auto separator=fields.find(':');
    const auto countText=fields.substr(0,separator);
    const auto positive=[](std::string_view text,std::uint32_t& value) {
        if (text.empty() || text.size()>2 || text.front()<'1' || text.front()>'9') return false;
        const auto parsed=std::from_chars(text.data(),text.data()+text.size(),value);
        return parsed.ec==std::errc{} && parsed.ptr==text.data()+text.size();
    };
    std::uint32_t count{};
    if (!positive(countText,count)) return {};
    if (separator!=fields.npos) {
        std::uint32_t code{};
        if (!positive(fields.substr(separator+1),code)) return {};
        const auto* spec=checkinMaterial(code,count);
        if (!spec || !spec->aux || spec->stackItem()!=item) return {};
        return CheckinNativeStack{code,count,spec->aux};
    }
    for (std::uint32_t code=1;code<=checkinMaterials.size();++code) {
        const auto* spec=checkinMaterial(code,count);
        if (spec && !spec->aux && spec->stackItem()==item) return CheckinNativeStack{code,count,0};
    }
    return {};
}
}
