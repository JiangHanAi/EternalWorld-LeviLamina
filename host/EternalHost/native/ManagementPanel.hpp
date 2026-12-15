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
enum class View { Home, Status, List, Case, Acknowledge, Appeal, Review, Decide };
enum class Section : std::uint8_t { Mine, Alerts, Pending, Decisions };
enum class Decision { None, Approve, Reject, Uphold, Dismiss, Withdraw };
struct Page {
    View view;
    Section section{Section::Mine};
    std::int64_t id{};
    std::string_view reason{}; // Borrowed only for the synchronous native request.
    Decision decision{Decision::None};
    std::string_view code{}; // Kept in server form callback, never exposed as form content.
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

struct Verdict {
    Decision decision;
    Section section;
    std::string_view verb, state;
    const char* title;
};
inline constexpr std::array verdicts{
    Verdict{Decision::Approve,Section::Pending,"approve","approved","通过申请"},
    Verdict{Decision::Reject,Section::Pending,"reject","rejected","驳回申请"},
    Verdict{Decision::Uphold,Section::Alerts,"uphold","upheld","维持警示"},
    Verdict{Decision::Dismiss,Section::Alerts,"dismiss","dismissed","撤销警示"},
    Verdict{Decision::Withdraw,Section::Pending,"withdraw","withdrawn","撤回本人申请"}};
inline const Verdict* verdictFor(Decision decision,Section section) {
    for (const auto& row:verdicts)
        if (row.decision==decision && row.section==section) return &row;
    return nullptr;
}
inline bool validReviewCode(std::string_view code) {
    return code.size()==wire::reviewCodeLength && code.find_first_not_of("0123456789abcdef")==code.npos;
}
inline bool appendReason(std::string& command,std::string_view reason) {
    if (reason.empty() || reason.size()>wire::reasonMaxBytes || reason.front()==' ' ||
        reason.back()==' ') return false;
    static constexpr char hex[]="0123456789abcdef";
    command+=' ';
    for (unsigned char c:reason) {
        if (c<32 || c==127) return false;
        command+=hex[c>>4];
        command+=hex[c&15];
    }
    return true;
}

// Do not convert arbitrary JSON/button labels to commands. Reports and any
// rendered text stay presentation data. These typed requests use fixed verbs;
// each reason is encoded as a single bounded data token.
inline std::string nativeCommand(Page page) {
    std::string command="invoke management cases panel ";
    if (page.view==View::Review || page.view==View::Decide) {
        const auto* verdict=verdictFor(page.decision,page.section);
        if (page.id<=0 || !verdict) return {};
        if (page.view==View::Review) {
            if (!page.code.empty() || !page.reason.empty()) return {};
            command+="review "+std::to_string(page.id)+" ";
            command+=verdict->verb;
            return command;
        }
        if (!validReviewCode(page.code)) return {};
        command+="decide "+std::to_string(page.id)+" ";
        command+=page.code;
        command+=' ';
        command+=verdict->verb;
        if (!appendReason(command,page.reason)) return {};
        return command;
    }
    if (!page.code.empty() || page.decision!=Decision::None) return {};
    if (page.view==View::Acknowledge || page.view==View::Appeal) {
        if (page.id<=0 || page.section!=Section::Mine) return {};
        if (page.view==View::Acknowledge)
            return page.reason.empty()?command+"ack "+std::to_string(page.id):std::string{};
        command+="appeal "+std::to_string(page.id);
        if (!appendReason(command,page.reason)) return {};
        return command;
    }
    if (!page.reason.empty()) return {};
    switch (page.view) {
    case View::Home: return command+"home";
    case View::Status: return !page.id && page.section==Section::Mine?command+"status":std::string{};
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
inline bool status(Player&,Invoke) noexcept;
inline bool list(Player&,Invoke,Section,std::int64_t) noexcept;
inline bool detail(Player&,Invoke,Section,std::int64_t,std::int64_t) noexcept;
inline void unavailable(Player& player) noexcept {
    try { player.sendMessage("案件暂不可读：状态、会话或权限可能已变更。请重新打开管理台。"); }
    catch (...) {}
}

inline bool open(Player& player,Invoke read) noexcept {
    try {
        const auto json=readPage(player,{View::Home},read,"home");
        if (!json || json->size()!=4) return false;
        const auto statusToggle=json->find("status");
        if (statusToggle==json->end() || !statusToggle->is_boolean()) return false;
        const bool canSeeStatus=statusToggle->get<bool>();
        const auto sections=json->find("sections");
        if (sections==json->end() || !sections->is_array() || sections->empty() || sections->size()>entries.size())
            return false;
        ll::form::SimpleForm form("江湖管理台","可处理自己的警示。服主可记录审批决定；案件台不会执行处罚或变更资产。");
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
        if (canSeeStatus) form.appendButton("发布与审计状态");
        form.sendTo(player,[read=std::move(read),navigation,count,canSeeStatus](
                Player& sender,int selection,ll::form::FormCancelReason reason) {
            if (reason || selection<0) return;
            const auto index=static_cast<size_t>(selection);
            if (index<count) {
                if (!list(sender,read,navigation[index],0)) unavailable(sender);
            } else if (canSeeStatus && index==count && !status(sender,read)) unavailable(sender);
        });
        return true;
    } catch (...) { return false; }
}

inline bool status(Player& player,Invoke read) noexcept {
    try {
        const auto json=readPage(player,{View::Status},read,"status");
        if (!json || json->size()!=3) return false;
        const auto body=label(*json,"body",4096);
        if (!body) return false;
        ll::form::SimpleForm form("发布与审计状态",*body);
        form.appendButton("返回管理台");
        form.sendTo(player,[read=std::move(read)](Player& sender,int selection,ll::form::FormCancelReason why) {
            if (!why && selection==0 && !open(sender,read)) unavailable(sender);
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

inline std::optional<bool> receipt(Player& player,Page request,const Invoke& invoke,std::string_view state) {
    const auto json=readPage(player,request,invoke,"receipt");
    if (!json || json->size()!=5 || positiveOrZero(*json,"id")!=request.id || !stringField(*json,"state",state))
        return {};
    const auto mirror=json->find("mirrorPending");
    if (mirror==json->end() || !mirror->is_boolean()) return {};
    return mirror->get<bool>();
}

inline void showReceipt(Player& player,std::string message,bool mirrorPending) {
    if (mirrorPending) message+=" 记录已保存，审计文件待同步，请勿重复提交。";
    try { player.sendMessage(message); } catch (...) {}
}

inline bool submit(Player& player,const Invoke& read,View action,std::int64_t id,
                   std::string_view reason={}) noexcept {
    try {
        if (action!=View::Acknowledge && action!=View::Appeal) return false;
        const bool ack=action==View::Acknowledge;
        const auto mirror=receipt(player,{action,Section::Mine,id,reason},read,ack?"acknowledged":"appealed");
        if (!mirror) return false;
        showReceipt(player,ack?"警示已签收；如有异议，仍可提交申诉。":"申诉已记录，等待人工复核。",*mirror);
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

inline bool prepareDecision(Player& player,Invoke read,Section section,
                                 std::int64_t id,Decision decision) noexcept {
    try {
        const auto* selected=verdictFor(decision,section);
        if (!selected) return false;
        const auto json=readPage(player,{View::Review,section,id,{},decision},read,"review");
        if (!json || json->size()!=7 || positiveOrZero(*json,"id")!=id ||
            !stringField(*json,"decision",selected->verb)) return false;
        const auto code=label(*json,"code",wire::reviewCodeLength);
        const auto title=label(*json,"label",160);
        const auto body=label(*json,"body",4096);
        if (!code || !validReviewCode(*code) || !title || !body) return false;
        const bool withdrawing=decision==Decision::Withdraw;
        ll::form::CustomForm form(std::string(withdrawing?"确认撤回：":"确认复核：")+selected->title);
        form.appendLabel(*title+"\n\n"+*body);
        form.appendLabel(withdrawing?
            "将撤回你提交且仍待审的申请。不会撤销已有审批，不会更改资产或处罚。此确认 60 秒内有效。":
            std::string("即将记录「")+selected->title+
            "」。只记录决定，不执行处罚、资产变更或通知。此确认 60 秒内有效。");
        form.appendInput("reason","请填写理由（最多 256 字节），不要填写账号等隐私信息。");
        form.setSubmitButton(std::string("确认记录：")+selected->title);
        form.sendTo(player,[read=std::move(read),section,id,decision,code=*code](
            Player& sender,ll::form::CustomFormResult const& response,ll::form::FormCancelReason cancel) {
            try {
                if (cancel || !response) return;
                const auto* verdict=verdictFor(decision,section);
                const auto input=response->find("reason");
                const auto* value=input!=response->end()?std::get_if<std::string>(&input->second):nullptr;
                if (!verdict || !value || value->empty() || value->size()>wire::reasonMaxBytes) {
                    sender.sendMessage("理由必填，且不能超过 256 字节。请重新打开该案。");
                    return;
                }
                const auto mirror=receipt(sender,{View::Decide,section,id,*value,decision,code},read,verdict->state);
                if (!mirror) { submissionUnknown(sender); return; }
                showReceipt(sender,std::string("已记录「")+verdict->title+"」；没有执行处罚或资产变更。",*mirror);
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
        const auto available=section==Section::Mine?wire::personalActions:
                             section==Section::Alerts?wire::canReviewWarning:
                             section==Section::Pending?(wire::canReviewRequest|wire::canWithdrawOwnRequest):0u;
        if (!actions || *actions>wire::allActions || (static_cast<uint32_t>(*actions)&~available)) return false;
        const auto title=label(*json,"label",160);
        const auto body=label(*json,"body",4096);
        if (!title || !body) return false;
        ll::form::SimpleForm form(*title,*body);
        const bool canAcknowledge=(*actions&wire::canAcknowledge)!=0;
        const bool canAppeal=(*actions&wire::canAppeal)!=0;
        if (canAcknowledge) form.appendButton("签收警示");
        if (canAppeal) form.appendButton("提交申诉");
        const bool canReview=(*actions&wire::reviewActions)!=0;
        const auto accept=section==Section::Alerts?Decision::Uphold:Decision::Approve;
        const auto refuse=section==Section::Alerts?Decision::Dismiss:Decision::Reject;
        if (canReview) {
            form.appendButton(std::string("复核：")+verdictFor(accept,section)->title);
            form.appendButton(std::string("复核：")+verdictFor(refuse,section)->title);
        }
        const bool canWithdraw=(*actions&wire::canWithdrawOwnRequest)!=0;
        if (canWithdraw) form.appendButton("撤回本人申请");
        form.appendButton("返回案件列表");
        form.sendTo(player,[read=std::move(read),section,cursor,id,canAcknowledge,canAppeal,canReview,canWithdraw,accept,refuse](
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
            if (canReview) {
                if (selection<2) {
                    if (!prepareDecision(sender,read,section,id,selection==0?accept:refuse)) unavailable(sender);
                    return;
                }
                selection-=2;
            }
            if (canWithdraw) {
                if (selection==0) {
                    if (!prepareDecision(sender,read,section,id,Decision::Withdraw)) unavailable(sender);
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
