#pragma once

#include "EternalSDK/Core/core_abi.h"
#include "EternalSDK/UI/content_editor.hpp"
#include "ll/api/form/CustomForm.h"
#include "ll/api/form/SimpleForm.h"
#include "mc/world/actor/player/Player.h"
#include <array>
#include <chrono>
#include <cstdio>
#include <functional>
#include <limits>
#include <optional>
#include <utility>
#include <variant>

namespace eternal::adapter::content_editor {
namespace wire=eternal::content::editor_wire;
struct Reply { EcStatus status; std::string payload; };
using Invoke=std::function<std::optional<Reply>(Player&,const wire::Request&)>;

inline const std::string* input(const ll::form::CustomFormResult& response,const char* key) {
    if(!response) return nullptr;
    const auto field=response->find(key);
    return field==response->end()?nullptr:std::get_if<std::string>(&field->second);
}
inline void message(Player& player,std::string text) noexcept {
    try { player.sendMessage(text); } catch (...) {}
}
inline std::string version(std::int64_t value) {
    return value?"v"+std::to_string(value):"无";
}
inline std::string reviewCopy(const wire::Snapshot& state) {
    if(!state.latest) return "尚无公告草稿。";
    return state.title+"\n\n"+state.body;
}
inline void submit(Player& player,const Invoke& invoke,const wire::Request& request) noexcept {
    try {
        if(wire::command(request).empty()) {
            if (request.action==wire::Action::Draft)
                message(player,"输入无效或超出长度：标题、正文和原因必填，正文可用 \\n 换行。");
            else message(player,"办理理由必填，且不能超过 180 字节。");
            return;
        }
        const auto reply=invoke(player,request);
        if(!reply) { message(player,"未收到保存确认，请先重新打开编审台核对版本，不要重复提交。");return; }
        if(reply->status==EC_CONFLICT) {
            message(player,"草稿或已发布版本已变更；没有覆盖现有版本，请重新打开编审台核对。");
            return;
        }
        if(reply->status==EC_DENIED || reply->status==EC_REVOKED || reply->status==EC_NOT_READY || reply->status==EC_EXPIRED) {
            message(player,"会话、内容服务或内容管理权限已变化，请重新打开编审台。");
            return;
        }
        if(reply->status==EC_INVALID_ARGUMENT || reply->status==EC_INVALID_UTF8) {
            message(player,"内容不符合格式或长度要求，未保存。");
            return;
        }
        const auto saved=reply->status==EC_OK?wire::readReceipt(reply->payload,request.action):std::nullopt;
        if(!saved) { message(player,"未收到有效的保存确认，请先核对版本，不要重复提交。");return; }
        if(request.action==wire::Action::Draft && request.latest<std::numeric_limits<std::int64_t>::max() &&
           *saved==request.latest+1)
            message(player,"已保存草稿 "+version(*saved)+"，公告尚未发布。");
        else if(request.action==wire::Action::Publish && *saved==request.latest)
            message(player,"江湖公告 "+version(*saved)+" 已发布。");
        else if(request.action==wire::Action::Withdraw && *saved==request.published)
            message(player,"江湖公告 "+version(*saved)+" 已撤回公开展示。稿件及审计未删除。");
        else message(player,"保存回执无法核对，请重新打开编审台检查版本。");
    } catch (...) { message(player,"未能核对保存回执。"); }
}

inline bool draft(Player& player,Invoke invoke,const wire::Snapshot& state) noexcept {
    try {
        ll::form::CustomForm form("保存公告草稿");
        form.appendLabel("当前草稿："+version(state.latest)+"；已发布："+version(state.published)+
            "。本表单只保存新草稿，不会发布。");
        const auto encodedBody=state.body.empty()?std::optional<std::string>{std::string{}}:
            wire::escape(state.body,wire::bodyMax,true);
        if(!encodedBody) return false;
        form.appendInput("title","标题（最多 120 字节）","标题",state.title);
        form.appendInput("body","正文（最多 1350 字节）；用 \\n 换行，反斜线写 \\\\。",
            "正文",*encodedBody);
        form.appendInput("reason","修改原因（必填，最多 180 字节）");
        form.setSubmitButton("只保存草稿");
        form.sendTo(player,[invoke=std::move(invoke),latest=state.latest](
                Player& sender,const ll::form::CustomFormResult& response,ll::form::FormCancelReason cancel) {
            try {
                if(cancel || !response || response->size()!=3) return;
                const auto* title=input(response,"title");const auto* body=input(response,"body");
                const auto* reason=input(response,"reason");
                if(!title || !body || !reason) return;
                const auto decoded=wire::unescape(*body,wire::bodyMax,true);
                if(!decoded) {message(sender,"正文必填。请用 \\n 换行、用 \\\\ 输入反斜线。");return;}
                submit(sender,invoke,{wire::Action::Draft,latest,0,*title,*decoded,*reason});
            } catch (...) {}
        });
        return true;
    } catch (...) {return false;}
}

inline bool publish(Player& player,Invoke invoke,const wire::Snapshot& state) noexcept {
    try {
        if(!state.latest || state.published>=state.latest) return false;
        ll::form::CustomForm form("确认发布江湖公告 "+version(state.latest));
        form.appendLabel("即将公开下列草稿。当前已公开："+version(state.published)+"。");
        form.appendLabel(reviewCopy(state));
        form.appendInput("reason","发布原因（必填，最多 180 字节）");
        form.setSubmitButton("确认公开此版本");
        form.sendTo(player,[invoke=std::move(invoke),latest=state.latest,current=state.published](
                Player& sender,const ll::form::CustomFormResult& response,ll::form::FormCancelReason cancel) {
            try {
                if(cancel || !response || response->size()!=1) return;
                const auto* reason=input(response,"reason");
                if(reason) submit(sender,invoke,{wire::Action::Publish,latest,current,{},{},*reason});
            } catch (...) {}
        });
        return true;
    } catch (...) {return false;}
}

inline bool prepareWithdrawal(Player& player,Invoke invoke,std::int64_t current) noexcept {
    try {
        if (!invoke || current<=0 || player.isSimulated()) return false;
        wire::Request pending{wire::Action::ReviewWithdrawal};
        pending.published=current;
        const auto reply=invoke(player,pending);
        if (!reply || reply->status!=EC_OK) return false;
        const auto review=wire::readWithdrawalReview(reply->payload);
        if (!review || review->published!=current) return false;
        ll::form::CustomForm form("确认撤回公开公告 "+version(review->published));
        form.appendLabel("下方是当前公开的确切内容，不是最新草稿。撤回不会删除任何版本或审计。"
                         "复核在 60 秒内有效。");
        form.appendLabel(review->title+"\n\n"+review->body);
        form.appendInput("reason","撤回原因（必填，最多 180 字节）");
        form.setSubmitButton("确认撤回这个公开版本");
        form.sendTo(player,[invoke=std::move(invoke),published=review->published,ticket=review->ticket](
                Player& sender,const ll::form::CustomFormResult& response,ll::form::FormCancelReason cancel) {
            try {
                if (cancel || !response || response->size()!=1) return;
                const auto* reason=input(response,"reason");
                if (!reason) return;
                wire::Request request{wire::Action::Withdraw};
                request.published=published;request.auditTicket=ticket;request.reason=*reason;
                submit(sender,invoke,request);
            } catch (...) {}
        });
        return true;
    } catch (...) { return false; }
}

inline std::optional<wire::Snapshot> readState(Player& player,const Invoke& invoke) {
    if(!invoke || player.isSimulated()) return {};
    const auto reply=invoke(player,{wire::Action::Snapshot});
    return reply && reply->status==EC_OK ? wire::readSnapshot(reply->payload) : std::nullopt;
}

inline bool open(Player&,Invoke) noexcept;
inline bool history(Player&,Invoke,std::int64_t before) noexcept;

inline const char* auditLabel(wire::AuditOperation op) {
    switch (op) {
    case wire::AuditOperation::Draft: return "保存草稿";
    case wire::AuditOperation::Publish: return "正式发布";
    case wire::AuditOperation::Withdraw: return "撤回发布";
    default: return "未知操作";
    }
}

inline std::string shanghaiTime(std::int64_t epochMs) {
    using namespace std::chrono;
    const auto wall=sys_seconds{seconds{epochMs/1000}}+hours{8};
    if (epochMs<0 || wall>=sys_days{year{10000}/January/1}) return "时间不可用";
    const auto day=floor<days>(wall);
    const year_month_day date{day};
    const hh_mm_ss time{wall-day};
    char buf[40]{};
    const auto size=std::snprintf(buf,sizeof(buf),"%04d-%02u-%02u %02d:%02d:%02d",
        static_cast<int>(date.year()),static_cast<unsigned>(date.month()),static_cast<unsigned>(date.day()),
        static_cast<int>(time.hours().count()),static_cast<int>(time.minutes().count()),
        static_cast<int>(time.seconds().count()));
    if (size<=0 || static_cast<size_t>(size)>=sizeof(buf)) return "时间不可用";
    return buf;
}

inline bool auditDetail(Player& player,Invoke invoke,const wire::AuditEvent& selected,
                        std::int64_t before) noexcept {
    try {
        wire::Request request{wire::Action::AuditDetail};
        request.auditTicket=selected.ticket;
        const auto reply=invoke(player,request);
        if (!reply || reply->status!=EC_OK) return false;
        const auto detail=wire::readAuditDetail(reply->payload);
        if (!detail) return false;
        const auto& row=detail->event;
        if (row.ticket!=selected.ticket || row.version!=selected.version ||
            row.operation!=selected.operation || row.before!=selected.before || row.atMs!=selected.atMs) return false;
        std::string body=std::string("操作：")+auditLabel(row.operation)+" ｜ 版本 "+version(row.version)+
            "\n北京时间："+shanghaiTime(row.atMs)+
            "\n操作前校验的版本："+version(row.before)+"\n操作原因："+detail->reason+
            "\n\n此版本内容（仅供编审）：\n"+detail->title+"\n\n"+detail->body;
        ll::form::SimpleForm form("公告审计详情",body);
        form.appendButton("返回审计历史");
        form.sendTo(player,[invoke=std::move(invoke),before](
                Player& sender,int choice,ll::form::FormCancelReason cancel) {
            if (!cancel && choice==0 && !history(sender,invoke,before))
                message(sender,"权限、会话或审计数据已变化，请重新打开编审台。");
        });
        return true;
    } catch (...) { return false; }
}

inline bool history(Player& player,Invoke invoke,std::int64_t before) noexcept {
    try {
        if (!invoke || player.isSimulated()) return false;
        wire::Request request{wire::Action::History};
        request.historyBefore=before;
        const auto reply=invoke(player,request);
        if (!reply || reply->status!=EC_OK) return false;
        auto page=wire::readAuditPage(reply->payload,before);
        if (!page) return false;
        const auto shown=page->events.size();
        const auto next=page->next;
        ll::form::SimpleForm form("公告审计历史",shown?
            "公告的保存草稿、发布和撤回记录。仅供编审，不改变线上内容。":
            next?"此段无公告记录，可继续向前查阅。":"没有更早的公告审计记录。");
        for (const auto& row:page->events)
            form.appendButton(std::string(auditLabel(row.operation))+" "+version(row.version)+
                " ｜ "+shanghaiTime(row.atMs));
        if (next) form.appendButton("查阅更早记录");
        form.appendButton("返回编审台");
        form.sendTo(player,[invoke=std::move(invoke),events=std::move(page->events),shown,before,next](
                Player& sender,int choice,ll::form::FormCancelReason cancel) {
            if (cancel || choice<0) return;
            const auto index=static_cast<size_t>(choice);
            bool success=false;
            if (index<shown) success=auditDetail(sender,invoke,events[index],before);
            else if (next && index==shown) success=history(sender,invoke,next);
            else if (index==shown+(next?1u:0u)) success=open(sender,invoke);
            else return;
            if (!success) message(sender,"权限、会话或审计数据已变化，请重新打开编审台。");
        });
        return true;
    } catch (...) { return false; }
}

inline bool open(Player& player,Invoke invoke) noexcept {
    try {
        const auto state=readState(player,invoke);
        if(!state) return false;
        enum class Entry { Draft, Publish, Withdraw, History };
        std::array<Entry,4> items{};
        size_t count=0;
        ll::form::SimpleForm form("江湖公告编审台","最新草稿："+version(state->latest)+
            "\n当前公开："+version(state->published)+"\n\n"+reviewCopy(*state));
        auto button=[&](Entry entry,const char* label) {
            items[count++]=entry;
            form.appendButton(label);
        };
        button(Entry::Draft,"编辑为新草稿");
        if (state->latest>state->published) button(Entry::Publish,"复核并发布");
        if (state->published>0) button(Entry::Withdraw,"复核并撤回公开版本");
        button(Entry::History,"查看公告审计历史");
        form.sendTo(player,[invoke=std::move(invoke),latest=state->latest,current=state->published,items,count](
                Player& sender,int choice,ll::form::FormCancelReason reason) {
            try {
                if (reason || choice<0 || static_cast<size_t>(choice)>=count) return;
                const auto mode=items[static_cast<size_t>(choice)];
                if (mode==Entry::History) {
                    if (!history(sender,invoke,0)) message(sender,"公告审计暂不可访问。");
                    return;
                }
                if (mode==Entry::Withdraw) {
                    if (!prepareWithdrawal(sender,invoke,current))
                        message(sender,"撤回复核不可用，或公开版本已变化，请重新打开编审台。");
                    return;
                }
                // Re-authenticate before giving the callback sender any draft
                // copy, even when the first viewer had ContentManage.
                const auto fresh=readState(sender,invoke);
                if (!fresh || fresh->latest!=latest || fresh->published!=current) {
                    message(sender,"权限、会话或版本已变化，请重新打开编审台。");return;
                }
                const bool opened=mode==Entry::Draft?draft(sender,invoke,*fresh):publish(sender,invoke,*fresh);
                if (!opened) message(sender,"编审视图暂不可用，请重新打开。");
            } catch (...) {}
        });
        return true;
    } catch (...) {return false;}
}
} // namespace eternal::adapter::content_editor
