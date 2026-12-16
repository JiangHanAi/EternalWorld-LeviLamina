#pragma once

#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace eternal::content::editor_wire {
// Private payload over the already-authorized Content edit route. It neither
// grants new permissions nor participates in the public Content C ABI.
inline constexpr std::size_t titleMax=120, bodyMax=1350, reasonMax=180, argsMax=1800;
inline constexpr std::string_view commandPrefix="invoke content edit ";
inline constexpr std::size_t historyPageSize=6;
enum class Column { Notice, Rules, Guide, Updates, Activities };
struct Scope {
    Column column{Column::Notice};
    std::string key;
    bool operator==(const Scope&) const=default;
};
inline constexpr std::string_view columnWord(Column column) noexcept {
    switch (column) {
    case Column::Notice: return "notice";
    case Column::Rules: return "rules";
    case Column::Guide: return "guide";
    case Column::Updates: return "updates";
    case Column::Activities: return "activities";
    }
    return {};
}
inline bool validScope(const Scope& scope) {
    if (scope.column==Column::Notice) return scope.key.empty();
    if (columnWord(scope.column).empty() || scope.key.empty() || scope.key.size()>48 || scope.key=="list" ||
        (scope.column==Column::Activities && scope.key.starts_with("commission-"))) return false;
    const auto alnum=[](char c){ return (c>='a'&&c<='z') || (c>='0'&&c<='9'); };
    if (!alnum(scope.key.front())) return false;
    for (char c:scope.key) if (!alnum(c) && c!='-' && c!='_') return false;
    return true;
}
inline std::optional<Column> ordinaryColumn(std::string_view word) {
    for (auto value:{Column::Rules,Column::Guide,Column::Updates,Column::Activities})
        if (columnWord(value)==word) return value;
    return {};
}
enum class Action { Snapshot, Draft, Publish, History, AuditDetail, ReviewWithdrawal, Withdraw, Access };
enum class AuditOperation : uint32_t { Draft=1, Publish=2, Withdraw=3 };
struct Request {
    Action action{};
    std::int64_t latest{}, published{};
    std::string title, body, reason;
    std::int64_t historyBefore{};
    std::string auditTicket;
    Scope scope{};
};
struct Snapshot {
    std::int64_t latest{}, published{};
    std::string title, body;
};
struct AuditEvent {
    std::int64_t sequence{}, version{}, before{}, atMs{};
    AuditOperation operation{};
    std::string ticket;
};
struct AuditPage { std::int64_t next{}; std::vector<AuditEvent> events; };
struct AuditDetail { AuditEvent event; std::string title, body, reason; };
struct WithdrawalReview { std::int64_t published{}; std::string ticket, title, body; Scope scope{}; };

inline bool validAuditTicket(std::string_view id) {
    return id.size()==32 && id.find_first_not_of("0123456789abcdef")==id.npos &&
           id.find_first_not_of('0')!=id.npos;
}
inline std::string_view token(std::string_view& remaining) {
    const auto end=remaining.find(' ');
    const auto value=remaining.substr(0,end);
    remaining=end==remaining.npos ? std::string_view{} : remaining.substr(end+1);
    return value;
}
template<class Integer> bool number(std::string_view field, Integer& out) {
    if (field.empty() || field.size()>19) return false;
    if (field.size()>1 && field.front()=='0') return false;
    for (const char c:field) if (c<'0' || c>'9') return false;
    const auto parsed=std::from_chars(field.data(),field.data()+field.size(),out);
    return parsed.ec==std::errc{} && parsed.ptr==field.data()+field.size();
}

inline std::optional<std::string> escape(std::string_view value,std::size_t cap,bool multiline=false) {
    if (value.empty() || value.size()>cap || value.find_first_not_of(" \n")==value.npos ||
        value.find("§")!=value.npos) return {};
    std::string out;
    for (const auto c : value) {
        const auto byte=static_cast<unsigned char>(c);
        if (multiline && c=='\n') out+="\\n";
        else if (byte<32 || byte==127) return {};
        else if (c=='\\') out+="\\\\";
        else out+=c;
    }
    return out;
}
inline std::optional<std::string> unescape(std::string_view value,std::size_t cap,bool multiline=false) {
    if (value.empty() || value.size()>2*cap) return {};
    std::string out;
    for (std::size_t i=0;i<value.size();++i) {
        const auto c=value[i];
        if (c!='\\') out+=c;
        else {
            if (++i>=value.size()) return {};
            if (value[i]=='\\') out+='\\';
            else if (multiline && value[i]=='n') out+='\n';
            else return {};
        }
    }
    // Match the single canonical representation; validation of UTF-8 and
    // durable storage policy remain the server-side Content domain's job.
    const auto canonical=escape(out,cap,multiline);
    return canonical && *canonical==value ? std::optional<std::string>{std::move(out)} : std::nullopt;
}

template<std::size_t N> bool fields(std::string_view& payload,std::array<std::size_t,N>& sizes) {
    for (auto& size:sizes) if (!number(token(payload),size)) return false;
    if (!payload.starts_with('@')) return false;
    payload.remove_prefix(1);
    auto total=payload.size();
    for (auto size:sizes) {
        if (size>total) return false;
        total-=size;
    }
    return total==0;
}

// Preserve the original unprefixed notice format. Other columns must carry
// their exact key on both the command and the private withdrawal review.
inline bool readScope(std::string_view& wire,Scope& scope) {
    if (!wire.starts_with("item ")) {scope={};return true;}
    (void)token(wire);
    const auto column=ordinaryColumn(token(wire));
    if (!column) return false;
    scope={*column,std::string(token(wire))};
    return validScope(scope);
}
inline std::string scopePrefix(const Scope& scope) {
    if (scope.column==Column::Notice) return {};
    return "item "+std::string(columnWord(scope.column))+" "+scope.key+" ";
}
inline std::optional<Request> decode(std::string_view wire) {
    // This receives arguments after the authenticated operation selected "panel".
    if (wire.size()>argsMax-6 || token(wire)!="v1") return {};
    if (wire=="access") return Request{Action::Access};
    Request out;
    if (!readScope(wire,out.scope)) return {};
    if (wire=="snapshot") {out.action=Action::Snapshot;return out;}
    const auto action=token(wire);
    if (action=="history") {
        out.action=Action::History;
        if (!number(wire,out.historyBefore)) return {};
    } else if (action=="audit-detail") {
        out.action=Action::AuditDetail;
        if (!validAuditTicket(wire)) return {};
        out.auditTicket=wire;
    } else if (action=="review-withdrawal") {
        out.action=Action::ReviewWithdrawal;
        if (!number(wire,out.published) || out.published<=0) return {};
    } else if (action=="withdraw") {
        out.action=Action::Withdraw;
        if (!number(token(wire),out.published) || out.published<=0) return {};
        const auto id=token(wire);
        if (!validAuditTicket(id)) return {};
        std::array<std::size_t,1> lengths{};
        if (!fields(wire,lengths)) return {};
        auto reason=unescape(wire,reasonMax);
        if (!reason) return {};
        out.auditTicket=id;out.reason=std::move(*reason);
    } else if (action=="draft") {
        out.action=Action::Draft;
        if(!number(token(wire),out.latest)) return {};
        std::array<std::size_t,3> lengths{};
        if(!fields(wire,lengths)) return {};
        auto title=unescape(wire.substr(0,lengths[0]),titleMax);
        auto body=unescape(wire.substr(lengths[0],lengths[1]),bodyMax,true);
        auto reason=unescape(wire.substr(lengths[0]+lengths[1]),reasonMax);
        if(!title || !body || !reason) return {};
        out.title=std::move(*title);out.body=std::move(*body);out.reason=std::move(*reason);
    } else if(action=="publish") {
        out.action=Action::Publish;
        if(!number(token(wire),out.latest) || !number(token(wire),out.published) ||
            out.latest<=out.published) return {};
        std::array<std::size_t,1> lengths{};
        if(!fields(wire,lengths)) return {};
        auto reason=unescape(wire,reasonMax);
        if(!reason) return {};
        out.reason=std::move(*reason);
    } else return {};
    return out;
}
inline std::string command(const Request& input) {
    if (!validScope(input.scope)) return {};
    std::string args="panel v1 "+scopePrefix(input.scope);
    // Keep destructive or private review selections separate from the original
    // editor verbs. No render label or client text becomes a verb or key.
    if (input.action==Action::ReviewWithdrawal || input.action==Action::Withdraw) {
        if (input.latest || input.published<=0 || input.historyBefore || !input.title.empty() ||
            !input.body.empty()) return {};
        if (input.action==Action::ReviewWithdrawal) {
            if (!input.reason.empty() || !input.auditTicket.empty()) return {};
            args+="review-withdrawal "+std::to_string(input.published);
        } else {
            auto reason=escape(input.reason,reasonMax);
            if (!validAuditTicket(input.auditTicket) || !reason) return {};
            args+="withdraw "+std::to_string(input.published)+" "+input.auditTicket+" "+
                std::to_string(reason->size())+" @"+*reason;
        }
        return args.size()<=argsMax ? std::string(commandPrefix)+args : std::string{};
    }
    const bool writing=input.action==Action::Draft || input.action==Action::Publish;
    if (!writing) {
        if (input.latest || input.published || !input.title.empty() || !input.body.empty() || !input.reason.empty()) return {};
        if (input.action==Action::Snapshot || input.action==Action::Access) {
            if (input.historyBefore || !input.auditTicket.empty() ||
                (input.action==Action::Access && input.scope.column!=Column::Notice)) return {};
            args+=input.action==Action::Snapshot?"snapshot":"access";
        } else if (input.action==Action::History) {
            if (input.historyBefore<0 || !input.auditTicket.empty()) return {};
            args+="history "+std::to_string(input.historyBefore);
        } else if (input.action==Action::AuditDetail) {
            if (input.historyBefore || !validAuditTicket(input.auditTicket)) return {};
            args+="audit-detail "+input.auditTicket;
        } else return {};
    } else {
        if (input.historyBefore || !input.auditTicket.empty()) return {};
        auto reason=escape(input.reason,reasonMax);
        if (!reason || input.latest<0 || input.published<0) return {};
        if (input.action==Action::Draft) {
            auto title=escape(input.title,titleMax);
            auto body=escape(input.body,bodyMax,true);
            if(!title || !body || input.published) return {};
            args+="draft "+std::to_string(input.latest)+" "+std::to_string(title->size())+" "+
                std::to_string(body->size())+" "+std::to_string(reason->size())+" @"+*title+*body+*reason;
        } else if (input.action==Action::Publish) {
            if(input.latest<=input.published || !input.title.empty() || !input.body.empty()) return {};
            args+="publish "+std::to_string(input.latest)+" "+std::to_string(input.published)+" "+
                std::to_string(reason->size())+" @"+*reason;
        } else return {};
    }
    return args.size()<=argsMax ? std::string(commandPrefix)+args : std::string{};
}

inline std::string encodeSnapshot(const Snapshot& state) {
    if(state.latest<0 || state.published<0 || state.published>state.latest) return {};
    if(!state.latest) return state.title.empty() && state.body.empty()?"v1 snapshot 0 0 0 0 @":std::string{};
    const auto title=escape(state.title,titleMax);
    const auto body=escape(state.body,bodyMax,true);
    if(!title || !body) return {};
    return "v1 snapshot "+std::to_string(state.latest)+" "+std::to_string(state.published)+" "+
        std::to_string(title->size())+" "+std::to_string(body->size())+" @"+*title+*body;
}
inline std::optional<Snapshot> readSnapshot(std::string_view value) {
    Snapshot result;
    if(value.size()>2*(titleMax+bodyMax)+100 || token(value)!="v1" || token(value)!="snapshot" ||
       !number(token(value),result.latest) || !number(token(value),result.published) ||
       result.published>result.latest) return {};
    std::array<std::size_t,2> lengths{};
    if(!fields(value,lengths)) return {};
    if(!result.latest) return value.empty()?std::optional<Snapshot>{std::move(result)}:std::nullopt;
    auto title=unescape(value.substr(0,lengths[0]),titleMax);
    auto body=unescape(value.substr(lengths[0]),bodyMax,true);
    if(!title || !body) return {};
    result.title=std::move(*title);
    result.body=std::move(*body);
    return result;
}
inline bool validAuditEvent(const AuditEvent& event) {
    const auto op=static_cast<uint32_t>(event.operation);
    return event.sequence>0 && event.version>0 && event.before>=0 && event.atMs>=0 &&
           op>=1 && op<=3 && validAuditTicket(event.ticket);
}
inline std::string encodeAuditEvent(const AuditEvent& event) {
    if (!validAuditEvent(event)) return {};
    return std::to_string(event.sequence)+" "+std::to_string(static_cast<uint32_t>(event.operation))+
        " "+std::to_string(event.version)+" "+std::to_string(event.before)+" "+
        std::to_string(event.atMs)+" "+event.ticket;
}
inline bool parseAuditEvent(std::string_view& payload,AuditEvent& event) {
    uint32_t op{};
    if (!number(token(payload),event.sequence) || !number(token(payload),op) ||
        !number(token(payload),event.version) || !number(token(payload),event.before) ||
        !number(token(payload),event.atMs)) return false;
    event.operation=static_cast<AuditOperation>(op);
    event.ticket=token(payload);
    return validAuditEvent(event);
}
inline std::string encodeAuditPage(const AuditPage& page) {
    if (page.next<0 || page.events.size()>historyPageSize) return {};
    auto result="v1 history "+std::to_string(page.next)+" "+std::to_string(page.events.size());
    std::int64_t prior=0;
    for (const auto& event:page.events) {
        auto raw=encodeAuditEvent(event);
        if (raw.empty() || (prior && event.sequence>=prior)) return {};
        prior=event.sequence;
        result+=" "+raw;
    }
    if (prior && page.next>prior) return {};
    return result;
}
inline std::optional<AuditPage> readAuditPage(std::string_view wire,std::int64_t before) {
    if (wire.size()>1450 || before<0 || token(wire)!="v1" || token(wire)!="history") return {};
    AuditPage result;
    std::size_t n{};
    if (!number(token(wire),result.next) || !number(token(wire),n) || n>historyPageSize ||
        (before && result.next>=before)) return {};
    std::int64_t previous=before;
    while (n--) {
        AuditEvent event;
        if (!parseAuditEvent(wire,event) || (previous && event.sequence>=previous)) return {};
        previous=event.sequence;
        result.events.push_back(std::move(event));
    }
    if (!wire.empty() || (!result.events.empty() && result.next>previous)) return {};
    return result;
}
inline std::string encodeAuditDetail(const AuditDetail& detail) {
    auto event=encodeAuditEvent(detail.event);
    auto title=escape(detail.title,titleMax);
    auto body=escape(detail.body,bodyMax,true);
    auto reason=escape(detail.reason,reasonMax);
    if (event.empty() || !title || !body || !reason) return {};
    return "v1 audit-detail "+event+" "+std::to_string(title->size())+" "+
        std::to_string(body->size())+" "+std::to_string(reason->size())+" @"+*title+*body+*reason;
}
inline std::optional<AuditDetail> readAuditDetail(std::string_view wire) {
    AuditDetail result;
    if (wire.size()>2*(titleMax+bodyMax+reasonMax)+250 ||
        token(wire)!="v1" || token(wire)!="audit-detail" || !parseAuditEvent(wire,result.event)) return {};
    std::array<std::size_t,3> lengths{};
    if (!fields(wire,lengths)) return {};
    auto title=unescape(wire.substr(0,lengths[0]),titleMax);
    auto body=unescape(wire.substr(lengths[0],lengths[1]),bodyMax,true);
    auto reason=unescape(wire.substr(lengths[0]+lengths[1]),reasonMax);
    if (!title || !body || !reason) return {};
    result.title=std::move(*title); result.body=std::move(*body); result.reason=std::move(*reason);
    return result;
}

inline std::string encodeWithdrawalReview(const WithdrawalReview& review) {
    if (!validScope(review.scope) || review.published<=0 || !validAuditTicket(review.ticket)) return {};
    const auto title=escape(review.title,titleMax),body=escape(review.body,bodyMax,true);
    if (!title || !body) return {};
    return "v1 review-withdrawal "+scopePrefix(review.scope)+std::to_string(review.published)+" "+review.ticket+" "+
        std::to_string(title->size())+" "+std::to_string(body->size())+" @"+*title+*body;
}
inline std::optional<WithdrawalReview> readWithdrawalReview(std::string_view value) {
    WithdrawalReview result{};
    if (value.size()>2*(titleMax+bodyMax)+220 || token(value)!="v1" || token(value)!="review-withdrawal" ||
        !readScope(value,result.scope) || !number(token(value),result.published) || result.published<=0) return {};
    const auto code=token(value);
    if (!validAuditTicket(code)) return {};
    std::array<std::size_t,2> lengths{};
    if (!fields(value,lengths)) return {};
    auto title=unescape(value.substr(0,lengths[0]),titleMax),body=unescape(value.substr(lengths[0]),bodyMax,true);
    if (!title || !body) return {};
    result.ticket=code;result.title=std::move(*title);result.body=std::move(*body);
    return result;
}
inline const char* receiptVerb(Action action) noexcept {
    return action==Action::Draft?"drafted":action==Action::Publish?"published":
        action==Action::Withdraw?"withdrawn":nullptr;
}
inline std::string receipt(Action action,std::int64_t version) {
    const auto verb=receiptVerb(action);
    return verb && version>0 ? std::string("v1 ")+verb+" "+std::to_string(version) : std::string{};
}
inline std::optional<std::int64_t> readReceipt(std::string_view value, Action action) {
    const auto verb=receiptVerb(action);
    std::int64_t result{};
    if(!verb || token(value)!="v1" || token(value)!=verb || !number(value,result) || !result) return {};
    return result;
}
}
