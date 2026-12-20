#pragma once

#include "EternalSDK/Core/phase2_abi.h"
#include "ll/api/form/CustomForm.h"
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
#include <variant>
#include <vector>

namespace eternal::adapter::contacts_panel {
enum class Section { Connected, Incoming, Outgoing, Blocked };
enum class Action {
    Lease, Home, List, Detail, OwnCode, Rotate, Invite, Accept, Decline,
    Withdraw, Remove, BlockEntry, BlockCode, Unblock, Hide, Reveal, EnablePresence, DisablePresence,
    FindName, InviteName, Nearby, InviteNearby
};
struct Request {
    Action action{Action::Home};
    Section section{Section::Connected};
    std::int64_t number{};
    std::string code{};
    std::string target{}; // Host-resolved identity captured privately by the form.
};
struct Reply {EcStatus result;std::string text;};
using Invoke=std::function<std::optional<Reply>(Player&,Request)>;
using Back=std::function<bool(Player&)>;
struct Menu {Invoke invoke;Back back;};

struct Entry {std::string_view wire;const char* title;const char* row;};
inline constexpr std::array entries{
    Entry{"connected","我的知己","知己"},Entry{"incoming","收到的书帖","收到的书帖"},
    Entry{"outgoing","发出的书帖","发出的书帖"},Entry{"blocked","避世名单","避世条目"}
};
static_assert(entries.size()==4); // Home's trailing buttons start after these four.
inline const Entry& entry(Section section) {return entries.at(static_cast<std::size_t>(section));}
inline bool validCode(std::string_view value) {
    return value.size()==32 && value.find_first_not_of("0123456789abcdef")==value.npos &&
           value.find_first_not_of('0')!=value.npos;
}
inline std::string command(const Request& r) {
    if (r.number<0 || !r.target.empty()) return {};
    constexpr std::string_view prefix="invoke life friends ";
    const auto base=std::string(prefix);
    switch (r.action) {
    case Action::Lease:return {};
    case Action::Home:return !r.number&&r.code.empty()?base+"panel home":std::string{};
    case Action::List:
    case Action::Detail:
        if (!r.code.empty() || (!r.number && r.action==Action::Detail)) return {};
        return base+(r.action==Action::List?"panel list ":"panel detail ")+
               std::string(entry(r.section).wire)+" "+std::to_string(r.number);
    case Action::Invite:
    case Action::BlockCode:
        return !r.number&&validCode(r.code)?base+(r.action==Action::Invite?"request ":"block ")+r.code:
               std::string{};
    default:break;
    }
    if (!r.code.empty()) return {};
    if (!r.number) {
        switch (r.action) {
        case Action::OwnCode:return base+"code";
        case Action::Rotate:return base+"rotate";
        case Action::Hide:return base+"hide on";
        case Action::Reveal:return base+"hide off";
        case Action::EnablePresence:return base+"presence on";
        case Action::DisablePresence:return base+"presence off";
        default:return {};
        }
    }
    const char* verb=nullptr;
    switch (r.action) {
    case Action::Accept:if (r.section==Section::Incoming) verb="accept";break;
    case Action::Decline:if (r.section==Section::Incoming) verb="reject";break;
    case Action::Withdraw:if (r.section==Section::Outgoing) verb="withdraw";break;
    case Action::Remove:if (r.section==Section::Connected) verb="unfriend";break;
    case Action::BlockEntry:if (r.section!=Section::Blocked) verb="block";break;
    case Action::Unblock:if (r.section==Section::Blocked) verb="unblock";break;
    default:break;
    }
    return verb?base+verb+" "+std::to_string(r.number):std::string{};
}

using Json=nlohmann::json;
inline std::optional<std::int64_t> number(const Json& value) {
    if (!value.is_number_integer() || (value.is_number_unsigned() &&
        value.get<std::uint64_t>()>static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())))
        return {};
    const auto result=value.get<std::int64_t>();
    return result<0?std::nullopt:std::optional<std::int64_t>{result};
}
inline std::optional<std::int64_t> number(const Json& obj,std::string_view name) {
    const auto value=obj.find(std::string(name));
    return value==obj.end()?std::nullopt:number(*value);
}
inline bool field(const Json& obj,const char* key,std::string_view expected) {
    const auto value=obj.find(key);
    return value!=obj.end() && value->is_string() && value->get_ref<const std::string&>()==expected;
}
inline std::optional<Json> read(Player& who,const Menu& menu,Request r,std::string_view type) {
    const auto reply=menu.invoke(who,std::move(r));
    if (!reply || reply->result!=EC_OK || reply->text.empty() || reply->text.size()>1024) return {};
    auto json=Json::parse(reply->text,nullptr,false);
    if (!json.is_object() || number(json,"v")!=1 || !field(json,"view",type)) return {};
    return json;
}
inline bool hasLease(Player& player,const Menu& menu) {
    const auto reply=menu.invoke(player,{Action::Lease});
    return reply && reply->result==EC_OK;
}
inline void unavailable(Player& player) noexcept {
    try {player.sendMessage("知己名录已变更或表单已失效。请从 /ecore life 重新打开。");}
    catch (...) {}
}
inline bool open(Player&,Menu) noexcept;
inline bool list(Player&,Menu,Section,std::int64_t) noexcept;
inline bool detail(Player&,Menu,Section,std::int64_t,std::int64_t) noexcept;
inline bool privacy(Player&,Menu) noexcept;
inline bool enterCode(Player&,Menu,Action) noexcept;
inline bool enterName(Player&,Menu) noexcept;

inline bool result(Player& player,Menu menu,Request request) noexcept {
    try {
        const auto reply=menu.invoke(player,std::move(request));
        if (!reply || reply->text.empty() || reply->text.size()>512 || reply->text.find("§")!=reply->text.npos ||
            std::any_of(reply->text.begin(),reply->text.end(),[](unsigned char c){return c<0x20||c==0x7f;}))
            return false;
        switch (reply->result) {
        case EC_OK:case EC_DENIED:case EC_INVALID_ARGUMENT:case EC_CONFLICT:case EC_LIMIT_EXCEEDED:break;
        default:return false;
        }
        ll::form::SimpleForm form("知己名录",reply->text);
        form.appendButton("返回知己名录");
        form.sendTo(player,[menu=std::move(menu)](Player& sender,int choice,ll::form::FormCancelReason reason) {
            try {if (!reason && choice==0 && !open(sender,menu)) unavailable(sender);}
            catch (...) {unavailable(sender);}
        });
        return true;
    } catch (...) {return false;}
}
inline bool confirm(Player& player,Menu menu,Request request,const char* button,const char* explanation) noexcept {
    try {
        if (!hasLease(player,menu)) return false;
        auto used=std::make_shared<std::atomic_bool>(false);
        ll::form::SimpleForm form(button,explanation);
        form.appendButton(button);
        form.appendButton("取消并返回");
        form.sendTo(player,[menu=std::move(menu),request=std::move(request),used=std::move(used)](
                          Player& sender,int choice,ll::form::FormCancelReason reason) {
            try {
                if (reason || (choice!=0 && choice!=1) || used->exchange(true)) return;
                const bool shown=choice==0?result(sender,menu,request):open(sender,menu);
                if (!shown) unavailable(sender);
            } catch (...) {unavailable(sender);}
        });
        return true;
    } catch (...) {return false;}
}
inline bool enterCode(Player& player,Menu menu,Action action) noexcept {
    try {
        if ((action!=Action::Invite && action!=Action::BlockCode) || !hasLease(player,menu)) return false;
        const bool blocking=action==Action::BlockCode;
        ll::form::CustomForm form(blocking?"通过知己码避世":"递出结交书帖");
        form.appendInput("friend_code","粘贴对方私下分享的 32 位小写十六进制知己码。");
        form.setSubmitButton("检查知己码");
        form.sendTo(player,[menu=std::move(menu),action](Player& sender,ll::form::CustomFormResult const& response,
                                                      ll::form::FormCancelReason reason) {
            try {
                if (reason || !response) return;
                const auto item=response->find("friend_code");
                const auto* code=item==response->end()?nullptr:std::get_if<std::string>(&item->second);
                if (!code || !validCode(*code)) {
                    if (hasLease(sender,menu)) sender.sendMessage("知己码格式不正确，请重新打开名录。");
                    else unavailable(sender);
                    return;
                }
                const bool blocking=action==Action::BlockCode;
                if (!confirm(sender,menu,{action,Section::Connected,0,*code},
                      blocking?"确认避世":"确认递出书帖",
                      blocking?"屏蔽这个知己码当前对应的人。这会关闭你们之间的待处理书帖和现有知己关系。":
                               "向这个知己码当前对应的人提交结交书帖。对方需自行接受，提交并不等于建立知己关系。"))
                    unavailable(sender);
            } catch (...) {unavailable(sender);}
        });
        return true;
    } catch (...) {return false;}
}
inline bool validName(std::string_view name) {
    return !name.empty()&&name.size()<=128&&name.front()!=' '&&name.back()!=' '&&
        name.find("§")==name.npos&&std::none_of(name.begin(),name.end(),[](unsigned char c){return c<32||c==127;});
}
inline bool enterName(Player& player,Menu menu) noexcept {
    try {
        if(!hasLease(player,menu))return false;
        auto used=std::make_shared<std::atomic_bool>(false);
        ll::form::CustomForm form("查找江湖好友");
        form.appendInput("name","输入当前在线玩家的完整游戏名称（不列出在线玩家）。");
        form.setSubmitButton("查找");
        form.sendTo(player,[menu=std::move(menu),used](Player& sender,ll::form::CustomFormResult const& response,
                ll::form::FormCancelReason reason){
            try{
                if(reason||!response||used->exchange(true)||!hasLease(sender,menu))return;
                const auto it=response->find("name");
                const auto* name=it==response->end()?nullptr:std::get_if<std::string>(&it->second);
                if(!name||!validName(*name)){sender.sendMessage("请输入完整、有效的玩家名称。");return;}
                const auto found=menu.invoke(sender,{Action::FindName,Section::Connected,0,*name});
                if(!found||found->result!=EC_OK||!validCode(found->text)){
                    sender.sendMessage("未找到可递交书帖的玩家。");return;
                }
                if(!confirm(sender,menu,{Action::InviteName,Section::Connected,0,*name,found->text},
                    "确认递出结交书帖","向刚刚核验的同一玩家递出书帖？对方必须接受才会成为知己。"))
                    unavailable(sender);
            }catch(...){unavailable(sender);}
        });
        return true;
    }catch(...){return false;}
}
inline bool nearby(Player& player,Menu menu) noexcept {
    try {
        auto reply=menu.invoke(player,{Action::Nearby});
        if(!reply||reply->result!=EC_OK||reply->text.size()>4096)return false;
        const auto rows=Json::parse(reply->text,nullptr,false);
        if(!rows.is_array()||rows.size()>6)return false;
        ll::form::SimpleForm form("附近的侠士",rows.empty()?"附近暂无可结交的侠士。":
            "仅显示 12 格内、视线可达且允许被查找的侠士。选择后还需确认。");
        std::vector<Request> invites;
        for(const auto& row:rows){
            const auto name=row.at("name").get<std::string>(),id=row.at("id").get<std::string>();
            if(!validName(name)||!validCode(id))return false;
            invites.push_back({Action::InviteNearby,Section::Connected,0,name,id});
            form.appendButton(name);
        }
        form.appendButton("返回知己名录");
        auto once=std::make_shared<std::atomic_bool>(false);
        form.sendTo(player,[menu=std::move(menu),invites=std::move(invites),once](
                Player& sender,int choice,ll::form::FormCancelReason reason){
            try {
                if(reason||choice<0||once->exchange(true))return;
                const auto index=static_cast<std::size_t>(choice);
                if(index==invites.size()){if(!open(sender,menu))unavailable(sender);return;}
                if(index>invites.size())return;
                const auto& selected=invites[index];
                const auto prompt="向「"+selected.code+"」递出结交书帖？提交时会再次核验距离、身份与隐私设置。";
                if(!confirm(sender,menu,selected,"确认递出书帖",prompt.c_str()))unavailable(sender);
            } catch(...){unavailable(sender);}
        });
        return true;
    }catch(...){return false;}
}
inline bool privacy(Player& player,Menu menu) noexcept {
    try {
        const auto json=read(player,menu,{Action::Home},"home");
        if (!json || json->size()!=8 || !json->contains("hidden") || !json->at("hidden").is_boolean() ||
            !json->contains("presence") || !json->at("presence").is_boolean())
            return false;
        const bool hidden=json->at("hidden").get<bool>();
        const bool opted=json->at("presence").get<bool>();
        std::string info=opted?"知己上线提醒：已同意。":"知己上线提醒：未同意。";
        if (hidden) info+="\n隐世期间暂停收发提醒。";
        info+="\n只有双方都同意的知己才会收到游戏内提示；不广播、不补发，也不提供在线名单。";
        ll::form::SimpleForm form("知己隐私",info);
        form.appendButton(hidden?"关闭隐世偏好":"开启隐世偏好");
        form.appendButton(opted?"关闭知己上线互相提醒":"开启知己上线互相提醒");
        form.appendButton("重新生成我的知己码");
        form.appendButton("按知己码加入避世名单");
        form.appendButton("返回知己名录");
        form.sendTo(player,[menu=std::move(menu),hidden,opted](Player& sender,int choice,ll::form::FormCancelReason reason) {
            try {
                if (reason) return;
                bool shown=false;
                switch (choice) {
                case 0:shown=confirm(sender,menu,{hidden?Action::Reveal:Action::Hide},
                    hidden?"确认关闭隐世偏好":"确认开启隐世偏好",
                    hidden?"若已经同意上线提醒，关闭隐世后会恢复双向提醒。":
                           "开启隐世会暂停收发上线提醒，不会改变已经保存的同意设置。");break;
                case 1:shown=confirm(sender,menu,{opted?Action::DisablePresence:Action::EnablePresence},
                    opted?"确认关闭上线提醒":"确认开启上线提醒",
                    opted?"你不会再收到提醒，其他知己也不会收到你的上线提示。":
                          "同样同意且未隐世、未屏蔽的在线知己会收到你真实上线的游戏内提示。你也会收到他们的提示。可随时关闭。");break;
                case 2:shown=confirm(sender,menu,{Action::Rotate},"确认换码",
                    "旧知己码将失效；已发送书帖与已有知己关系不会被清空。");break;
                case 3:shown=enterCode(sender,menu,Action::BlockCode);break;
                case 4:shown=open(sender,menu);break;
                default:return;
                }
                if (!shown) unavailable(sender);
            } catch (...) {unavailable(sender);}
        });
        return true;
    } catch (...) {return false;}
}
inline bool detail(Player& player,Menu menu,Section section,std::int64_t id,std::int64_t cursor) noexcept {
    try {
        const auto page=read(player,menu,{Action::Detail,section,id},"detail");
        if (!page || page->size()!=4 || number(*page,"id")!=id || !field(*page,"section",entry(section).wire))
            return false;
        struct Choice {Action action;const char* title;const char* explanation;};
        std::array<Choice,3> choices{};
        std::size_t count=0;
        const auto add=[&](Action action,const char* title,const char* explanation) {
            choices[count++]={action,title,explanation};
        };
        switch(section) {
        case Section::Incoming:
            add(Action::Accept,"接受结交","确认双方建立知己关系？不会共享资产、宅地权限或在线状态。");
            add(Action::Decline,"谢绝书帖","只拒绝当前书帖，不会屏蔽对方。");
            break;
        case Section::Outgoing:add(Action::Withdraw,"撤回书帖","撤回仍未被接受的结交书帖。");break;
        case Section::Connected:add(Action::Remove,"解除知己关系","双方知己关系结束，不会修改已独立授予的宅地权限。");break;
        case Section::Blocked:add(Action::Unblock,"解除避世","只解除本人的屏蔽，不恢复旧书帖或知己关系。");break;
        }
        if (section!=Section::Blocked)
            add(Action::BlockEntry,"加入避世名单","屏蔽这条记录对应的人，并关闭你们的待处理书帖和知己关系。");
        ll::form::SimpleForm form(std::string(entry(section).row)+" #"+std::to_string(id),
                                  "仅展示本人有权查看的编号。不展示对方知己码或在线状态。");
        for (std::size_t i=0;i<count;++i) form.appendButton(choices[i].title);
        form.appendButton("返回列表");
        form.sendTo(player,[menu=std::move(menu),section,id,cursor,choices,count](
                          Player& sender,int choice,ll::form::FormCancelReason reason) {
            try {
                if (reason || choice<0 || static_cast<std::size_t>(choice)>count) return;
                if (static_cast<std::size_t>(choice)==count) {
                    if (!list(sender,menu,section,cursor)) unavailable(sender);
                    return;
                }
                const auto chosen=choices[static_cast<std::size_t>(choice)];
                if (!confirm(sender,menu,{chosen.action,section,id},chosen.title,chosen.explanation))
                    unavailable(sender);
            } catch (...) {unavailable(sender);}
        });
        return true;
    } catch (...) {return false;}
}
inline bool list(Player& player,Menu menu,Section section,std::int64_t cursor) noexcept {
    try {
        const auto json=read(player,menu,{Action::List,section,cursor},"list");
        if (!json || json->size()!=5 || !field(*json,"section",entry(section).wire)) return false;
        const auto next=number(*json,"next");
        const auto rows=json->find("ids");
        constexpr std::size_t limit=8;
        if (!next || rows==json->end() || !rows->is_array() || rows->size()>limit) return false;
        std::array<std::int64_t,limit> ids{};
        std::size_t shown=0;
        ll::form::SimpleForm form(entry(section).title,rows->empty()?"本页没有记录。":"按最新编号排序。");
        for (const auto& value:*rows) {
            const auto id=number(value);
            if (!id || !*id || (cursor&&*id>=cursor) || (shown&&*id>=ids[shown-1])) return false;
            ids[shown++]=*id;
            form.appendButton(std::string(entry(section).row)+" #"+std::to_string(*id));
        }
        if (*next) {
            if (shown!=limit || *next!=ids[shown-1]) return false;
            form.appendButton("更早的记录");
        }
        if (cursor) form.appendButton("回到最新");
        form.appendButton("返回知己名录");
        form.sendTo(player,[menu=std::move(menu),section,cursor,ids,shown,later=*next](
                          Player& sender,int choice,ll::form::FormCancelReason reason) {
            try {
                if (reason || choice<0) return;
                const auto selected=static_cast<std::size_t>(choice);
                bool opened=false;
                const auto latestIndex=shown+(later?1u:0u);
                const auto homeIndex=latestIndex+(cursor?1u:0u);
                if (selected<shown) opened=detail(sender,menu,section,ids[selected],cursor);
                else if (later && selected==shown) opened=list(sender,menu,section,later);
                else if (cursor && selected==latestIndex) opened=list(sender,menu,section,0);
                else if (selected==homeIndex) opened=open(sender,menu);
                else return;
                if (!opened) unavailable(sender);
            } catch (...) {unavailable(sender);}
        });
        return true;
    } catch (...) {return false;}
}
inline bool open(Player& player,Menu menu) noexcept {
    try {
        const auto json=read(player,menu,{Action::Home},"home");
        if (!json || json->size()!=8 || !json->contains("hidden") || !json->at("hidden").is_boolean() ||
            !json->contains("presence") || !json->at("presence").is_boolean())
            return false;
        ll::form::SimpleForm form("知己名录","书帖需双方同意。请只向相识的人分享自己的知己码。");
        for (const auto& section:entries) {
            const auto count=number(*json,section.wire);
            if (!count || *count>1000) return false;
            form.appendButton(std::string(section.title)+"（"+std::to_string(*count)+"）");
        }
        form.appendButton("查看或生成我的知己码");
        form.appendButton("凭知己码递出书帖");
        form.appendButton("按完整名称查找在线侠士");
        form.appendButton("查找附近的侠士");
        form.appendButton("隐世与知己码设置");
        form.appendButton("返回江湖档案");
        form.sendTo(player,[menu=std::move(menu)](Player& sender,int choice,ll::form::FormCancelReason reason) {
            try {
                if (reason || choice<0) return;
                bool opened=false;
                if (static_cast<std::size_t>(choice)<entries.size())
                    opened=list(sender,menu,static_cast<Section>(choice),0);
                else {
                    switch (choice) {
                    case 4:opened=result(sender,menu,{Action::OwnCode});break;
                    case 5:opened=enterCode(sender,menu,Action::Invite);break;
                    case 6:opened=enterName(sender,menu);break;
                    case 7:opened=nearby(sender,menu);break;
                    case 8:opened=privacy(sender,menu);break;
                    case 9:opened=menu.back&&menu.back(sender);break;
                    default:return;
                    }
                }
                if (!opened) unavailable(sender);
            } catch (...) {unavailable(sender);}
        });
        return true;
    } catch (...) {return false;}
}
} // namespace eternal::adapter::contacts_panel
