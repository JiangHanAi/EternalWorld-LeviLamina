#include "EternalSDK/Core/Phase2Client.hpp"
#include "EternalSDK/Content/content_abi.h"
#include "EternalSDK/Content/commissions_abi.h"
#include "EternalSDK/UI/management_panel.hpp"
#include "domain/Journal.hpp"
#include <sqlite3.h>
#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cstring>
#include <iterator>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace {
using namespace eternal::management;
using namespace eternal::sdk;
using View = std::string_view;
namespace wire = eternal::management::panel_contract;
static_assert(wire::version==5, "Update Management panel JSON when its wire version changes");
constexpr uint64_t caps=EC_MODULE_CAP_PLAYER_READ;
const EmDependency dependencies[]{
    {sizeof(EmDependency),EM_STRUCT_VERSION,view("core"),{0,1,0,0},caps,0,0},
    {sizeof(EmDependency),EM_STRUCT_VERSION,view("content"),{0,1,0,0},0,EM_DEPENDENCY_OPTIONAL,0}};
const EmModuleDescriptor descriptor{
    sizeof(EmModuleDescriptor),EM_STRUCT_VERSION,view("management"),view("JiangHuWorldManagement"),
    {0,1,0,0},EM_ABI_MAJOR,EM_ABI_MINOR,EM_HOST_LOGGING|EM_HOST_SERVICES,0,0,dependencies,2,0,{0,0}};
EmHostContext host{};
Phase2Client core;
std::unique_ptr<Journal> journal;
bool loaded{}, enabled{};
constexpr View routeName="cases";
enum class ReviewChannel { Command, Panel };
struct Review {
    Number id, latestEvent;
    std::string state, owner, code, verdict;
    uint64_t session, permissionRevision, identityRevision, targetRoleRevision, moduleGeneration;
    std::chrono::steady_clock::time_point expires;
    ReviewChannel channel;
};
struct ReviewExpired {};
// At most one live Owner review; issuing another preview invalidates the old one.
std::optional<Review> review;
struct WithdrawalReview {
    Number id;
    std::string actor, code;
    uint64_t session, permission, identity, module;
    std::chrono::steady_clock::time_point expires;
};
std::vector<WithdrawalReview> withdrawalReviews;
// A filing confirmation carries no mutable case fields. The caller can only
// confirm one exact, role-checked draft; drafts are never audit records.
struct FilingDraft {
    std::string actor, code, target, kind, reason;
    Number delta;
    uint64_t session, permission, identity, targetRole, module;
    std::chrono::steady_clock::time_point expires;
};
std::vector<FilingDraft> filingDrafts;

EcUtf8View bytes(View s) { return {s.data(),static_cast<uint32_t>(s.size()),0}; }
bool equal(EcId128 a,EcId128 b) { return a.low==b.low && a.high==b.high; }
bool zero(EcId128 a) { return !a.low && !a.high; }
std::string key(EcId128 id) {
    constexpr char hex[]="0123456789abcdef";
    std::string result(32,'0');
    for (int i=0;i<16;++i) {
        result[i]=hex[(id.high>>(4*(15-i)))&15];
        result[i+16]=hex[(id.low>>(4*(15-i)))&15];
    }
    return result;
}
EcPlayerId playerId(View s) {
    if (s.starts_with("player_")) s.remove_prefix(7);
    if (s.size()!=32) throw Fault::Invalid;
    EcPlayerId player{};
    auto first=std::from_chars(s.data(),s.data()+16,player.high,16);
    auto second=std::from_chars(s.data()+16,s.data()+32,player.low,16);
    if (first.ec!=std::errc{} || second.ec!=std::errc{} || first.ptr!=s.data()+16 ||
        second.ptr!=s.data()+32 || zero(player)) throw Fault::Invalid;
    return player;
}
Number number(View s,bool positive=true) {
    if (s.empty() || s.size()>20) throw Fault::Invalid;
    Number value{};
    auto parsed=std::from_chars(s.data(),s.data()+s.size(),value);
    if (parsed.ec!=std::errc{} || parsed.ptr!=s.data()+s.size() || (positive && value<=0))
        throw Fault::Invalid;
    return value;
}
View word(View& args) {
    auto end=args.find(' ');
    auto token=args.substr(0,end);
    args=end==args.npos ? View{} : args.substr(end+1);
    if (token.empty()) throw Fault::Invalid;
    return token;
}
EcStatus reply(EcUtf8Buffer* out,View text,EcStatus code=EC_OK) noexcept {
    if (!out || !out->data || text.size()>=out->capacity) return EC_BUFFER_TOO_SMALL;
    std::memcpy(out->data,text.data(),text.size());
    out->data[text.size()]='\0';
    out->required=static_cast<uint32_t>(text.size()+1);
    return code;
}
struct AuthFailure { EcStatus status; };
EcPhase2RoleSnapshot roles(const EcPhase2Invocation& inv,EcPlayerId player) {
    EcPhase2InvocationAuthorization auth{};
    auth.invocation=inv.invocation;
    auth.target=player;
    auth.operation=EC_P2_OP_ROLE_READ;
    EcPhase2InvocationGrant grant{};
    auto status=core.authorize(auth,grant);
    if (status!=EC_OK) throw AuthFailure{status};
    if (!equal(grant.subject,inv.subject) || grant.caller_generation!=inv.module_generation ||
        zero(grant.capability)) throw Fault::Forbidden;
    EcPhase2QueryRequest request{};
    request.meta.capability=grant.capability;
    request.target=player;
    EcPhase2RoleSnapshot snapshot{};
    status=core.roles(request,snapshot);
    if (status!=EC_OK) throw AuthFailure{status};
    if (!equal(snapshot.player_id,player) || snapshot.reserved0 || snapshot.reserved1 ||
        (snapshot.role_mask&~EC_P2_ROLE_ALL) ||
        (equal(player,inv.subject) && snapshot.role_revision!=inv.permission_revision))
        throw Fault::Forbidden;
    return snapshot;
}
uint64_t targetRevision(const EcPhase2Invocation& inv,EcPlayerId target,bool owner) {
    if (equal(inv.subject,target)) throw Fault::Forbidden;
    auto result=roles(inv,target);
    if ((result.role_mask&EC_P2_ROLE_OWNER) || (!owner && (result.role_mask&EC_P2_ROLE_ADMINISTRATOR)))
        throw Fault::Forbidden;
    return result.role_revision;
}
std::string summary(const Case& c) {
    std::string value="#"+std::to_string(c.id)+" "+c.kind+" ["+c.state+"]";
    if (c.delta) value+=" "+std::to_string(c.delta)+(c.kind=="coin"?" 分":" 点");
    return value;
}
std::string details(const Case& c,View viewer) {
    auto text=summary(c)+" ｜ "+(c.requester==viewer?"本人提交":"他人提交")+" ｜ 原因："+c.reason;
    return text+journal->history(c.id,viewer);
}
std::string confirmationCode() {
    static_assert(wire::reviewCodeLength%2==0);
    std::array<unsigned char,wire::reviewCodeLength/2> random{};
    sqlite3_randomness(static_cast<int>(random.size()),random.data());
    if (std::all_of(random.begin(),random.end(),[](auto c){return c==0;})) throw Fault::Storage;
    constexpr char digits[]="0123456789abcdef";
    std::string code;
    for (auto byte:random) { code+=digits[byte>>4]; code+=digits[byte&15]; }
    return code;
}
bool mirrorChange(const Change& result,bool warningReminder=true) {
    const auto batch=journal->flushAudit();
    if (!batch) host.log(host.instance,EM_LOG_ERROR,view("Management journal committed; file mirror pending"));
    if (warningReminder && !result.replay && (result.state=="unread" || result.state=="appealed"))
        host.log(host.instance,EM_LOG_WARNING,view("Management warning requires review; see management cases alerts"));
    return batch && batch->caughtUp;
}
void flushLifecycleAudit(Journal& source) {
    const auto batch=source.flushAudit();
    if (!batch || !batch->caughtUp)
        host.log(host.instance,EM_LOG_WARNING,view("Management audit mirror pending; Owner may retry batches"));
}
EcStatus syncAudit(EcUtf8Buffer* out) {
    const auto batch=journal->flushAudit();
    if (!batch) {
        host.log(host.instance,EM_LOG_WARNING,view("Management audit mirror retry failed; cursor not confirmed advanced"));
        return reply(out,"审计镜像恢复失败，未确认游标已推进；请检查服务器日志存储后再试。案件未改变。",EC_STORAGE_FAILURE);
    }
    if (!batch->appended) return reply(out,"没有待同步的审计事件。案件未改变。");
    auto result="已补写 "+std::to_string(batch->appended)+" 条审计事件。";
    result+=batch->caughtUp?"待同步队列已清空。":"仍有待同步事件，可再次运行本命令。";
    return reply(out,result+"案件未改变。");
}
EcStatus changed(const Change& result,EcUtf8Buffer* out) {
    const bool mirrored=mirrorChange(result);
    auto response="案件 #"+std::to_string(result.id)+" ["+result.state+"]";
    if (result.state=="approved") response+=" ｜ 仅记录审批，未执行封禁或调整数值";
    if (!mirrored) response+=" ｜ 审计文件待同步，不要重复提交";
    return reply(out,response);
}

// Case viewer protocol. JSON response fields are presentation data only.
// They are never interpreted as Native command text.
std::string jsonText(View text) {
    std::string result;
    result.reserve(text.size()+2);
    result+='"';
    for (unsigned char c:text) {
        if (c=='"' || c=='\\') { result+='\\'; result+=static_cast<char>(c); }
        else if (c=='\n') result+="\\n";
        else if (c<' ') { result+=' '; }
        else result+=static_cast<char>(c);
    }
    result+='"';
    return result;
}

struct PanelSection { View id; Inbox inbox; };
constexpr std::array panelSections{
    PanelSection{"mine",Inbox::Personal}, PanelSection{"alerts",Inbox::Alerts},
    PanelSection{"pending",Inbox::Pending}, PanelSection{"decisions",Inbox::Decisions}};

bool panelAllows(Inbox view,const Case& row,View actor) {
    if (view==Inbox::Personal) return row.player==actor && row.kind=="warning";
    if (view==Inbox::Pending) return row.state=="pending";
    if (view==Inbox::Alerts)
        return row.kind=="warning" && (row.state=="unread" || row.state=="appealed" || row.state=="acknowledged");
    return row.state=="rejected" || row.state=="approved" || row.state=="withdrawn" ||
           row.state=="upheld" || row.state=="dismissed";
}

View kindLabel(View kind) {
    if (kind=="warning") return "江湖戒律";
    if (kind=="ban") return "封禁申请";
    if (kind=="unban") return "解封申请";
    if (kind=="coin") return "银两调整";
    if (kind=="reputation") return "声望调整";
    return "经验调整";
}

View stateLabel(View state) {
    if (state=="unread") return "未读";
    if (state=="acknowledged") return "已签收";
    if (state=="appealed") return "申诉待复核";
    if (state=="dismissed") return "已撤销警示";
    if (state=="upheld") return "已维持警示";
    if (state=="approved") return "审批通过（未执行）";
    if (state=="rejected") return "申请驳回";
    if (state=="withdrawn") return "申请撤回";
    return "待审批";
}

std::string panelLabel(const Case& row) {
    auto value="#"+std::to_string(row.id)+" ";
    value+=kindLabel(row.kind);
    value+=" · ";
    value+=stateLabel(row.state);
    return value;
}

template<class Api> struct Source {
    const Api* table{};
    EmStatus status{EM_NOT_READY};
};

template<class Api>
Source<Api> lookup(View id,uint32_t major,uint32_t minor) {
    const EmServiceRequest request{sizeof(EmServiceRequest),EM_STRUCT_VERSION,view(id),major,minor,0,0};
    auto info=output<EmServiceReference>();
    const auto status=host.query_service(host.instance,&request,&info);
    if (status!=EM_OK) return {nullptr,status};
    if (!info.table || !info.generation || info.reserved || info.struct_size!=sizeof(info) ||
        info.struct_version!=EM_STRUCT_VERSION || info.api_major!=major || info.api_minor<minor ||
        info.table_size<sizeof(Api)) return {nullptr,EM_ABI_MISMATCH};
    const auto* result=static_cast<const Api*>(info.table);
    if (result->struct_size<sizeof(Api) || result->struct_size>info.table_size ||
        result->struct_version!=EM_STRUCT_VERSION || result->api_major!=major ||
        result->api_minor<minor) return {nullptr,EM_ABI_MISMATCH};
    return {result,EM_OK};
}

View sourceState(EmStatus status) {
    if (status==EM_NOT_FOUND) return "服务未启用";
    if (status==EM_ABI_MISMATCH) return "服务版本不兼容";
    return "暂不可读取";
}
std::string boundedCount(Number count,Number cap) {
    return count>cap?"≥"+std::to_string(cap):std::to_string(count);
}
std::string pageCount(uint32_t count,uint32_t cap) {
    return count==cap?"≥"+std::to_string(cap):std::to_string(count);
}

bool validSummary(const EwContentSummary& row) {
    return row.version && row.key[0] && row.title[0] &&
        std::memchr(row.key,0,sizeof(row.key)) && std::memchr(row.title,0,sizeof(row.title)) &&
        std::all_of(std::begin(row.reserved),std::end(row.reserved),[](auto byte){return byte==0;});
}

std::string publications() {
    auto published=lookup<EternalContentApi>(ETERNAL_CONTENT_SERVICE_ID,
        ETERNAL_CONTENT_API_MAJOR,ETERNAL_CONTENT_API_MINOR);
    auto commissions=lookup<EternalCommissionsApi>(ETERNAL_COMMISSIONS_SERVICE_ID,
        ETERNAL_COMMISSIONS_API_MAJOR,ETERNAL_COMMISSIONS_API_MINOR);
    if (published.table && !published.table->list_published) published={nullptr,EM_ABI_MISMATCH};
    if (commissions.table && !commissions.table->list_active) commissions={nullptr,EM_ABI_MISMATCH};

    std::string body="发布情况（不含草稿）";
    if (!published.table) {
        body+="\n公告、规则、指南、日志和活动：";
        body+=sourceState(published.status);
    } else {
        std::array<EwContentSummary,ETERNAL_CONTENT_MAX_PAGE> rows{};
        uint32_t count=0;
        auto status=published.table->list_published(ETERNAL_CONTENT_NOTICE,{},rows.data(),1,&count);
        body+="\n当前公告：";
        if (status!=EM_OK) body+=sourceState(status);
        else if (!count) body+="未发布";
        else if (count==1 && validSummary(rows[0]) && View(rows[0].key)=="current")
            body+="已发布，第 "+std::to_string(rows[0].version)+" 版";
        else body+="发布元数据异常";
        constexpr std::array kinds{
            std::pair{ETERNAL_CONTENT_RULE,"江湖规矩"}, std::pair{ETERNAL_CONTENT_GUIDE,"江湖须知"},
            std::pair{ETERNAL_CONTENT_CHANGELOG,"更新纪要"}, std::pair{ETERNAL_CONTENT_ACTIVITY,"江湖活动"}};
        for (const auto& [kind,label]:kinds) {
            count=0;
            status=published.table->list_published(kind,{},rows.data(),ETERNAL_CONTENT_MAX_PAGE,&count);
            body+='\n'; body+=label; body+="：";
            if (status!=EM_OK) body+=sourceState(status);
            else if (count>rows.size() || !std::all_of(rows.begin(),rows.begin()+count,validSummary))
                body+="发布元数据异常";
            else body+=pageCount(count,ETERNAL_CONTENT_MAX_PAGE);
        }
    }

    body+="\n\n生效委托（按当前服务器时间）";
    if (!commissions.table) {
        body+="\n";
        body+=sourceState(commissions.status);
    } else {
        constexpr std::array periods{
            std::pair{ETERNAL_COMMISSION_DAILY,"每日"},std::pair{ETERNAL_COMMISSION_WEEKLY,"每周"},
            std::pair{ETERNAL_COMMISSION_EVENT,"活动期"}};
        std::array<EwCommissionDefinition,ETERNAL_CONTENT_MAX_PAGE> rows{};
        for (const auto& [period,label]:periods) {
            uint32_t count=0;
            const auto status=commissions.table->list_active(period,{},rows.data(),ETERNAL_CONTENT_MAX_PAGE,&count);
            body+='\n'; body+=label; body+="：";
            if (status!=EM_OK) body+=sourceState(status);
            else if (count>rows.size() || !std::all_of(rows.begin(),rows.begin()+count,[&](const auto& row) {
                return validSummary(row.content) && row.period==period && row.goal &&
                       row.ends_at_unix_ms>row.starts_at_unix_ms;
            })) body+="委托元数据异常";
            else body+=pageCount(count,ETERNAL_CONTENT_MAX_PAGE);
        }
    }
    return body;
}

EcStatus statusPanel(EcUtf8Buffer* out) {
    auto body=publications();
    body+="\n\n案件与审计（只读）";
    try {
        const auto health=journal->queueHealth();
        body+="\n待审申请："+boundedCount(health.pendingCases,healthCountCap);
        body+="\n待研判警示："+boundedCount(health.warningReviews,healthCountCap);
        body+="\n尚未写入日志镜像："+boundedCount(health.unmirroredEvents,healthCountCap);
    } catch (...) {
        body+="\n案件与审计状态暂不可读取。";
    }
    body+="\n达到显示上限时仅显示下限，不统计玩家余额、身份或处罚执行。";
    return reply(out,"{\"v\":5,\"view\":\"status\",\"body\":"+jsonText(body)+"}");
}

EcStatus panel(View args,bool staff,bool owner,View actor,EcUtf8Buffer* out) {
    const auto action=word(args);
    if (action=="home") {
        if (!args.empty()) throw Fault::Invalid;
        return reply(out,staff ?
          R"JSON({"v":5,"view":"home","sections":["mine","alerts","pending","decisions"],"status":true})JSON" :
          R"JSON({"v":5,"view":"home","sections":["mine"],"status":false})JSON");
    }
    if (action=="status") {
        if (!args.empty()) throw Fault::Invalid;
        if (!staff) throw Fault::Forbidden;
        return statusPanel(out);
    }
    if (action!="list" && action!="detail") throw Fault::Invalid;
    const auto rawSection=word(args);
    const auto selected=std::find_if(panelSections.begin(),panelSections.end(),
        [&](const PanelSection& s){return s.id==rawSection;});
    if (selected==panelSections.end()) throw Fault::Invalid;
    const bool personal=selected->inbox==Inbox::Personal;
    if (!personal && !staff) throw Fault::Forbidden;
    const auto section=jsonText(selected->id);
    if (action=="list") {
        const auto before=args.empty()?std::numeric_limits<Number>::max():number(args);
        const auto rows=journal->inbox(selected->inbox,actor,before,9);
        const auto displayed=std::min<size_t>(8,rows.size());
        const auto next=rows.size()>8?rows[7].id:0;
        std::string body="{\"v\":5,\"view\":\"list\",\"section\":"+section+
                         ",\"next\":"+std::to_string(next)+",\"items\":[";
        for (size_t i=0;i<displayed;++i) {
            if (i) body+=',';
            body+="{\"id\":"+std::to_string(rows[i].id)+",\"label\":"+jsonText(panelLabel(rows[i]))+"}";
        }
        body+="]}";
        return reply(out,body);
    }
    const auto id=number(args);
    Case c;
    try { c=journal->get(id); }
    catch (Fault error) { if (personal && error==Fault::Missing) throw Fault::Forbidden; throw; }
    if (!panelAllows(selected->inbox,c,actor)) throw Fault::Forbidden;
    auto label=panelLabel(c);
    std::string description="原因："+c.reason;
    if (!personal) {
        description+=c.requester==actor?"\n\n本人提交":"\n\n他人提交";
        if (c.delta) description+="\n申请差值："+std::to_string(c.delta)+(c.kind=="coin"?" 分":" 点");
        auto history=journal->history(c.id,actor);
        if (!history.empty()) description+="\n\n处理记录："+history;
    }
    uint32_t actions=0;
    if (personal && c.state=="unread") actions|=wire::canAcknowledge|wire::canAppeal;
    if (personal && c.state=="acknowledged") actions|=wire::canAppeal;
    if (owner && selected->inbox==Inbox::Pending) actions|=wire::canReviewRequest;
    if (staff && selected->inbox==Inbox::Pending && c.requester==actor) actions|=wire::canWithdrawOwnRequest;
    if (owner && selected->inbox==Inbox::Alerts) actions|=wire::canReviewWarning;
    return reply(out,"{\"v\":5,\"view\":\"case\",\"section\":"+section+
        ",\"id\":"+std::to_string(c.id)+",\"label\":"+jsonText(label)+
        ",\"body\":"+jsonText(description)+",\"actions\":"+std::to_string(actions)+"}");
}

Change ownWarning(Number id,const Event& event) {
    // Presenting a warning button is not authorization. Check current row
    // ownership and let the Journal enforce transitions under its transaction.
    Case row;
    try { row=journal->get(id); }
    catch (Fault error) { if (error==Fault::Missing) throw Fault::Forbidden; throw; }
    if (row.player!=event.actor || row.kind!="warning") throw Fault::Forbidden;
    return journal->transition(event,id,row.state);
}

std::string decodedReason(View hex) {
    if (hex.empty() || hex.size()>2*wire::reasonMaxBytes || hex.size()%2) throw Fault::Invalid;
    auto digit=[](char c) {
        if (c>='0' && c<='9') return c-'0';
        if (c>='a' && c<='f') return c-'a'+10;
        throw Fault::Invalid;
    };
    std::string reason;
    reason.reserve(hex.size()/2);
    for (size_t i=0;i<hex.size();i+=2)
        reason+=static_cast<char>((digit(hex[i])<<4)|digit(hex[i+1]));
    if (!validReason(reason)) throw Fault::Invalid;
    return reason;
}

EcStatus panelReceipt(const Change& result,EcUtf8Buffer* out) {
    const bool mirrored=mirrorChange(result);
    return reply(out,"{\"v\":5,\"view\":\"receipt\",\"id\":"+std::to_string(result.id)+
                     ",\"state\":"+jsonText(result.state)+",\"mirrorPending\":"+
                     (mirrored?"false":"true")+"}");
}
bool correctVerdict(View verdict,bool warning) {
    return warning?(verdict=="uphold" || verdict=="dismiss"):(verdict=="approve" || verdict=="reject");
}

Case reviewableCase(Number id,View actor) {
    const auto row=journal->get(id);
    const bool warning=row.kind=="warning";
    if (warning ? !panelAllows(Inbox::Alerts,row,actor) : row.state!="pending")
        throw Fault::Conflict;
    return row;
}

Case beginReview(const EcPhase2Invocation& inv,View actor,Number id,ReviewChannel channel,View verdict) {
    const auto row=reviewableCase(id,actor);
    if (!correctVerdict(verdict,row.kind=="warning")) throw Fault::Invalid;
    const auto targetVersion=targetRevision(inv,playerId(row.player),true);
    review=Review{row.id,journal->latestEvent(row.id),row.state,std::string(actor),confirmationCode(),std::string(verdict),
        inv.session_generation,inv.permission_revision,inv.identity_revision,targetVersion,
        inv.module_generation,std::chrono::steady_clock::now()+std::chrono::seconds(60),channel};
    return row;
}

Change consumeReview(const EcPhase2Invocation& inv,Number id,View code,ReviewChannel channel,
                     const Event& event) {
    // A stale confirmation must not silently clear a newer review, and panel
    // and command tokens are never interchangeable.
    if (!review || review->owner!=event.actor || review->channel!=channel ||
        review->code!=code) throw ReviewExpired{};
    const auto ticket=std::move(*review);
    review.reset();
    if (ticket.id!=id || ticket.session!=inv.session_generation ||
        ticket.permissionRevision!=inv.permission_revision || ticket.identityRevision!=inv.identity_revision ||
        ticket.moduleGeneration!=inv.module_generation || ticket.expires<=std::chrono::steady_clock::now() ||
        ticket.verdict!=event.verb) throw ReviewExpired{};
    const auto c=journal->get(id);
    if (c.state!=ticket.state || targetRevision(inv,playerId(c.player),true)!=ticket.targetRoleRevision)
        throw Fault::Conflict;
    if (!correctVerdict(event.verb,c.kind=="warning")) throw Fault::Invalid;
    // Commits the decision to the journal only. No sanction or asset path is
    // registered or reachable via this review token.
    return journal->transition(event,id,ticket.state,ticket.latestEvent);
}

EcStatus reviewSnapshot(const Case& c,View verdict,View code,View viewer,EcUtf8Buffer* out) {
    return reply(out,"{\"v\":5,\"view\":\"review\",\"id\":"+std::to_string(c.id)+
        ",\"decision\":"+jsonText(verdict)+",\"code\":"+jsonText(code)+
        ",\"label\":"+jsonText(panelLabel(c))+",\"body\":"+jsonText(details(c,viewer))+"}");
}

void expireWithdrawals() {
    const auto now=std::chrono::steady_clock::now();
    std::erase_if(withdrawalReviews,[&](const auto& row){return row.expires<=now;});
}
EcStatus beginWithdrawal(const EcPhase2Invocation& inv,View actor,Number id,EcUtf8Buffer* out) {
    const auto c=journal->get(id);
    if (c.requester!=actor) throw Fault::Forbidden;
    if (c.kind=="warning" || c.state!="pending") throw Fault::Conflict;
    expireWithdrawals();
    std::erase_if(withdrawalReviews,[&](const auto& row){return row.actor==actor;});
    if (withdrawalReviews.size()>=64)
        return reply(out,"待确认请求太多，请稍后重新打开",EC_LIMIT_EXCEEDED);
    withdrawalReviews.push_back({id,std::string(actor),confirmationCode(),inv.session_generation,
        inv.permission_revision,inv.identity_revision,inv.module_generation,
        std::chrono::steady_clock::now()+std::chrono::seconds(60)});
    return reviewSnapshot(c,"withdraw",withdrawalReviews.back().code,actor,out);
}

Change consumeWithdrawal(const EcPhase2Invocation& inv,Number id,View code,const Event& event) {
    expireWithdrawals();
    const auto found=std::find_if(withdrawalReviews.begin(),withdrawalReviews.end(),
        [&](const auto& row){return row.actor==event.actor && row.code==code;});
    if (found==withdrawalReviews.end()) throw ReviewExpired{};
    const auto ticket=std::move(*found);
    withdrawalReviews.erase(found);
    if (ticket.id!=id || ticket.session!=inv.session_generation ||
        ticket.permission!=inv.permission_revision || ticket.identity!=inv.identity_revision ||
        ticket.module!=inv.module_generation || ticket.expires<=std::chrono::steady_clock::now() ||
        event.verb!="withdraw") throw ReviewExpired{};
    // The same transaction still requires a pending row and the original
    // requester. If an Owner decision already committed, there is no undo.
    return journal->transition(event,id,"pending");
}
void expireFilings() {
    const auto now=std::chrono::steady_clock::now();
    std::erase_if(filingDrafts,[&](const auto& draft){return draft.expires<=now;});
}

EcStatus beginFiling(const EcPhase2Invocation& inv,View actor,bool owner,View args,EcUtf8Buffer* out) {
    const auto kind=word(args);
    const auto target=playerId(word(args));
    const auto delta=number(word(args),false);
    if (!validKind(kind,delta)) throw Fault::Invalid;
    const auto reason=decodedReason(args);
    const auto revision=targetRevision(inv,target,owner);
    expireFilings();
    std::erase_if(filingDrafts,[&](const auto& draft){return draft.actor==actor;});
    if (filingDrafts.size()>=64)
        return reply(out,"待确认请求太多，请稍后重新打开",EC_LIMIT_EXCEEDED);
    auto body=std::string(kindLabel(kind));
    if (delta) body+="："+std::to_string(delta)+(kind=="coin"?" 分":" 点");
    body+="\n理由："+reason;
    FilingDraft draft{std::string(actor),confirmationCode(),key(target),std::string(kind),reason,delta,
        inv.session_generation,inv.permission_revision,inv.identity_revision,revision,inv.module_generation,
        std::chrono::steady_clock::now()+std::chrono::seconds(60)};
    const auto result=reply(out,"{\"v\":5,\"view\":\"draft\",\"kind\":"+jsonText(kind)+
        ",\"body\":"+jsonText(body)+",\"code\":"+jsonText(draft.code)+"}");
    if (result==EC_OK) filingDrafts.push_back(std::move(draft));
    return result;
}

Change fileDraft(const EcPhase2Invocation& inv,bool owner,View args,Event event) {
    const auto code=word(args);
    expireFilings();
    const auto found=std::find_if(filingDrafts.begin(),filingDrafts.end(),
        [&](const auto& draft){return draft.actor==event.actor && draft.code==code;});
    if (found==filingDrafts.end()) throw ReviewExpired{};
    auto draft=std::move(*found);
    filingDrafts.erase(found);
    // Re-entering a suffix prevents a mis-paste without returning account IDs
    // to the client. It is not authority to substitute a different target.
    if (draft.session!=inv.session_generation || draft.permission!=inv.permission_revision ||
        draft.identity!=inv.identity_revision || draft.module!=inv.module_generation ||
        draft.expires<=std::chrono::steady_clock::now() || args.size()!=wire::targetCheckLength ||
        !draft.target.ends_with(args)) throw ReviewExpired{};
    if (targetRevision(inv,playerId(draft.target),owner)!=draft.targetRole) throw Fault::Conflict;
    event.reason=std::move(draft.reason);
    return journal->open(event,draft.target,draft.kind,draft.delta);
}

EcStatus dispatch(const EcPhase2Invocation& inv,EcUtf8Buffer* out) {
    const auto access=roles(inv,inv.subject);
    const bool owner=(access.role_mask&EC_P2_ROLE_OWNER)!=0;
    const bool staff=owner || (access.role_mask&EC_P2_ROLE_ADMINISTRATOR);
    const auto actor=key(inv.subject);
    View args(inv.arguments.data ? inv.arguments.data : "",inv.arguments.length);
    const auto verb=args.empty()?View{"clock"}:word(args);
    const auto event=[&](View action,View reason) {
        return Event{actor,key(inv.request_id),std::string(action),std::string(reason),
            std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::system_clock::now().time_since_epoch()).count()};
    };
    if (verb=="panel") {
        if (args.starts_with("draft ") || args.starts_with("file ")) {
            if (!staff) throw Fault::Forbidden;
            if (word(args)=="draft") return beginFiling(inv,actor,owner,args,out);
            return panelReceipt(fileDraft(inv,owner,args,event("open",{})),out);
        }
        if (args.starts_with("ack ") || args.starts_with("appeal ")) {
            const auto action=word(args);
            const auto id=number(word(args));
            if (action=="ack" && !args.empty()) throw Fault::Invalid;
            const auto reason=action=="ack"?std::string("read"):decodedReason(args);
            return panelReceipt(ownWarning(id,event(action,reason)),out);
        }
        if (args.starts_with("review ") || args.starts_with("decide ")) {
            if (!staff) throw Fault::Forbidden;
            const auto action=word(args);
            const auto id=number(word(args));
            if (action=="review") {
                const auto verdict=word(args);
                if (!args.empty()) throw Fault::Invalid;
                if (verdict=="withdraw") return beginWithdrawal(inv,actor,id,out);
                if (!owner) throw Fault::Forbidden;
                const auto row=beginReview(inv,actor,id,ReviewChannel::Panel,verdict);
                return reviewSnapshot(row,verdict,review->code,actor,out);
            }
            const auto code=word(args);
            const auto verdict=word(args);
            if (code.size()!=wire::reviewCodeLength) throw Fault::Invalid;
            if (verdict!="withdraw" && !owner) throw Fault::Forbidden;
            const auto reason=decodedReason(args);
            const auto change=event(verdict,reason);
            return panelReceipt(verdict=="withdraw"?consumeWithdrawal(inv,id,code,change):
                consumeReview(inv,id,code,ReviewChannel::Panel,change),out);
        }
        return panel(args,staff,owner,actor,out);
    }
    if (verb=="clock-access") {
        // Current Core identity/role only. No item assertion, token or mutation.
        // Host must independently verify the actual registered clock on every use.
        if (!args.empty()) throw Fault::Invalid;
        if (!staff || !inv.permission_revision || !inv.identity_revision ||
            !inv.module_generation) throw Fault::Forbidden;
        return reply(out,"{\"v\":1,\"view\":\"clock-access\",\"role\":\""+
            std::string(owner?"owner":"administrator")+"\",\"roleRevision\":"+
            std::to_string(inv.permission_revision)+",\"identityRevision\":"+
            std::to_string(inv.identity_revision)+",\"moduleGeneration\":"+
            std::to_string(inv.module_generation)+"}");
    }
    if (verb=="clock") {
        if (!args.empty()) throw Fault::Invalid;
        std::string menu="我的戒律：mine / ack / appeal";
        if (staff) menu+=" ｜ 管理：warn / request / triage / withdraw / alerts / pending / decisions / show / panel status";
        if (owner) menu+=" ｜ 服主：review / confirm / audit-sync";
        return reply(out,menu);
    }
    if (verb=="mine" || verb=="alerts" || verb=="pending" || verb=="decisions") {
        const bool personal=verb=="mine";
        if (!personal && !staff) throw Fault::Forbidden;
        const auto viewType=personal?Inbox::Personal:verb=="alerts"?Inbox::Alerts:
                            verb=="decisions"?Inbox::Decisions:Inbox::Pending;
        const auto cursor=args.empty()?std::numeric_limits<Number>::max():number(args);
        const auto list=journal->inbox(viewType,actor,cursor);
        std::string result;
        for (const auto& c:list) {
            if (!result.empty()) result+=" ｜ ";
            result+=summary(c);
            if (personal) result+=" 原因："+c.reason;
        }
        if (list.size()==8) result+=" ｜ 更早记录："+std::string(verb)+" "+std::to_string(list.back().id);
        return reply(out,result.empty()?"暂无记录":result);
    }
    if (verb=="ack" || verb=="appeal") {
        const auto id=number(word(args));
        if (verb=="ack" && !args.empty()) throw Fault::Invalid;
        return changed(ownWarning(id,event(verb,verb=="ack"?View{"read"}:args)),out);
    }
    if (!staff) throw Fault::Forbidden;
    if (verb=="warn" || verb=="request") {
        const auto kind=verb=="warn"?View{"warning"}:word(args);
        if (verb=="request" && kind=="warning") throw Fault::Invalid;
        const auto target=playerId(word(args));
        const Number delta=(kind=="warning" || kind=="ban" || kind=="unban")?0:number(word(args),false);
        if (!validKind(kind,delta) || !validReason(args)) throw Fault::Invalid;
        (void)targetRevision(inv,target,owner);
        return changed(journal->open(event("open",args),key(target),kind,delta),out);
    }
    if (verb=="triage") {
        const auto id=number(word(args));
        if (!validReason(args)) throw Fault::Invalid;
        const auto row=journal->get(id);
        (void)targetRevision(inv,playerId(row.player),owner);
        const auto note=journal->recordTriage(event("triage",args),id,row.state);
        const bool mirrored=mirrorChange(note,false);
        auto response="案件 #"+std::to_string(note.id)+" 已登记初核备注；未改变决定或处罚。";
        if (!mirrored) response+=" 审计镜像待同步，请勿重复提交。";
        return reply(out,response);
    }
    if (verb=="withdraw") {
        const auto id=number(word(args));
        return changed(journal->transition(event(verb,args),id,"pending"),out);
    }
    if (verb=="show") return reply(out,details(journal->get(number(args)),actor));
    if (!owner) throw Fault::Forbidden;
    if (verb=="audit-sync") {
        if (!args.empty()) throw Fault::Invalid;
        return syncAudit(out);
    }
    if (verb=="review") {
        const auto id=number(word(args));
        if (args.empty()) {
            // Preserve the established case lookup. An inspection is not
            // authorization to pick a different verdict at confirmation.
            const auto c=reviewableCase(id,actor);
            (void)targetRevision(inv,playerId(c.player),true);
            return reply(out,details(c,actor)+" ｜ 请先选择决定：review "+std::to_string(c.id)+" "+
                (c.kind=="warning"?"<dismiss|uphold>":"<approve|reject>")+"。本次没有发确认码。");
        }
        const auto verdict=word(args);
        if (!args.empty()) throw Fault::Invalid;
        const auto c=beginReview(inv,actor,id,ReviewChannel::Command,verdict);
        const auto label=verdict=="approve"?"通过申请":verdict=="reject"?"驳回申请":
                         verdict=="dismiss"?"撤销警示":"维持警示";
        return reply(out,details(c,actor)+" ｜ 已选："+label+"（只写案件记录，不执行处罚）"+
            " ｜ 60 秒内确认：confirm "+std::to_string(c.id)+" "+review->code+" "+
            std::string(verdict)+" <理由>");
    }
    if (verb=="confirm") {
        const auto id=number(word(args));
        const auto code=word(args);
        const auto verdict=word(args);
        if (!validReason(args)) throw Fault::Invalid;
        return changed(consumeReview(inv,id,code,ReviewChannel::Command,event(verdict,args)),out);
    }
    throw Fault::Invalid;
}
EcStatus EM_CALL onCases(void*,const EcPhase2Invocation* inv,EcUtf8Buffer* out) noexcept {
    try {
        if (!enabled || !journal) return EC_NOT_READY;
        if (!inv || inv->struct_size!=sizeof(*inv) || inv->struct_version!=EC_PHASE2_STRUCT_VERSION ||
            zero(inv->subject) || zero(inv->request_id) || zero(inv->invocation) ||
            inv->reserved0 || inv->reserved1 || inv->arguments.reserved ||
            inv->arguments.length>1800 || (!inv->arguments.data && inv->arguments.length)) return EC_INVALID_ARGUMENT;
        if (!out || !out->data || out->capacity<256) return EC_BUFFER_TOO_SMALL;
        return dispatch(*inv,out);
    } catch (ReviewExpired) {
        return reply(out,"确认已失效，请重新复核",EC_EXPIRED);
    } catch (AuthFailure failure) {
        return reply(out,"Core 未授予本次查询，无法操作",failure.status);
    } catch (Fault failure) {
        switch (failure) {
        case Fault::Invalid: return reply(out,"参数无效，操作原因必填且最多 256 字节",EC_INVALID_ARGUMENT);
        case Fault::Forbidden: return reply(out,"没有此案件的操作权限",EC_DENIED);
        case Fault::Missing: return reply(out,"找不到案件",EC_NOT_FOUND);
        case Fault::Conflict: return reply(out,"已有相同阶段记录或案件内容已变，请重新查询或复核",EC_CONFLICT);
        case Fault::TriageUnavailable: return reply(out,"当前管理私库未启用初核版本；既有案件操作仍可使用",EC_UNSUPPORTED);
        case Fault::Busy: return reply(out,"管理队列繁忙，请稍后查询",EC_NOT_READY);
        default: return reply(out,"管理日志不可用",EC_STORAGE_FAILURE);
        }
    } catch (...) { return EC_INTERNAL_ERROR; }
}
} // namespace

extern "C" EM_EXPORT const EmModuleDescriptor* EM_CALL EternalModule_GetDescriptor() noexcept {
    return &descriptor;
}
extern "C" EM_EXPORT EmStatus EM_CALL EternalModule_Load(const EmHostContext* context) noexcept {
    if (loaded) return EM_CONFLICT;
    if (!context || !accepts(*context) || !context->instance || !context->query_service ||
        !context->log || !context->data_directory.data || !context->data_directory.length ||
        context->data_directory.reserved || context->data_directory.length>32768) return EM_ABI_MISMATCH;
    if ((context->capabilities&descriptor.required_host_capabilities)!=descriptor.required_host_capabilities)
        return EM_UNSUPPORTED;
    host=*context;
    loaded=true;
    return EM_OK;
}
extern "C" EM_EXPORT EmStatus EM_CALL EternalModule_Enable() noexcept {
    if (!loaded) return EM_NOT_READY;
    if (enabled) return EM_CONFLICT;
    try {
        Phase2Client client;
        const auto discovered=Phase2Client::discover(host,caps,client);
        if (discovered!=EM_OK) return discovered;
        EcPhase2FeatureInfo info{};
        if (client.features(info)!=EC_OK || info.lifecycle!=EC_LIFECYCLE_READY) return EM_NOT_READY;
        uint64_t available=info.enabled;
#ifdef ETERNAL_MANAGEMENT_VALIDATION_BUILD
        client.setDevelopmentValidation(true);
        available|=info.development_only;
#endif
        if (!(available&EC_P2_FEATURE_ROLES)) return EM_UNSUPPORTED;
        const auto raw=text(host.data_directory);
        if (raw.find('\0')!=View::npos) return EM_INVALID_ARGUMENT;
        const auto path=std::filesystem::u8path(raw.begin(),raw.end());
        auto opened=std::make_unique<Journal>(path);
        flushLifecycleAudit(*opened);
        EcPhase2CommandRouteRequest route{};
        route.route_id=bytes(routeName);
        route.operation_mask=UINT64_C(1)<<(EC_P2_OP_ROLE_READ-1);
        route.callback=onCases;
        if (client.registerRoute(route)!=EC_OK) return EM_UNSUPPORTED;
        core=client; journal=std::move(opened); enabled=true;
        return EM_OK;
    } catch (...) { return EM_INTERNAL_ERROR; }
}
extern "C" EM_EXPORT EmStatus EM_CALL EternalModule_Disable() noexcept {
    if (enabled) {
        EcPhase2RouteRemovalRequest route{};
        route.route_id=bytes(routeName);
        const auto status=core.unregisterRoute(route);
        // During final shutdown Host may already have revoked this binding.
        if (status==EC_CONFLICT) return EM_CONFLICT;
        enabled=false;
    }
    review.reset();
    withdrawalReviews.clear();
    filingDrafts.clear();
    if (journal) flushLifecycleAudit(*journal);
    journal.reset(); core.reset();
    return EM_OK;
}
extern "C" EM_EXPORT EmStatus EM_CALL EternalModule_Unload() noexcept {
    if (enabled) return EM_CONFLICT;
    host={}; loaded=false;
    return EM_OK;
}
