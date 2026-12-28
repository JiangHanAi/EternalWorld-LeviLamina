#pragma once
#include "ContactsPanel.hpp"
#include "HubNavigation.hpp"
#include "CheckinReceiptHistory.hpp"
#include "EternalSDK/Life/streak_material_policy.hpp"
#include <chrono>
#include <cstdio>
#include "EternalSDK/Core/phase2_abi.h"
#include "EternalSDK/Life/honorary_titles.hpp"
#include "EternalSDK/Life/paid_titles.hpp"
#include "ll/api/form/SimpleForm.h"
#include "mc/world/actor/player/Player.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace eternal::adapter::life_panel {
enum class Action { Status, Profile, ActiveTitle, TitleWardrobe, TitleEquip, PaidShop, PaidView, PaidBuy, PaidEquip, Lease, ConfirmWelcome, StarterView, ClaimStarter, HandbookState, HandbookChapter, AttachHandbook, RegisterCheckin, CheckinPanel, FinalizeCheckin, AdvanceCheckin, CheckinPlan, CheckinReceipts, AdvanceStarter, Makeup, MakeupState, MakeupPrepare, MakeupStart, MakeupContinue, MakeupClose, StreakState, StreakPrepare, StreakStart, StreakClose, Progress, Contacts };
struct Request {
    Action action;
    std::int64_t parameter{};
    contacts_panel::Request contacts{};
    std::string receipt; // Exact server-captured original receipt or single-session preflight ticket.
};
struct Reply {EcStatus result;std::string text;std::string ticket{};bool ready{};};
using Invoke=hub_navigation::Endpoint<std::optional<Reply>(Player&,Request)>;

inline bool leaseOnly(const Request& request) {
    if (request.parameter || !request.receipt.empty()) return false;
    return request.action==Action::Lease ||
           (request.action==Action::Contacts && request.contacts.action==contacts_panel::Action::Lease &&
            !request.contacts.number && request.contacts.code.empty() && request.contacts.target.empty());
}
inline bool exactReceipt(std::string_view receipt) {
    return receipt.size()==32 && receipt.find_first_not_of("0123456789abcdef")==receipt.npos &&
        receipt!="00000000000000000000000000000000";
}
inline std::string command(const Request& request) {
    if (request.action==Action::CheckinPlan)
        return !request.parameter&&exactReceipt(request.receipt)?"invoke life check-in-plan "+request.receipt:std::string{};
    if (!request.receipt.empty()) return {};
    if (request.action==Action::Contacts)
        return !request.parameter?contacts_panel::command(request.contacts):std::string{};
    if (request.action==Action::RegisterCheckin)
        return request.parameter>0 ? "invoke life check-in "+std::to_string(request.parameter):std::string{};
    if (request.action==Action::HandbookChapter)
        return request.parameter>=1&&request.parameter<=3 ?
            "invoke life starter-handbook "+std::to_string(request.parameter):std::string{};
    if (request.action==Action::Makeup)
        return request.parameter>=1&&request.parameter<=7 ?
            "invoke life makeup-window "+std::to_string(request.parameter):std::string{};
    if (request.action==Action::TitleEquip) {
        if (!life::honorary::validWire(request.parameter)) return {};
        const auto title=static_cast<life::honorary::Title>(request.parameter);
        return "invoke life titles equip "+std::string(life::honorary::key(title));
    }
    if (request.parameter) return {};
    switch (request.action) {
    case Action::Status:return "invoke life panel-status";
    case Action::Profile:return "invoke life profile";
    case Action::ActiveTitle:return "invoke life titles active";
    case Action::TitleWardrobe:return "invoke life titles wardrobe";
    case Action::ConfirmWelcome:return "invoke life welcome";
    case Action::StarterView:return "invoke life starter-status panel";
    case Action::ClaimStarter:return "invoke life starter-claim confirm";
    case Action::HandbookState:return "invoke life starter-handbook state";
    case Action::AttachHandbook:return "invoke life starter-handbook attach";
    case Action::CheckinPanel:return "invoke life check-in-panel";
    case Action::CheckinReceipts:return "invoke life check-in-receipts panel";
    case Action::Progress:return "invoke life progress";
    default:return {};
    }
}
inline void unavailable(Player& player) noexcept {
    try {player.sendMessage("江湖档案已失效或暂不可用。请重新输入 /ecore life。");}
    catch (...) {}
}
struct SelfStatus {
    std::int64_t day{};
    int checkin{};
    bool welcomed{},starterPending{};
};
inline std::optional<std::int64_t> signedNumber(const nlohmann::json& value) {
    if (!value.is_number_integer() || (value.is_number_unsigned() &&
        value.get<std::uint64_t>()>static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())))
        return {};
    return value.get<std::int64_t>();
}
inline std::optional<SelfStatus> status(Player& player,const Invoke& invoke) {
    if (!invoke || player.isSimulated()) return {};
    const auto reply=invoke(player,{Action::Status});
    if (!reply || reply->result!=EC_OK || reply->text.size()>512) return {};
    const auto object=nlohmann::json::parse(reply->text,nullptr,false);
    if (!object.is_object() || object.size()!=5 || !object.contains("v") || !object.contains("day") ||
        !object.contains("checkin") || !object.contains("welcomed") || !object.contains("starter_pending"))
        return {};
    const auto version=signedNumber(object.at("v"));
    const auto day=signedNumber(object.at("day"));
    const auto check=signedNumber(object.at("checkin"));
    if (!version || *version!=1 || !day || *day<=0 || !check || *check<0 || *check>2 ||
        !object.at("welcomed").is_boolean() || !object.at("starter_pending").is_boolean()) return {};
    return SelfStatus{*day,static_cast<int>(*check),object.at("welcomed").get<bool>(),
                     object.at("starter_pending").get<bool>()};
}
enum class CheckinDisplay { Unregistered=0, Pending=1, Settled=2 };
struct CheckinView {
    CheckinDisplay state{};
    std::int64_t day{},streak{};
    std::string receipt;
};
inline std::optional<CheckinView> checkinView(Player& player,const Invoke& invoke) {
    if (!invoke || player.isSimulated()) return {};
    const auto reply=invoke(player,{Action::CheckinPanel});
    if (!reply || reply->result!=EC_OK || reply->text.size()>512) return {};
    const auto json=nlohmann::json::parse(reply->text,nullptr,false);
    if (!json.is_object() || json.size()!=5 || !json.contains("v") || !json.contains("day") ||
        !json.contains("state") || !json.contains("streak") || !json.contains("receipt") ||
        !json.at("receipt").is_string()) return {};
    const auto version=signedNumber(json.at("v"));
    const auto day=signedNumber(json.at("day"));
    const auto state=signedNumber(json.at("state"));
    const auto streak=signedNumber(json.at("streak"));
    if (!version || *version!=1 || !day || *day<=0 || !state || *state<0 || *state>2 ||
        !streak || *streak<0 || (*streak>0 && *streak-1>*day)) return {};
    auto receipt=json.at("receipt").get<std::string>();
    const auto current=static_cast<CheckinDisplay>(*state);
    if (!receipt.empty() && (current!=CheckinDisplay::Pending || !exactReceipt(receipt))) return {};
    return CheckinView{current,*day,*streak,std::move(receipt)};
}
inline std::string settledStreak(std::int64_t streak) {
    return "已结算连签："+std::to_string(streak)+" 天。";
}
enum class StarterState { Unverified=0, GuideRequired=1, Ready=2, AwaitingSettlement=3 };
struct StarterStatus { StarterState state; std::string receipt; };
inline std::optional<StarterStatus> starterStatus(Player& player,const Invoke& invoke) {
    if (!invoke || player.isSimulated()) return {};
    const auto reply=invoke(player,{Action::StarterView});
    if (!reply || reply->result!=EC_OK || reply->text.size()>256) return {};
    const auto object=nlohmann::json::parse(reply->text,nullptr,false);
    if (!object.is_object() || object.size()!=3 || !object.contains("v") || !object.contains("state") ||
        !object.contains("receipt") || !object.at("receipt").is_string()) return {};
    const auto version=signedNumber(object.at("v"));
    const auto state=signedNumber(object.at("state"));
    if (!version || *version!=1 || !state || *state<0 || *state>3) return {};
    auto receipt=object.at("receipt").get<std::string>();
    const auto value=static_cast<StarterState>(*state);
    if (value==StarterState::AwaitingSettlement) {
        if (receipt.size()!=32 || receipt.find_first_not_of("0123456789abcdef")!=receipt.npos ||
            receipt=="00000000000000000000000000000000") return {};
    } else if (!receipt.empty()) return {};
    return StarterStatus{value,std::move(receipt)};
}
inline bool displayable(const std::string& text) {
    return !text.empty() && text.size()<=8192 && text.find("§")==text.npos &&
        std::none_of(text.begin(),text.end(),[](unsigned char c){return c<0x20 || c==0x7f;});
}
inline std::optional<std::string> activeTitle(Player& player,const Invoke& invoke) noexcept {
    try {
        const auto result=invoke(player,{Action::ActiveTitle});
        if (!result || result->result!=EC_OK || result->text.size()>194 || !displayable(result->text))
            return {};
        return result->text;
    } catch (...) {return {};}
}
inline std::string formatted(std::string text) {
    constexpr std::string_view separator=" ｜ ";
    std::size_t at=0;
    while ((at=text.find(separator,at))!=text.npos) {
        text.replace(at,separator.size(),"\n");
        ++at;
    }
    return text;
}
inline bool open(Player&,Invoke) noexcept;
inline bool onboarding(Player&,Invoke) noexcept;
inline bool starter(Player&,Invoke) noexcept;
inline bool starterHandbook(Player&,Invoke) noexcept;
inline bool checkin(Player&,Invoke,bool inn=false) noexcept;
inline bool makeup(Player&,Invoke) noexcept;
inline bool streak(Player&,Invoke) noexcept;
inline bool show(Player&,Invoke,std::string,std::string,bool) noexcept;
inline bool rewardText(std::string_view text) {
    return !text.empty()&&text.size()<=8192&&text.find("§")==text.npos&&
        std::none_of(text.begin(),text.end(),[](unsigned char c){return (c<0x20&&c!='\n')||c==0x7f;});
}
inline bool showReward(Player& player,Invoke invoke,Request request,std::string title) noexcept {
    try {
        const auto reply=invoke(player,request);
        return reply&&rewardText(reply->text)&&show(player,std::move(invoke),std::move(title),formatted(reply->text),false);
    }catch(...){return false;}
}

inline bool routeOrArchive(Player& player,const Invoke& invoke) {
    return invoke.backToGuide && invoke.back?invoke.back(player):open(player,invoke);
}
inline bool show(Player& player,Invoke invoke,std::string title,std::string content,bool inn=false) noexcept {
    try {
        ll::form::SimpleForm form(std::move(title),std::move(content));
        form.appendButton(inn?"关闭":(invoke.backToGuide?invoke.backLabel():"返回江湖档案"));
        form.sendTo(player,[invoke=std::move(invoke),inn](Player& sender,int choice,ll::form::FormCancelReason reason) {
            if (!inn && !reason && choice==0 && !routeOrArchive(sender,invoke)) unavailable(sender);
        });
        return true;
    } catch (...) {return false;}
}
inline bool readPage(Player& player,Invoke invoke,Request request,std::string title) noexcept {
    try {
        const auto reply=invoke(player,request);
        if (!reply || !displayable(reply->text)) return false;
        const bool allowed=reply->result==EC_OK ||
            (request.action==Action::Progress&&reply->result==EC_NOT_READY) ||
            (request.action==Action::Makeup&&reply->result==EC_CONFLICT);
        if (!allowed) return false;
        auto content=formatted(reply->text);
        if (request.action==Action::Profile) {
            if (const auto identity=activeTitle(player,invoke))
                content=*identity+"\n当前佩戴的称号\n\n"+content;
        }
        return show(player,std::move(invoke),std::move(title),std::move(content));
    } catch (...) {return false;}
}
inline bool confirm(Player& player,Invoke invoke,Request request,std::string title,
                           std::string details,std::string confirmLabel,bool inn=false) noexcept {
    try {
        // Confirmation parameters exist only in this server-owned callback,
        // never in client form JSON, player text, or an invented identity.
        auto used=std::make_shared<std::atomic_bool>(false);
        ll::form::SimpleForm form(title,std::move(details));
        form.appendButton(std::move(confirmLabel));
        form.appendButton(inn?"离开，不登记":(invoke.backToGuide?"返回新手路线，不登记":"返回，不登记"));
        form.sendTo(player,[invoke=std::move(invoke),request,title=std::move(title),used=std::move(used),inn](
                            Player& sender,int choice,ll::form::FormCancelReason reason) {
            try {
                if (reason || (choice!=0&&choice!=1) || used->exchange(true)) return;
                if (choice==1) {
                    if (!inn && !routeOrArchive(sender,invoke)) unavailable(sender);
                    return;
                }
                const auto reply=invoke(sender,request);
                if(reply&&reply->result==EC_OK&&!inn&&request.action==Action::RegisterCheckin) {
                    const auto fresh=checkinView(sender,invoke);
                    if(fresh&&fresh->day==request.parameter&&fresh->state==CheckinDisplay::Pending&&exactReceipt(fresh->receipt)) {
                        if(!showReward(sender,invoke,{Action::AdvanceCheckin,fresh->day,{},fresh->receipt},"今日签到 · 奖励结果"))unavailable(sender);
                        return;
                    }
                }
                if(reply&&reply->result==EC_OK&&request.action==Action::ClaimStarter) {
                    const auto fresh=starterStatus(sender,invoke);
                    if(fresh&&fresh->state==StarterState::AwaitingSettlement&&exactReceipt(fresh->receipt)) {
                        if(!showReward(sender,invoke,{Action::AdvanceStarter,0,{},fresh->receipt},"新手行囊 · 领取结果"))unavailable(sender);
                        return;
                    }
                }
                const bool paid=request.action==Action::PaidBuy || request.action==Action::PaidEquip;
                if (!reply || !displayable(reply->text) ||
                    (!paid && reply->result!=EC_OK && !(reply->result==EC_CONFLICT &&
                        (request.action==Action::RegisterCheckin || request.action==Action::ClaimStarter ||
                         request.action==Action::AttachHandbook || request.action==Action::TitleEquip))) ||
                    !show(sender,invoke,title,formatted(reply->text),inn)) unavailable(sender);
            } catch (...) {unavailable(sender);}
        });
        return true;
    } catch (...) {return false;}
}
inline bool onboarding(Player& player,Invoke invoke) noexcept {
    try {
        const auto self=status(player,invoke);
        if (!self) return false;
        std::string detail="使用 /eternal handbook 查看已发布的江湖规矩与须知。";
        detail+=self->starterPending ?
            "\n当前有已核验的新手行囊资格；可在档案中查询申请与回执。" : "\n当前没有已核验的新手行囊资格。";
        if (self->welcomed) {
            detail+="\n入门引导已确认。";
            return show(player,std::move(invoke),"初入江湖",std::move(detail));
        }
        detail+="\n确认只记录你已阅读引导，不代表首次登录或领到行囊。";
        return confirm(player,std::move(invoke),{Action::ConfirmWelcome},"初入江湖",
                       std::move(detail),"确认已阅读");
    } catch (...) {return false;}
}
inline bool starter(Player& player,Invoke invoke) noexcept {
    try {
        const auto self=starterStatus(player,invoke);
        if (!self) return false;
        switch (self->state) {
        case StarterState::Unverified:
            return show(player,std::move(invoke),"新手行囊","当前没有已核验的新手行囊资格。");
        case StarterState::GuideRequired:
            return onboarding(player,std::move(invoke));
        case StarterState::Ready:
            return confirm(player,std::move(invoke),{Action::ClaimStarter},"新手行囊",
                           "登记本人行囊，绑定电子手册，并按原单尝试领取 300 两、面包×8、火把×16、木剑×1、皮靴×1。仅隔离服已批准的分项可办理；结果不明保留原单。",
                           "确认登记并尝试领取");
        case StarterState::AwaitingSettlement:
            {
                ll::form::SimpleForm form("新手行囊","本人原单：300 两、面包×8、火把×16、木剑×1、皮靴×1、账号绑定电子手册。\n已确认送达不重发，其余首次物资按原行囊成批预检、同次交接；需有足够空背包格。存档未知则暂停。未发行实体手册。");
                form.appendButton("核对并继续领取原行囊");
                form.appendButton("查看我的电子手册");
                form.appendButton(invoke.backToGuide?invoke.backLabel():"返回江湖档案");
                const auto used=std::make_shared<std::atomic_bool>(false);
                form.sendTo(player,[invoke=std::move(invoke),receipt=self->receipt,used](Player& sender,int choice,ll::form::FormCancelReason reason){
                    try{
                        if(reason||choice<0||choice>2||used->exchange(true))return;
                        if(choice==2){if(!routeOrArchive(sender,invoke))unavailable(sender);return;}
                        if(choice==1){if(!starterHandbook(sender,invoke))unavailable(sender);return;}
                        const auto fresh=starterStatus(sender,invoke);
                        if(!fresh||fresh->state!=StarterState::AwaitingSettlement||fresh->receipt!=receipt||
                           !showReward(sender,invoke,{Action::AdvanceStarter,0,{},receipt},"新手行囊 · 领取结果"))unavailable(sender);
                    }catch(...){unavailable(sender);}
                });
                return true;
            }
        }
        return false;
    } catch (...) {return false;}
}
inline bool starterHandbook(Player& player,Invoke invoke) noexcept {
    try {
        const auto gate=invoke(player,{Action::HandbookState});
        if(!gate||gate->result!=EC_OK)return false;
        if(gate->text=="locked:v1")return show(player,std::move(invoke),"我的入门手册",
            "尚无绑定电子手册。请查看本人的新手行囊资格。公开规矩与须知仍可从 /eternal handbook 阅读。");
        if(gate->text=="attach:v1")return confirm(player,std::move(invoke),{Action::AttachHandbook},
            "我的入门手册","仅将本人的已核验原申请关联到账号绑定电子手册；不创建新申请，不改变任何背包或银两。",
            "绑定我的电子手册");
        if(gate->text!="owned:v1")return false;
        ll::form::SimpleForm form("我的入门手册","账号绑定 · 第 1 版。不占背包格，不作为物品或货币发放凭证。");
        form.appendButton("开卷 · 认清自己的回执");
        form.appendButton("行囊 · 核对交付");
        form.appendButton("初入江湖 · 找到规矩与帮助");
        form.appendButton("返回江湖档案");
        form.sendTo(player,[invoke=std::move(invoke)](Player& sender,int choice,ll::form::FormCancelReason reason) {
            if(reason||choice<0||choice>3)return;
            // The Core self-route rechecks the live account and entitlement for each chapter.
            const bool shown=choice==3?open(sender,invoke):
                readPage(sender,invoke,{Action::HandbookChapter,choice+1},"我的入门手册");
            if(!shown)unavailable(sender);
        });
        return true;
    }catch(...){return false;}
}
inline std::optional<checkin_history::Page> receiptHistory(Player& player,const Invoke& invoke) {
    if(!invoke||player.isSimulated())return {};
    const auto reply=invoke(player,{Action::CheckinReceipts});
    if(!reply||reply->result!=EC_OK)return {};
    return checkin_history::parse(reply->text);
}
inline bool finalizeMyCheckin(Player& player,Invoke invoke,const CheckinView& current,std::string originalDate={}) noexcept {
    try {
        if (current.state!=CheckinDisplay::Pending || current.day<=0 || !exactReceipt(current.receipt))
            return false;
        const bool historical=!originalDate.empty();
        const auto context=historical?"原服务日："+originalDate:settledStreak(current.streak);
        ll::form::SimpleForm form(historical?"核验原日签到":"核验今日签到",
            "本回执已登记，但只有银两与声望、独立经验存档，以及冻单需领取的物资都被证实后，才结算并计入连签。\n"+
            context+(historical?"\n历史原单只核对，不补发。":"\n今日原单可尝试继续办理未发分项；结果不明不重发。"));
        form.appendButton(historical?"核验并结算这张回执":"核对并继续领取今日奖励");
        form.appendButton(invoke.backToGuide?invoke.backLabel():"返回江湖档案");
        const auto used=std::make_shared<std::atomic_bool>(false);
        form.sendTo(player,[invoke=std::move(invoke),current,used,originalDate=std::move(originalDate)](
            Player& sender,int choice,ll::form::FormCancelReason reason) {
            try {
                if (reason || (choice!=0 && choice!=1) || used->exchange(true)) return;
                if (choice==1) {if (!routeOrArchive(sender,invoke)) unavailable(sender);return;}
                if(!originalDate.empty()) {
                    const auto fresh=receiptHistory(sender,invoke);
                    const auto* row=fresh?checkin_history::find(*fresh,current.day,current.receipt):nullptr;
                    if(!row){unavailable(sender);return;}
                    if(row->settled) {
                        if(!show(sender,invoke,"原日签到",originalDate+" 已结算，没有重复操作。"))unavailable(sender);
                        return;
                    }
                }
                if(originalDate.empty()) {
                    const auto fresh=checkinView(sender,invoke);
                    if(!fresh||fresh->day!=current.day||fresh->state!=CheckinDisplay::Pending||fresh->receipt!=current.receipt) {
                        unavailable(sender);return;
                    }
                    if(!showReward(sender,invoke,{Action::AdvanceCheckin,current.day,{},current.receipt},"今日签到 · 奖励结果"))unavailable(sender);
                    return;
                }
                const auto reply=invoke(sender,{Action::FinalizeCheckin,current.day,{},current.receipt});
                if (!reply) {unavailable(sender);return;}
                std::string content;
                if (reply->result==EC_OK && reply->text==std::to_string(current.day)) {
                    content="这张回执对应的原服务日已结算。没有再次发放任何奖励。";
                    const auto after=checkinView(sender,invoke);
                    if (after && (after->day>current.day || (after->day==current.day && after->state==CheckinDisplay::Settled)))
                        content+="\n"+settledStreak(after->streak);
                    else content+="\n最新连签未能复核，请返回档案查看。";
                } else if (reply->result==EC_PENDING) {
                    content="原回执的证据尚未齐全，本次未确认结算，也没有增加连签。请核对账本、经验存档及需要领取的物资。";
                } else if (reply->result==EC_UNSUPPORTED) {
                    content="此回执的冻单类别暂不支持整单核验。未确认结算，不发放替代物资。";
                } else if (reply->result==EC_DENIED) {
                    content="当前存档未开启结算核验，或会话已失效。没有确认任何新结算。";
                } else {
                    content="没有确认这张原回执结算。请重新打开档案查询，不要重复领取奖励。";
                }
                if (!show(sender,invoke,"本人签到核验",std::move(content))) unavailable(sender);
            } catch (...) {unavailable(sender);}
        });
        return true;
    } catch (...) {return false;}
}
inline bool openReceipts(Player& player,Invoke invoke) noexcept {
    try {
        const auto page=receiptHistory(player,invoke);
        if(!page)return false;
        if(page->empty())return show(player,std::move(invoke),"签到回执","还没有签到登记回执。");
        ll::form::SimpleForm form("我的签到回执","最近 14 张本人回执。点待核验记录可核对原服务日，不是补签，也不会补发。");
        for(const auto& row:*page)form.appendButton(row.date+(row.settled?" · 已结算":" · 待核验"));
        form.appendButton("返回江湖档案");
        const auto used=std::make_shared<std::atomic_bool>(false);
        form.sendTo(player,[invoke=std::move(invoke),rows=*page,used](Player& sender,int choice,ll::form::FormCancelReason reason) {
            try {
                if(reason||choice<0||static_cast<std::size_t>(choice)>rows.size()||used->exchange(true))return;
                if(static_cast<std::size_t>(choice)==rows.size()){if(!open(sender,invoke))unavailable(sender);return;}
                const auto& picked=rows[static_cast<std::size_t>(choice)];
                const auto fresh=receiptHistory(sender,invoke);
                const auto* row=fresh?checkin_history::find(*fresh,picked.day,picked.receipt):nullptr;
                if(!row){unavailable(sender);return;}
                const bool shown=row->settled?
                    show(sender,invoke,"原日签到",row->date+" 已结算，无需重复核验。"):
                    finalizeMyCheckin(sender,invoke,{CheckinDisplay::Pending,row->day,0,row->receipt},row->date);
                if(!shown)unavailable(sender);
            }catch(...){unavailable(sender);}
        });
        return true;
    }catch(...){return false;}
}
inline bool checkin(Player& player,Invoke invoke,bool inn) noexcept {
    try {
        if (!inn) {
            const auto self=checkinView(player,invoke);
            if (!self) return false;
            if (self->state==CheckinDisplay::Settled)
                return show(player,std::move(invoke),"今日签到","今日签到已结算。\n"+settledStreak(self->streak));
            if (self->state==CheckinDisplay::Pending) {
                if (self->receipt.empty()) return show(player,std::move(invoke),"今日签到",
                    "今日已登记，未能核对精确的本人回执。尚未结算，不计入连签。\n"+settledStreak(self->streak));
                return finalizeMyCheckin(player,std::move(invoke),*self);
            }
            return confirm(player,std::move(invoke),{Action::RegisterCheckin,self->day},"今日签到",
                "为当前北京时间 04:00 周期登记私密回执，并按同一原单尝试领取。各项到账经核验后才计入连签。\n"+settledStreak(self->streak),
                "确认签到并尝试领取");
        }
        const auto self=status(player,invoke);
        if (!self) return false;
        const char* title=inn?"江湖客栈 · 今日签到":"今日签到";
        if (self->checkin==1)
            return confirm(player,std::move(invoke),{Action::RegisterCheckin,self->day},title,
                           "当前周期已有签到记录。再次确认只读取或保存同一笔登记的回执，不重抽、不发奖。",
                           "确认获取今日回执",inn);
        if (self->checkin==2)
            return show(player,std::move(invoke),title,"今日已签到，无需再次登记。",inn);
        return confirm(player,std::move(invoke),{Action::RegisterCheckin,self->day},title,
                       "登记本周期签到并保存待结算回执。服务器每天北京时间 04:00 更新。\n这一步不发放银两、经验、声望或物品。",
                       "确认登记今日签到",inn);
    } catch (...) {return false;}
}
inline std::string serviceDate(std::int64_t day) {
    if(day<0||day>2932896)return {};
    using namespace std::chrono;
    const year_month_day date{sys_days{days{day}}};
    if(!date.ok())return {};
    char text[11]{};
    if(std::snprintf(text,sizeof(text),"%04d-%02u-%02u",int(date.year()),unsigned(date.month()),unsigned(date.day()))!=10)return {};
    return text;
}
inline bool commitOffer(Player& player,Invoke invoke,Request request,std::string title,std::string content,
                        std::string button) noexcept {
    try {
        ll::form::SimpleForm form(title,std::move(content));
        form.appendButton(std::move(button));form.appendButton("取消，不办理");
        const auto used=std::make_shared<std::atomic_bool>(false);
        form.sendTo(player,[invoke=std::move(invoke),request=std::move(request),title,used](Player& sender,int choice,ll::form::FormCancelReason reason){
            try{
                if(reason||choice<0||choice>1||used->exchange(true))return;
                if(choice==1){if(!routeOrArchive(sender,invoke))unavailable(sender);return;}
                if(!showReward(sender,invoke,request,title))unavailable(sender);
            }catch(...){unavailable(sender);}
        });
        return true;
    }catch(...){return false;}
}
inline bool makeupDay(Player& player,Invoke invoke,std::int64_t day) noexcept {
    try {
        const auto date=serviceDate(day);
        const auto current=invoke(player,{Action::MakeupState,day});
        if(date.empty()||!current||!rewardText(current->text))return false;
        ll::form::SimpleForm form("补签 · "+date,current->text+"\n在同一原日恢复，不会重复扣费或重新抽取奖励。");
        form.appendButton("申请并预检新补签（未扣费）");
        form.appendButton("继续已收费原单");
        form.appendButton("核验并登记原日");
        form.appendButton("返回江湖档案");
        const auto used=std::make_shared<std::atomic_bool>(false);
        form.sendTo(player,[invoke=std::move(invoke),day,date,used](Player& sender,int choice,ll::form::FormCancelReason reason){
            try{
                if(reason||choice<0||choice>3||used->exchange(true))return;
                if(choice==3){if(!routeOrArchive(sender,invoke))unavailable(sender);return;}
                if(choice==0){
                    const auto offer=invoke(sender,{Action::MakeupPrepare,day});
                    if(!offer||!rewardText(offer->text)){unavailable(sender);return;}
                    if(!offer->ready){
                        if(!show(sender,invoke,"补签预检",offer->text))unavailable(sender);
                        return;
                    }
                    if(!commitOffer(sender,invoke,{Action::MakeupStart,day},"补签 · "+date,
                        offer->text+"\n确认一次扣除 150 两并办理同一原日；结果不明保留原单。","确认支付 150 两"))unavailable(sender);
                    return;
                }
                if(!showReward(sender,invoke,{choice==1?Action::MakeupContinue:Action::MakeupClose,day},"补签 · "+date))unavailable(sender);
            }catch(...){unavailable(sender);}
        });return true;
    }catch(...){return false;}
}
inline bool makeup(Player& player,Invoke invoke) noexcept {
    try {
        const auto me=status(player,invoke);
        if(!me)return false;
        ll::form::SimpleForm form("补签 · 原日办理","选择此前 1—7 个北京时间服务日（04:00 更新）。只打开原日查询，不扣银两。");
        for(int i=1;i<=7;++i){
            const auto date=serviceDate(me->day-i);
            if(date.empty())return false;
            form.appendButton(date+" · "+std::to_string(i)+" 天前");
        }
        form.appendButton("返回江湖档案");
        const auto used=std::make_shared<std::atomic_bool>(false);
        form.sendTo(player,[invoke=std::move(invoke),today=me->day,used](Player& sender,int choice,ll::form::FormCancelReason reason) {
            if(reason||choice<0||choice>7||used->exchange(true))return;
            if(choice==7){if(!routeOrArchive(sender,invoke))unavailable(sender);return;}
            if(!makeupDay(sender,invoke,today-choice-1))unavailable(sender);
        });
        return true;
    }catch(...){return false;}
}
inline std::int64_t currentMonth() noexcept {
    const auto t=std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    return eternal::sdk::streakMaterialMonth(t);
}
inline bool streakTier(Player& player,Invoke invoke,std::int64_t selection) noexcept {
    try {
        const auto tier=selection%100;
        const auto title="连签 "+std::to_string(tier)+" 日";
        if(tier==30)return show(player,std::move(invoke),title,
            "30 日《江湖月帖》暂未开放领奖。缺少经审核的原版署名书生成、存档复核及配套钱包许可；不会用普通书或银两代替。");
        const auto current=invoke(player,{Action::StreakState,selection});
        if(!current||!rewardText(current->text))return false;
        ll::form::SimpleForm form(title,current->text);
        form.appendButton("预检原奖励（不发放）");
        form.appendButton("全部凭证齐全后核验结案");
        form.appendButton("返回江湖档案");
        const auto used=std::make_shared<std::atomic_bool>(false);
        form.sendTo(player,[invoke=std::move(invoke),selection,title,used](Player& sender,int choice,ll::form::FormCancelReason reason){
            try{
                if(reason||choice<0||choice>2||used->exchange(true))return;
                if(choice==2){if(!routeOrArchive(sender,invoke))unavailable(sender);return;}
                if(choice==1){if(!showReward(sender,invoke,{Action::StreakClose,selection},title))unavailable(sender);return;}
                const auto offer=invoke(sender,{Action::StreakPrepare,selection});
                if(!offer||!rewardText(offer->text)){unavailable(sender);return;}
                if(!offer->ready||!exactReceipt(offer->ticket)){
                    if(!show(sender,invoke,title,offer->text))unavailable(sender);
                    return;
                }
                if(!commitOffer(sender,invoke,{Action::StreakStart,selection,{},offer->ticket},title,offer->text,"确认这份原奖励"))unavailable(sender);
            }catch(...){unavailable(sender);}
        });
        return true;
    }catch(...){return false;}
}
inline bool streak(Player& player,Invoke invoke) noexcept {
    try {
        if(!status(player,invoke))return false;
        const auto month=currentMonth();
        if(!month)return false;
        constexpr std::array<int,4> tiers{3,7,15,30};
        ll::form::SimpleForm form("连签奖励","北京时间自然月 "+std::to_string(month)+"。各档由真实已结算原日形成，一次领取；30 日档未开放。");
        for(auto t:tiers)form.appendButton("连签 "+std::to_string(t)+" 日"+(t==30?" · 待开放":""));
        form.appendButton("返回江湖档案");
        const auto used=std::make_shared<std::atomic_bool>(false);
        form.sendTo(player,[invoke=std::move(invoke),month,used,tiers](Player& sender,int choice,ll::form::FormCancelReason reason){
            if(reason||choice<0||choice>4||used->exchange(true))return;
            if(choice==4){if(!routeOrArchive(sender,invoke))unavailable(sender);return;}
            if(!streakTier(sender,invoke,month*100+tiers[choice]))unavailable(sender);
        });return true;
    }catch(...){return false;}
}
inline bool paidShop(Player& player,Invoke invoke) noexcept {
    try {
        const auto enabled=invoke(player,{Action::PaidShop});
        if(!enabled||enabled->result!=EC_OK)return false;
        ll::form::SimpleForm form("声望称号","购买后永久持有，不会自动佩戴。声望只用于门槛，不会扣除。打开单项可核对本人原单。");
        for(const auto& rank:life::paid_titles::catalog) {
            form.appendButton(std::string(rank.name)+" · "+std::to_string(rank.reputation)+" 声望 / "+
                              std::to_string(rank.coinMinor/100)+" 两");
        }
        form.appendButton("返回江湖档案");
        auto used=std::make_shared<std::atomic_bool>(false);
        form.sendTo(player,[invoke=std::move(invoke),used=std::move(used)](
                            Player& sender,int choice,ll::form::FormCancelReason reason) {
            try {
                if(reason||choice<0||static_cast<std::size_t>(choice)>life::paid_titles::catalog.size()||
                   used->exchange(true))return;
                if(static_cast<std::size_t>(choice)==life::paid_titles::catalog.size()) {
                    if(!open(sender,invoke))unavailable(sender);
                    return;
                }
                const auto& rank=life::paid_titles::catalog[static_cast<std::size_t>(choice)];
                const auto proof=invoke(sender,{Action::PaidView,rank.id});
                if(!proof||(proof->result!=EC_OK&&proof->result!=EC_NOT_FOUND)){unavailable(sender);return;}
                const auto label=std::string(rank.name);
                if(proof->result==EC_OK) {
                    if(!confirm(sender,invoke,{Action::PaidEquip,rank.id},label,
                        "原购买单已核验。现在佩戴会替换当前称号，不会再次扣费。","确认佩戴"))unavailable(sender);
                    return;
                }
                if(!confirm(sender,invoke,{Action::PaidBuy,rank.id},label,
                    "尚无本人的原购买单。需要至少 "+std::to_string(rank.reputation)+" 声望，确认后扣 "+
                    std::to_string(rank.coinMinor/100)+" 两。只购买，不自动佩戴。","确认购买"))unavailable(sender);
            }catch(...){unavailable(sender);}
        });
        return true;
    }catch(...){return false;}
}
inline bool titleWardrobe(Player& player,Invoke invoke) noexcept {
    try {
        using life::honorary::Title;
        const auto reply=invoke(player,{Action::TitleWardrobe});
        if (!reply || reply->result!=EC_OK || reply->text.size()>128) return false;
        const auto json=nlohmann::json::parse(reply->text,nullptr,false);
        if(!json.is_object() || json.size()!=4 || !json.contains("v") || !json.contains("active") ||
           !json.contains("unlocked") || !json.contains("paid")) return false;
        const auto v=signedNumber(json.at("v")),active=signedNumber(json.at("active")),
                   mask=signedNumber(json.at("unlocked")),paid=signedNumber(json.at("paid"));
        if(!v || *v!=2 || !active || !life::honorary::validWire(*active) || !mask || *mask<0 ||
           *mask>life::honorary::allBits || !paid || *paid<0 ||
           *paid>static_cast<std::int64_t>(life::paid_titles::catalog.size()) || (*paid && *active)) return false;
        const auto selected=static_cast<Title>(*active);
        const auto available=[flags=static_cast<std::uint32_t>(*mask)](Title id) {
            return id==Title::Default || (flags&life::honorary::bit(id));
        };
        if(!available(selected))return false;
        const auto label=[](Title id){return std::string(life::honorary::name(id));};
        std::string details;
        if(*paid) {
            const auto verified=activeTitle(player,invoke);
            details=verified?"当前佩戴："+*verified:"已保存付费称号选择，当前无法核验原单或渲染称号。";
        } else details="当前佩戴：["+label(selected)+"]";
        details+="\n"+label(Title::Streak)+"：曾连续 "+
            std::to_string(life::honorary::streakTarget)+" 个服务日完整结算签到。"+
            (available(Title::Streak)?"已达成。":"未达成。");
        details+="\n"+label(Title::Lifetime)+"：累计完整结算签到 "+
            std::to_string(life::honorary::lifetimeTarget)+" 个服务日。"+
            (available(Title::Lifetime)?"已达成。":"未达成。");
        details+="\n"+label(Title::Commission)+"：累计完成并真实结案 "+
            std::to_string(life::honorary::commissionTarget)+" 笔江湖悬赏。"+
            (available(Title::Commission)?"已达成。":"未达成。");
        details+="\n佩戴免费，仅在本人江湖档案展示，不会扣除银两或声望。";
        ll::form::SimpleForm form("称号阁",std::move(details));
        std::vector<Title> choices;
        for(const auto id:life::honorary::allTitles) {
            if((!*paid && id==selected) || !available(id))continue;
            choices.push_back(id);
            form.appendButton("佩戴 ["+label(id)+"]");
        }
        const auto shop=invoke(player,{Action::PaidShop});
        const bool enabled=shop&&shop->result==EC_OK;
        if(enabled)form.appendButton("声望称号与原单");
        form.appendButton("返回江湖档案");
        auto used=std::make_shared<std::atomic_bool>(false);
        form.sendTo(player,[invoke=std::move(invoke),choices=std::move(choices),used=std::move(used),enabled](
                               Player& sender,int choice,ll::form::FormCancelReason reason) {
            try {
                if(reason || choice<0 || static_cast<std::size_t>(choice)>choices.size()+unsigned(enabled) ||
                   used->exchange(true))return;
                if(enabled && static_cast<std::size_t>(choice)==choices.size()) {
                    if(!paidShop(sender,invoke))unavailable(sender);
                    return;
                }
                if (static_cast<std::size_t>(choice)==choices.size()+unsigned(enabled)) {
                    if(!open(sender,invoke))unavailable(sender);
                    return;
                }
                // Revalidate the same native lease before showing any private form.
                if(!invoke(sender,{Action::Lease})){unavailable(sender);return;}
                const auto title=choices[static_cast<std::size_t>(choice)];
                if(!confirm(sender,invoke,{Action::TitleEquip,static_cast<std::int64_t>(title)},"确认佩戴",
                            "将 ["+std::string(life::honorary::name(title))+"] 设为当前称号？",
                            "确认佩戴"))unavailable(sender);
            }catch(...){unavailable(sender);}
        });
        return true;
    }catch(...){return false;}
}
inline bool openContacts(Player& player,const Invoke& invoke) noexcept {
    try {
        return contacts_panel::open(player,{
            [invoke](Player& sender,contacts_panel::Request request) {
                const auto reply=invoke(sender,{Action::Contacts,0,std::move(request)});
                return reply?std::optional<contacts_panel::Reply>{{reply->result,reply->text}}:std::nullopt;
            },
            [invoke](Player& sender) {return open(sender,invoke);}
        });
    } catch (...) {return false;}
}
inline bool open(Player& player,Invoke invoke) noexcept {
    try {
        const auto self=status(player,invoke);
        if (!self) return false;
        std::string info=self->checkin==0?"今日尚未登记签到。":
            self->checkin==1?"今日已登记，整笔尚未结算，不计入连签。":"今日签到已结算。";
        if (!self->welcomed) info+="\n你还可以查看入门引导。";
        if (const auto identity=activeTitle(player,invoke)) info=*identity+"\n\n"+info;
        ll::form::SimpleForm form("江湖档案",info);
        form.appendButton("本人档案");
        form.appendButton("入门引导");
        form.appendButton("今日签到");
        form.appendButton("补签 · 原日办理");
        form.appendButton("已核验悬赏进度");
        form.appendButton("知己名录");
        form.appendButton("新手行囊");
        form.appendButton("签到登记回执");
        form.appendButton("我的入门手册");
        form.appendButton("称号阁");
        form.appendButton("连签奖励");
        if(invoke.back)form.appendButton(invoke.backLabel());
        form.sendTo(player,[invoke=std::move(invoke)](Player& sender,int choice,ll::form::FormCancelReason reason) {
            if (reason) return;
            bool opened=false;
            switch (choice) {
            case 0:opened=readPage(sender,invoke,{Action::Profile},"本人档案");break;
            case 1:opened=onboarding(sender,invoke);break;
            case 2:opened=checkin(sender,invoke);break;
            case 3:opened=makeup(sender,invoke);break;
            case 4:opened=readPage(sender,invoke,{Action::Progress},"已核验悬赏进度");break;
            case 5:opened=openContacts(sender,invoke);break;
            case 6:opened=starter(sender,invoke);break;
            case 7:opened=openReceipts(sender,invoke);break;
            case 8:opened=starterHandbook(sender,invoke);break;
            case 9:opened=titleWardrobe(sender,invoke);break;
            case 10:opened=streak(sender,invoke);break;
            case 11:if(invoke.back)invoke.back(sender);return;
            default:return;
            }
            if (!opened) unavailable(sender);
        });
        return true;
    } catch (...) {return false;}
}
} // namespace eternal::adapter::life_panel
