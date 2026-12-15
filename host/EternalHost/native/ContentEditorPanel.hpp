#pragma once

#include "EternalSDK/Core/core_abi.h"
#include "EternalSDK/UI/content_editor.hpp"
#include "ll/api/form/CustomForm.h"
#include "ll/api/form/SimpleForm.h"
#include "mc/world/actor/player/Player.h"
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
            message(player,"输入无效或超出长度：标题、正文和原因必填，正文可用 \\n 换行。");
            return;
        }
        const auto reply=invoke(player,request);
        if(!reply) { message(player,"未收到保存确认，请先重新打开编审台核对版本，不要重复提交。");return; }
        if(reply->status==EC_CONFLICT) {
            message(player,"草稿或已发布版本已变更；没有覆盖现有版本，请重新打开编审台核对。");
            return;
        }
        if(reply->status==EC_DENIED || reply->status==EC_REVOKED || reply->status==EC_NOT_READY) {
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

inline std::optional<wire::Snapshot> readState(Player& player,const Invoke& invoke) {
    if(!invoke || player.isSimulated()) return {};
    const auto reply=invoke(player,{wire::Action::Snapshot});
    return reply && reply->status==EC_OK ? wire::readSnapshot(reply->payload) : std::nullopt;
}

inline bool open(Player& player,Invoke invoke) noexcept {
    try {
        const auto state=readState(player,invoke);
        if(!state) return false;
        const bool publishable=state->latest>state->published;
        ll::form::SimpleForm form("江湖公告编审台","最新草稿："+version(state->latest)+
            "\n当前公开："+version(state->published)+"\n\n"+reviewCopy(*state));
        form.appendButton("编辑为新草稿");
        if(publishable) form.appendButton("复核并发布");
        form.sendTo(player,[invoke=std::move(invoke),latest=state->latest,
                current=state->published,publishable](Player& sender,int choice,ll::form::FormCancelReason reason) {
            try {
                if(reason || choice<0 || choice>(publishable?1:0)) return;
                // Re-authenticate before giving the callback sender any draft
                // copy, even when the first viewer had ContentManage.
                const auto fresh=readState(sender,invoke);
                if(!fresh || fresh->latest!=latest || fresh->published!=current) {
                    message(sender,"权限、会话或版本已变化，请重新打开编审台。");return;
                }
                const bool opened=choice==0?draft(sender,invoke,*fresh):publish(sender,invoke,*fresh);
                if(!opened) message(sender,"编审视图暂不可用，请重新打开。");
            } catch (...) {}
        });
        return true;
    } catch (...) {return false;}
}
} // namespace eternal::adapter::content_editor
