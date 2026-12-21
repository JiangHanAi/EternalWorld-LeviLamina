#pragma once

#include "EternalSDK/Core/core_abi.h"
#include "ll/api/form/SimpleForm.h"
#include "mc/world/actor/player/Player.h"
#include <nlohmann/json.hpp>
#include <array>
#include <atomic>
#include <cstdint>
#include <chrono>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace eternal::adapter::commerce_inbox {
enum class Section : std::size_t { Parcels, Orders, Acquisitions };
inline constexpr std::array<std::string_view,3> names{"parcels","orders","acquisitions"};
inline constexpr std::array<const char*,3> titles{"我的取件箱","我的购买单","我的收购单"};
inline constexpr std::size_t pageSize=6, historyLimit=16;
using Read=std::function<std::optional<std::string>(Player&,Section,std::int64_t)>;
struct PickupTarget {
    std::int64_t id{},attempt{};
    std::string item;
    bool operator==(const PickupTarget&) const = default;
};
struct PickupOutcome {
    EcStatus status; bool full{};
    PickupOutcome(EcStatus code,bool noFreeSlot=false):status(code),full(noFreeSlot){}
};
struct PickupActions {
    std::function<std::optional<std::string>(Player&,std::int64_t)> inspect;
    std::function<PickupOutcome(Player&,const PickupTarget&)> submit;
    // Pure lookup: the UI can only submit the server-selected original order id.
    // Kept independent of pickup so readers can reconcile without inventory access.
    std::function<std::optional<std::string>(Player&,std::int64_t)> inspectOrder;
    explicit operator bool() const {return inspect&&submit;}
};
using Json=nlohmann::json;
struct Page {
    Section section{Section::Parcels};
    std::int64_t before{};
    std::vector<std::int64_t> history;
};

inline std::string nativeReadCommand(Section section,std::int64_t cursor) {
    const auto i=static_cast<std::size_t>(section);
    if(i>=names.size()||cursor<0)return {};
    return "invoke commerce parcels ui "+std::string(names[i])+" "+std::to_string(cursor);
}
inline std::optional<std::int64_t> count(const Json& object,const char* key) {
    const auto part=object.find(key);
    if(part==object.end()||!part->is_number_integer())return {};
    if(part->is_number_unsigned()&&part->get<std::uint64_t>()>
        static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()))return {};
    const auto n=part->get<std::int64_t>();
    if(n<0)return {};
    return n;
}
inline std::optional<std::string_view> string(const Json& object,const char* key) {
    const auto part=object.find(key);
    if(part==object.end()||!part->is_string())return {};
    return part->get_ref<const std::string&>();
}
inline std::string_view label(Section section,std::string_view state) {
    if(section==Section::Parcels||section==Section::Orders) {
        if(state=="available")return "可取件 · 领到背包后仍须存档核验";
        if(state=="inventory-review")return "暂停取件 · 先核对本人先前的背包操作";
        if(state=="received")return "已领取并复核";
        if(state=="delivery-review")return "交割待核验，勿重复取件";
        if(section==Section::Parcels)return {};
        if(state=="quoted")return "报价待确认 · 尚未付款";
        if(state=="paid-awaiting-parcel")return "已确认扣款 · 原包裹尚未生成，勿再买";
        if(state=="rejected-review")return "原扣款已拒绝 · 待核对关闭，不必再付";
        if(state=="expired")return "报价已过期";
        if(state=="quote-unavailable")return "审批已失效，请重新报价";
        if(state=="rejected-closed")return "扣款被拒 · 原单已关闭";
    }
    if(state=="payment-review")return "款项待核对 · 目前不能判断是否已到账";
    if(section==Section::Acquisitions) {
        if(state=="collection-open")return "待收货或审批";
        if(state=="paid")return "收购已付款";
        if(state=="cancelled")return "已取消";
    }
    return {};
}
inline std::string silver(std::int64_t minor) {
    const auto fraction=minor%100;
    return std::to_string(minor/100)+"."+(fraction<10?"0":"")+std::to_string(fraction)+" 两";
}
inline void unavailable(Player& player) noexcept {
    try { player.sendMessage("个人商贸记录暂不可查看：请重新打开 /ecore commerce。"); }
    catch (...) {}
}

inline std::string nativePickupRead(std::int64_t id) {
    if(id<=0)return {};
    return "invoke commerce parcels ui pickup "+std::to_string(id);
}
inline std::optional<PickupTarget> pickupTarget(std::string_view bytes,std::int64_t id) {
    if(bytes.empty()||bytes.size()>1024)return {};
    const auto json=Json::parse(bytes,nullptr,false);
    if(!json.is_object()||json.size()!=5||count(json,"v")!=1||
       string(json,"view")!=std::string_view("pickup")||count(json,"id")!=id)return {};
    const auto attempt=count(json,"attempt");
    const auto item=string(json,"item");
    if(!attempt||!item||item->empty()||*item=="unknown"||item->size()>96||
       item->find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_:./-")!=item->npos)return {};
    return PickupTarget{id,*attempt,std::string(*item)};
}
inline void pickupResult(Player& player,PickupOutcome result) {
    if(result.full){
        player.sendMessage("你的物品栏没有空槽，本次未提交取件。腾出一个空槽，再从原包裹领取。");
        return;
    }
    switch(result.status) {
    case EC_OK: player.sendMessage("这件包裹已完成复核，没有重复发放。");break;
    case EC_PENDING: player.sendMessage("包裹交割待存档复核。未确认到账，请勿重领。");break;
    case EC_NOT_READY: player.sendMessage("本次未能开始取件。先确认有空槽、且服主已启用背包验证；该提示不证明背包已满。");break;
    case EC_EXPIRED: case EC_REVOKED: case EC_CONFLICT: case EC_NOT_FOUND:
        player.sendMessage("会话、包裹状态或领取尝试已变，请重新打开取件箱确认。");break;
    default: player.sendMessage("未确认领取结果。请先查取件箱，不要重复提交。");break;
    }
}
inline void confirmPickup(Player& player,const PickupActions& pickup,std::int64_t id) noexcept {
    try {
        if(!pickup||player.isSimulated())return;
        const auto bytes=pickup.inspect(player,id);
        const auto target=bytes?pickupTarget(*bytes,id):std::nullopt;
        if(!target){pickupResult(player,EC_CONFLICT);return;}
        ll::form::SimpleForm form("确认领取包裹",
            "包裹 #"+std::to_string(target->id)+"："+target->item+
            "\n仅尝试放入你本人的背包，需有空位。交割结果仍须存档复核。");
        form.appendButton("是，确认领取");
        form.appendButton("否，取消");
        const auto expires=std::chrono::steady_clock::now()+std::chrono::seconds(20);
        auto accepted=std::make_shared<std::atomic_bool>(false);
        form.sendTo(player,[submit=pickup.submit,expected=*target,expires,accepted](
                         Player& sender,int selected,ll::form::FormCancelReason cancelled){
            if(accepted->exchange(true)||cancelled||selected!=0)return;
            try {
                if(std::chrono::steady_clock::now()>=expires){pickupResult(sender,EC_EXPIRED);return;}
                pickupResult(sender,submit(sender,expected));
            } catch(...) { unavailable(sender); }
        });
    } catch(...) { unavailable(player); }
}

inline bool open(Player& player,Read read,Page requested={},PickupActions pickup={}) noexcept {
    try {
        const auto index=static_cast<std::size_t>(requested.section);
        if(index>=names.size()||requested.before<0||player.isSimulated()||!read)return false;
        const auto bytes=read(player,requested.section,requested.before);
        if(!bytes||bytes->empty()||bytes->size()>8192)return false;
        const auto json=Json::parse(*bytes,nullptr,false);
        if(!json.is_object()||json.size()!=4||count(json,"v")!=1||string(json,"view")!=names[index])
            return false;
        const auto next=count(json,"next");
        const auto rows=json.find("rows");
        if(!next||rows==json.end()||!rows->is_array()||rows->size()>pageSize)return false;
        std::string content;
        std::vector<std::int64_t> eligible, orderIds;
        std::int64_t previous=requested.before;
        for(const auto& row:*rows) {
            if(!row.is_object()||row.size()!=6)return false;
            const auto id=count(row,"id"),qty=count(row,"quantity"),amount=count(row,"totalMinor"),
                       parcel=count(row,"parcelId");
            const auto item=string(row,"item"), state=string(row,"state");
            if(!id||!*id||(previous&&*id>=previous)||!qty||*qty>320||!amount||!parcel||
               !item||item->empty()||item->size()>96||
               item->find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_:./-")!=item->npos||
               !state)return false;
            const auto status=label(requested.section,*state);
            if(status.empty())return false;
            if(requested.section==Section::Parcels&&(*qty||*amount||*parcel))return false;
            if(requested.section!=Section::Parcels&&(!*qty||!*amount))return false;
            if(requested.section==Section::Acquisitions&&*parcel)return false;
            previous=*id;
            if(pickup.inspectOrder&&requested.section==Section::Orders)orderIds.push_back(*id);
            if(pickup&&requested.section==Section::Parcels&&*state=="available")eligible.push_back(*id);
            content+="#"+std::to_string(*id)+" "+std::string(*item);
            if(*qty)content+=" × "+std::to_string(*qty)+" ｜ "+silver(*amount);
            content+="\n"+std::string(status);
            if(*parcel)content+=" · 取件 #"+std::to_string(*parcel);
            content+="\n\n";
        }
        if(*next&&(rows->size()!=pageSize||*next!=previous))return false;
        if(content.empty())content="本页暂无记录。\n\n";
        content+=pickup?"浏览不产生交割；取件需单独确认，结果仍须复核。":
                        "此处仅查看；可用时请使用 /ecore custody claim <编号>。";
        ll::form::SimpleForm form(titles[index],content);
        for(const auto id:eligible)form.appendButton("领取包裹 #"+std::to_string(id));
        for(const auto id:orderIds)form.appendButton("核对购买单 #"+std::to_string(id)+"（只读）");
        std::vector<Page> buttons;
        for(std::size_t i=0;i<titles.size();++i) {
            if(i==index)continue;
            buttons.push_back({static_cast<Section>(i),0,{}});
            form.appendButton(titles[i]);
        }
        if(!requested.history.empty()) {
            Page prev=requested;
            prev.before=prev.history.back();prev.history.pop_back();
            buttons.push_back(std::move(prev));
            form.appendButton("上一页");
        }
        if(*next) {
            Page following=requested;
            if(following.history.size()>=historyLimit)
                following.history.erase(following.history.begin());
            following.history.push_back(following.before);
            following.before=*next;
            buttons.push_back(std::move(following));
            form.appendButton("下一页");
        }
        if(requested.before){
            buttons.push_back({requested.section,0,{}});
            form.appendButton("回到最新");
        } else {
            buttons.push_back(requested);
            form.appendButton("刷新");
        }
        form.appendButton("关闭");
        auto claimed=std::make_shared<std::atomic_bool>(false);
        form.sendTo(player,[read=std::move(read),buttons=std::move(buttons),
                            pickup=std::move(pickup),eligible=std::move(eligible),orderIds=std::move(orderIds),requested,claimed](
                Player& sender,int selected,ll::form::FormCancelReason cancelled) {
            if(claimed->exchange(true)||cancelled||selected<0)return;
            const auto chosen=static_cast<std::size_t>(selected);
            if(chosen<eligible.size()){
                confirmPickup(sender,pickup,eligible[chosen]);
                return;
            }
            const auto orderIndex=chosen-eligible.size();
            if(orderIndex<orderIds.size()){
                try {
                    const auto id=orderIds[orderIndex];
                    const auto evidence=pickup.inspectOrder(sender,id);
                    if(!evidence){unavailable(sender);return;}
                    ll::form::SimpleForm detail("本人购买单 #"+std::to_string(id),
                        *evidence+"\n\n此页只查原单，不重新扣款、建包裹或发货。");
                    detail.appendButton("返回我的购买单");
                    detail.appendButton("关闭");
                    const auto once=std::make_shared<std::atomic_bool>(false);
                    detail.sendTo(sender,[read,requested,pickup,once](Player& back,int select,ll::form::FormCancelReason why){
                        if(once->exchange(true)||why||select!=0)return;
                        if(!open(back,read,requested,pickup))unavailable(back);
                    });
                }catch(...){unavailable(sender);}
                return;
            }
            const auto navigation=orderIndex-orderIds.size();
            if(navigation<buttons.size()&&!open(sender,read,buttons[navigation],pickup))unavailable(sender);
        });
        return true;
    } catch(...) { return false; }
}
} // namespace eternal::adapter::commerce_inbox
