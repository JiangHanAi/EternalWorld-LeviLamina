#pragma once

#include "CommerceMarket.hpp"

namespace eternal::adapter::commerce_consignments {
using commerce_market::Invoke;
using commerce_market::Reply;
using commerce_inbox::Json;
using commerce_inbox::count;
using commerce_inbox::string;
using commerce_inbox::silver;

struct Offer {
    std::int64_t id{},quantity{},gross{};
    std::string item,terms;
};
inline std::optional<std::vector<Offer>> catalog(std::string_view body) {
    if(body.empty()||body.size()>8192)return {};
    const auto json=Json::parse(body,nullptr,false);
    if(!json.is_object()||json.size()!=3||count(json,"v")!=1||
       string(json,"view")!=std::string_view("consignment-catalog"))return {};
    const auto rows=json.find("rows");
    if(rows==json.end()||!rows->is_array()||rows->size()>12)return {};
    std::vector<Offer> offers;
    std::int64_t prior=0;
    for(const auto& row:*rows){
        if(!row.is_object()||row.size()!=5)return {};
        const auto id=count(row,"id"),qty=count(row,"quantity"),gross=count(row,"grossMinor");
        const auto item=string(row,"item"),terms=string(row,"terms");
        if(!id||!*id||(prior&&prior<=*id)||!qty||!*qty||*qty>64||!gross||!*gross||
           !item||item->empty()||item->size()>96||
           item->find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_:./-")!=item->npos||
           !terms||terms->size()!=64||terms->find_first_not_of("0123456789abcdef")!=terms->npos)return {};
        offers.push_back({*id,*qty,*gross,std::string(*item),std::string(*terms)});
        prior=*id;
    }
    return offers;
}

inline void result(Player& player,const Offer& chosen,std::optional<Reply> reply) {
    const auto id=std::to_string(chosen.id);
    if(reply&&reply->status==EC_OK) {
        player.sendMessage("寄售 #"+id+" 已记账。请到 /ecore commerce 查看原包裹；不会直接发到背包。");
    } else {
        player.sendMessage("未确认寄售 #"+id+" 的最终结果。请先到 /ecore commerce 查看；"
            "若原单待核对，使用 /ecore native invoke commerce buy recover "+id+"，不要重复付款。");
    }
}
inline void confirm(Player& player,const Invoke& invoke,const Offer& chosen) noexcept {
    try {
        if(!invoke||player.isSimulated())return;
        ll::form::SimpleForm form("确认购买寄售",
            "寄售 #"+std::to_string(chosen.id)+"\n"+chosen.item+" × "+std::to_string(chosen.quantity)+
            "（整叠）\n总价 "+silver(chosen.gross)+"\n此页不展示附魔、耐久等物品细节。\n确认后核对原托管。"
            "只在这张原单扣款，另在取件箱领取。");
        form.appendButton("确认支付 "+silver(chosen.gross));
        form.appendButton("取消，不扣款");
        auto used=std::make_shared<std::atomic_bool>(false);
        form.sendTo(player,[invoke,chosen,used](Player& sender,int selection,ll::form::FormCancelReason cancelled){
            if(used->exchange(true)||cancelled||selection!=0||sender.isSimulated())return;
            try{
                // The form carries immutable terms from the authenticated
                // Commerce response, never payment values from client input.
                const auto command="invoke commerce buy confirm "+std::to_string(chosen.id)+" "+
                    chosen.item+" "+std::to_string(chosen.quantity)+" "+std::to_string(chosen.gross)+" "+chosen.terms;
                result(sender,chosen,invoke(sender,command));
            }catch(...){try{result(sender,chosen,{});}catch(...){}}
        });
    }catch(...){}
}
inline bool open(Player& player,Invoke invoke) noexcept {
    try {
        if(!invoke||player.isSimulated())return false;
        const auto loaded=invoke(player,"invoke commerce stalls ui catalog");
        auto offers=loaded&&loaded->status==EC_OK?catalog(loaded->body):std::nullopt;
        if(!offers)return false;
        ll::form::SimpleForm form("大侠商铺 · 隔离验证",offers->empty()?
            "暂无其他玩家已复核且可买的托管物品。":"显示原物品 ID 和整叠数量，不展示附魔或耐久。浏览和取消均不扣款。");
        for(const auto& offer:*offers)
            form.appendButton("#"+std::to_string(offer.id)+" "+offer.item+" × "+std::to_string(offer.quantity)+
                              " · "+silver(offer.gross));
        form.appendButton("关闭");
        auto used=std::make_shared<std::atomic_bool>(false);
        form.sendTo(player,[invoke=std::move(invoke),offers=std::move(*offers),used](
                Player& sender,int selection,ll::form::FormCancelReason cancelled){
            if(used->exchange(true)||cancelled||selection<0||sender.isSimulated()||
               static_cast<std::size_t>(selection)>=offers.size())return;
            confirm(sender,invoke,offers[static_cast<std::size_t>(selection)]);
        });
        return true;
    }catch(...){return false;}
}
} // namespace eternal::adapter::commerce_consignments
