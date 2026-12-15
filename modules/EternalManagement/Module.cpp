#include "EternalSDK/Core/Phase2Client.hpp"
#include "EternalSDK/UI/management_panel.hpp"
#include "domain/Journal.hpp"
#include <sqlite3.h>
#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cstring>
#include <limits>
#include <memory>
#include <optional>
#include <string>

namespace {
using namespace eternal::management;
using namespace eternal::sdk;
using View = std::string_view;
namespace wire = eternal::management::panel_contract;
static_assert(wire::version==3, "Update Management panel JSON when its wire version changes");
constexpr uint64_t caps=EC_MODULE_CAP_PLAYER_READ;
const EmDependency dependencies[]{
    {sizeof(EmDependency),EM_STRUCT_VERSION,view("core"),{0,1,0,0},caps,0,0}};
const EmModuleDescriptor descriptor{
    sizeof(EmModuleDescriptor),EM_STRUCT_VERSION,view("management"),view("EternalManagement"),
    {0,1,0,0},EM_ABI_MAJOR,EM_ABI_MINOR,EM_HOST_LOGGING|EM_HOST_SERVICES,0,0,dependencies,1,0,{0,0}};
EmHostContext host{};
Phase2Client core;
std::unique_ptr<Journal> journal;
bool loaded{}, enabled{};
constexpr View routeName="cases";
enum class ReviewChannel { Command, Panel };
struct Review {
    Number id;
    std::string state, owner, code, verdict;
    uint64_t session, permissionRevision, identityRevision, targetRoleRevision, moduleGeneration;
    std::chrono::steady_clock::time_point expires;
    ReviewChannel channel;
};
struct ReviewExpired {};
// At most one live Owner review; issuing another preview invalidates the old one.
std::optional<Review> review;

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
std::string summary(const Case& c,bool staff) {
    std::string value="#"+std::to_string(c.id)+" "+c.kind+" ["+c.state+"]";
    if (staff) value+=" player_"+c.player;
    if (c.delta) value+=" "+std::to_string(c.delta)+(c.kind=="coin"?" 分":" 点");
    return value;
}
std::string details(const Case& c) {
    auto text=summary(c,true)+" ｜ 提交人 player_"+c.requester+" ｜ 原因："+c.reason;
    return text+journal->history(c.id);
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
bool mirrorChange(const Change& result) {
    const bool mirrored=journal->flushAudit();
    if (!mirrored) host.log(host.instance,EM_LOG_ERROR,view("Management journal committed; file mirror pending"));
    if (!result.replay && (result.state=="unread" || result.state=="appealed"))
        host.log(host.instance,EM_LOG_WARNING,view("Management warning requires review; see management cases alerts"));
    return mirrored;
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

EcStatus panel(View args,bool staff,bool owner,View actor,EcUtf8Buffer* out) {
    const auto action=word(args);
    if (action=="home") {
        if (!args.empty()) throw Fault::Invalid;
        return reply(out,staff ?
          R"JSON({"v":3,"view":"home","sections":["mine","alerts","pending","decisions"]})JSON" :
          R"JSON({"v":3,"view":"home","sections":["mine"]})JSON");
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
        std::string body="{\"v\":3,\"view\":\"list\",\"section\":"+section+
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
        description+="\n\n目标 player_"+c.player+"\n提交者 player_"+c.requester;
        if (c.delta) description+="\n申请差值："+std::to_string(c.delta)+(c.kind=="coin"?" 分":" 点");
        auto history=journal->history(c.id);
        if (!history.empty()) description+="\n\n处理记录："+history;
    }
    uint32_t actions=0;
    if (personal && c.state=="unread") actions|=wire::canAcknowledge|wire::canAppeal;
    if (personal && c.state=="acknowledged") actions|=wire::canAppeal;
    if (owner && selected->inbox==Inbox::Pending) actions|=wire::canReviewRequest;
    if (owner && selected->inbox==Inbox::Alerts) actions|=wire::canReviewWarning;
    return reply(out,"{\"v\":3,\"view\":\"case\",\"section\":"+section+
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
    return reply(out,"{\"v\":3,\"view\":\"receipt\",\"id\":"+std::to_string(result.id)+
                     ",\"state\":"+jsonText(result.state)+",\"mirrorPending\":"+
                     (mirrored?"false":"true")+"}");
}
bool correctVerdict(View verdict,bool warning) {
    return warning?(verdict=="uphold" || verdict=="dismiss"):(verdict=="approve" || verdict=="reject");
}

Case beginReview(const EcPhase2Invocation& inv,View actor,Number id,ReviewChannel channel,View verdict={}) {
    const auto row=journal->get(id);
    const bool warning=row.kind=="warning";
    if (warning ? !panelAllows(Inbox::Alerts,row,actor) : row.state!="pending")
        throw Fault::Conflict;
    if (channel==ReviewChannel::Panel && !correctVerdict(verdict,warning))
        throw Fault::Invalid;
    const auto targetVersion=targetRevision(inv,playerId(row.player),true);
    review=Review{row.id,row.state,std::string(actor),confirmationCode(),std::string(verdict),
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
        (channel==ReviewChannel::Panel && ticket.verdict!=event.verb)) throw ReviewExpired{};
    const auto c=journal->get(id);
    if (c.state!=ticket.state || targetRevision(inv,playerId(c.player),true)!=ticket.targetRoleRevision)
        throw Fault::Conflict;
    if (!correctVerdict(event.verb,c.kind=="warning")) throw Fault::Invalid;
    // Commits the decision to the journal only. No sanction or asset path is
    // registered or reachable via this review token.
    return journal->transition(event,id,ticket.state);
}

EcStatus reviewSnapshot(const Case& c,View verdict,EcUtf8Buffer* out) {
    return reply(out,"{\"v\":3,\"view\":\"review\",\"id\":"+std::to_string(c.id)+
        ",\"decision\":"+jsonText(verdict)+",\"code\":"+jsonText(review->code)+
        ",\"label\":"+jsonText(panelLabel(c))+",\"body\":"+jsonText(details(c))+"}");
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
        if (args.starts_with("ack ") || args.starts_with("appeal ")) {
            const auto action=word(args);
            const auto id=number(word(args));
            if (action=="ack" && !args.empty()) throw Fault::Invalid;
            const auto reason=action=="ack"?std::string("read"):decodedReason(args);
            return panelReceipt(ownWarning(id,event(action,reason)),out);
        }
        if (args.starts_with("review ") || args.starts_with("decide ")) {
            if (!owner) throw Fault::Forbidden;
            const auto action=word(args);
            const auto id=number(word(args));
            if (action=="review") {
                const auto verdict=word(args);
                if (!args.empty()) throw Fault::Invalid;
                const auto row=beginReview(inv,actor,id,ReviewChannel::Panel,verdict);
                return reviewSnapshot(row,verdict,out);
            }
            const auto code=word(args);
            const auto verdict=word(args);
            if (code.size()!=wire::reviewCodeLength) throw Fault::Invalid;
            const auto reason=decodedReason(args);
            return panelReceipt(consumeReview(inv,id,code,ReviewChannel::Panel,event(verdict,reason)),out);
        }
        return panel(args,staff,owner,actor,out);
    }
    if (verb=="clock") {
        if (!args.empty()) throw Fault::Invalid;
        std::string menu="我的戒律：mine / ack / appeal";
        if (staff) menu+=" ｜ 管理：warn / request / withdraw / alerts / pending / decisions / show";
        if (owner) menu+=" ｜ 服主复核：review / confirm";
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
            result+=summary(c,!personal);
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
    if (verb=="withdraw") {
        const auto id=number(word(args));
        return changed(journal->transition(event(verb,args),id,"pending"),out);
    }
    if (verb=="show") return reply(out,details(journal->get(number(args))));
    if (!owner) throw Fault::Forbidden;
    if (verb=="review") {
        const auto c=beginReview(inv,actor,number(args),ReviewChannel::Command);
        return reply(out,details(c)+" ｜ "+(c.kind=="warning"?"dismiss/uphold":"approve/reject")+
            " ｜ 60 秒内确认：confirm "+std::to_string(c.id)+" "+review->code+" <决定> <理由>");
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
        case Fault::Conflict: return reply(out,"已有待审记录或案件状态已变，请重新查询",EC_CONFLICT);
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
        if (!opened->flushAudit()) host.log(host.instance,EM_LOG_WARNING,view("Management audit mirror pending"));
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
    if (journal && !journal->flushAudit()) host.log(host.instance,EM_LOG_WARNING,view("Management audit mirror pending"));
    journal.reset(); core.reset();
    return EM_OK;
}
extern "C" EM_EXPORT EmStatus EM_CALL EternalModule_Unload() noexcept {
    if (enabled) return EM_CONFLICT;
    host={}; loaded=false;
    return EM_OK;
}
