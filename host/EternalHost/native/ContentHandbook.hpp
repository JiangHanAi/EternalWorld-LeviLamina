#pragma once
#include "PresentationTheme.hpp"
#include "HubNavigation.hpp"
#include "EternalSDK/Content/content_abi.h"
#include "ll/api/form/SimpleForm.h"
#include "mc/world/actor/player/Player.h"
#include <array>
#include <functional>
#include <string>
#include <string_view>
#include <utility>

namespace eternal::adapter::handbook {
using Host = eternal::host::Host;
struct Section { uint32_t kind; const char* label; };
inline constexpr std::array sections{
    Section{ETERNAL_CONTENT_NOTICE,"江湖公告"}, Section{ETERNAL_CONTENT_RULE,"江湖规矩"},
    Section{ETERNAL_CONTENT_GUIDE,"江湖须知"}, Section{ETERNAL_CONTENT_CHANGELOG,"更新纪要"},
    Section{ETERNAL_CONTENT_ACTIVITY,"江湖活动"}
};
inline EmUtf8View view(std::string_view text) {
    return {text.data(),static_cast<uint32_t>(text.size()),0};
}
template<size_t N>
inline std::string bounded(const char (&bytes)[N]) {
    for (size_t i=0;i<N;++i) if (!bytes[i]) return std::string(bytes,i);
    return {};
}
// Bedrock forms recognize inline formatting codes by default. Editorial
// text stays plain; only the validated P8 palette supplies native formatting.
inline std::string plain(std::string text) {
    for (size_t i=0;(i=text.find("§",i))!=text.npos;++i) text.replace(i,2,"#");
    return text;
}
inline std::string colored(std::string text, std::string_view color) {
    return presentation::styled(plain(std::move(text)), color);
}
inline void button(ll::form::SimpleForm& form, std::string text,
                   std::string_view color, const std::string& icon = {}) {
    const auto rendered=colored(std::move(text),color);
    if (icon.empty()) form.appendButton(rendered);
    else form.appendButton(rendered,icon,"path");
}
inline const EternalContentApi* readApi(Host& host) {
    const EmServiceRequest request{sizeof(EmServiceRequest), EM_STRUCT_VERSION,
        view(ETERNAL_CONTENT_SERVICE_ID), ETERNAL_CONTENT_API_MAJOR,ETERNAL_CONTENT_API_MINOR,0,0};
    EmServiceReference ref{sizeof(EmServiceReference),EM_STRUCT_VERSION};
    if (host.queryService(request,ref)!=EM_OK || ref.table_size<sizeof(EternalContentApi)) return nullptr;
    const auto* api=static_cast<const EternalContentApi*>(ref.table);
    return api && api->struct_size>=sizeof(*api) && api->struct_version==EM_STRUCT_VERSION &&
        api->api_major==ETERNAL_CONTENT_API_MAJOR && api->read_published && api->list_published ? api : nullptr;
}
// Existing public callers need no private lease. A private entry may
// supply a short, same-session verifier for every downstream transition.
using Access=hub_navigation::Endpoint<bool(Player&)>;
inline bool home(Host&, Player&, Access={}) noexcept;
inline bool browse(Host&, Player&, Section, std::string, Access) noexcept;

inline void article(Host& host, Player& player, Section section,
                    std::string key, std::string backCursor,Access access) noexcept {
    try {
        auto trusted=host.guardTrustedDispatch();
        if (!trusted || player.isSimulated() || (access && !access(player))) return;
        const auto* api=readApi(host);
        if (!api) return;
        EwContentSummary item{};
        std::array<char,ETERNAL_CONTENT_BODY_CAP> body{};
        uint32_t length{};
        const auto status=api->read_published(section.kind,view(key),&item,body.data(),
            static_cast<uint32_t>(body.size()),&length);
        if (status==EM_NOT_FOUND) { player.sendMessage("这条内容尚未发布或已撤回。"); return; }
        if (status!=EM_OK || !length || length>body.size() || body[length-1]!=0) return;
        const auto title=bounded(item.title);
        if (title.empty()) return;
        const auto theme=presentation::formTheme(host);
        const auto& bodyColor=section.kind==ETERNAL_CONTENT_NOTICE ? theme.notice : theme.body;
        ll::form::SimpleForm form(colored(title,theme.heading),
            colored(std::string(body.data(),length-1),bodyColor));
        button(form,"返回上一级",theme.back,theme.backIcon);
        form.sendTo(player,[&host,section,backCursor=std::move(backCursor),access=std::move(access)](
            Player& sender,int selection,ll::form::FormCancelReason reason) {
            if (reason || selection!=0 || (access && !access(sender))) return;
            if (section.kind==ETERNAL_CONTENT_NOTICE) (void)home(host,sender,access);
            else (void)browse(host,sender,section,backCursor,access);
        });
    } catch (...) { /* Engine forms can disappear on disconnect. */ }
}

inline bool browse(Host& host, Player& player, Section section, std::string after,Access access) noexcept {
    try {
        auto trusted=host.guardTrustedDispatch();
        if (!trusted || player.isSimulated() || (access && !access(player))) return false;
        const auto* api=readApi(host);
        if (!api) return false;
        constexpr uint32_t pageSize=8;
        std::array<EwContentSummary,pageSize+1> rows{};
        uint32_t count{};
        if (api->list_published(section.kind,view(after),rows.data(),
            static_cast<uint32_t>(rows.size()),&count)!=EM_OK || count>rows.size()) return false;
        const uint32_t shown=count>pageSize ? pageSize : count;
        std::array<std::string,pageSize> keys{};
        const auto theme=presentation::formTheme(host);
        ll::form::SimpleForm form(colored(section.label,theme.heading),
            colored(shown ? "请选择要查看的条目。" : "暂无已发布条目。",theme.body));
        for (uint32_t i=0;i<shown;++i) {
            keys[i]=bounded(rows[i].key);
            auto title=bounded(rows[i].title);
            if (keys[i].empty() || title.empty()) return false;
            button(form,std::move(title),theme.button);
        }
        const bool more=count>pageSize;
        if (more) button(form,"下一页",theme.button);
        button(form,"返回江湖告示",theme.back,theme.backIcon);
        form.sendTo(player,[&host,section,after=std::move(after),keys=std::move(keys),shown,more,
                            access=std::move(access)](Player& sender,int selection,ll::form::FormCancelReason reason) {
            if (reason || selection<0 || (access && !access(sender))) return;
            const auto index=static_cast<uint32_t>(selection);
            if (index<shown) article(host,sender,section,keys[index],after,access);
            else if (more && index==shown) (void)browse(host,sender,section,keys[shown-1],access);
            else if (index==shown+(more ? 1u : 0u)) (void)home(host,sender,access);
        });
        return true;
    } catch (...) { return false; }
}

inline bool home(Host& host, Player& player,Access access) noexcept {
    try {
        auto trusted=host.guardTrustedDispatch();
        if (!trusted || player.isSimulated() || (access && !access(player)) || !readApi(host)) return false;
        const auto theme=presentation::formTheme(host);
        ll::form::SimpleForm form(colored("江湖告示",theme.heading),
            colored("查看已发布的公告、规矩、须知、更新和活动。",theme.body));
        for (const auto& section:sections) {
            if (section.kind==ETERNAL_CONTENT_NOTICE)
                button(form,section.label,theme.button,theme.noticeIcon);
            else button(form,section.label,theme.button);
        }
        if(access.back)button(form,access.backLabel(),theme.back,theme.backIcon);
        form.sendTo(player,[&host,access=std::move(access)](Player& sender,int selection,ll::form::FormCancelReason reason) {
            if(reason || selection<0 || (access && !access(sender)))return;
            if(static_cast<size_t>(selection)==sections.size() && access.back){access.back(sender);return;}
            if(static_cast<size_t>(selection)>=sections.size())return;
            const auto section=sections[static_cast<size_t>(selection)];
            if (section.kind==ETERNAL_CONTENT_NOTICE) article(host,sender,section,"current",{},access);
            else (void)browse(host,sender,section,{},access);
        });
        return true;
    } catch (...) { return false; }
}
} // namespace eternal::adapter::handbook
