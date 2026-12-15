#pragma once

#include "../runtime/Host.hpp"
#include "EternalSDK/UI/presentation_abi.h"
#include "ll/api/command/CommandHandle.h"
#include "ll/api/form/SimpleForm.h"
#include "mc/network/packet/SetTitlePacket.h"
#include "mc/server/commands/CommandOrigin.h"
#include "mc/server/commands/CommandOriginType.h"
#include "mc/server/commands/CommandOutput.h"
#include "mc/world/actor/player/Player.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace eternal::adapter::presentation {
using Host = eternal::host::Host;
using Json = nlohmann::json;
enum class Page { Home, Poem, ServerName, ActionBar, Center };

inline EmUtf8View view(std::string_view text) {
    return {text.data(), static_cast<uint32_t>(text.size()), 0};
}

inline const EpPresentationApi* readApi(Host& host) noexcept {
    const EmServiceRequest request{sizeof(EmServiceRequest), EM_STRUCT_VERSION,
        view(EP_SERVICE_ID), EP_API_MAJOR, EP_API_MINOR, 0, 0};
    EmServiceReference ref{sizeof(EmServiceReference), EM_STRUCT_VERSION};
    if (host.queryService(request, ref) != EM_OK || !ref.table ||
        ref.api_major != EP_API_MAJOR || ref.table_size < sizeof(EpPresentationApi)) return nullptr;
    const auto* api = static_cast<const EpPresentationApi*>(ref.table);
    return api->struct_size >= sizeof(EpPresentationApi) && api->struct_version == EM_STRUCT_VERSION &&
        api->theme && api->motd && api->poem && api->player && api->notice ? api : nullptr;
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
        icon.find("..") == icon.npos && !icon.ends_with('/') &&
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
    const auto& colors = theme.at("tokens").at(token).at("colors");
    if (!colors.is_array() || colors.empty() || !colors.front().is_string()) return {};
    return colors.front().get<std::string>();
}

inline EpFrame now(bool sampleAnimatedFrame = false) {
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    return {sizeof(EpFrame), EM_STRUCT_VERSION, ms > 0 ? static_cast<uint64_t>(ms) : 0ull,
        sampleAnimatedFrame ? EP_ANIMATIONS : 0u, 0};
}

inline bool screen(Player& player, const EpPresentationApi& api, Page page) {
    const auto animatedSample = now(true);
    auto t = animatedSample;
    t.flags = 0;
    Json motd, notice;
    if (readObject([&](EpJsonBuffer* out) { return api.motd(&animatedSample, out); }, motd) != EM_OK)
        return false;
    const bool center = page == Page::Center;
    const auto text = center ? label(motd, "title", 96) : label(motd, "subtitle", 120);
    if (text.empty()) return false;
    const auto channel = center ? EP_NOTICE_CENTER : EP_NOTICE_ACTIONBAR;
    const EpNotice request{sizeof(EpNotice), EM_STRUCT_VERSION, t, view(text),
        static_cast<uint32_t>(channel), 0};
    if (readObject([&](EpJsonBuffer* out) { return api.notice(&request, out); }, notice) != EM_OK)
        return false;
    const auto message = styled(label(notice, "text", 128), label(notice.at("style"), "color", 20));
    if (message.empty()) return false;
    const auto kind = center ? SetTitlePacketPayload::TitleType::Title : SetTitlePacketPayload::TitleType::Actionbar;
    SetTitlePacket packet(kind, message, std::optional<std::string>{});
    player.sendNetworkPacket(packet); // This player only; no global title or broadcast.
    return true;
}

inline bool show(Host& host, Player& player, Page page) noexcept {
    try {
        auto guard = host.guardTrustedDispatch();
        if (!guard || player.isSimulated()) return false;
        const auto* api = readApi(host);
        if (!api) return false;
        if (page == Page::ActionBar || page == Page::Center) return screen(player, *api, page);
        Json theme;
        if (readObject(api->theme, theme) != EM_OK) return false;

        const auto headingColor = themeColor(theme, "heading"), buttonColor = themeColor(theme, "button");
        auto title = label(theme.at("handbook"), "title", 96);
        if (title.empty()) return false;
        if (page == Page::Home) {
            auto summary = label(theme.at("handbook"), "subtitle", 120);
            const auto name = player.getRealName();
            const EpPlayerView snapshot{sizeof(EpPlayerView), EM_STRUCT_VERSION, now(), view(name), {},
                0, 0, 0, 0, EP_HANDBOOK, 0, 0, 0, 0};
            // Only the caller's game-server display name is used. Account
            // counters, role data and unknown check-in state are not supplied.
            Json hud;
            if (readObject([&](EpJsonBuffer* out) { return api->player(&snapshot, out); }, hud) == EM_OK) {
                const auto& lines = hud.at("lines");
                if (lines.is_array() && lines.size() == 1 && lines.front().is_string()) {
                    const Json line{{"text", lines.front()}};
                    auto ownName = label(line, "text", 128);
                    if (!ownName.empty()) summary += "\n\n" + ownName;
                }
            }
            ll::form::SimpleForm form(styled(std::move(title), headingColor), summary);
            form.appendButton(styled("今日诗笺", buttonColor));
            form.appendButton(styled("服名与副标语预览", buttonColor));
            form.appendButton(styled("屏幕浮条预览", buttonColor));
            form.appendButton(styled("中央提示预览", buttonColor));
            form.sendTo(player, [&host](Player& sender, int selection, ll::form::FormCancelReason reason) {
                constexpr std::array targets{Page::Poem, Page::ServerName, Page::ActionBar, Page::Center};
                if (reason || selection < 0 || static_cast<size_t>(selection) >= targets.size()) return;
                (void)show(host, sender, targets[static_cast<size_t>(selection)]);
            });
            return true;
        }

        std::string content;
        if (page == Page::Poem) {
            const auto time = now();
            Json poem;
            const auto status = readObject([&](EpJsonBuffer* out) { return api->poem(&time, out); }, poem);
            title = "今日诗笺";
            if (status == EM_NOT_FOUND) content = "今日暂无已配置的诗笺。";
            else {
                if (status != EM_OK) return false;
                auto verse = label(poem, "line", 320);
                auto author = label(poem, "author", 60);
                auto work = label(poem, "title", 90);
                if (verse.empty() || author.empty() || work.empty()) return false;
                content = styled(std::move(verse), label(poem.at("style"), "color", 20)) +
                    "\n\n" + author + " · 《" + work + "》";
            }
        } else {
            const auto time = now(true);
            Json motd;
            if (readObject([&](EpJsonBuffer* out) { return api->motd(&time, out); }, motd) != EM_OK) return false;
            auto primary = label(motd, "title", 96);
            auto secondary = label(motd, "subtitle", 120);
            if (primary.empty() || secondary.empty()) return false;
            title = "服名与副标语预览";
            content = styled(std::move(primary), label(motd.at("style"), "color", 20)) +
                "\n" + secondary + "\n\n仅为预览，不会改变服务器列表。";
        }
        auto back = label(theme.at("back"), "text", 24);
        if (back.empty()) back = "返回";
        const auto icon = label(theme.at("back"), "icon", 128);
        ll::form::SimpleForm form(styled(std::move(title), headingColor), content);
        if (iconPath(icon)) form.appendButton(styled(std::move(back), themeColor(theme, "back")), icon, "path");
        else form.appendButton(styled(std::move(back), themeColor(theme, "back")));
        form.sendTo(player, [&host](Player& sender, int selection, ll::form::FormCancelReason reason) {
            if (!reason && selection == 0) (void)show(host, sender, Page::Home);
        });
        return true;
    } catch (...) { return false; }
}

inline void registerCommand(Host& host, ll::command::CommandHandle& command) {
    command.overload().text("presentation").execute([&host](CommandOrigin const& origin, CommandOutput& output) {
        if (origin.getOriginType() != CommandOriginType::Player) {
            output.error("江湖风物仅可在游戏内打开");
            return;
        }
        auto* entity = origin.getEntity();
        if (!entity || !entity->isPlayer() || !show(host, *static_cast<Player*>(entity), Page::Home)) {
            output.error("江湖风物未开放");
            return;
        }
        output.success("已请求打开江湖风物");
    });
}
} // namespace eternal::adapter::presentation
