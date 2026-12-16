#pragma once

#include "ll/api/form/SimpleForm.h"
#include "mc/world/actor/player/Player.h"
#include <nlohmann/json.hpp>
#include <array>
#include <atomic>
#include <charconv>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace eternal::adapter::commerce_audit {
using Json=nlohmann::json;
enum class Section : std::size_t { Intake, Parcel };
inline constexpr std::array<std::string_view,2> names{"intake","parcel"};
inline constexpr std::array<const char*,2> titles{"暂存入库复核","包裹发放复核"};
inline constexpr std::size_t pageLimit=6,historyLimit=16;
struct Request {
    Section section{Section::Intake};
    std::int64_t before{};
    std::string reference;
    std::int64_t attempt{};
};
struct Page {
    Section section{Section::Intake};
    std::int64_t before{};
    std::vector<std::int64_t> history;
};
using Read=std::function<std::optional<std::string>(Player&,const Request&)>;

inline bool validReference(Section section,std::string_view ref) {
    if(section==Section::Intake)
        return ref.starts_with("native:")&&ref.size()==39&&
               ref.substr(7).find_first_not_of("0123456789abcdef")==ref.npos;
    if(section!=Section::Parcel||ref.empty()||ref.front()<'1'||ref.front()>'9')return false;
    std::int64_t id{};
    const auto parsed=std::from_chars(ref.data(),ref.data()+ref.size(),id);
    return parsed.ec==std::errc{}&&parsed.ptr==ref.data()+ref.size()&&id>0;
}
inline std::string nativeReadCommand(const Request& request) {
    const auto section=static_cast<std::size_t>(request.section);
    if(section>=names.size()||request.before<0)return {};
    auto command="invoke commerce delivery audit "+std::string(names[section])+" ";
    if(request.reference.empty())
        return request.attempt==0?command+"list "+std::to_string(request.before):std::string{};
    if(request.before||!validReference(request.section,request.reference))return {};
    if(request.section==Section::Intake)
        return request.attempt==0?command+"detail "+request.reference:std::string{};
    if(request.attempt<=0)return {};
    return command+"detail "+request.reference+" "+std::to_string(request.attempt);
}
inline std::optional<std::int64_t> integer(const Json& value,const char* key) {
    const auto field=value.find(key);
    if(field==value.end()||!field->is_number_integer())return {};
    if(field->is_number_unsigned()&&field->get<std::uint64_t>()>
       static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()))return {};
    return field->get<std::int64_t>();
}
inline std::optional<std::string_view> text(const Json& value,const char* key) {
    const auto field=value.find(key);
    if(field==value.end()||!field->is_string())return {};
    return field->get_ref<const std::string&>();
}
inline bool itemId(std::string_view item) {
    return !item.empty()&&item.size()<=96&&
           item.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_:./-")==item.npos;
}
inline std::optional<Json> payload(Player& player,const Read& read,const Request& request,bool detail) {
    if(!read||player.isSimulated())return {};
    const auto raw=read(player,request);
    if(!raw||raw->empty()||raw->size()>8192)return {};
    auto json=Json::parse(*raw,nullptr,false);
    const auto index=static_cast<std::size_t>(request.section);
    if(index>=names.size()||!json.is_object()||integer(json,"v")!=(detail?3:1)||
       text(json,"mode")!=std::string_view(detail?"detail":"list")||
       text(json,"section")!=names[index])return {};
    return json;
}
inline void unavailable(Player& player) noexcept {
    try {player.sendMessage("待核验记录已变更或服主会话不可用；请重新打开审核台。");}
    catch(...) {}
}
inline bool open(Player&,Read,Page page={}) noexcept;

inline bool detail(Player& player,Read read,Page page,Request request) noexcept {
    try {
        const auto dto=payload(player,read,request,true);
        if(!dto||(dto->size()!=14&&dto->size()!=15)||text(*dto,"ref")!=std::string_view(request.reference)||
           integer(*dto,"attempt")!=request.attempt)return false;
        const auto item=text(*dto,"item"),observation=text(*dto,"observation"),hash=text(*dto,"payloadHash");
        const auto attemptHash=text(*dto,"attemptHash");
        const auto beforeHash=text(*dto,"beforeHash"),afterHash=text(*dto,"afterHash");
        const auto logged=integer(*dto,"loggedAtMs"),count=integer(*dto,"quantity"),slot=integer(*dto,"slot");
        if(!item||!itemId(*item)||!observation||!hash||!logged||*logged<0||
           !count||*count<0||*count>64||!slot)return false;
        const auto validHash=[](std::string_view value){
            return value.size()==64&&value.find_first_not_of("0123456789abcdef")==value.npos;
        };
        if(!validHash(*hash)||!attemptHash||!validHash(*attemptHash)||!beforeHash||!afterHash)return false;
        const bool intake=request.section==Section::Intake;
        const auto sourceWorld=text(*dto,"sourceWorld");
        if(dto->size()==15&&(!intake||!sourceWorld||sourceWorld->size()!=32||
           sourceWorld->find_first_not_of('0')==sourceWorld->npos||
           sourceWorld->find_first_not_of("0123456789abcdef")!=sourceWorld->npos))return false;
        const bool plan=intake?(!beforeHash->empty()||!afterHash->empty()):*slot>=0;
        if((request.section==Section::Intake&&(*slot<0||*slot>8))||
           (request.section==Section::Parcel&&(*slot< -1||*slot>35))||
           (plan&&(!validHash(*beforeHash)||!validHash(*afterHash)||*beforeHash==*afterHash))||
           (intake&&plan&&(*beforeHash!=*hash||!*count))||
           (!plan&&(!beforeHash->empty()||!afterHash->empty())))return false;
        std::string content="单号："+request.reference+"\n物品："+std::string(*item);
        if(*count)content+=" × "+std::to_string(*count);
        if(sourceWorld)content+="\n只核验此隔离存档："+std::string(*sourceWorld);
        if(plan&&!intake)content+="\n计划发放槽位（从 0 计）："+std::to_string(*slot);
        else if(*slot>=0)content+="\n原槽位（从 0 计）："+std::to_string(*slot);
        if(request.attempt)content+="\n发放尝试："+std::to_string(request.attempt);
        if(*observation=="memory")content+="\n现场记录：仅观察到内存背包变化";
        else if(*observation=="legacy")content+="\n现场记录：旧记录缺少存档证明";
        else if(*observation=="uncertain")content+="\n现场记录：实际变更未确认";
        else return false;
        content+="\n记录时间（UTC 毫秒）："+std::to_string(*logged);
        if(intake&&plan){
            content+="\n扣取前：整叠物品 SHA-256\n"+std::string(*beforeHash)+
                     "\n预期扣取后：原槽为空 SHA-256\n"+std::string(*afterHash)+
                     "\n原槽为空不等于物品已扣除。须排除换槽或物品转移。";
        } else {
            content+="\n托管副本 SHA-256（仅供对照）：\n"+std::string(*hash);
            if(plan)content+="\n计划：空槽 SHA-256\n"+std::string(*beforeHash)+
                             "\n计划：物品 SHA-256\n"+std::string(*afterHash);
        }
        if(plan)content+="\n以上是交割前记录的线索，不证明已经保存。";
        content+="\n本次尝试校验码（不是存档证据）：\n"+std::string(*attemptHash);
        content+="\n\n本页不读取玩家存档，也不是存档证据。只有核对真实保存记录或重载结果后，"
                 "才可在审核指令中填写该次独立证据编号和本次校验码。不确定时保留待核验。";
        ll::form::SimpleForm form("存档复核线索 · 只读",content);
        form.appendButton("返回队列");
        form.appendButton("关闭");
        auto used=std::make_shared<std::atomic_bool>(false);
        form.sendTo(player,[read=std::move(read),page=std::move(page),used](
                    Player& sender,int selection,ll::form::FormCancelReason cancel){
            if(used->exchange(true)||cancel||selection!=0)return;
            if(!open(sender,read,page))unavailable(sender);
        });
        return true;
    } catch(...) {return false;}
}
inline bool open(Player& player,Read read,Page page) noexcept {
    try {
        const auto index=static_cast<std::size_t>(page.section);
        if(index>=names.size()||page.before<0)return false;
        const auto dto=payload(player,read,{page.section,page.before,{},0},false);
        if(!dto||dto->size()!=5)return false;
        const auto next=integer(*dto,"next");
        const auto rows=dto->find("rows");
        if(!next||*next<0||rows==dto->end()||!rows->is_array()||rows->size()>pageLimit)return false;
        ll::form::SimpleForm form(titles[index],
            rows->empty()?"本页没有待核验记录。":"选择单据查看存档复核线索。此审核台只读，不提交结论。");
        std::vector<Request> records;
        auto previous=page.before;
        for(const auto& row:*rows){
            if(!row.is_object()||row.size()!=4)return false;
            const auto cursor=integer(row,"cursor"),attempt=integer(row,"attempt");
            const auto ref=text(row,"ref"),item=text(row,"item");
            if(!cursor||*cursor<=0||(previous&&*cursor>=previous)||!attempt||!ref||
               !validReference(page.section,*ref)||!item||!itemId(*item))return false;
            if((page.section==Section::Intake&&*attempt!=0)||
               (page.section==Section::Parcel&&(*attempt<=0||*ref!=std::to_string(*cursor))))return false;
            previous=*cursor;
            records.push_back({page.section,0,std::string(*ref),*attempt});
            auto title=std::string(*item)+" ｜ "+std::string(*ref);
            if(*attempt)title+=" / 尝试 "+std::to_string(*attempt);
            form.appendButton(title);
        }
        if(*next&&(records.size()!=pageLimit||*next!=previous))return false;
        std::vector<Page> nav;
        const auto other=1-index;
        nav.push_back({static_cast<Section>(other),0,{}});
        form.appendButton(titles[other]);
        if(!page.history.empty()){
            auto back=page;
            back.before=back.history.back();back.history.pop_back();
            nav.push_back(std::move(back));
            form.appendButton("上一页");
        }
        if(*next){
            auto after=page;
            if(after.history.size()>=historyLimit)after.history.erase(after.history.begin());
            after.history.push_back(page.before);after.before=*next;
            nav.push_back(std::move(after));
            form.appendButton("下一页");
        }
        nav.push_back({page.section,0,{}});
        form.appendButton(page.before?"返回最新":"刷新");
        form.appendButton("关闭");
        auto used=std::make_shared<std::atomic_bool>(false);
        form.sendTo(player,[read=std::move(read),page=std::move(page),records=std::move(records),
                            nav=std::move(nav),used](Player& sender,int selection,ll::form::FormCancelReason cancel){
            if(used->exchange(true)||cancel||selection<0)return;
            const auto chosen=static_cast<std::size_t>(selection);
            if(chosen<records.size()){
                if(!detail(sender,read,page,records[chosen]))unavailable(sender);
            } else if(chosen-records.size()<nav.size()&&!open(sender,read,nav[chosen-records.size()])) {
                unavailable(sender);
            }
        });
        return true;
    } catch(...) {return false;}
}
} // namespace eternal::adapter::commerce_audit
