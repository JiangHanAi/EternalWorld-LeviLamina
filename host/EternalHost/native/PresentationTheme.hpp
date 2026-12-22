#pragma once

#include "../runtime/Host.hpp"
#include "EternalSDK/UI/presentation_abi.h"
#include "EternalSDK/UI/player_menu_layout.hpp"
#include <algorithm>
#include <array>
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace eternal::adapter::presentation {
using Host = eternal::host::Host;
using Json = nlohmann::json;

inline EmUtf8View view(std::string_view text) {
    return {text.data(), static_cast<uint32_t>(text.size()), 0};
}

inline const EpPresentationApi* readApi(Host& host,std::uint64_t* generation=nullptr) noexcept {
    if(generation)*generation=0;
    const EmServiceRequest request{sizeof(EmServiceRequest), EM_STRUCT_VERSION,
        view(EP_SERVICE_ID), EP_API_MAJOR, EP_API_MINOR, 0, 0};
    EmServiceReference ref{sizeof(EmServiceReference), EM_STRUCT_VERSION};
    if (host.queryService(request, ref) != EM_OK || !ref.table ||
        ref.api_major != EP_API_MAJOR || ref.table_size < sizeof(EpPresentationApi)) return nullptr;
    const auto* api = static_cast<const EpPresentationApi*>(ref.table);
    if(api->struct_size<sizeof(EpPresentationApi) || api->struct_version!=EM_STRUCT_VERSION ||
       !api->theme || !api->motd || !api->poem || !api->player || !api->notice) return nullptr;
    if(generation)*generation=ref.generation;
    return api;
}

// Resolved values are copied before entering LL. Never keep a provider table
// or an engine Player pointer in a form continuation.
template <class Read>
inline EmStatus readObject(Read&& getter, Json& result) {
    EpJsonBuffer reply{sizeof(EpJsonBuffer), EM_STRUCT_VERSION, nullptr, 0, 0};
    const auto status = getter(&reply);
    if (status != EM_LIMIT_EXCEEDED) return status == EM_OK ? EM_INTERNAL_ERROR : status;
    if (reply.required < 3 || reply.required > 16 * 1024) return EM_INTERNAL_ERROR;
    std::vector<char> bytes(reply.required);
    reply.data = bytes.data();
    reply.capacity = reply.required;
    const auto read = getter(&reply);
    if (read != EM_OK) return read;
    if (reply.required < 3 || reply.required > bytes.size() || bytes[reply.required-1] != '\0')
        return EM_INTERNAL_ERROR;
    auto end = bytes.begin() + (reply.required-1);
    if (std::find(bytes.begin(), end, '\0') != end) return EM_INTERNAL_ERROR;
    result = Json::parse(bytes.begin(), end, nullptr, false);
    if (!result.is_object() || result.value("schema_version", 0) != 1) return EM_INTERNAL_ERROR;
    return EM_OK;
}

inline std::string label(const Json& entry, const char* key, size_t limit) {
    const auto item = entry.find(key);
    if (item == entry.end() || !item->is_string()) return {};
    const auto& text = item->get_ref<const std::string&>();
    if (text.size() > limit || text.find("§") != text.npos ||
        std::any_of(text.begin(), text.end(), [](unsigned char c) { return c < 0x20 || c == 0x7f; }))
        return {};
    return text;
}

inline bool iconPath(std::string_view icon) {
    return icon.starts_with("textures/") && icon.size() > 9 && icon.size() <= 128 &&
        icon.find("..") == icon.npos && icon.find("//") == icon.npos && !icon.ends_with('/') &&
        std::all_of(icon.begin(), icon.end(), [](char c) {
            return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
                c == '_' || c == '-' || c == '.' || c == '/';
        });
}

inline std::string styled(std::string text, std::string_view color) {
    constexpr std::array<std::string_view, 16> names{"black", "dark_blue", "dark_green",
        "dark_aqua", "dark_red", "dark_purple", "gold", "grey", "dark_grey", "blue", "green",
        "aqua", "red", "light_purple", "yellow", "white"};
    const auto it = std::find(names.begin(), names.end(), color);
    if (text.empty() || it == names.end()) return text;
    constexpr std::string_view palette = "0123456789abcdef";
    return std::string("§") + palette[static_cast<size_t>(it-names.begin())] + text + "§r";
}

inline std::string themeColor(const Json& theme, const char* token) {
    const auto tokens = theme.find("tokens");
    if (tokens == theme.end() || !tokens->is_object()) return {};
    const auto entry = tokens->find(token);
    if (entry == tokens->end() || !entry->is_object()) return {};
    const auto colors = entry->find("colors");
    if (colors == entry->end() || !colors->is_array() || colors->empty() ||
        !colors->front().is_string()) return {};
    const auto& color = colors->front().get_ref<const std::string&>();
    return color.size() <= 20 ? color : std::string{};
}


// Native forms are rendered once per open. Use the static first swatch, never a
// live animation or a markup sequence supplied by the configuration.
struct FormTheme {
    std::string heading, body, button, back, notice;
    std::string backIcon, noticeIcon;
    bool playerClockMenu{};
    ui::player_menu::Order playerMenuOrder=ui::player_menu::defaultOrder();
};

inline FormTheme formTheme(Host& host) noexcept {
    try {
        // The caller holds Host::TrustedDispatch; no provider reference escapes.
        const auto* api = readApi(host);
        Json source;
        if (!api || readObject(api->theme, source) != EM_OK) return {};
        FormTheme result{themeColor(source, "heading"), themeColor(source, "body"),
            themeColor(source, "button"), themeColor(source, "back"), themeColor(source, "notice"), {}, {}};
        if (const auto back = source.find("back"); back != source.end() && back->is_object()) {
            auto icon = label(*back, "icon", 128);
            if (iconPath(icon)) result.backIcon = std::move(icon);
        }
        if (const auto book = source.find("handbook"); book != source.end() && book->is_object()) {
            if (const auto buttons = book->find("buttons");
                buttons != book->end() && buttons->is_array() && buttons->size() <= 32) {
                for (const auto& entry : *buttons) {
                    if (!entry.is_object() || label(entry, "id", 48) != "notice") continue;
                    auto icon = label(entry, "icon", 128);
                    if (iconPath(icon)) result.noticeIcon = std::move(icon);
                    break;
                }
            }
        }
        if (const auto flag=source.find("player_clock_menu");flag!=source.end() && flag->is_boolean())
            result.playerClockMenu=flag->get<bool>();
        if(const auto priority=source.find("player_menu_priority");priority!=source.end()){
            if(!priority->is_array() || priority->size()>=ui::player_menu::entries.size())return {};
            std::vector<std::string_view> ids;
            for(const auto& entry:*priority){
                if(!entry.is_string())return {};
                ids.emplace_back(entry.get_ref<const std::string&>());
            }
            auto order=ui::player_menu::prioritize(ids);
            if(!order)return {};
            result.playerMenuOrder=*order;
        }
        return result;
    } catch (...) {
        // Presentation is optional: malformed/missing theme leaves Content usable.
        return {};
    }
}
} // namespace eternal::adapter::presentation
