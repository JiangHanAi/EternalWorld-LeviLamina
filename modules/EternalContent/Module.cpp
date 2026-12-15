#include "EternalSDK/Content/content_abi.h"
#include "EternalSDK/Core/Phase2Client.hpp"
#include "domain/Content.hpp"
#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <iterator>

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
EcStatus EM_CALL readCommand(void *, const EcPhase2Invocation *call, EcUtf8Buffer *out) noexcept {
    if (!enabled || !canHandle(call,out))
        return EC_NOT_READY;
    try {
        std::string_view args(call->arguments.data ? call->arguments.data : "", call->arguments.length);
        if (args.empty())
            return reply(*out, "江湖告示：notice 江湖公告 ｜ rules 江湖规矩 ｜ guide 江湖须知 ｜ updates 更新纪要 ｜ activities 江湖活动");
        const auto kind = kindOf(token(args));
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
EcStatus EM_CALL editCommand(void *, const EcPhase2Invocation *call, EcUtf8Buffer *out) noexcept {
    if (!enabled || !canHandle(call,out))
        return EC_NOT_READY;
    try {
        const auto allowed = authorizeEditor(*call);
        if (allowed != EC_OK)
            return allowed;
        std::string_view args(call->arguments.data ? call->arguments.data : "", call->arguments.length);
        const auto operation = token(args);
        const auto kind = kindOf(token(args));
        const auto key = token(args);
        if (!validKey(kind, key))
            return EC_INVALID_ARGUMENT;
        if (operation == "inspect") {
            if (!args.empty())
                return EC_INVALID_ARGUMENT;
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
        if (operation == "draft") {
            action.action = Action::Draft;
            if (!integer(token(args), action.expected))
                return EC_INVALID_ARGUMENT;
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
        return answer(*out, store->change(action));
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
struct Route { const char *id; std::uint64_t mask; EcPhase2CommandCallback callback; };
constexpr Route routes[]{
    {"read", UINT64_C(1) << (EC_P2_OP_ROLE_READ-1), readCommand},
    {"edit", UINT64_C(1) << (EC_P2_OP_PERMISSION_CHECK-1), editCommand}
};
void cleanup(std::size_t registered) noexcept {
    enabled = false;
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
