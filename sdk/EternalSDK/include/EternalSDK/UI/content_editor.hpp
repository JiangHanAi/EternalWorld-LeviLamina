#pragma once

#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace eternal::content::editor_wire {
// Private payload over the already-authorized Content edit route. It neither
// grants new permissions nor participates in the public Content C ABI.
inline constexpr std::size_t titleMax=120, bodyMax=1350, reasonMax=180, argsMax=1800;
inline constexpr std::string_view commandPrefix="invoke content edit ";
enum class Action { Snapshot, Draft, Publish };
struct Request {
    Action action{};
    std::int64_t latest{}, published{};
    std::string title, body, reason;
};
struct Snapshot {
    std::int64_t latest{}, published{};
    std::string title, body;
};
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

inline std::optional<Request> decode(std::string_view wire) {
    // This receives arguments after the authenticated operation selected "panel".
    if (wire.size()>argsMax-6 || token(wire)!="v1") return {};
    if (wire=="snapshot") return Request{Action::Snapshot};
    const auto action=token(wire);
    Request out;
    if (action=="draft") {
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
    std::string args="panel v1 ";
    if (input.action==Action::Snapshot) {
        if (input.latest || input.published || !input.title.empty() || !input.body.empty() || !input.reason.empty()) return {};
        args+="snapshot";
    } else {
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
inline const char* receiptVerb(Action action) noexcept {
    return action==Action::Draft?"drafted":action==Action::Publish?"published":nullptr;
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
