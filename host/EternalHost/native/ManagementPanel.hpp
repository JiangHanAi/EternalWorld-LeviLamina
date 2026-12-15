#pragma once

#include "ll/api/form/SimpleForm.h"
#include "mc/world/actor/player/Player.h"
#include <nlohmann/json.hpp>
#include <array>
#include <cstdint>
#include <functional>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace eternal::adapter::management_panel {
enum class View { Home, List, Case };
enum class Section : std::uint8_t { Mine, Alerts, Pending, Decisions };
struct Page {
    View view;
    Section section{Section::Mine};
    std::int64_t id{};
};
using Read = std::function<std::optional<std::string>(Player&,Page)>;

struct Entry { std::string_view id; const char* name; };
inline constexpr std::array entries{
    Entry{"mine","我的戒律"}, Entry{"alerts","待研判警示"},
    Entry{"pending","待审申请"}, Entry{"decisions","审批记录"}};
inline const Entry& entry(Section section) {
    return entries.at(static_cast<size_t>(section));
}
inline std::optional<Section> asSection(std::string_view id) {
    for (size_t n=0;n<entries.size();++n)
        if (entries[n].id==id) return static_cast<Section>(n);
    return {};
}

// The game form yields a button index. Do not convert arbitrary JSON fields,
// text/body or client arguments to commands: only these fixed read-only
// requests can cross the trusted native ingress.
inline std::string nativeCommand(Page page) {
    std::string command="invoke management cases panel ";
    switch (page.view) {
    case View::Home: return command+"home";
    case View::List:
        command+="list ";
        break;
    case View::Case:
        if (page.id<=0) return {};
        command+="detail ";
        break;
    default: return {};
    }
    if (page.id<0) return {};
    command+=entry(page.section).id;
    if (page.id) command+=" "+std::to_string(page.id);
    return command;
}
inline std::string plain(std::string text) {
    // Defense in depth: the journal already refuses formatting codes.
    for (size_t i=0;(i=text.find("§",i))!=text.npos;++i) text.replace(i,2,"#");
    return text;
}

using Json = nlohmann::json;
inline bool stringField(const Json& object,const char* key,std::string_view expected) {
    const auto item=object.find(key);
    return item!=object.end() && item->is_string() &&
           item->get_ref<const std::string&>()==expected;
}
inline std::optional<std::string> label(const Json& object,const char* key,size_t max) {
    const auto item=object.find(key);
    if (item==object.end() || !item->is_string()) return {};
    const auto& value=item->get_ref<const std::string&>();
    if (value.empty() || value.size()>max || value.find('\0')!=value.npos) return {};
    return plain(value);
}
inline std::optional<std::int64_t> positiveOrZero(const Json& object,const char* key) {
    const auto item=object.find(key);
    if (item==object.end() || !item->is_number_integer()) return {};
    if (item->is_number_unsigned() &&
        item->get<std::uint64_t>()>static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()))
        return {};
    const auto value=item->get<std::int64_t>();
    return value<0?std::nullopt:std::optional<std::int64_t>(value);
}
inline std::optional<Json> readPage(Player& player,Page request,const Read& read,std::string_view type) {
    if (player.isSimulated() || !read) return {};
    const auto response=read(player,request);
    if (!response || response->empty() || response->size()>8192) return {};
    auto json=Json::parse(*response,nullptr,false);
    if (!json.is_object() || positiveOrZero(json,"v")!=1 || !stringField(json,"view",type)) return {};
    return json;
}

inline bool open(Player&,Read) noexcept;
inline bool list(Player&,Read,Section,std::int64_t) noexcept;
inline bool detail(Player&,Read,Section,std::int64_t,std::int64_t) noexcept;
inline void unavailable(Player& player) noexcept {
    try { player.sendMessage("案件暂不可读：状态、会话或权限可能已变更。请重新打开管理台。"); }
    catch (...) {}
}

inline bool open(Player& player,Read read) noexcept {
    try {
        const auto json=readPage(player,{View::Home},read,"home");
        if (!json || json->size()!=3) return false;
        const auto sections=json->find("sections");
        if (sections==json->end() || !sections->is_array() || sections->empty() || sections->size()>entries.size())
            return false;
        ll::form::SimpleForm form("江湖管理台","仅查看。审批记录不代表封禁或资产变更已经执行。");
        std::array<Section,entries.size()> navigation{};
        std::array<bool,entries.size()> seen{};
        size_t count=0;
        for (const auto& value:*sections) {
            if (!value.is_string()) return false;
            const auto section=asSection(value.get_ref<const std::string&>());
            if (!section || seen[static_cast<size_t>(*section)]) return false;
            seen[static_cast<size_t>(*section)]=true;
            navigation[count++]=*section;
            form.appendButton(entry(*section).name);
        }
        form.sendTo(player,[read=std::move(read),navigation,count](
                Player& sender,int selection,ll::form::FormCancelReason reason) {
            if (reason || selection<0 || static_cast<size_t>(selection)>=count) return;
            if (!list(sender,read,navigation[static_cast<size_t>(selection)],0)) unavailable(sender);
        });
        return true;
    } catch (...) { return false; }
}

inline bool list(Player& player,Read read,Section section,std::int64_t cursor) noexcept {
    try {
        const auto json=readPage(player,{View::List,section,cursor},read,"list");
        if (!json || json->size()!=5 || !stringField(*json,"section",entry(section).id)) return false;
        const auto next=positiveOrZero(*json,"next");
        const auto rows=json->find("items");
        constexpr size_t limit=8;
        if (!next || rows==json->end() || !rows->is_array() || rows->size()>limit) return false;
        ll::form::SimpleForm form(entry(section).name,rows->empty()?"暂无记录。":"选择要查看的案件。");
        std::array<std::int64_t,limit> ids{};
        size_t shown=0;
        for (const auto& item:*rows) {
            if (!item.is_object() || item.size()!=2) return false;
            const auto id=positiveOrZero(item,"id");
            const auto title=label(item,"label",160);
            if (!id || !*id || !title || (cursor && *id>=cursor) || (shown && *id>=ids[shown-1]))
                return false;
            ids[shown++]=*id;
            form.appendButton(*title);
        }
        const auto later=*next;
        if (later) {
            if (shown!=limit || later!=ids[limit-1]) return false;
            form.appendButton("下一页");
        }
        form.appendButton("返回管理台");
        form.sendTo(player,[read=std::move(read),section,cursor,later,ids,shown](
                 Player& sender,int selection,ll::form::FormCancelReason reason) {
            if (reason || selection<0) return;
            const auto index=static_cast<size_t>(selection);
            if (index<shown) {
                if (!detail(sender,read,section,ids[index],cursor)) unavailable(sender);
            } else if (later && index==shown) {
                if (!list(sender,read,section,later)) unavailable(sender);
            } else if (index==shown+(later?1u:0u)) {
                if (!open(sender,read)) unavailable(sender);
            }
        });
        return true;
    } catch (...) { return false; }
}

inline bool detail(Player& player,Read read,Section section,std::int64_t id,std::int64_t cursor) noexcept {
    try {
        const auto json=readPage(player,{View::Case,section,id},read,"case");
        if (!json || json->size()!=6 || !stringField(*json,"section",entry(section).id) ||
            positiveOrZero(*json,"id")!=id) return false;
        const auto title=label(*json,"label",160);
        const auto body=label(*json,"body",4096);
        if (!title || !body) return false;
        ll::form::SimpleForm form(*title,*body);
        form.appendButton("返回案件列表");
        form.sendTo(player,[read=std::move(read),section,cursor](
                Player& sender,int selection,ll::form::FormCancelReason reason) {
            if (reason || selection!=0) return;
            if (!list(sender,read,section,cursor)) unavailable(sender);
        });
        return true;
    } catch (...) { return false; }
}
} // namespace eternal::adapter::management_panel
