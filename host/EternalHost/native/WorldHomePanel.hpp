#pragma once

#include "EternalSDK/Core/core_abi.h"
#include "ll/api/form/SimpleForm.h"
#include "mc/world/actor/player/Player.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace eternal::adapter::home_panel {
enum class Action { Main, Private, Remove };
struct Slot {
    unsigned number{}, flags{};
    std::string revision;
    bool operator==(const Slot&) const = default;
};
struct Mutation { Action action; Slot expected; };
struct Reply { EcStatus status; std::string text; };
using Invoke=std::function<std::optional<Reply>(Player&,std::optional<Mutation>)>;

inline bool key(std::string_view value) {
    return value.size()==32 && value.find_first_not_of("0123456789abcdef")==value.npos &&
           value.find_first_not_of('0')!=value.npos;
}
inline std::string key(EcId128 id) {
    constexpr char digits[]="0123456789abcdef";
    std::string value(32,'0');
    for (int i=0;i<16;++i) {
        value[i]=digits[(id.high>>(60-i*4))&15];
        value[i+16]=digits[(id.low>>(60-i*4))&15];
    }
    return value;
}
inline std::string command(EcId128 savedWorld,const std::optional<Mutation>& edit) {
    const auto target=key(savedWorld);
    if (!key(target)) return {};
    std::string result="invoke world homes panel "+target;
    if (!edit) return result;
    const auto& slot=edit->expected;
    if (slot.number<1 || slot.number>4 || slot.flags>3 || !key(slot.revision)) return {};
    switch (edit->action) {
    case Action::Main:result+=" main ";break;
    case Action::Private:result+=" private ";break;
    case Action::Remove:result+=" remove ";break;
    default:return {};
    }
    return result+std::to_string(slot.number)+' '+slot.revision+' '+std::to_string(slot.flags);
}

template<unsigned max>
inline std::optional<unsigned> number(const nlohmann::json& value) {
    if (!value.is_number_integer()) return {};
    if (value.is_number_unsigned()) {
        const auto n=value.get<std::uint64_t>();
        return n>max ? std::nullopt : std::optional<unsigned>{static_cast<unsigned>(n)};
    }
    const auto n=value.get<std::int64_t>();
    return n<0 || n>static_cast<std::int64_t>(max) ? std::nullopt :
        std::optional<unsigned>{static_cast<unsigned>(n)};
}
inline std::optional<std::vector<Slot>> read(Player& player,const Invoke& run) {
    const auto reply=run(player,{});
    if (!reply || reply->status!=EC_OK || reply->text.empty() || reply->text.size()>640) return {};
    const auto json=nlohmann::json::parse(reply->text,nullptr,false);
    if (!json.is_object() || json.size()!=3 || !json.contains("v") || !json.contains("view") ||
        !json.contains("slots") || json["v"]!=1 || json["view"]!="homes" ||
        !json["slots"].is_array() || json["slots"].size()>4) return {};
    std::vector<Slot> rows;
    unsigned last{};
    for (const auto& row:json["slots"]) {
        if (!row.is_array() || row.size()!=3 || !row[2].is_string()) return {};
        const auto slot=number<4>(row[0]), flags=number<3>(row[1]);
        const auto& revision=row[2].get_ref<const std::string&>();
        if (!slot || *slot<=last || !flags || !key(revision)) return {};
        rows.push_back(Slot{*slot,*flags,revision});
        last=*slot;
    }
    return rows;
}
inline std::string title(const Slot& row) {
    return "居所 "+std::to_string(row.number)+(row.flags&1?" · 主居所":"")+
        (row.flags&2?" · 已公开的旧标记":" · 私有");
}
inline void expired(Player& player) noexcept {
    try {player.sendMessage("居所表单不可用或已失效，请执行 /ecore homes 重新打开。");} catch (...) {}
}
inline bool open(Player&,Invoke) noexcept;
inline bool detail(Player&,Invoke,Slot) noexcept;
inline bool confirm(Player&,Invoke,Mutation) noexcept;

inline bool open(Player& player,Invoke run) noexcept {
    try {
        auto rows=read(player,run);
        if (!rows) return false;
        auto used=std::make_shared<std::atomic_bool>(false);
        ll::form::SimpleForm form("我的居所",rows->empty()
            ?"当前隔离存档没有居所标记。可在获准位置使用 /ecore home-mark <1–4>。"
            :"这里只管理当前存档中你的标记。不会显示位置、传送或扣费。");
        for (const auto& row:*rows) form.appendButton(title(row));
        form.appendButton("关闭");
        form.sendTo(player,[run=std::move(run),rows=std::move(*rows),used=std::move(used)](
            Player& sender,int choice,ll::form::FormCancelReason reason) {
            if (reason || choice<0 || static_cast<std::size_t>(choice)>=rows.size() || used->exchange(true)) return;
            if (!detail(sender,run,rows[static_cast<std::size_t>(choice)])) expired(sender);
        });
        return true;
    } catch (...) {return false;}
}
inline bool detail(Player& player,Invoke run,Slot slot) noexcept {
    try {
        const auto rows=read(player,run);
        if (!rows || std::find(rows->begin(),rows->end(),slot)==rows->end()) return false;
        ll::form::SimpleForm form(title(slot),"选择操作后，还会再请你明确确认。");
        std::array<Action,3> actions{};
        std::size_t count{};
        if (!(slot.flags&1)) {
            form.appendButton("设为主居所");
            actions[count++]=Action::Main;
        }
        if (slot.flags&2) {
            form.appendButton("撤下公开状态");
            actions[count++]=Action::Private;
        }
        form.appendButton("移除居所标记");
        actions[count++]=Action::Remove;
        form.appendButton("返回我的居所");
        auto used=std::make_shared<std::atomic_bool>(false);
        form.sendTo(player,[run=std::move(run),slot=std::move(slot),actions,count,used=std::move(used)](
            Player& sender,int choice,ll::form::FormCancelReason reason) {
            if (reason || choice<0 || static_cast<std::size_t>(choice)>count || used->exchange(true)) return;
            const auto i=static_cast<std::size_t>(choice);
            const bool shown=i==count ? open(sender,run) : confirm(sender,run,{actions[i],slot});
            if (!shown) expired(sender);
        });
        return true;
    } catch (...) {return false;}
}
inline bool confirm(Player& player,Invoke run,Mutation mutation) noexcept {
    try {
        const auto rows=read(player,run);
        if (!rows || std::find(rows->begin(),rows->end(),mutation.expected)==rows->end()) return false;
        const char* action{};
        const char* explanation{};
        switch (mutation.action) {
        case Action::Main:
            action="确认设为主居所";
            explanation="替换此存档的现有主居所，其他标记保留。不移动玩家。";
            break;
        case Action::Private:
            action="确认撤下公开状态";
            explanation="保留这个标记，仅撤回公开状态，不会把位置发给任何玩家。";
            break;
        case Action::Remove:
            action="确认移除此标记";
            explanation="只移除选中的居所标记，不改动建筑、背包或银两。此标记不会自动恢复。";
            break;
        }
        if (!action || !explanation) return false;
        ll::form::SimpleForm form(title(mutation.expected),explanation);
        form.appendButton(action);
        form.appendButton("取消，返回");
        auto used=std::make_shared<std::atomic_bool>(false);
        form.sendTo(player,[run=std::move(run),mutation=std::move(mutation),used=std::move(used)](
            Player& sender,int choice,ll::form::FormCancelReason reason) {
            try {
                if (reason || (choice!=0 && choice!=1) || used->exchange(true)) return;
                if (choice==1) {if (!open(sender,run)) expired(sender); return;}
                const auto result=run(sender,mutation);
                if (!result) {expired(sender); return;}
                if (result->status==EC_OK) sender.sendMessage("居所标记已更新。");
                else if (result->status==EC_CONFLICT)
                    sender.sendMessage("居所状态已变更，或主居所在另一存档。没有应用这次变更。");
                else {expired(sender); return;}
                if (!open(sender,run)) expired(sender);
            } catch (...) {expired(sender);}
        });
        return true;
    } catch (...) {return false;}
}
} // namespace eternal::adapter::home_panel
