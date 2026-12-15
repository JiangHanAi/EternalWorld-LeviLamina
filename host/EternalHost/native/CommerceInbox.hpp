#pragma once

#include "ll/api/form/SimpleForm.h"
#include "mc/world/actor/player/Player.h"
#include <nlohmann/json.hpp>
#include <array>
#include <atomic>
#include <cstdint>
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
        if(state=="available")return "待领取";
        if(state=="received")return "已领取并复核";
        if(state=="delivery-review")return "交割待核验，勿重复取件";
        if(section==Section::Parcels)return {};
        if(state=="quoted")return "未付款";
        if(state=="expired")return "报价已过期";
        if(state=="quote-unavailable")return "审批已失效，请重新报价";
    }
    if(state=="payment-review")return "款项待核对";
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

inline bool open(Player& player,Read read,Page requested={}) noexcept {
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
            content+="#"+std::to_string(*id)+" "+std::string(*item);
            if(*qty)content+=" × "+std::to_string(*qty)+" ｜ "+silver(*amount);
            content+="\n"+std::string(status);
            if(*parcel)content+=" · 取件 #"+std::to_string(*parcel);
            content+="\n\n";
        }
        if(*next&&(rows->size()!=pageSize||*next!=previous))return false;
        if(content.empty())content="本页暂无记录。\n\n";
        content+="只读视图，不扣款、不发货。待领取请使用 /ecore custody claim <编号>。";
        ll::form::SimpleForm form(titles[index],content);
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
            buttons.push_back(std::move(requested));
            form.appendButton("刷新");
        }
        form.appendButton("关闭");
        auto claimed=std::make_shared<std::atomic_bool>(false);
        form.sendTo(player,[read=std::move(read),buttons=std::move(buttons),claimed](
                Player& sender,int selected,ll::form::FormCancelReason cancelled) {
            if(claimed->exchange(true)||cancelled||selected<0||
               static_cast<std::size_t>(selected)>=buttons.size())return;
            if(!open(sender,read,buttons[static_cast<std::size_t>(selected)]))unavailable(sender);
        });
        return true;
    } catch(...) { return false; }
}
} // namespace eternal::adapter::commerce_inbox
