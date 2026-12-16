#pragma once

#include "Fenghua.hpp"
#include "ll/api/form/SimpleForm.h"
#include <atomic>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>

namespace eternal::adapter::fenghua_panel {
namespace catalog=eternal::presentation::fenghua;
struct Request {std::uint32_t action{},style{},tier{};};
struct Reply {EcStatus status;EcFenghuaOriginal proof;};
using Invoke=std::function<std::optional<Reply>(Player&,Request)>;

inline void unavailable(Player& player) noexcept {
    try{player.sendMessage("风华阁仅对当前已确认隔离资源包的本人会话开放；未确认本次操作。");}
    catch(...){}
}
inline bool open(Player&,Invoke) noexcept;
inline bool result(Player& p,Invoke invoke,std::string details) noexcept {
    try {
        ll::form::SimpleForm form("风华阁",std::move(details));
        form.appendButton("返回风华阁");
        form.sendTo(p,[invoke=std::move(invoke)](Player& sender,int i,ll::form::FormCancelReason cancelled){
            if(!cancelled&&i==0&&!open(sender,invoke))unavailable(sender);
        });
        return true;
    }catch(...){return false;}
}
inline bool confirm(Player& p,Invoke invoke,Request request,std::string label,std::string prompt) noexcept {
    try {
        ll::form::SimpleForm form("风华阁 · "+label,std::move(prompt));
        form.appendButton("确认"+label);form.appendButton("取消");
        auto once=std::make_shared<std::atomic_bool>(false);
        form.sendTo(p,[invoke=std::move(invoke),request,once](Player& sender,int i,ll::form::FormCancelReason cancelled){
            try {
                if(cancelled||i<0||i>1||once->exchange(true))return;
                if(i==1){if(!open(sender,invoke))unavailable(sender);return;}
                const auto r=invoke(sender,request);
                if(!r){unavailable(sender);return;}
                std::string details;
                if(r->status==EC_OK) {
                    if(request.action==EC_FENGHUA_BUY)details=r->proof.flags==EC_FENGHUA_POSTED?
                        "该风华阶已永久购得；没有自动佩戴。":"已核对原购买单，没有重复扣银两。";
                    else if(request.action==EC_FENGHUA_OFF)details="已关闭个人风华；原购买资格不变。";
                    else details="已佩戴该风华，替换先前选择；没有再次扣费。";
                } else if(r->status==EC_INSUFFICIENT_COIN) details="银两不足，未扣费。";
                else if(r->status==EC_CONFLICT)details="该风华的先前阶位或原单未能核验，未确认这次操作。";
                else details="结果未确认。先返回查看原购买单，不要连续购买。";
                if(!result(sender,invoke,std::move(details)))unavailable(sender);
            }catch(...){unavailable(sender);}
        });
        return true;
    }catch(...){return false;}
}
inline bool shopStyle(Player& p,Invoke invoke,std::uint32_t style) noexcept {
    try {
        const auto* type=catalog::style(style);
        const auto scope=invoke(p,{EC_FENGHUA_ACTIVE});
        if(!type||!scope||scope->status!=EC_OK)return false;
        ll::form::SimpleForm form(std::string(type->name),"按同类风华逐阶购买；已拥有的阶位可免费佩戴。");
        for(std::uint32_t tier=1;tier<=catalog::priceMinor.size();++tier)
            form.appendButton("第 "+std::to_string(tier)+" 阶 · "+std::to_string(catalog::fee(tier)/100)+" 两");
        form.appendButton("返回风华阁");
        auto once=std::make_shared<std::atomic_bool>(false);
        form.sendTo(p,[invoke=std::move(invoke),style,once](Player& sender,int i,ll::form::FormCancelReason cancelled){
            try {
                if(cancelled||i<0||static_cast<std::size_t>(i)>catalog::priceMinor.size()||once->exchange(true))return;
                if(static_cast<std::size_t>(i)==catalog::priceMinor.size()){
                    if(!open(sender,invoke))unavailable(sender);return;
                }
                const auto tier=static_cast<std::uint32_t>(i+1);
                const auto r=invoke(sender,{EC_FENGHUA_READ,style,tier});
                if(!r){unavailable(sender);return;}
                if(r->status==EC_OK) {
                    if(!confirm(sender,invoke,{EC_FENGHUA_EQUIP,style,tier},"佩戴",
                        "该阶原单已核验。佩戴只替换当前个人风华，不扣费。"))unavailable(sender);
                    return;
                }
                if(r->status!=EC_NOT_FOUND){unavailable(sender);return;}
                auto details="确认后从本人钱包扣除 "+std::to_string(catalog::fee(tier)/100)+
                    " 两，永久购买本阶，不自动佩戴。";
                if(tier>1)details+=" 必须已实际拥有同类的前序阶位。";
                if(!confirm(sender,invoke,{EC_FENGHUA_BUY,style,tier},"购买",std::move(details)))unavailable(sender);
            }catch(...){unavailable(sender);}
        });
        return true;
    }catch(...){return false;}
}
inline bool open(Player& p,Invoke invoke) noexcept {
    try {
        const auto r=invoke(p,{EC_FENGHUA_ACTIVE});
        if(!r||r->status!=EC_OK)return false;
        std::string content="风华只有视觉效果，不增加属性。节拍不足或画面条件不满足时停止发送。";
        if(const auto* style=catalog::style(r->proof.style))
            content="当前装备："+std::string(style->name)+" 第 "+std::to_string(r->proof.tier)+" 阶。\n"+content;
        else content="个人风华已关闭。\n"+content;
        ll::form::SimpleForm form("风华阁",std::move(content));
        for(const auto& style:catalog::styles)form.appendButton(std::string(style.name));
        form.appendButton("关闭个人风华");
        auto once=std::make_shared<std::atomic_bool>(false);
        form.sendTo(p,[invoke=std::move(invoke),once](Player& sender,int i,ll::form::FormCancelReason cancelled){
            try {
                if(cancelled||i<0||static_cast<std::size_t>(i)>catalog::styles.size()||once->exchange(true))return;
                if(static_cast<std::size_t>(i)==catalog::styles.size()){
                    const auto r=invoke(sender,{EC_FENGHUA_ACTIVE});
                    if(!r||r->status!=EC_OK||!confirm(sender,invoke,{EC_FENGHUA_OFF},"关闭",
                        "关闭当前个人风华，同一账号已购买的阶位不会消失。"))unavailable(sender);
                    return;
                }
                if(!shopStyle(sender,invoke,catalog::styles[static_cast<std::size_t>(i)].id))unavailable(sender);
            }catch(...){unavailable(sender);}
        });
        return true;
    }catch(...){return false;}
}
} // namespace eternal::adapter::fenghua_panel
