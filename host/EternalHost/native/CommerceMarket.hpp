#pragma once

#include "CommerceInbox.hpp"
#include <algorithm>

namespace eternal::adapter::commerce_market {
using Json=commerce_inbox::Json;
using commerce_inbox::count;
using commerce_inbox::string;
using commerce_inbox::silver;
using Clock=std::chrono::steady_clock;
inline constexpr std::int64_t orderLimit=1'000'000;

struct Reply {
    EcStatus status{EC_NOT_READY};
    std::string body;
};
using Invoke=std::function<std::optional<Reply>(Player&,std::string_view)>;
struct Offer {
    std::string item,label;
    std::int64_t unit{};
};
struct Quote {
    std::string item;
    std::int64_t id{},quantity{},total{},remainingMs{};
};

inline bool itemId(std::string_view text) {
    return text.starts_with("minecraft:")&&text.size()>10&&text.size()<=74&&
           text.substr(10).find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_")==text.npos;
}
inline bool safeLabel(std::string_view text) {
    return !text.empty()&&text.size()<=72&&text.find("§")==text.npos&&
           std::none_of(text.begin(),text.end(),[](unsigned char c){return c<32||c==127;});
}
inline std::optional<std::vector<Offer>> catalog(std::string_view body) {
    if(body.empty()||body.size()>4096)return {};
    const auto json=Json::parse(body,nullptr,false);
    if(!json.is_object()||json.size()!=3||count(json,"v")!=1||
       string(json,"view")!=std::string_view("market-catalog"))return {};
    const auto rows=json.find("rows");
    if(rows==json.end()||!rows->is_array()||rows->size()>16)return {};
    std::vector<Offer> offers;
    for(const auto& row:*rows){
        if(!row.is_object()||row.size()!=3)return {};
        const auto item=string(row,"item"),label=string(row,"label");
        const auto price=count(row,"unitMinor");
        if(!item||!itemId(*item)||!label||!safeLabel(*label)||!price||!*price||*price>orderLimit||
           std::any_of(offers.begin(),offers.end(),[&](const auto& offer){return offer.item==*item;}))return {};
        offers.push_back({std::string(*item),std::string(*label),*price});
    }
    return offers;
}
inline std::optional<Quote> quote(std::string_view body,const Offer& offer,std::int64_t quantity) {
    if(body.empty()||body.size()>1024||quantity<1||quantity>64||offer.unit<1||
       offer.unit>orderLimit/quantity)return {};
    const auto json=Json::parse(body,nullptr,false);
    if(!json.is_object()||json.size()!=7||count(json,"v")!=1||
       string(json,"view")!=std::string_view("market-quote")||string(json,"item")!=std::string_view(offer.item)||
       count(json,"quantity")!=quantity||count(json,"totalMinor")!=offer.unit*quantity)return {};
    const auto id=count(json,"id"),remaining=count(json,"remainingMs");
    if(!id||!*id||!remaining||!*remaining||*remaining>60000)return {};
    return Quote{offer.item,*id,quantity,offer.unit*quantity,*remaining};
}
inline void unavailable(Player& player) {
    player.sendMessage("江湖集市暂不可用，或报价已变化。请重新打开 /ecore market。");
}
inline void outcome(Player& player,const Quote& frozen,std::optional<Reply> reply) {
    const auto id=std::to_string(frozen.id);
    if(reply&&reply->status==EC_OK){
        player.sendMessage("购买 #"+id+" 已记账。请到 /ecore commerce 查看原取件单；背包不会直接发货。");
    }else{
        const char* notice=reply&&reply->status==EC_EXPIRED?"报价或会话已过期。":
                           reply&&reply->status==EC_INSUFFICIENT_COIN?"本次确认返回余额不足。":"暂未确认购买结果。";
        // A transport result (even a known failure) is not itself evidence
        // that the original order has no debit from another earlier session.
        player.sendMessage(std::string(notice)+"请到 /ecore commerce 查看，或用 /ecore native invoke "
            "commerce market receipt "+id+" 核对原款；不要重新购买。");
    }
}
inline void confirm(Player& player,Invoke invoke,const Offer& offer,std::int64_t quantity) noexcept {
    try {
        if(!invoke||player.isSimulated())return;
        const auto before=Clock::now();
        const auto result=invoke(player,"invoke commerce market ui quote "+offer.item+" "+std::to_string(quantity));
        const auto frozen=result&&result->status==EC_OK?quote(result->body,offer,quantity):std::nullopt;
        if(!frozen){unavailable(player);return;}
        const auto expiry=before+std::chrono::milliseconds(frozen->remainingMs);
        if(Clock::now()>=expiry){unavailable(player);return;}
        ll::form::SimpleForm form("确认江湖集市购买",
            offer.label+" × "+std::to_string(frozen->quantity)+"\n总计 "+silver(frozen->total)+
            "\n报价单 #"+std::to_string(frozen->id)+"，剩余约 "+
            std::to_string((frozen->remainingMs+999)/1000)+" 秒。"
            "\n仅确认后才从本人账户扣款，交割另走取件箱。");
        form.appendButton("确认支付 "+silver(frozen->total));
        form.appendButton("取消，不扣款");
        auto used=std::make_shared<std::atomic_bool>(false);
        form.sendTo(player,[invoke=std::move(invoke),frozen=*frozen,expiry,used](
                        Player& sender,int selection,ll::form::FormCancelReason cancelled){
            if(used->exchange(true)||cancelled||selection!=0||sender.isSimulated())return;
            try{
                if(Clock::now()>=expiry){unavailable(sender);return;}
                // Never create a fresh quote here. Native Core authorizes the
                // exact 4 fields and Commerce commits the original order once.
                const auto command="invoke commerce market-buy "+std::to_string(frozen.id)+" "+
                    frozen.item+" "+std::to_string(frozen.quantity)+" "+std::to_string(frozen.total);
                outcome(sender,frozen,invoke(sender,command));
            }catch(...) {
                try{outcome(sender,frozen,{});}catch(...){}
            }
        });
    } catch(...) { try{unavailable(player);}catch(...){} }
}
inline void chooseQuantity(Player& player,Invoke invoke,const Offer& offer) noexcept {
    try {
        if(!invoke||player.isSimulated())return;
        ll::form::SimpleForm form(offer.label,"单价 "+silver(offer.unit)+"；选择数量不扣款。");
        std::vector<std::int64_t> choices;
        for(const auto n:std::array{1,8,16,32,64}){
            if(offer.unit>orderLimit/n)continue;
            choices.push_back(n);
            form.appendButton(std::to_string(n)+" 件 · "+silver(offer.unit*n));
        }
        form.appendButton("取消，不扣款");
        auto used=std::make_shared<std::atomic_bool>(false);
        form.sendTo(player,[invoke=std::move(invoke),offer,choices=std::move(choices),used](
                        Player& sender,int selection,ll::form::FormCancelReason cancelled){
            if(used->exchange(true)||cancelled||selection<0||sender.isSimulated()||
               static_cast<std::size_t>(selection)>=choices.size())return;
            confirm(sender,invoke,offer,choices[static_cast<std::size_t>(selection)]);
        });
    } catch(...) { try{unavailable(player);}catch(...){} }
}
inline bool open(Player& player,Invoke invoke) noexcept {
    try {
        if(!invoke||player.isSimulated())return false;
        const auto loaded=invoke(player,"invoke commerce market ui catalog");
        auto offers=loaded&&loaded->status==EC_OK?catalog(loaded->body):std::nullopt;
        if(!offers)return false;
        ll::form::SimpleForm form("江湖集市 · 隔离验证",offers->empty()?
            "当前没有已审核的售价，不提供购买。":"仅显示已审核货品。选择商品或数量不会扣款。");
        for(const auto& offer:*offers)
            form.appendButton(offer.label+" · "+silver(offer.unit)+"/件");
        form.appendButton("关闭");
        auto used=std::make_shared<std::atomic_bool>(false);
        form.sendTo(player,[invoke=std::move(invoke),offers=std::move(*offers),used](
                        Player& sender,int selection,ll::form::FormCancelReason cancelled){
            if(used->exchange(true)||cancelled||selection<0||sender.isSimulated()||
               static_cast<std::size_t>(selection)>=offers.size())return;
            chooseQuantity(sender,invoke,offers[static_cast<std::size_t>(selection)]);
        });
        return true;
    } catch(...) { return false; }
}
} // namespace eternal::adapter::commerce_market
