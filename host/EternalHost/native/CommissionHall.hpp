#pragma once

#include "ContentHandbook.hpp"
#include "EternalSDK/Content/commissions_abi.h"
#include "EternalSDK/Content/commission_rewards_abi.h"
#include <array>
#include <atomic>
#include <memory>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace eternal::adapter::commission_hall {
using Host=eternal::host::Host;
enum class Query { Access, Catalog, Definition, Progress, CommissionRewards, BossRewards };
struct Request {
    Query query;
    std::uint32_t period{};
    std::string key;
    std::uint64_t version{};
};
struct Task {
    std::string key, title;
    std::uint64_t version{}, goal{};
    std::uint32_t event{};
};
struct Reply {
    std::vector<Task> rows;
    std::string text;
    bool verifiedDefinition{};
};
using Invoke=hub_navigation::Endpoint<std::optional<Reply>(Player&,const Request&)>;
inline constexpr std::uint32_t pageSize=6;
struct Period { std::uint32_t code; const char* label; };
inline constexpr std::array periods{
    Period{ETERNAL_COMMISSION_DAILY,"日常悬赏"},
    Period{ETERNAL_COMMISSION_WEEKLY,"周常悬赏"},
    Period{ETERNAL_COMMISSION_EVENT,"活动悬赏"}
};

inline const char* eventName(std::uint32_t event) {
    switch (event) {
    case ETERNAL_COMMISSION_NATURAL_LOG_BROKEN: return "采集天然原木";
    case ETERNAL_COMMISSION_NATURAL_IRON_ORE_MINED: return "开采天然铁矿";
    case ETERNAL_COMMISSION_HOSTILE_MOB_DEFEATED: return "击败符合条件的敌对生物";
    case ETERNAL_COMMISSION_OVERWORLD_DISTANCE_TRAVELLED: return "主世界有效探索距离";
    case ETERNAL_COMMISSION_MATURE_CROP_HARVESTED: return "收获成熟作物";
    default: return nullptr;
    }
}

inline bool validKey(std::string_view key) {
    return key.size()>11 && key.size()<ETERNAL_CONTENT_KEY_CAP &&
        key.starts_with("commission-") && key.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789-_")==key.npos;
}
inline std::optional<Task> parse(const EwCommissionDefinition& row,std::uint32_t period) {
    const auto key=handbook::bounded(row.content.key), title=handbook::bounded(row.content.title);
    if (!validKey(key) || title.empty() || !row.content.version || !row.goal || row.goal>1000000 ||
        row.period!=period || !eventName(row.event_kind) || row.starts_at_unix_ms>=row.ends_at_unix_ms)
        return {};
    return Task{key,handbook::plain(title),row.content.version,row.goal,row.event_kind};
}
// Resolve provider tables only inside a live guarded invocation. Forms only
// retain public keys, exact versions and callbacks, never provider pointers.
inline const EternalCommissionsApi* api(Host& host) {
    const EmServiceRequest req{sizeof(req),EM_STRUCT_VERSION,handbook::view(ETERNAL_COMMISSIONS_SERVICE_ID),
        ETERNAL_COMMISSIONS_API_MAJOR,ETERNAL_COMMISSIONS_API_MINOR,0,0};
    EmServiceReference ref{sizeof(ref),EM_STRUCT_VERSION};
    if (host.queryService(req,ref)!=EM_OK || ref.table_size<sizeof(EternalCommissionsApi) ||
        !ref.generation) return nullptr;
    const auto* table=static_cast<const EternalCommissionsApi*>(ref.table);
    return table && table->struct_size>=sizeof(*table) && table->struct_size<=ref.table_size &&
        table->struct_version==EM_STRUCT_VERSION && table->api_major==ETERNAL_COMMISSIONS_API_MAJOR &&
        table->read_active && table->list_active ? table : nullptr;
}

inline std::string rewardSummary(Host& host,const Task& task) {
    constexpr const char* unavailable="公开奖励条款暂无法核验。";
    const EmServiceRequest req{sizeof(req),EM_STRUCT_VERSION,handbook::view(ETERNAL_COMMISSION_REWARDS_SERVICE_ID),
        ETERNAL_COMMISSION_REWARDS_API_MAJOR,ETERNAL_COMMISSION_REWARDS_API_MINOR,0,0};
    EmServiceReference ref{sizeof(ref),EM_STRUCT_VERSION};
    if (host.queryService(req,ref)!=EM_OK || ref.table_size<sizeof(EternalCommissionRewardsApi) || !ref.generation)
        return unavailable;
    const auto* table=static_cast<const EternalCommissionRewardsApi*>(ref.table);
    if (!table || table->struct_size<sizeof(*table) || table->struct_size>ref.table_size ||
        table->struct_version!=EM_STRUCT_VERSION || table->api_major!=ETERNAL_COMMISSION_REWARDS_API_MAJOR ||
        !table->read_released_terms) return unavailable;
    EwCommissionRewardTerms terms{};
    const auto status=table->read_released_terms(handbook::view(task.key),task.version,&terms);
    if (status==EM_NOT_FOUND) return "本版本未公布结构化奖励条款。";
    if (status!=EM_OK || terms.version!=task.version || handbook::bounded(terms.key)!=task.key ||
        terms.coin_minor>ETERNAL_COMMISSION_REWARD_MAX_COIN_MINOR || terms.xp>ETERNAL_COMMISSION_REWARD_MAX_XP ||
        terms.reputation>ETERNAL_COMMISSION_REWARD_MAX_REPUTATION ||
        (!terms.coin_minor && !terms.xp && !terms.reputation)) return unavailable;
    auto amount=std::to_string(terms.coin_minor/100);
    const auto remainder=terms.coin_minor%100;
    if (remainder) {
        amount+='.';
        if (remainder<10) amount+='0';
        amount+=std::to_string(remainder);
    }
    return "公开条款（不代表可领取）："+amount+" 两，经验 "+std::to_string(terms.xp)+
        "，声望 "+std::to_string(terms.reputation)+"。";
}

inline std::optional<Reply> read(Host& host,const Request& request) {
    const auto* service=api(host);
    const auto* articles=handbook::readApi(host);
    if (!service || !articles) return {};
    if (request.query==Query::Access) return Reply{};
    bool periodValid=false;
    for (const auto& period:periods) if (period.code==request.period) periodValid=true;
    if (!periodValid || (!request.key.empty() && !validKey(request.key))) return {};
    const auto key=handbook::view(request.key);
    if (request.query==Query::Catalog) {
        std::array<EwCommissionDefinition,pageSize+1> rows{};
        std::uint32_t count{};
        if (request.version || service->list_active(request.period,key,rows.data(),
            static_cast<std::uint32_t>(rows.size()),&count)!=EM_OK || count>rows.size()) return {};
        Reply result{};
        auto previous=request.key;
        for (std::uint32_t i=0;i<count;++i) {
            auto task=parse(rows[i],request.period);
            if (!task || task->key<=previous) return {};
            previous=task->key;
            result.rows.push_back(std::move(*task));
        }
        return result;
    }
    if (request.query!=Query::Definition || request.key.empty() || !request.version) return {};

    EwCommissionDefinition active{};
    const auto status=service->read_active(key,&active);
    if (status==EM_NOT_FOUND) return Reply{{},"该条悬赏已结束、撤回或不再开放。请返回查看当前列表。"};
    if (status!=EM_OK) return {};
    const auto task=parse(active,request.period);
    if (!task || task->key!=request.key) return {};
    if (task->version!=request.version) return Reply{{},"公开版本已更新，请从当前列表重新打开。"};

    std::array<char,ETERNAL_CONTENT_BODY_CAP> body{};
    EwContentSummary summary{};
    std::uint32_t length{};
    if (articles->read_published(ETERNAL_CONTENT_ACTIVITY,key,&summary,body.data(),
        static_cast<std::uint32_t>(body.size()),&length)!=EM_OK ||
        summary.version!=task->version || handbook::bounded(summary.key)!=task->key ||
        length<2 || length>body.size() || body[length-1]!=0) return {};
    std::string text(body.data(),length-1);
    for (const unsigned char c:text) if ((c<32 && c!='\n') || c==127) return {};
    EwCommissionDefinition confirmed{};
    if (service->read_active(key,&confirmed)!=EM_OK || confirmed.content.version!=task->version ||
        handbook::bounded(confirmed.content.key)!=task->key ||
        confirmed.period!=active.period || confirmed.event_kind!=active.event_kind ||
        confirmed.goal!=active.goal || confirmed.starts_at_unix_ms!=active.starts_at_unix_ms ||
        confirmed.ends_at_unix_ms!=active.ends_at_unix_ms)
        return Reply{{},"悬赏刚刚发生变化，请返回当前列表。"};
    return Reply{{},task->title+" · v"+std::to_string(task->version)+"\n目标："+eventName(task->event)+
        " "+std::to_string(task->goal)+"\n\n"+handbook::plain(std::move(text))+
        "\n\n"+rewardSummary(host,*task)+"\n进度以本人已核验记录为准。此页不登记或发奖。",true};
}

inline bool open(Player&,Invoke) noexcept;
inline void unavailable(Player& player) noexcept {
    try {player.sendMessage("悬赏堂或当前查询不可用。请从当前入口重新打开；没有登记或发放奖励。");}
    catch (...) {}
}
inline bool show(Player& player,Invoke invoke,std::string title,const Reply& reply) {
    if (reply.text.empty()) return false;
    ll::form::SimpleForm form(std::move(title),reply.text);
    form.appendButton("返回悬赏堂");
    form.sendTo(player,[invoke=std::move(invoke)](Player& sender,int choice,ll::form::FormCancelReason reason){
        if (!reason && choice==0 && !open(sender,invoke)) unavailable(sender);
    });
    return true;
}
// First by daily, weekly, event, then the catalogue's stable key order.
// Never infer a mission or reward where the current published definition is absent.
inline bool firstPublished(Player& player,Invoke invoke) noexcept {
    try {
        if(!invoke || !invoke.back || !invoke(player,{Query::Access}))return false;
        for(const auto& period:periods) {
            const auto rows=invoke(player,{Query::Catalog,period.code});
            if(!rows || rows->rows.size()>pageSize+1)return false;
            if(rows->rows.empty())continue;
            const auto& first=rows->rows.front();
            const auto detail=invoke(player,{Query::Definition,period.code,first.key,first.version});
            if(!detail || !detail->verifiedDefinition || detail->text.empty())return false;
            ll::form::SimpleForm form("第一条委托 · "+first.title,detail->text+
                "\n\n按上方目标在当前存档行动。重开本页可查本人进度；看完说明不算完成。");
            form.appendButton("查看本人已核验进度");
            form.appendButton("返回新手路线");
            const auto used=std::make_shared<std::atomic_bool>(false);
            form.sendTo(player,[invoke=std::move(invoke),used](Player& who,int pick,ll::form::FormCancelReason reason){
                try {
                    if(reason || pick<0 || pick>1 || used->exchange(true))return;
                    if(pick==1){invoke.back(who);return;}
                    const auto progress=invoke(who,{Query::Progress});
                    if(!progress || !show(who,invoke,"本人已核验进度",*progress))unavailable(who);
                }catch(...){unavailable(who);}
            });
            return true;
        }
        return false;
    }catch(...){return false;}
}
inline bool browse(Player& player,Invoke invoke,Period period,std::string after={}) noexcept {
    try {
        const auto catalog=invoke(player,{Query::Catalog,period.code,std::move(after)});
        if (!catalog || catalog->rows.size()>pageSize+1) return false;
        const bool more=catalog->rows.size()>pageSize;
        const auto shown=more?pageSize:catalog->rows.size();
        std::vector<Task> choices(catalog->rows.begin(),catalog->rows.begin()+shown);
        ll::form::SimpleForm form(period.label,shown?"仅列已发布且当前开放的定义。":"本周期暂无已发布且开放的悬赏。");
        for (const auto& task:choices) form.appendButton(task.title+" · v"+std::to_string(task.version));
        if (more) form.appendButton("下一页");
        form.appendButton("返回悬赏堂");
        form.sendTo(player,[invoke=std::move(invoke),period,choices=std::move(choices),more](
                Player& sender,int choice,ll::form::FormCancelReason reason) {
            try {
                if (reason || choice<0) return;
                const auto index=static_cast<std::size_t>(choice);
                if (index<choices.size()) {
                    const auto& picked=choices[index];
                    const auto reply=invoke(sender,{Query::Definition,period.code,picked.key,picked.version});
                    if (!reply || !show(sender,invoke,period.label,*reply)) unavailable(sender);
                } else if (more && index==choices.size()) {
                    if (!browse(sender,invoke,period,choices.back().key)) unavailable(sender);
                } else if (index==choices.size()+(more?1u:0u) && !open(sender,invoke)) unavailable(sender);
            } catch (...) {unavailable(sender);}
        });
        return true;
    } catch (...) {return false;}
}
inline bool open(Player& player,Invoke invoke) noexcept {
    try {
        if (!invoke || !invoke(player,{Query::Access})) return false;
        ll::form::SimpleForm form("江湖悬赏堂",
            "查看当前公开任务和本人已核验进度。仅展示现有记录，不代接任务或发放奖励。");
        for (const auto& period:periods) form.appendButton(period.label);
        form.appendButton("查看本人已核验进度");
        form.appendButton("查看本人悬赏奖励状态");
        form.appendButton("查看本人首领奖励状态");
        form.appendButton(invoke.back?invoke.backLabel():"关闭");
        form.sendTo(player,[invoke=std::move(invoke)](Player& sender,int choice,ll::form::FormCancelReason reason) {
            try {
                if (reason || choice<0) return;
                const auto index=static_cast<std::size_t>(choice);
                if(index==periods.size()+3 && invoke.back){invoke.back(sender);return;}
                if (index<periods.size()) {
                    if (!browse(sender,invoke,periods[index])) unavailable(sender);
                } else if (index>=periods.size() && index<periods.size()+3) {
                    const auto selected=index-periods.size();
                    const auto request=selected==0?Query::Progress:selected==1?Query::CommissionRewards:Query::BossRewards;
                    const auto title=selected==0?"本人已核验进度":selected==1?"本人悬赏奖励状态":"本人首领奖励状态";
                    const auto reply=invoke(sender,{request});
                    if (!reply || !show(sender,invoke,title,*reply)) unavailable(sender);
                }
            } catch (...) {unavailable(sender);}
        });
        return true;
    } catch (...) {return false;}
}
} // namespace eternal::adapter::commission_hall
