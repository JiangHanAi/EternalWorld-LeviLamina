#include "EternalSDK/Content/commissions_abi.h"
#include "EternalSDK/Content/commission_rewards_abi.h"
#include "EternalSDK/Core/Phase2Client.hpp"
#include "EternalSDK/UI/content_editor.hpp"
#include "domain/Content.hpp"
#include "EternalSDK/Content/event_ticket_abi.h"
#include <sqlite3.h>
#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <iterator>
#include <limits>
#include <variant>
#include <utility>

namespace {
using namespace eternal::sdk;
using namespace eternal::content;
constexpr auto caps = EC_MODULE_CAP_PLAYER_READ | EC_MODULE_CAP_PERMISSION_CHECK;
const EmDependency dependencies[]{
    {sizeof(EmDependency), EM_STRUCT_VERSION, view("core"), {0,1,0,0}, caps, 0, 0}
};
const EmModuleDescriptor descriptor{sizeof(EmModuleDescriptor), EM_STRUCT_VERSION, view("content"),
    view("EternalContent"), {0,1,0,0}, EM_ABI_MAJOR, EM_ABI_MINOR,
    EM_HOST_LOGGING | EM_HOST_SERVICES, 0, 0, dependencies, 1, 0, {0, 0}};
EmHostContext host{};
Phase2Client core;
std::unique_ptr<Content> store;
bool loaded{}, enabled{};

std::string_view str(EmUtf8View input) {
    return {input.data ? input.data : "", input.length};
}
EcUtf8View ec(std::string_view text) {
    return {text.data(), static_cast<std::uint32_t>(text.size()), 0};
}
std::string hex(EcId128 id) {
    constexpr char digits[] = "0123456789abcdef";
    std::string out(32, '0');
    for (unsigned i = 0; i < 16; ++i) {
        out[i] = digits[(id.high >> ((15-i)*4)) & 15];
        out[16+i] = digits[(id.low >> ((15-i)*4)) & 15];
    }
    return out;
}
std::int64_t nowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
}
std::string_view token(std::string_view &rest) {
    const auto start = rest.find_first_not_of(' ');
    if (start == std::string_view::npos) {
        rest = {};
        return {};
    }
    rest.remove_prefix(start);
    const auto split = rest.find(' ');
    const auto result = rest.substr(0, split);
    if (split == std::string_view::npos) {
        rest = {};
    } else {
        rest.remove_prefix(split + 1);
        const auto next = rest.find_first_not_of(' ');
        rest = next == std::string_view::npos ? std::string_view{} : rest.substr(next);
    }
    return result;
}
bool integer(std::string_view input, std::int64_t &out) {
    if (input.empty())
        return false;
    const auto parsed = std::from_chars(input.data(), input.data() + input.size(), out);
    return parsed.ec == std::errc{} && parsed.ptr == input.data() + input.size() && out >= 0;
}
Kind kindOf(std::string_view label) {
    if (label == "notice") return Kind::Notice;
    if (label == "rules") return Kind::Rule;
    if (label == "guide") return Kind::Guide;
    if (label == "updates") return Kind::Changelog;
    if (label == "activities") return Kind::Activity;
    return {};
}
CommissionPeriod periodOf(std::string_view name) {
    if (name=="daily") return CommissionPeriod::Daily;
    if (name=="weekly") return CommissionPeriod::Weekly;
    if (name=="event") return CommissionPeriod::Event;
    return {};
}
struct EventName { std::string_view name; CommissionEvent event; };
constexpr EventName eventNames[]{
    {"natural-log-broken",CommissionEvent::NaturalLogBroken},
    {"natural-iron-ore-mined",CommissionEvent::NaturalIronOreMined},
    {"hostile-mob-defeated",CommissionEvent::HostileMobDefeated},
    {"overworld-distance-travelled",CommissionEvent::OverworldDistanceTravelled},
    {"mature-crop-harvested",CommissionEvent::MatureCropHarvested}
};
CommissionEvent eventOf(std::string_view name) {
    for (const auto &entry : eventNames)
        if (entry.name==name)
            return entry.event;
    return {};
}
std::string_view eventLabel(CommissionEvent event) {
    for (const auto &entry : eventNames)
        if (entry.event==event)
            return entry.name;
    return {};
}
EcStatus reply(EcUtf8Buffer &out, std::string_view text, EcStatus status = EC_OK) {
    out.required = static_cast<std::uint32_t>(text.size() + 1);
    if (!out.data || out.capacity < out.required)
        return EC_BUFFER_TOO_SMALL;
    std::memcpy(out.data, text.data(), text.size());
    out.data[text.size()] = '\0';
    return status;
}
bool canHandle(const EcPhase2Invocation *call, const EcUtf8Buffer *out) {
    return call && out && (!call->arguments.length || call->arguments.data) &&
           !call->arguments.reserved && call->arguments.length <= 1800;
}
EcStatus authorizeEditor(const EcPhase2Invocation &call) {
    EcPhase2InvocationAuthorization auth{};
    auth.invocation = call.invocation;
    auth.target = call.subject;
    auth.operation = EC_P2_OP_PERMISSION_CHECK;
    auth.reserved[1] = EC_P2_CONTENT_MANAGE_V1;
    EcPhase2InvocationGrant grant{};
    return core.authorize(auth, grant);
}
EcStatus answer(EcUtf8Buffer &out, Result result) {
    switch (result.status) {
    case Status::Ok:
        return reply(out, "版本 " + std::to_string(result.version));
    case Status::Conflict:
        return reply(out, "版本已变化或请求内容冲突，请刷新后重试", EC_CONFLICT);
    case Status::NotFound: return reply(out, "未找到该条目", EC_NOT_FOUND);
    case Status::Busy: return reply(out, "内容库忙，请稍后重试", EC_PENDING);
    case Status::StorageError: return EC_STORAGE_FAILURE;
    default: return reply(out, "内容参数无效", EC_INVALID_ARGUMENT);
    }
}
EcStatus show(EcUtf8Buffer &out, const std::optional<Record> &record) {
    if (!record)
        return reply(out, "暂无此内容", EC_NOT_FOUND);
    auto body = record->body;
    // Core textual callbacks disallow all ASCII control characters. The public
    // C service keeps multiline UTF-8 for a scrolling handbook/UI.
    std::replace(body.begin(), body.end(), '\n', ' ');
    return reply(out, "v" + std::to_string(record->version) + " " + record->title + " ｜ " + body);
}
std::string describeCommission(const CommissionRecord &row) {
    return row.content.key+" v"+std::to_string(row.content.version)+" "+row.content.title+
           " ["+std::string(eventLabel(row.definition.event))+" ×"+std::to_string(row.definition.goal)+"]";
}
std::string describeReward(const std::optional<CommissionReward>& reward) {
    if (!reward) return "未公布结构化奖励条款";
    if (!validCommissionReward(*reward)) return "奖励条款暂无法核验";
    return "奖励条款：银两最小单位 "+std::to_string(reward->coinMinor)+"（100 = 1 两），经验 "+
        std::to_string(reward->xp)+"，声望 "+std::to_string(reward->reputation)+"；非结算凭证";
}
EcStatus commissionCommand(std::string_view args, EcUtf8Buffer &out) {
    const auto section=token(args);
    const auto cursor=token(args);
    if (section=="get") {
        if (!args.empty() || !validKey(Kind::Activity,cursor) || !commissionKey(cursor))
            return EC_INVALID_ARGUMENT;
        const auto result=store->activeCommission(cursor,nowMs());
        if (!result) return reply(out,"该悬赏当前未生效",EC_NOT_FOUND);
        return reply(out,describeCommission(*result)+" ｜ "+
                         describeReward(store->releasedCommissionReward(cursor,result->content.version)));
    }
    const auto period=periodOf(section);
    if (!args.empty() || !validPeriod(period) ||
        (!cursor.empty() && (!validKey(Kind::Activity,cursor) || !commissionKey(cursor))))
        return reply(out,"用法：read commissions daily|weekly|event [游标] 或 read commissions get <条目>",
                     EC_INVALID_ARGUMENT);
    std::string listing;
    for (const auto &row : store->listActiveCommissions(period,cursor,ETERNAL_CONTENT_MAX_PAGE,nowMs())) {
        if (!listing.empty())
            listing+=" ｜ ";
        listing+=describeCommission(row);
    }
    return reply(out, listing.empty() ? "当前无已生效悬赏" : listing);
}
EcStatus EM_CALL readCommand(void *, const EcPhase2Invocation *call, EcUtf8Buffer *out) noexcept {
    if (!enabled || !canHandle(call,out))
        return EC_NOT_READY;
    try {
        std::string_view args(call->arguments.data ? call->arguments.data : "", call->arguments.length);
        if (args.empty())
            return reply(*out, "江湖告示：notice 江湖公告 ｜ rules 江湖规矩 ｜ guide 江湖须知 ｜ updates 更新纪要 ｜ activities 江湖活动");
        const auto section=token(args);
        if (section=="commissions")
            return commissionCommand(args,*out);
        const auto kind = kindOf(section);
        const auto key = token(args);
        if (!validKind(kind))
            return EC_INVALID_ARGUMENT;
        if (key != "list") {
            const auto chosen = kind == Kind::Notice && key.empty() ? "current" : key;
            if (!args.empty() || !validKey(kind, chosen))
                return reply(*out, "用法：read <分类> <条目> 或 read <分类> list [游标]", EC_INVALID_ARGUMENT);
            return show(*out, store->published(kind, chosen));
        }
        const auto after = token(args);
        if (!args.empty() || (!after.empty() && !validKey(kind, after)))
            return EC_INVALID_ARGUMENT;
        const auto records = store->listPublished(kind, after, ETERNAL_CONTENT_MAX_PAGE);
        std::string summary;
        for (const auto &record : records) {
            if (!summary.empty())
                summary += " ｜ ";
            summary += record.key + " v" + std::to_string(record.version) + " " + record.title;
        }
        return reply(*out, summary.empty() ? "暂无已发布内容" : summary);
    } catch (...) {
        return EC_STORAGE_FAILURE;
    }
}
namespace editor = eternal::content::editor_wire;
static_assert(editor::titleMax==maxTitle && editor::bodyMax==maxBody && editor::reasonMax==maxReason);

// The stored actor/request key stays inside the module. Clients only receive a
// random, expiring ticket bound to the same current Core editorial session.
using TicketPayload=std::variant<NoticeAuditEvent,NoticeFence>;
struct AuditTicket {
    std::string code;
    TicketPayload proof;
    editor::Scope scope;
    EcPlayerId viewer;
    uint64_t session, identity, permission, module;
    std::chrono::steady_clock::time_point expiration;
};
std::vector<AuditTicket> auditTickets;

void expireAuditTickets() {
    const auto now=std::chrono::steady_clock::now();
    std::erase_if(auditTickets,[&](const auto& ticket){ return ticket.expiration<=now; });
}

std::string issueAuditTicket(TicketPayload proof,const editor::Scope& scope,const EcPhase2Invocation& call) {
    constexpr std::size_t cap=128;
    if (auditTickets.size()>=cap) auditTickets.erase(auditTickets.begin());
    for (unsigned attempt=0;attempt<4;++attempt) {
        EcId128 nonce{};
        sqlite3_randomness(static_cast<int>(sizeof(nonce)),&nonce);
        if (!nonce.high && !nonce.low) continue;
        auto code=hex(nonce);
        if (std::any_of(auditTickets.begin(),auditTickets.end(),
            [&](const auto& ticket){return ticket.code==code;})) continue;
        const auto lifespan=std::holds_alternative<NoticeFence>(proof)?
            std::chrono::seconds(60):std::chrono::seconds(120);
        auditTickets.push_back({code,std::move(proof),scope,call.subject,call.session_generation,call.identity_revision,
            call.permission_revision,call.module_generation,std::chrono::steady_clock::now()+lifespan});
        return code;
    }
    return {};
}

const AuditTicket* findAuditTicket(std::string_view code,const editor::Scope& scope,
                                   const EcPhase2Invocation& call) {
    expireAuditTickets();
    const auto ticket=std::find_if(auditTickets.begin(),auditTickets.end(),[&](const auto& value) {
        return value.code==code && value.scope==scope &&
            value.viewer.low==call.subject.low && value.viewer.high==call.subject.high &&
            value.session==call.session_generation && value.identity==call.identity_revision &&
            value.permission==call.permission_revision && value.module==call.module_generation;
    });
    return ticket!=auditTickets.end()?&*ticket:nullptr;
}

editor::AuditEvent auditSummary(const NoticeAuditEvent& row,std::string_view ticket) {
    static_assert(static_cast<uint32_t>(Action::Draft)==static_cast<uint32_t>(editor::AuditOperation::Draft) &&
                  static_cast<uint32_t>(Action::Publish)==static_cast<uint32_t>(editor::AuditOperation::Publish) &&
                  static_cast<uint32_t>(Action::Withdraw)==static_cast<uint32_t>(editor::AuditOperation::Withdraw));
    return {row.sequence,row.version,row.before,row.atMs,static_cast<editor::AuditOperation>(row.action),
            std::string(ticket)};
}
EcStatus editorCommand(std::string_view args,const EcPhase2Invocation& call,EcUtf8Buffer& out) {
    // Caller MUST have completed authorizeEditor. Scoped targets are the same
    // published Content items as the handbook, never structured commissions.
    const auto input=editor::decode(args);
    if (!input) return EC_INVALID_ARGUMENT;
    if (input->action==editor::Action::Access) return reply(out,"v1 access");
    const auto& scope=input->scope;
    const auto kind=kindOf(editor::columnWord(scope.column));
    const std::string_view key=kind==Kind::Notice?std::string_view{"current"}:std::string_view{scope.key};
    if (!editor::validScope(scope) || !validKey(kind,key) ||
        (kind==Kind::Activity && key.starts_with("commission-"))) return EC_INVALID_ARGUMENT;
    if(input->action==editor::Action::Snapshot) {
        const auto stored=store->editorialSnapshot(kind,key);
        editor::Snapshot snapshot{};
        snapshot.published=stored.published;
        if(stored.latest) {
            const auto& row=*stored.latest;
            if(row.version<=0 || !validText(row.title,maxTitle) || !validText(row.body,maxBody,true))
                return EC_STORAGE_FAILURE;
            snapshot.latest=row.version;snapshot.title=row.title;snapshot.body=row.body;
        }
        const auto encoded=editor::encodeSnapshot(snapshot);
        return encoded.empty()?EC_STORAGE_FAILURE:reply(out,encoded);
    }
    if(input->action==editor::Action::History) {
        static_assert(editor::historyPageSize==noticeAuditPageSize);
        const auto page=store->editorialAuditPage(kind,key,input->historyBefore);
        editor::AuditPage result{page.next,{}};
        expireAuditTickets();
        for (const auto& row:page.events) {
            const auto issued=issueAuditTicket(row,scope,call);
            if (issued.empty()) return EC_STORAGE_FAILURE;
            result.events.push_back(auditSummary(row,issued));
        }
        const auto encoded=editor::encodeAuditPage(result);
        return encoded.empty()?EC_STORAGE_FAILURE:reply(out,encoded);
    }
    if(input->action==editor::Action::AuditDetail) {
        const auto* ticket=findAuditTicket(input->auditTicket,scope,call);
        const auto* reviewed=ticket?std::get_if<NoticeAuditEvent>(&ticket->proof):nullptr;
        if (!reviewed) return reply(out,"审计详情会话已过期，请重新打开历史",EC_EXPIRED);
        const auto row=store->editorialAuditDetail(kind,key,reviewed->actor,reviewed->request);
        if (!row || row->event.version!=reviewed->version || row->event.action!=reviewed->action ||
            row->event.atMs!=reviewed->atMs || row->event.before!=reviewed->before)
            return reply(out,"未找到此条目的审计记录",EC_NOT_FOUND);
        if(!validText(row->title,maxTitle) || !validText(row->body,maxBody,true) ||
           !validText(row->reason,maxReason)) return EC_STORAGE_FAILURE;
        const auto encoded=editor::encodeAuditDetail({auditSummary(row->event,ticket->code),row->title,row->body,row->reason});
        return encoded.empty()?EC_STORAGE_FAILURE:reply(out,encoded);
    }
    if (input->action==editor::Action::ReviewWithdrawal) {
        const auto review=store->editorialWithdrawalReview(kind,key);
        if (!review || review->released.version!=input->published)
            return reply(out,"条目的公开版本已变化，请重新打开编审台",EC_CONFLICT);
        if (!validText(review->released.title,maxTitle) || !validText(review->released.body,maxBody,true))
            return EC_STORAGE_FAILURE;
        expireAuditTickets();
        const auto code=issueAuditTicket(review->fence,scope,call);
        if (code.empty()) return EC_STORAGE_FAILURE;
        const auto encoded=editor::encodeWithdrawalReview({review->released.version,code,
            review->released.title,review->released.body,scope});
        return encoded.empty()?EC_STORAGE_FAILURE:reply(out,encoded);
    }
    const auto actor=hex(call.subject), requestId=hex(call.request_id);
    Write change{};
    change.kind=kind;change.key=key;change.actor=actor;change.request=requestId;
    change.atMs=nowMs();change.reason=input->reason;
    if(input->action==editor::Action::Draft) {
        change.action=Action::Draft;change.expected=input->latest;change.title=input->title;change.body=input->body;
    } else if(input->action==editor::Action::Publish) {
        change.action=Action::Publish;change.expected=input->published;change.version=input->latest;
    } else if (input->action==editor::Action::Withdraw) {
        const auto* ticket=findAuditTicket(input->auditTicket,scope,call);
        const auto* reviewed=ticket?std::get_if<NoticeFence>(&ticket->proof):nullptr;
        if (!reviewed || reviewed->version!=input->published)
            return reply(out,"撤回复核已失效，请重新打开编审台",EC_EXPIRED);
        change.action=Action::Withdraw;change.expected=reviewed->version;change.version=reviewed->version;
        change.noticeFence=*reviewed;
        // Consume before attempting the write. Unknown or conflicting results
        // never cause a retry against a newer publication.
        std::erase_if(auditTickets,[&](const auto& row) {return row.code==input->auditTicket;});
    } else return EC_INVALID_ARGUMENT;
    const auto result=store->change(change);
    if(result.status!=Status::Ok) return answer(out,result);
    return reply(out,editor::receipt(input->action,result.version));
}

#include "EventTicketRoutes.inc"
EcStatus EM_CALL editCommand(void *, const EcPhase2Invocation *call, EcUtf8Buffer *out) noexcept {
    if (!enabled || !canHandle(call,out))
        return EC_NOT_READY;
    try {
        const auto allowed = authorizeEditor(*call);
        if (allowed != EC_OK)
            return allowed;
        std::string_view args(call->arguments.data ? call->arguments.data : "", call->arguments.length);
        const auto operation = token(args);
        if(operation=="panel") return editorCommand(args,*call,*out);
        if(operation=="event-pass") return issueTicketCommand(args,*call,*out);
        const auto kind = kindOf(token(args));
        const auto key = token(args);
        if (!validKey(kind, key))
            return EC_INVALID_ARGUMENT;
        if (operation == "inspect") {
            if (!args.empty())
                return EC_INVALID_ARGUMENT;
            if (kind==Kind::Activity && commissionKey(key)) {
                const auto draft=store->latestCommission(key);
                if (draft) {
                    auto body=draft->content.body;
                    std::replace(body.begin(),body.end(),'\n',' ');
                    return reply(*out,describeCommission(*draft)+" starts="+
                        std::to_string(draft->definition.startsAt)+" ends="+
                        std::to_string(draft->definition.endsAt)+" ｜ 草稿："+describeReward(draft->reward)+" ｜ "+body);
                }
            }
            return show(*out, store->latest(kind,key));
        }
        const auto actor = hex(call->subject);
        const auto request = hex(call->request_id);
        Write action{};
        action.kind = kind;
        action.key = key;
        action.actor = actor;
        action.request = request;
        action.atMs = nowMs();
        std::string body;
        if (operation == "commission-rollover") {
            action.action=Action::Draft;
            CommissionRollover rollover{};
            rollover.sourceKey=token(args);
            if (kind!=Kind::Activity || !commissionKey(key) || !commissionKey(rollover.sourceKey) ||
                !integer(token(args),rollover.sourceVersion) || !rollover.sourceVersion ||
                !integer(token(args),rollover.startsAt) || !rollover.startsAt || args.empty())
                return reply(*out,
                    "用法：edit commission-rollover activities <新条目> <源条目> <源公开版本> <新周期开始毫秒> <理由>",
                    EC_INVALID_ARGUMENT);
            action.rollover=rollover;
            action.reason=args;
        } else if (operation=="draft" || operation=="commission-draft" || operation=="commission-reward-draft") {
            action.action = Action::Draft;
            if (!integer(token(args), action.expected))
                return EC_INVALID_ARGUMENT;
            if (operation!="draft") {
                if (kind!=Kind::Activity || !commissionKey(key))
                    return EC_INVALID_ARGUMENT;
                Commission definition{};
                definition.period=periodOf(token(args));
                definition.event=eventOf(token(args));
                if (!integer(token(args),definition.goal) || !integer(token(args),definition.startsAt) ||
                    !integer(token(args),definition.endsAt) || !validCommission(definition))
                    return reply(*out,"悬赏需可信事件、目标和有效周期",EC_INVALID_ARGUMENT);
                action.commission=definition;
                if (operation=="commission-reward-draft") {
                    CommissionReward terms{};
                    if (!integer(token(args),terms.coinMinor) || !integer(token(args),terms.xp) ||
                        !integer(token(args),terms.reputation) || !validCommissionReward(terms))
                        return reply(*out,"请显式填写银两最小单位、经验、声望，至少一项为正且在协议范围内",EC_INVALID_ARGUMENT);
                    action.reward=terms;
                }
            }
            const auto titleEnd = args.find(" | ");
            const auto bodyEnd = titleEnd == std::string_view::npos ? titleEnd : args.find(" | ", titleEnd+3);
            if (bodyEnd == std::string_view::npos)
                return reply(*out, "用法：edit draft <分类> <条目> <草稿版本或0> <标题> | <正文> | <原因>",
                             EC_INVALID_ARGUMENT);
            action.title = args.substr(0,titleEnd);
            const auto escaped = args.substr(titleEnd+3, bodyEnd-titleEnd-3);
            for (std::size_t i=0; i<escaped.size(); ++i) {
                if (escaped[i] == '\\' && i+1 < escaped.size() && escaped[i+1] == 'n') {
                    body += '\n';
                    ++i;
                } else if (escaped[i] == '\\' && i+1 < escaped.size() && escaped[i+1] == '\\') {
                    body += '\\';
                    ++i;
                } else {
                    body += escaped[i];
                }
            }
            action.body = body;
            action.reason = args.substr(bodyEnd+3);
        } else if (operation == "publish" || operation == "withdraw") {
            if (!integer(token(args),action.version) || !action.version)
                return EC_INVALID_ARGUMENT;
            if (operation == "publish") {
                action.action = Action::Publish;
                if (!integer(token(args),action.expected))
                    return EC_INVALID_ARGUMENT;
            } else {
                action.action = Action::Withdraw;
                action.expected = action.version;
            }
            action.reason = args;
        } else {
            return EC_INVALID_ARGUMENT;
        }
        const auto result=store->change(action);
        if (operation=="commission-rollover" && result.status==Status::Ok)
            return reply(*out,"续期草稿 v"+std::to_string(result.version)+" 已保存，未发布。");
        return answer(*out,result);
    } catch (...) {
        return EC_STORAGE_FAILURE;
    }
}
bool summary(const Record &record, EwContentSummary &out) {
    if (record.version <= 0 || record.publishedAt < 0 || !validKey(record.kind, record.key) ||
        !validText(record.title, maxTitle))
        return false;
    out = {};
    out.version = static_cast<std::uint64_t>(record.version);
    out.published_at_unix_ms = static_cast<std::uint64_t>(record.publishedAt);
    std::memcpy(out.key, record.key.data(), record.key.size());
    std::memcpy(out.title, record.title.data(), record.title.size());
    return true;
}
EmStatus EM_CALL apiRead(std::uint32_t rawKind, EmUtf8View key, EwContentSummary *out,
                         char *body, std::uint32_t capacity, std::uint32_t *required) noexcept {
    if (!enabled)
        return EM_NOT_READY;
    if (!out || !required || (!body && capacity) || !key.data || key.reserved ||
        !key.length || key.length > maxKey)
        return EM_INVALID_ARGUMENT;
    *required = 0;
    *out = {};
    const auto kind = static_cast<Kind>(rawKind);
    if (!validKey(kind,str(key)))
        return EM_INVALID_ARGUMENT;
    try {
        const auto value = store->published(kind,str(key));
        if (!value)
            return EM_NOT_FOUND;
        if (!validText(value->body, maxBody, true))
            return EM_INTERNAL_ERROR;
        EwContentSummary info{};
        if (!summary(*value, info))
            return EM_INTERNAL_ERROR;
        *required = static_cast<std::uint32_t>(value->body.size() + 1);
        if (!body || capacity < *required)
            return EM_LIMIT_EXCEEDED;
        *out = info;
        std::memcpy(body,value->body.c_str(),*required);
        return EM_OK;
    } catch (...) {
        return EM_INTERNAL_ERROR;
    }
}
EmStatus EM_CALL apiList(std::uint32_t rawKind, EmUtf8View after, EwContentSummary *rows,
                         std::uint32_t capacity, std::uint32_t *count) noexcept {
    if (!enabled)
        return EM_NOT_READY;
    if (!rows || !count || !capacity || capacity > ETERNAL_CONTENT_MAX_PAGE ||
        (after.length && !after.data) || after.reserved || after.length > maxKey)
        return EM_INVALID_ARGUMENT;
    *count = 0;
    const auto kind = static_cast<Kind>(rawKind);
    if (!validKind(kind) || (after.length && !validKey(kind,str(after))))
        return EM_INVALID_ARGUMENT;
    try {
        const auto records = store->listPublished(kind,str(after),capacity);
        for (std::size_t i=0; i<records.size(); ++i)
            if (!summary(records[i],rows[i]))
                return EM_INTERNAL_ERROR;
        *count = static_cast<std::uint32_t>(records.size());
        return EM_OK;
    } catch (...) {
        return EM_INTERNAL_ERROR;
    }
}
static_assert(maxKey+1==ETERNAL_CONTENT_KEY_CAP && maxTitle+1==ETERNAL_CONTENT_TITLE_CAP &&
              maxBody+1==ETERNAL_CONTENT_BODY_CAP);
constexpr EternalContentApi api{sizeof(EternalContentApi), EM_STRUCT_VERSION,
    ETERNAL_CONTENT_API_MAJOR, ETERNAL_CONTENT_API_MINOR, apiRead, apiList};
bool fillCommission(const CommissionRecord &row, EwCommissionDefinition &out) {
    out={};
    if (!validCommission(row.definition) || !summary(row.content,out.content))
        return false;
    out.period=static_cast<std::uint32_t>(row.definition.period);
    out.event_kind=static_cast<std::uint32_t>(row.definition.event);
    out.goal=static_cast<std::uint64_t>(row.definition.goal);
    out.starts_at_unix_ms=static_cast<std::uint64_t>(row.definition.startsAt);
    out.ends_at_unix_ms=static_cast<std::uint64_t>(row.definition.endsAt);
    return true;
}
bool abiCommissionKey(EmUtf8View key, bool optional=false) {
    return !key.reserved && key.length<=maxKey &&
           (key.length ? key.data && commissionKey(str(key)) && validKey(Kind::Activity,str(key))
                       : optional);
}
EmStatus EM_CALL commissionActive(EmUtf8View key,EwCommissionDefinition *out) noexcept {
    if (!enabled)
        return EM_NOT_READY;
    if (!out || !abiCommissionKey(key))
        return EM_INVALID_ARGUMENT;
    *out={};
    try {
        const auto result=store->activeCommission(str(key),nowMs());
        if (!result)
            return EM_NOT_FOUND;
        return fillCommission(*result,*out) ? EM_OK : EM_INTERNAL_ERROR;
    } catch (...) {
        return EM_INTERNAL_ERROR;
    }
}
EmStatus EM_CALL commissionList(std::uint32_t rawPeriod,EmUtf8View after,EwCommissionDefinition *rows,
                                  std::uint32_t capacity,std::uint32_t *count) noexcept {
    if (!enabled)
        return EM_NOT_READY;
    const auto period=static_cast<CommissionPeriod>(rawPeriod);
    if (!rows || !count || !capacity || capacity>ETERNAL_CONTENT_MAX_PAGE ||
        !abiCommissionKey(after,true) || !validPeriod(period))
        return EM_INVALID_ARGUMENT;
    *count=0;
    try {
        const auto values=store->listActiveCommissions(period,str(after),capacity,nowMs());
        for (std::size_t i=0;i<values.size();++i)
            if (!fillCommission(values[i],rows[i]))
                return EM_INTERNAL_ERROR;
        *count=static_cast<std::uint32_t>(values.size());
        return EM_OK;
    } catch (...) {
        return EM_INTERNAL_ERROR;
    }
}
EmStatus EM_CALL commissionReleased(EmUtf8View key,std::uint64_t version,EwCommissionDefinition *out) noexcept {
    if (!enabled)
        return EM_NOT_READY;
    if (!out || !abiCommissionKey(key) || !version ||
        version>static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()))
        return EM_INVALID_ARGUMENT;
    *out={};
    try {
        const auto result=store->releasedCommission(str(key),static_cast<std::int64_t>(version));
        if (!result)
            return EM_NOT_FOUND;
        return fillCommission(*result,*out) ? EM_OK : EM_INTERNAL_ERROR;
    } catch (...) {
        return EM_INTERNAL_ERROR;
    }
}
static_assert(static_cast<std::uint32_t>(CommissionPeriod::Daily)==ETERNAL_COMMISSION_DAILY &&
              static_cast<std::uint32_t>(CommissionPeriod::Weekly)==ETERNAL_COMMISSION_WEEKLY &&
              static_cast<std::uint32_t>(CommissionPeriod::Event)==ETERNAL_COMMISSION_EVENT);
static_assert(static_cast<std::uint32_t>(CommissionEvent::NaturalLogBroken)==ETERNAL_COMMISSION_NATURAL_LOG_BROKEN &&
              static_cast<std::uint32_t>(CommissionEvent::NaturalIronOreMined)==ETERNAL_COMMISSION_NATURAL_IRON_ORE_MINED &&
              static_cast<std::uint32_t>(CommissionEvent::HostileMobDefeated)==ETERNAL_COMMISSION_HOSTILE_MOB_DEFEATED &&
              static_cast<std::uint32_t>(CommissionEvent::OverworldDistanceTravelled)==ETERNAL_COMMISSION_OVERWORLD_DISTANCE_TRAVELLED &&
              static_cast<std::uint32_t>(CommissionEvent::MatureCropHarvested)==ETERNAL_COMMISSION_MATURE_CROP_HARVESTED);
constexpr EternalCommissionsApi commissionsApi{sizeof(EternalCommissionsApi), EM_STRUCT_VERSION,
    ETERNAL_COMMISSIONS_API_MAJOR, ETERNAL_COMMISSIONS_API_MINOR,
    commissionActive,commissionList,commissionReleased};
static_assert(commissionCoinLimit==ETERNAL_COMMISSION_REWARD_MAX_COIN_MINOR &&
              commissionXpLimit==ETERNAL_COMMISSION_REWARD_MAX_XP &&
              commissionReputationLimit==ETERNAL_COMMISSION_REWARD_MAX_REPUTATION);
EmStatus EM_CALL commissionReward(EmUtf8View key,std::uint64_t version,EwCommissionRewardTerms* out) noexcept {
    if (!enabled) return EM_NOT_READY;
    if (!out || !abiCommissionKey(key) || !version ||
        version>static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) return EM_INVALID_ARGUMENT;
    *out={};
    try {
        const auto terms=store->releasedCommissionReward(str(key),static_cast<std::int64_t>(version));
        if (!terms) return EM_NOT_FOUND;
        if (!validCommissionReward(*terms)) return EM_INTERNAL_ERROR;
        out->version=version;
        out->coin_minor=static_cast<std::uint64_t>(terms->coinMinor);
        out->xp=static_cast<std::uint64_t>(terms->xp);
        out->reputation=static_cast<std::uint64_t>(terms->reputation);
        std::memcpy(out->key,key.data,key.length);
        return EM_OK;
    } catch (...) { return EM_INTERNAL_ERROR; }
}
constexpr EternalCommissionRewardsApi commissionRewardsApi{sizeof(EternalCommissionRewardsApi),EM_STRUCT_VERSION,
    ETERNAL_COMMISSION_REWARDS_API_MAJOR,ETERNAL_COMMISSION_REWARDS_API_MINOR,commissionReward};
struct Route { const char *id; std::uint64_t mask; EcPhase2CommandCallback callback; };
constexpr Route routes[]{
    {"read", UINT64_C(1) << (EC_P2_OP_ROLE_READ-1), readCommand},
    {"edit", UINT64_C(1) << (EC_P2_OP_PERMISSION_CHECK-1), editCommand}
};
void cleanup(std::size_t registered) noexcept {
    enabled = false;
    auditTickets.clear();
    while (registered) {
        EcPhase2RouteRemovalRequest remove{};
        remove.route_id = ec(routes[--registered].id);
        (void)core.unregisterRoute(remove);
    }
    store.reset();
    core.reset();
}
} // namespace

extern "C" EM_EXPORT const EmModuleDescriptor *EM_CALL EternalModule_GetDescriptor() noexcept {
    return &descriptor;
}
extern "C" EM_EXPORT EmStatus EM_CALL EternalModule_Load(const EmHostContext *ctx) noexcept {
    if (loaded)
        return EM_CONFLICT;
    if (!ctx || !accepts(*ctx) || !ctx->instance || !ctx->query_service || !ctx->publish_service ||
        !ctx->log || !ctx->data_directory.data || !ctx->data_directory.length)
        return EM_ABI_MISMATCH;
    if ((ctx->capabilities & descriptor.required_host_capabilities) != descriptor.required_host_capabilities)
        return EM_UNSUPPORTED;
    host = *ctx;
    loaded = true;
    return EM_OK;
}
extern "C" EM_EXPORT EmStatus EM_CALL EternalModule_Enable() noexcept {
    if (!loaded)
        return EM_NOT_READY;
    if (enabled)
        return EM_CONFLICT;
    std::size_t registered = 0;
    try {
        const auto discovered = Phase2Client::discover(host,caps,core);
        if (discovered != EM_OK)
            return discovered;
        const auto path = str(host.data_directory);
        const auto filename = std::filesystem::path(std::u8string(path.begin(),path.end())) /
                              "content.sqlite3";
        std::filesystem::create_directories(filename.parent_path());
        const auto utf8 = filename.u8string();
        store = std::make_unique<Content>(std::string(reinterpret_cast<const char *>(utf8.data()), utf8.size()));
        for (const auto &entry : routes) {
            EcPhase2CommandRouteRequest route{};
            route.route_id = ec(entry.id);
            route.operation_mask = entry.mask;
            route.callback = entry.callback;
            if (core.registerRoute(route) != EC_OK) {
                cleanup(registered);
                return EM_UNSUPPORTED;
            }
            ++registered;
        }
        const EmServiceOffer offer{sizeof(EmServiceOffer), EM_STRUCT_VERSION, view(ETERNAL_CONTENT_SERVICE_ID),
            ETERNAL_CONTENT_API_MAJOR, ETERNAL_CONTENT_API_MINOR, 0, &api, sizeof(api), 0};
        const auto published = host.publish_service(host.instance, &offer);
        if (published != EM_OK) {
            cleanup(registered);
            return published;
        }
        const EmServiceOffer commissions{sizeof(EmServiceOffer), EM_STRUCT_VERSION,
            view(ETERNAL_COMMISSIONS_SERVICE_ID), ETERNAL_COMMISSIONS_API_MAJOR, ETERNAL_COMMISSIONS_API_MINOR,
            0, &commissionsApi, sizeof(commissionsApi), 0};
        const auto offered=host.publish_service(host.instance,&commissions);
        if (offered!=EM_OK) {
            cleanup(registered);
            return offered;
        }
        const EmServiceOffer rewardTerms{sizeof(EmServiceOffer),EM_STRUCT_VERSION,
            view(ETERNAL_COMMISSION_REWARDS_SERVICE_ID),ETERNAL_COMMISSION_REWARDS_API_MAJOR,
            ETERNAL_COMMISSION_REWARDS_API_MINOR,0,&commissionRewardsApi,sizeof(commissionRewardsApi),0};
        if (const auto result=host.publish_service(host.instance,&rewardTerms);result!=EM_OK) {
            cleanup(registered);
            return result;
        }
        const EmServiceOffer tickets{sizeof(EmServiceOffer),EM_STRUCT_VERSION,view(EW_EVENT_TICKET_SERVICE),1,0,0,&eventTicketApi,sizeof(eventTicketApi),0};
        if(const auto result=host.publish_service(host.instance,&tickets);result!=EM_OK){cleanup(registered);return result;}
        enabled = true;
        return EM_OK;
    } catch (...) {
        cleanup(registered);
        return EM_INTERNAL_ERROR;
    }
}
extern "C" EM_EXPORT EmStatus EM_CALL EternalModule_Disable() noexcept {
    cleanup(enabled ? std::size(routes) : 0);
    return EM_OK;
}
extern "C" EM_EXPORT EmStatus EM_CALL EternalModule_Unload() noexcept {
    if (enabled)
        return EM_CONFLICT;
    loaded = false;
    host = {};
    return EM_OK;
}
