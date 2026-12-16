#pragma once

#include "CommerceMarket.hpp"
#include "ll/api/form/CustomForm.h"
#include "ll/api/form/SimpleForm.h"
#include "mc/world/actor/player/Player.h"
#include <algorithm>
#include <atomic>
#include <charconv>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <variant>

namespace eternal::adapter::commerce_bank {
using Reply=commerce_market::Reply;
struct Payee { std::string id, label; };
using Invoke=std::function<std::optional<Reply>(Player&,std::string_view)>;
using Find=std::function<std::optional<Payee>(Player&,std::string_view)>;
inline const std::string* input(const ll::form::CustomFormResult& response,const char* key) {
    if(!response)return nullptr;
    const auto row=response->find(key);
    return row==response->end()?nullptr:std::get_if<std::string>(&row->second);
}
inline std::optional<std::int64_t> natural(std::string_view value) {
    if(value.empty()||value.size()>19||!std::all_of(value.begin(),value.end(),
        [](char c){return c>='0'&&c<='9';}))return {};
    std::int64_t number{};
    const auto result=std::from_chars(value.data(),value.data()+value.size(),number);
    if(result.ec!=std::errc{}||result.ptr!=value.data()+value.size()||number<0)return {};
    return number;
}
inline std::optional<std::int64_t> liang(std::string_view value) {
    const auto dot=value.find('.');
    const auto whole=natural(value.substr(0,dot));
    if(!whole||*whole>std::numeric_limits<std::int64_t>::max()/100)return {};
    std::int64_t fraction{};
    if(dot!=std::string_view::npos){
        const auto part=value.substr(dot+1);
        const auto digits=natural(part);
        if(!digits||part.size()>2)return {};
        fraction=part.size()==1?*digits*10:*digits;
    }
    if(fraction>std::numeric_limits<std::int64_t>::max()-*whole*100)return {};
    const auto total=*whole*100+fraction;
    return total>0?std::optional<std::int64_t>(total):std::nullopt;
}
inline std::string display(std::int64_t minor) {
    return std::to_string(minor/100)+"."+(minor%100<10?"0":"")+std::to_string(minor%100)+" 两";
}
inline std::optional<std::int64_t> fee(const Reply& reply,std::int64_t amount) {
    const std::string prefix="bank-v1 "+std::to_string(amount)+" ";
    if(reply.status!=EC_OK||!reply.payload.starts_with(prefix))return {};
    const auto value=natural(std::string_view(reply.payload).substr(prefix.size()));
    return value&&*value<amount?value:std::nullopt;
}
inline void notify(Player& player,const std::optional<Reply>& reply,std::string_view fallback) {
    if(reply&&!reply->payload.empty())player.sendMessage(reply->payload);
    else player.sendMessage(fallback);
}
inline void transfer(Player& player,Invoke invoke,Find find) {
    ll::form::CustomForm form("钱庄 · 玩家转账");
    form.appendInput("recipient","收款人的完整在线昵称");
    form.appendInput("amount","金额（银两，最多两位小数）","如 25.50");
    auto entry=std::make_shared<std::atomic_bool>(false);
    form.sendTo(player,[invoke=std::move(invoke),find=std::move(find),entry]
        (Player& sender,ll::form::CustomFormResult const& response,ll::form::FormCancelReason cancelled) {
        if(cancelled||entry->exchange(true))return;
        const auto* recipient=input(response,"recipient");const auto* raw=input(response,"amount");
        const auto total=raw?liang(*raw):std::nullopt;
        if(!recipient||recipient->empty()||recipient->size()>128||!total){
            sender.sendMessage("钱庄未提交转账：请填写完整在线昵称与有效的正数金额。");return;
        }
        const auto payee=find(sender,*recipient);
        if(!payee){sender.sendMessage("钱庄未提交转账：该昵称不唯一或不在线。");return;}
        const auto estimate=invoke(sender,"invoke commerce transfer-quote ui "+std::to_string(*total));
        const auto cost=estimate?fee(*estimate,*total):std::nullopt;
        if(!cost){notify(sender,estimate,"报价不可用，未提交转账。");return;}
        ll::form::SimpleForm review("核对转账","收款人："+payee->label+
            "\n总扣："+display(*total)+"\n手续费："+display(*cost)+
            "\n到账："+display(*total-*cost)+"\n确认前不会扣款；收款人或手续费改变则拒绝此单。");
        review.appendButton("确认转账");review.appendButton("取消");
        auto used=std::make_shared<std::atomic_bool>(false);
        review.sendTo(sender,[invoke,find,recipient=*recipient,chosen=*payee,total=*total,cost=*cost,used]
            (Player& payer,int selected,ll::form::FormCancelReason reason) {
            if(reason||selected!=0||used->exchange(true))return;
            const auto current=find(payer,recipient);
            if(!current||current->id!=chosen.id){
                payer.sendMessage("收款人已离线或变化，未提交转账。");return;
            }
            const auto sent=invoke(payer,"invoke commerce transfer confirm "+chosen.id+" "+
                std::to_string(total)+" "+std::to_string(cost));
            notify(payer,sent,"原转账状态无法核实，请勿重付，先查看本人钱庄账簿。");
        });
    });
}
inline bool giftId(std::string_view id) {
    return id.size()==32&&std::all_of(id.begin(),id.end(),
        [](char c){return (c>='0'&&c<='9')||(c>='a'&&c<='f');})&&id.find_first_not_of('0')!=id.npos;
}
inline void giftClaim(Player& player,Invoke invoke,bool recover) {
    ll::form::CustomForm form(recover?"核对伴礼原回执":"领取江湖伴礼");
    form.appendInput("id","请输入发送者分享的 32 位伴礼号");
    auto once=std::make_shared<std::atomic_bool>(false);
    form.sendTo(player,[invoke=std::move(invoke),recover,once]
        (Player& sender,ll::form::CustomFormResult const& response,ll::form::FormCancelReason cancel){
        if(cancel||once->exchange(true))return;
        const auto* id=input(response,"id");
        if(!id||!giftId(*id)){sender.sendMessage("伴礼号无效。");return;}
        const auto prefix=recover?"invoke commerce gift-claim recover ":"invoke commerce gift-claim ";
        notify(sender,invoke(sender,std::string(prefix)+*id),"伴礼回执暂不可核对。");
    });
}
inline void giftFund(Player& player,Invoke invoke) {
    ll::form::CustomForm form("发放江湖伴礼");
    form.appendInput("share","每份银两，至少 10 两");
    form.appendInput("slots","份数：3 至 20 份，总额不超过 3000 两");
    auto once=std::make_shared<std::atomic_bool>(false);
    form.sendTo(player,[invoke=std::move(invoke),once]
        (Player& sender,ll::form::CustomFormResult const& response,ll::form::FormCancelReason cancel){
        if(cancel||once->exchange(true))return;
        const auto* per=input(response,"share");const auto* count=input(response,"slots");
        const auto share=per?liang(*per):std::nullopt,slots=count?natural(*count):std::nullopt;
        if(!share||!slots||*slots<3||*slots>20||*share<1000||*share>300000 / *slots){
            sender.sendMessage("伴礼金额或份数无效。未扣银两。");return;
        }
        const auto principal=*share * *slots,fee=principal*2/100;
        ll::form::SimpleForm review("确认发放江湖伴礼","每份："+display(*share)+"，份数 "+
            std::to_string(*slots)+"\n本金："+display(principal)+"\n规费："+display(fee)+
            "\n总扣："+display(principal+fee)+"\n未领本金按原规则到期退回。");
        review.appendButton("确认发放");review.appendButton("取消");
        auto used=std::make_shared<std::atomic_bool>(false);
        review.sendTo(sender,[invoke,share=*share,slots=*slots,used]
            (Player& payer,int selected,ll::form::FormCancelReason reason){
            if(reason||selected!=0||used->exchange(true))return;
            const auto sent=invoke(payer,"invoke commerce gift "+std::to_string(share)+" "+std::to_string(slots));
            constexpr std::string_view ok="Commerce gift accepted ";
            if(sent&&sent->status==EC_OK&&sent->payload.starts_with(ok)&&
               giftId(std::string_view(sent->payload).substr(ok.size()))){
                payer.sendMessage("伴礼已发放。可私下分享伴礼号："+sent->payload.substr(ok.size()));return;
            }
            if(sent&&(sent->status==EC_INVALID_ARGUMENT||sent->status==EC_DENIED||
               sent->status==EC_UNSUPPORTED||sent->status==EC_BUDGET_EXCEEDED)){
                payer.sendMessage("伴礼未获批准。");return;
            }
            notify(payer,sent,"原伴礼状态无法核实，请勿重复发放，先查看本人钱庄账簿。");
        });
    });
}
inline void gifts(Player& player,Invoke invoke) {
    const auto check=invoke(player,"invoke commerce balance");
    if(!check||check->status!=EC_OK)return;
    ll::form::SimpleForm form("江湖伴礼","伴礼领取以原单为准。已领的原单可另行核对。");
    form.appendButton("发放江湖伴礼");form.appendButton("领取江湖伴礼");form.appendButton("核对本人原回执");
    auto once=std::make_shared<std::atomic_bool>(false);
    form.sendTo(player,[invoke=std::move(invoke),once](Player& sender,int choice,ll::form::FormCancelReason reason){
        if(reason||choice<0||choice>2||once->exchange(true))return;
        if(choice==0)giftFund(sender,invoke);
        else giftClaim(sender,invoke,choice==2);
    });
}
inline bool open(Player& player,Invoke invoke,Find find) {
    if(!invoke||!find)return false;
    const auto balance=invoke(player,"invoke commerce balance");
    if(!balance||balance->status!=EC_OK)return false;
    ll::form::SimpleForm form("江湖钱庄","银钱往来，童叟无欺。\n"+balance->payload);
    form.appendButton("我的银两");form.appendButton("玩家转账");form.appendButton("江湖伴礼");
    form.appendButton("富甲榜");form.appendButton("钱庄账簿");
    auto entry=std::make_shared<std::atomic_bool>(false);
    form.sendTo(player,[invoke=std::move(invoke),find=std::move(find),entry]
        (Player& sender,int selected,ll::form::FormCancelReason reason) {
        if(reason||selected<0||selected>4||entry->exchange(true))return;
        if(selected==1){transfer(sender,invoke,find);return;}
        if(selected==2){gifts(sender,invoke);return;}
        const std::string_view cmd=selected==0?"invoke commerce balance":
            selected==3?"invoke commerce rich-list":"invoke commerce ledger";
        const auto reply=invoke(sender,cmd);
        if(!reply||reply->status!=EC_OK){notify(sender,reply,"钱庄暂不可用。");return;}
        ll::form::SimpleForm page(selected==0?"我的银两":selected==3?"富甲榜":"钱庄账簿",reply->payload);
        page.appendButton("关闭");
        page.sendTo(sender,[](Player&,int,ll::form::FormCancelReason){});
    });
    return true;
}
}
