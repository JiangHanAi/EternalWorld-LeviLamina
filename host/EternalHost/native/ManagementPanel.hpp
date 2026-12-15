#pragma once

#include "EternalSDK/UI/management_panel.hpp"
#include "ll/api/form/CustomForm.h"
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
#include <variant>

namespace eternal::adapter::management_panel {
namespace wire = eternal::management::panel_contract;
enum class View { Home, List, Case, Acknowledge, Appeal };
enum class Section : std::uint8_t { Mine, Alerts, Pending, Decisions };
struct Page {
    View view;
    Section section{Section::Mine};
    std::int64_t id{};
    std::string_view reason{}; // Borrowed only for the synchronous native request.
};
using Invoke = std::function<std::optional<std::string>(Player&,Page)>;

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

// Do not convert arbitrary JSON/button labels to commands. Reports and any
// rendered text stay presentation data. These typed requests use fixed verbs;
// an appeal reason is encoded as a single bounded data token.
inline std::string nativeCommand(Page page) {
    std::string command="invoke management cases panel ";
    if (page.view==View::Acknowledge || page.view==View::Appeal) {
        if (page.id<=0 || page.section!=Section::Mine) return {};
        if (page.view==View::Acknowledge)
            return page.reason.empty()?command+"ack "+std::to_string(page.id):std::string{};
        const auto reason=page.reason;
        if (reason.empty() || reason.size()>wire::reasonMaxBytes || reason.front()==' ' ||
            reason.back()==' ') return {};
        command+="appeal "+std::to_string(page.id)+" ";
        constexpr char hex[]="0123456789abcdef";
        for (unsigned char c:reason) {
            if (c<32 || c==127) return {};
            command+=hex[c>>4];
            command+=hex[c&15];
        }
        return command;
    }
    if (!page.reason.empty()) return {};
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
inline std::optional<Json> readPage(Player& player,Page request,const Invoke& read,std::string_view type) {
    if (player.isSimulated() || !read) return {};
    const auto response=read(player,request);
    if (!response || response->empty() || response->size()>8192) return {};
    auto json=Json::parse(*response,nullptr,false);
    if (!json.is_object() || positiveOrZero(json,"v")!=wire::version || !stringField(json,"view",type)) return {};
    return json;
}

inline bool open(Player&,Invoke) noexcept;
inline bool list(Player&,Invoke,Section,std::int64_t) noexcept;
inline bool detail(Player&,Invoke,Section,std::int64_t,std::int64_t) noexcept;
inline void unavailable(Player& player) noexcept {
    try { player.sendMessage("案件暂不可读：状态、会话或权限可能已变更。请重新打开管理台。"); }
    catch (...) {}
}

inline bool open(Player& player,Invoke read) noexcept {
    try {
        const auto json=readPage(player,{View::Home},read,"home");
        if (!json || json->size()!=3) return false;
        const auto sections=json->find("sections");
        if (sections==json->end() || !sections->is_array() || sections->empty() || sections->size()>entries.size())
            return false;
        ll::form::SimpleForm form("江湖管理台","可处理自己的警示。管理审批在此仅供查看，不代表资产变更或处罚已执行。");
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

inline bool list(Player& player,Invoke read,Section section,std::int64_t cursor) noexcept {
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

inline bool submit(Player& player,const Invoke& read,View action,std::int64_t id,
                   std::string_view reason={}) noexcept {
    try {
        if (action!=View::Acknowledge && action!=View::Appeal) return false;
        const auto json=readPage(player,{action,Section::Mine,id,reason},read,"receipt");
        const auto expected=action==View::Acknowledge?"acknowledged":"appealed";
        if (!json || json->size()!=5 || positiveOrZero(*json,"id")!=id || !stringField(*json,"state",expected))
            return false;
        const auto mirrored=json->find("mirrorPending");
        if (mirrored==json->end() || !mirrored->is_boolean()) return false;
        std::string message=action==View::Acknowledge
            ?"警示已签收；如有异议，仍可提交申诉。":"申诉已记录，等待人工复核。";
        if (mirrored->get<bool>()) message+=" 记录已保存，审计文件待同步，请勿重复提交。";
        try { player.sendMessage(message); } catch (...) {}
        return true;
    } catch (...) { return false; }
}

inline void submissionUnknown(Player& player) noexcept {
    try { player.sendMessage("未收到办理确认。请勿连续提交；重新打开案件核对状态。"); }
    catch (...) {}
}

inline bool confirmAcknowledge(Player& player,Invoke read,std::int64_t id,std::int64_t cursor) noexcept {
    try {
        ll::form::SimpleForm confirm("签收戒律 #"+std::to_string(id),"签收仅记录你已阅读，不表示认可，也不会影响申诉。");
        confirm.appendButton("确认签收");
        confirm.appendButton("返回");
        confirm.sendTo(player,[read=std::move(read),id,cursor](
                Player& sender,int selected,ll::form::FormCancelReason reason) {
            if (reason || selected<0 || selected>1) return;
            if (selected==1) {
                if (!detail(sender,read,Section::Mine,id,cursor)) unavailable(sender);
            } else if (!submit(sender,read,View::Acknowledge,id)) submissionUnknown(sender);
        });
        return true;
    } catch (...) { return false; }
}

inline bool openAppeal(Player& player,Invoke read,std::int64_t id) noexcept {
    try {
        ll::form::CustomForm form("申诉戒律 #"+std::to_string(id));
        form.appendInput("reason","简述申诉理由（最多 256 字节）。请勿填写账号、联系方式等隐私信息。");
        form.setSubmitButton("提交申诉");
        form.sendTo(player,[read=std::move(read),id](
                Player& sender,ll::form::CustomFormResult const& response,ll::form::FormCancelReason reason) {
            try {
                if (reason || !response) return;
                const auto input=response->find("reason");
                const auto* value=input!=response->end()?std::get_if<std::string>(&input->second):nullptr;
                if (!value || value->empty() || value->size()>wire::reasonMaxBytes) {
                    sender.sendMessage("申诉理由必填，且不能超过 256 字节。");
                    return;
                }
                if (!submit(sender,read,View::Appeal,id,*value)) submissionUnknown(sender);
            } catch (...) {}
        });
        return true;
    } catch (...) { return false; }
}

inline bool detail(Player& player,Invoke read,Section section,std::int64_t id,std::int64_t cursor) noexcept {
    try {
        const auto json=readPage(player,{View::Case,section,id},read,"case");
        if (!json || json->size()!=7 || !stringField(*json,"section",entry(section).id) ||
            positiveOrZero(*json,"id")!=id) return false;
        const auto actions=positiveOrZero(*json,"actions");
        if (!actions || *actions>wire::allActions || (*actions && section!=Section::Mine)) return false;
        const auto title=label(*json,"label",160);
        const auto body=label(*json,"body",4096);
        if (!title || !body) return false;
        ll::form::SimpleForm form(*title,*body);
        const bool canAcknowledge=(*actions&wire::canAcknowledge)!=0;
        const bool canAppeal=(*actions&wire::canAppeal)!=0;
        if (canAcknowledge) form.appendButton("签收警示");
        if (canAppeal) form.appendButton("提交申诉");
        form.appendButton("返回案件列表");
        form.sendTo(player,[read=std::move(read),section,cursor,id,canAcknowledge,canAppeal](
                Player& sender,int selection,ll::form::FormCancelReason reason) {
            if (reason || selection<0) return;
            if (canAcknowledge) {
                if (selection==0) {
                    if (!confirmAcknowledge(sender,read,id,cursor)) unavailable(sender);
                    return;
                }
                --selection;
            }
            if (canAppeal) {
                if (selection==0) {
                    if (!openAppeal(sender,read,id)) unavailable(sender);
                    return;
                }
                --selection;
            }
            if (selection==0 && !list(sender,read,section,cursor)) unavailable(sender);
        });
        return true;
    } catch (...) { return false; }
}
} // namespace eternal::adapter::management_panel
