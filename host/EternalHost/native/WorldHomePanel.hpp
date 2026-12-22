#pragma once

#include "EternalSDK/Core/phase2_abi.h"
#include "PrivateLandMap.hpp"
#include "mc/world/level/dimension/DimensionType.h"
#include "ll/api/form/SimpleForm.h"
#include "mc/world/actor/player/Player.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <cstdint>
#include <functional>
#include <memory>
#include <limits>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace eternal::adapter::home_panel {
enum class Action { Main, Private, Remove, Inspect, Share, Ride, Atlas };
struct Slot {
    unsigned number{}, flags{};
    std::string revision;
    bool operator==(const Slot&) const = default;
};
struct Mutation { Action action; Slot expected; std::int64_t after{}; };
struct Reply { EcStatus status; std::string text; bool canPublish{}, canRide{}; };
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
inline std::optional<EcRequestId> decodeRevision(std::string_view source) {
    if (!key(source)) return {};
    EcRequestId id{};
    const auto high=std::from_chars(source.data(),source.data()+16,id.high,16);
    const auto low=std::from_chars(source.data()+16,source.data()+32,id.low,16);
    if (high.ec!=std::errc{} || high.ptr!=source.data()+16 ||
        low.ec!=std::errc{} || low.ptr!=source.data()+32 || (!id.high && !id.low)) return {};
    return id;
}
inline std::string command(EcId128 savedWorld,const std::optional<Mutation>& edit) {
    const auto target=key(savedWorld);
    if (!key(target)) return {};
    std::string result="invoke world homes panel "+target;
    if (!edit) return result;
    if (edit->action==Action::Atlas) {
        if (edit->after<0) return {};
        return "invoke world land atlas "+target+(edit->after?" "+std::to_string(edit->after):std::string{});
    }
    const auto& slot=edit->expected;
    if (slot.number<1 || slot.number>4 || slot.flags>3 || !key(slot.revision)) return {};
    switch (edit->action) {
    case Action::Main:result+=" main ";break;
    case Action::Private:result+=" private ";break;
    case Action::Remove:result+=" remove ";break;
    case Action::Inspect: case Action::Share: case Action::Ride:return {};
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
inline std::optional<std::vector<Slot>> read(Player& player,const Invoke& run,bool* canPublish=nullptr,
                                              bool* canRide=nullptr) {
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
    if (canPublish) *canPublish=reply->canPublish;
    if (canRide) *canRide=reply->canRide;
    return rows;
}
inline std::string title(const Slot& row) {
    return "居所 "+std::to_string(row.number)+(row.flags&1?" · 主居所":"")+
        (row.flags&2?" · 已公开标记":" · 私有");
}
inline void expired(Player& player) noexcept {
    try {player.sendMessage("居所表单不可用或已失效，请执行 /ecore homes 重新打开。");} catch (...) {}
}
inline bool open(Player&,Invoke) noexcept;
inline bool detail(Player&,Invoke,Slot) noexcept;
inline bool confirm(Player&,Invoke,Mutation) noexcept;
inline bool inspect(Player&,Invoke,Slot) noexcept;

// Re-query this viewer's current page for every selection, detail, refresh or back.
// The captured parcel ID is only a selector; never retain coordinates or roles.
inline bool atlas(Player& player,Invoke run,std::int64_t after=0,std::int64_t selected=0) noexcept {
    try {
        const auto reply=run(player,Mutation{Action::Atlas,{},after});
        if (!reply || reply->status!=EC_OK || reply->text.size()>2048) return false;
        const auto data=nlohmann::json::parse(reply->text,nullptr,false);
        const auto fits=[](const nlohmann::json& n) {
            return n.is_number_integer() && (!n.is_number_unsigned() ||
                n.get<std::uint64_t>()<=static_cast<std::uint64_t>((std::numeric_limits<std::int64_t>::max)()));
        };
        if (!data.is_object() || data.size()!=3 || data.value("v",0)!=1 ||
            !data.contains("rows") || !data["rows"].is_array() || data["rows"].size()>4 ||
            !data.contains("next") || !fits(data["next"])) return false;
        std::vector<std::int64_t> ids;
        std::vector<std::string> labels;
        std::string body="选择宅地查看私人俯视图、四角坐标和你所在的位置。这里只列出当前存档中你拥有或仍受托的宅地；访客看不到其他宅地。";
        std::string detailBody,detailTitle;
        std::int64_t last=after;
        for (const auto& row:data["rows"]) {
            if (!row.is_array() || row.size()!=7 || !std::all_of(row.begin(),row.end(),fits)) return false;
            const auto id=row[0].get<std::int64_t>(),dim=row[1].get<std::int64_t>(),
                x=row[2].get<std::int64_t>(),z=row[3].get<std::int64_t>(),
                east=row[4].get<std::int64_t>(),south=row[5].get<std::int64_t>(),role=row[6].get<std::int64_t>();
            if(id<=last || dim<0 || dim>2 || role<1 || role>3 || x < -30000000 || z < -30000000 ||
               east>=30000000 || south>=30000000 || x>east || z>south) return false;
            const private_land_map::Bounds bounds{static_cast<int>(dim),static_cast<int>(x),static_cast<int>(z),
                static_cast<int>(east),static_cast<int>(south)};
            if(!private_land_map::valid(bounds)) return false;
            last=id;
            const auto label="宅地 "+std::to_string(id)+" · "+(dim==0?"主世界":dim==1?"下界":"末地")+" · "+
                (role==3?"庄主":role==2?"共同管理":"受托建造");
            ids.push_back(id); labels.push_back(label);
            if(id==selected) {
                const auto& pos=player.getPosition();
                detailTitle=label;
                detailBody=private_land_map::describe(bounds,{static_cast<int>(player.getDimensionId()),pos.x,pos.z})+
                    "\n\n"+private_land_map::permissions(static_cast<int>(role))+
                    "\n仅显示打开或刷新时的位置；不传送、不改方块、不向他人发送坐标。";
            }
        }
        const auto next=data["next"].get<std::int64_t>();
        if(next && (ids.size()!=4 || next!=last)) return false;
        if(selected && detailTitle.empty()) return false; // removed, revoked or no longer on page
        if(ids.empty()) body+="\n目前没有可查看的宅地。";
        ll::form::SimpleForm form(selected?detailTitle:"宅地边界与我的权限",selected?detailBody:body);
        if(selected) {
            form.appendButton("刷新我的位置"); form.appendButton("返回宅地列表");
        } else {
            for(const auto& label:labels) form.appendButton(label);
            if(next) form.appendButton("下一页");
            form.appendButton("返回我的居所");
        }
        auto used=std::make_shared<std::atomic_bool>(false);
        form.sendTo(player,[run=std::move(run),ids=std::move(ids),after,next,selected,used]
            (Player& who,int choice,ll::form::FormCancelReason reason) {
            if(reason || choice<0 || used->exchange(true)) return;
            const auto i=static_cast<std::size_t>(choice);
            bool shown=false;
            if(selected) {
                if(i>1) return;
                shown=atlas(who,run,after,i?0:selected);
            } else if(i<ids.size()) shown=atlas(who,run,after,ids[i]);
            else if(next && i==ids.size()) shown=atlas(who,run,next);
            else if(i==ids.size()+(next?1u:0u)) shown=open(who,run);
            else return;
            if(!shown) expired(who);
        });
        return true;
    } catch (...) {return false;}
}

inline bool open(Player& player,Invoke run) noexcept {
    try {
        auto rows=read(player,run);
        if (!rows) return false;
        auto used=std::make_shared<std::atomic_bool>(false);
        ll::form::SimpleForm form("我的居所",rows->empty()
            ?"当前隔离存档没有居所标记。可在获准位置使用 /ecore home-mark <1–4>。"
            :"这里只管理当前存档中你的标记。查看不会公开坐标、传送或扣费。");
        for (const auto& row:*rows) form.appendButton(title(row));
        form.appendButton("宅地边界与我的权限");
        form.appendButton("关闭");
        form.sendTo(player,[run=std::move(run),rows=std::move(*rows),used=std::move(used)](
            Player& sender,int choice,ll::form::FormCancelReason reason) {
            if (reason || choice<0 || static_cast<std::size_t>(choice)>rows.size() || used->exchange(true)) return;
            const bool shown=static_cast<std::size_t>(choice)==rows.size() ? atlas(sender,run) :
                detail(sender,run,rows[static_cast<std::size_t>(choice)]);
            if (!shown) expired(sender);
        });
        return true;
    } catch (...) {return false;}
}
inline bool detail(Player& player,Invoke run,Slot slot) noexcept {
    try {
        bool canPublish=false,canRide=false;
        const auto rows=read(player,run,&canPublish,&canRide);
        if (!rows || std::find(rows->begin(),rows->end(),slot)==rows->end()) return false;
        ll::form::SimpleForm form(title(slot),"选择操作后，还会再请你明确确认。");
        std::array<Action,5> actions{};
        std::size_t count{};
        if (!(slot.flags&1)) {
            form.appendButton("设为主居所");
            actions[count++]=Action::Main;
        }
        if (slot.flags&2) {
            form.appendButton("撤下公开状态");
            actions[count++]=Action::Private;
        }
        if (!(slot.flags&2)) {
            form.appendButton("复查落点（不传送）");
            actions[count++]=Action::Inspect;
            if (canPublish) {
                form.appendButton("公开这个居所的精确坐标");
                actions[count++]=Action::Share;
            }
        }
        if (canRide && !slot.flags) {
            form.appendButton("前往本人居所 · 5 银两");
            actions[count++]=Action::Ride;
        }
        form.appendButton("移除居所标记");
        actions[count++]=Action::Remove;
        form.appendButton("返回我的居所");
        auto used=std::make_shared<std::atomic_bool>(false);
        form.sendTo(player,[run=std::move(run),slot=std::move(slot),actions,count,used=std::move(used)](
            Player& sender,int choice,ll::form::FormCancelReason reason) {
            if (reason || choice<0 || static_cast<std::size_t>(choice)>count || used->exchange(true)) return;
            const auto i=static_cast<std::size_t>(choice);
            const bool shown=i==count ? open(sender,run) :
                actions[i]==Action::Inspect ? inspect(sender,run,slot) : confirm(sender,run,{actions[i],slot});
            if (!shown) expired(sender);
        });
        return true;
    } catch (...) {return false;}
}
inline bool inspect(Player& player,Invoke run,Slot slot) noexcept {
    try {
        if ((slot.flags&2) || slot.number<1 || slot.number>4 || !key(slot.revision)) return false;
        const auto result=run(player,Mutation{Action::Inspect,std::move(slot)});
        if (!result) return false;
        const char* message=result->status==EC_OK
            ? "当前地形与宅地权限已通过复查。结果只反映此刻，不能用作传送许可。没有移动或扣费。"
            : result->status==EC_CONFLICT
            ? "标记已变更或不再可核验。请刷新后重新选择；没有移动或扣费。"
            : "当前未能确认落点的加载状态、地形或权限。没有移动或扣费。";
        ll::form::SimpleForm form("居所落点复查",message);
        form.appendButton("返回我的居所");
        auto used=std::make_shared<std::atomic_bool>(false);
        form.sendTo(player,[run=std::move(run),used=std::move(used)](
            Player& sender,int choice,ll::form::FormCancelReason reason) {
            if (!reason && choice==0 && !used->exchange(true) && !open(sender,run)) expired(sender);
        });
        return true;
    } catch (...) {return false;}
}

inline bool confirm(Player& player,Invoke run,Mutation mutation) noexcept {
    try {
        bool canPublish=false,canRide=false;
        const auto rows=read(player,run,&canPublish,&canRide);
        if (!rows || std::find(rows->begin(),rows->end(),mutation.expected)==rows->end() ||
            (mutation.action==Action::Share && (!canPublish || (mutation.expected.flags&2))) ||
            (mutation.action==Action::Ride && (!canRide || mutation.expected.flags))) return false;
        const char* action{};
        const char* explanation{};
        switch (mutation.action) {
        case Action::Main:
            action="确认设为主居所";
            explanation="替换此存档的现有主居所，其他标记保留。不移动玩家。";
            break;
        case Action::Private:
            action="确认撤下公开状态";
            explanation="保留这个标记，停止新的公开查询。别人已经看到或抄下的位置无法收回。";
            break;
        case Action::Remove:
            action="确认移除此标记";
            explanation="只移除选中的居所标记，不改动建筑、背包或银两。此标记不会自动恢复。";
            break;
        case Action::Share:
            action="确认公开这个居所的精确坐标";
            explanation="同一存档的认证玩家（包括陌生人）在你在线时可按角色名查到此标记的主世界与精确 X/Y/Z。请只公开你愿意让人到访的入口，先保护箱柜和建筑。撤下后停止新的查询，但不能收回他人已抄下的位置。不传送、不收费，也不授予建造或开箱权限。";
            break;
        case Action::Ride:
            action="确认托管 5 银两并前往";
            explanation="只前往这个仍私有的非主居所。已在目标时不扣费。落点当前安全后才托管 5 两；仅限一次原生尝试。若结果不明保留原单，不重复传送或自动退款。可用 /ecore home-order 核对。";
            break;
        case Action::Inspect:return false;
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
                if (mutation.action==Action::Ride) {
                    // Host reports against the re-resolved live session.
                    // The form's Player& might stop being valid upon a move.
                    try {if (!run(sender,mutation)) expired(sender);} catch (...) {}
                    return;
                }
                const auto result=run(sender,mutation);
                if (!result) {expired(sender); return;}
                if (result->status==EC_OK) sender.sendMessage(mutation.action==Action::Share
                    ?"该居所的精确坐标已公开。可在此处随时撤下。":"居所标记已更新。");
                else if (result->status==EC_CONFLICT)
                    sender.sendMessage("居所状态已变更，或主居所在另一存档。没有应用这次变更。");
                else if (mutation.action==Action::Share)
                    sender.sendMessage("未确认公开。标记须完整落在你自己的同一块宅地内，且平台当前已加载并安全。");
                else {expired(sender); return;}
                if (!open(sender,run)) expired(sender);
            } catch (...) {expired(sender);}
        });
        return true;
    } catch (...) {return false;}
}
} // namespace eternal::adapter::home_panel
