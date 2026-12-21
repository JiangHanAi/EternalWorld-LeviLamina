#pragma once
#include "ContentHandbook.hpp"
#include "EternalSDK/Content/event_ticket_abi.h"
#include "ll/api/form/CustomForm.h"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <bcrypt.h>
#include <array>
#include <atomic>
#include <memory>
#include <optional>
#include <variant>
#pragma comment(lib, "bcrypt.lib")
namespace eternal::adapter::event_pass {
struct Service {const EwEventTicketApi* api{};uint64_t generation{};};
inline Service service(eternal::host::Host& host){
    EmServiceRequest req{sizeof(req),EM_STRUCT_VERSION,handbook::view(EW_EVENT_TICKET_SERVICE),1,0,0,0};
    EmServiceReference ref{sizeof(ref),EM_STRUCT_VERSION};
    if(host.queryService(req,ref)!=EM_OK||!ref.generation||ref.table_size<sizeof(EwEventTicketApi))return {};
    auto* api=static_cast<const EwEventTicketApi*>(ref.table);
    if(!api||api->struct_size!=sizeof(*api)||api->struct_version!=EM_STRUCT_VERSION||
       api->api_major!=1||api->api_minor!=0||!api->use||!api->mine)return {};
    return {api,ref.generation};
}
// Only the normalized digest crosses the private Host -> Content interface.
inline std::optional<std::string> digestCode(std::string_view input) {
    if(input.size()!=32)return {};
    std::array<UCHAR,32> normalized{}, bytes{};
    for(size_t i=0;i<input.size();++i){
        auto c=input[i];if(c>='a'&&c<='f')c=static_cast<char>(c-'a'+'A');
        if(!(c>='0'&&c<='9')&&!(c>='A'&&c<='F'))return {};
        normalized[i]=static_cast<UCHAR>(c);
    }
    BCRYPT_ALG_HANDLE h{};
    if(BCryptOpenAlgorithmProvider(&h,BCRYPT_SHA256_ALGORITHM,nullptr,0)!=0)return {};
    const auto ok=BCryptHash(h,nullptr,0,normalized.data(),static_cast<ULONG>(normalized.size()),bytes.data(),static_cast<ULONG>(bytes.size()));
    BCryptCloseAlgorithmProvider(h,0);SecureZeroMemory(normalized.data(),normalized.size());if(ok!=0)return {};
    constexpr char hex[]="0123456789abcdef";std::string out;out.reserve(64);
    for(auto b:bytes){out.push_back(hex[b>>4]);out.push_back(hex[b&15]);}
    return out;
}
inline std::string key(const EwTicketRow& row){
    const auto text=handbook::bounded(row.key);
    if(text.empty()||text.size()>48||text.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789-_")!=text.npos)return {};
    return text;
}
using Submit=std::function<void(Player&,std::string_view)>;
inline bool show(Player& player,const Service& svc,EcPlayerId who,Submit submit){
    std::array<EwTicketRow,EW_EVENT_TICKET_ROWS> rows{};uint32_t count{};
    if(!svc.api||svc.api->mine(who,rows.data(),static_cast<uint32_t>(rows.size()),&count)!=EM_OK||count>rows.size())return false;
    std::string caption="报名只登记本人参加活动，不发银两、经验或物品。\n最近的本人报名：";
    if(!count)caption+="暂无。";
    for(uint32_t i=0;i<count;++i){
        auto id=key(rows[i]);if(id.empty()||!rows[i].version||!rows[i].seats)return false;
        caption+="\n"+id+" v"+std::to_string(rows[i].version)+" · "+std::to_string(rows[i].seats)+" 个名额";
    }
    ll::form::CustomForm form("我的活动报名券");
    form.appendLabel(caption);
    form.appendInput("code","输入 32 位活动券码（不要发在聊天里），留空不报名");
    form.setSubmitButton("确认本人报名");
    auto once=std::make_shared<std::atomic_bool>(false);
    form.sendTo(player,[submit=std::move(submit),once](Player& sender,const ll::form::CustomFormResult& response,ll::form::FormCancelReason reason){
        try{
            if(once->exchange(true)||reason||!response)return;
            auto entry=response->find("code");if(entry==response->end())return;
            const auto* raw=std::get_if<std::string>(&entry->second);
            if(!raw||raw->empty())return;
            const auto digest=digestCode(*raw);if(!digest){sender.sendMessage("券码格式不正确，需要 32 位十六进制字符。");return;}
            submit(sender,*digest);
        }catch(...){}
    });
    return true;
}
inline void result(Player& player,uint32_t state,const EwTicketRow& row){
    switch(state){
    case EW_TICKET_REGISTERED:case EW_TICKET_ALREADY:{
        const auto id=key(row);if(id.empty()||!row.version)break;
        player.sendMessage((state==EW_TICKET_ALREADY?"你已用过这张券，不重复占用名额：":"报名已登记：")+id+" v"+std::to_string(row.version));return;}
    case EW_TICKET_PERSON_LIMIT:player.sendMessage("本人已达到这次活动的名额上限。");return;
    case EW_TICKET_FULL:player.sendMessage("本次活动名额已满。");return;
    case EW_TICKET_INVALID:player.sendMessage("未能报名：券码无效、未到时间、已过期，或原活动已下架。");return;
    case EW_TICKET_BUSY:player.sendMessage("活动登记簿正忙；稍后重新打开，先看本人报名。");return;
    }
    player.sendMessage("结果未确认；请重新打开，先查看本人报名记录。");
}
} // namespace eternal::adapter::event_pass
