#include "EternalSDK/Module/Module.hpp"
#include "EternalSDK/UI/login_poem_abi.h"
#include "domain/LoginPoemLedger.hpp"
#include "domain/Presentation.hpp"
#include <chrono>
#include <cstring>
#include <limits>
#include <memory>
#include <mutex>
#include <thread>

namespace {
using eternal::presentation::Json;
using eternal::presentation::Model;
using eternal::presentation::LoginPoemLedger;
using eternal::sdk::view;

constexpr uint64_t requiredHost = EM_HOST_LOGGING | EM_HOST_SERVICES;
const EmModuleDescriptor descriptor{
    .struct_size=sizeof(EmModuleDescriptor),
    .struct_version=EM_STRUCT_VERSION,
    .id={"presentation", 12, 0},
    .display_name={"EternalPresentation", 19, 0},
    .version={0, 1, 0, 0},
    .abi_major=EM_ABI_MAJOR,
    .abi_minor=EM_ABI_MINOR,
    .required_host_capabilities=requiredHost,
    .optional_host_capabilities=0,
    .provided_capabilities=0,
    .dependencies=nullptr,
    .dependency_count=0,
    .flags=0,
    .reserved={0, 0}
};
struct State {
    std::mutex mutex;
    EmHostContext host{};
    std::filesystem::path directory, dataDirectory;
    std::thread::id thread;
    std::unique_ptr<Model> model;
    std::unique_ptr<LoginPoemLedger> loginPoems;
    bool ready = false;
};
State state;

template <class T> bool sized(const T* value) noexcept {
    return value && value->struct_size == sizeof(T) && value->struct_version == EM_STRUCT_VERSION;
}

template <class Render> EmStatus render(EpJsonBuffer* out, Render fn) noexcept {
    if (!sized(out)) return EM_INVALID_ARGUMENT;
    out->required = 0;
    if (out->capacity != 0 && !out->data) return EM_INVALID_ARGUMENT;
    try {
        std::lock_guard lock(state.mutex);
        if (!state.ready || !state.model) return EM_NOT_READY;
        if (state.thread != std::this_thread::get_id()) return EM_WRONG_THREAD;
        const Json value = fn(*state.model);
        if (value.is_null()) return EM_NOT_FOUND;
        const std::string encoded = value.dump();
        const size_t count = encoded.size() + 1;
        if (count > UINT32_MAX) return EM_LIMIT_EXCEEDED;
        out->required = static_cast<uint32_t>(count);
        if (out->capacity < count) return EM_LIMIT_EXCEEDED;
        std::memcpy(out->data, encoded.c_str(), count);
        return EM_OK;
    } catch (const std::invalid_argument&) {
        return EM_INVALID_ARGUMENT;
    } catch (...) {
        return EM_INTERNAL_ERROR;
    }
}
void frame(const EpFrame* time) {
    if (!time || !eternal::presentation::validFrame(*time)) throw std::invalid_argument("Invalid render time");
}
template <class Request> void request(const Request* data) {
    if (!sized(data)) throw std::invalid_argument("Invalid request layout");
    frame(&data->time);
}
EmStatus EM_CALL theme(EpJsonBuffer* out) noexcept {
    return render(out, [](const Model& m) { return m.theme(); });
}
EmStatus EM_CALL motd(const EpFrame* in, EpJsonBuffer* out) noexcept {
    return render(out, [&](const Model& m) { frame(in); return m.motd(*in); });
}
EmStatus EM_CALL poem(const EpFrame* in, EpJsonBuffer* out) noexcept {
    return render(out, [&](const Model& m) { frame(in); return m.poem(*in); });
}
EmStatus EM_CALL player(const EpPlayerView* in, EpJsonBuffer* out) noexcept {
    return render(out, [&](const Model& m) { request(in); return m.player(*in); });
}
EmStatus EM_CALL notice(const EpNotice* in, EpJsonBuffer* out) noexcept {
    return render(out, [&](const Model& m) { request(in); return m.notice(*in); });
}
EmStatus EM_CALL particles(const EpParticleView* in, EpJsonBuffer* out) noexcept {
    return render(out, [&](const Model& m) { request(in); return m.particles(*in); });
}
bool livePlayer(const EpLoginPoemPlayer* player) {
    return sized(player) && !player->reserved && player->session_generation &&
        (player->player.low || player->player.high);
}
std::string playerKey(EcPlayerId player) {
    constexpr char digits[]="0123456789abcdef";
    std::string key(32,'0');
    for (std::size_t i=0;i<16;++i) {
        key[i]=digits[(player.high>>((15-i)*4))&15];
        key[i+16]=digits[(player.low>>((15-i)*4))&15];
    }
    return key;
}
template<std::size_t N> bool field(char (&out)[N],const Json& value,const char* name) {
    const auto it=value.find(name);
    if (it==value.end() || !it->is_string()) return false;
    const auto& text=it->get_ref<const std::string&>();
    if (text.empty() || text.size()>=N) return false;
    (void)eternal::presentation::plain(view(text),N-1);
    std::memcpy(out,text.data(),text.size());
    return true;
}
EmStatus reserveLogin(const EpLoginPoemPlayer* player,EpLoginPoemOutput* out,uint32_t* surface) noexcept {
    if (!livePlayer(player) || !sized(out)) return EM_INVALID_ARGUMENT;
    *out={sizeof(*out),EM_STRUCT_VERSION};
    try {
        std::lock_guard lock(state.mutex);
        if (!state.ready || !state.model || !state.loginPoems) return EM_NOT_READY;
        if (state.thread!=std::this_thread::get_id()) return EM_WRONG_THREAD;
        const auto now=std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();
        if (now<=0) return EM_NOT_READY;
        const EpFrame frame{sizeof(frame),EM_STRUCT_VERSION,static_cast<uint64_t>(now),0,0};
        if (!eternal::presentation::validFrame(frame)) return EM_NOT_READY;
        const auto key=playerKey(player->player);
        const auto chosen=state.loginPoems->surface(key);
        if (chosen==EP_LOGIN_POEM_QUIET || (!surface && chosen!=EP_LOGIN_POEM_CHAT))
            return EM_NOT_FOUND; // Quiet, or an older Host cannot honor this surface.
        const auto body=state.model->poem(frame);
        if (body.is_null()) return EM_NOT_FOUND;
        EpLoginPoemOutput resolved{sizeof(resolved),EM_STRUCT_VERSION};
        resolved.service_day=body.at("day_key").get<uint64_t>();
        resolved.revision=body.at("revision").get<uint32_t>();
        if (!resolved.revision || resolved.service_day!=eternal::presentation::dayKey(frame.unix_ms) ||
            resolved.service_day>static_cast<uint64_t>(std::numeric_limits<int64_t>::max()) ||
            !field(resolved.line,body,"line") || !field(resolved.author,body,"author") ||
            !field(resolved.title,body,"title") || !field(resolved.color,body.at("style"),"color"))
            return EM_INTERNAL_ERROR;
        if (!state.loginPoems->reserve(key,static_cast<int64_t>(resolved.service_day),
                                      std::to_string(player->session_generation))) return EM_CONFLICT;
        *out=resolved;
        if (surface) *surface=chosen;
        return EM_OK;
    } catch (...) {return EM_INTERNAL_ERROR;}
}
EmStatus EM_CALL reserveLoginPoem(const EpLoginPoemPlayer* player,EpLoginPoemOutput* out) noexcept {
    return reserveLogin(player,out,nullptr);
}
EmStatus EM_CALL reserveLoginPoemSurface(const EpLoginPoemPlayer* player,EpLoginPoemOutput* out,
                                         uint32_t* surface) noexcept {
    if (!surface) return EM_INVALID_ARGUMENT;
    return reserveLogin(player,out,surface);
}
EmStatus EM_CALL readLoginPoemSurface(const EpLoginPoemPlayer* player,uint32_t* surface) noexcept {
    if (!livePlayer(player) || !surface) return EM_INVALID_ARGUMENT;
    try {
        std::lock_guard lock(state.mutex);
        if (!state.ready || !state.loginPoems) return EM_NOT_READY;
        if (state.thread!=std::this_thread::get_id()) return EM_WRONG_THREAD;
        *surface=state.loginPoems->surface(playerKey(player->player));
        return EM_OK;
    } catch (...) {return EM_INTERNAL_ERROR;}
}
EmStatus EM_CALL setLoginPoemSurface(const EpLoginPoemPlayer* player,uint32_t surface) noexcept {
    if (!livePlayer(player) || surface>EP_LOGIN_POEM_QUIET) return EM_INVALID_ARGUMENT;
    try {
        std::lock_guard lock(state.mutex);
        if (!state.ready || !state.loginPoems) return EM_NOT_READY;
        if (state.thread!=std::this_thread::get_id()) return EM_WRONG_THREAD;
        state.loginPoems->setSurface(playerKey(player->player),surface);
        return EM_OK;
    } catch (...) {return EM_INTERNAL_ERROR;}
}
EmStatus EM_CALL recordLoginPoemAttempt(const EpLoginPoemPlayer* player,uint64_t day) noexcept {
    if (!livePlayer(player) || day>static_cast<uint64_t>(std::numeric_limits<int64_t>::max()))
        return EM_INVALID_ARGUMENT;
    try {
        std::lock_guard lock(state.mutex);
        if (!state.ready || !state.loginPoems) return EM_NOT_READY;
        if (state.thread!=std::this_thread::get_id()) return EM_WRONG_THREAD;
        return state.loginPoems->attempted(playerKey(player->player),static_cast<int64_t>(day),
            std::to_string(player->session_generation))?EM_OK:EM_CONFLICT;
    } catch (...) {return EM_INTERNAL_ERROR;}
}
const EpLoginPoemNativeApi loginApi{sizeof(loginApi),EM_STRUCT_VERSION,
    EP_LOGIN_POEM_MAJOR,EP_LOGIN_POEM_MINOR,reserveLoginPoem,recordLoginPoemAttempt,
    readLoginPoemSurface,setLoginPoemSurface,reserveLoginPoemSurface};
const EmServiceOffer loginOffer{sizeof(loginOffer),EM_STRUCT_VERSION,view(EP_LOGIN_POEM_SERVICE),
    EP_LOGIN_POEM_MAJOR,EP_LOGIN_POEM_MINOR,0,&loginApi,sizeof(loginApi),0};
const EpPresentationApi api{sizeof(api), EM_STRUCT_VERSION, theme, motd, poem, player, notice, particles};
const EmServiceOffer offer{
    sizeof(EmServiceOffer), EM_STRUCT_VERSION, {EP_SERVICE_ID, sizeof(EP_SERVICE_ID)-1, 0},
    EP_API_MAJOR, EP_API_MINOR, 0, &api, sizeof(api), 0
};
}

extern "C" EM_EXPORT const EmModuleDescriptor* EM_CALL EternalModule_GetDescriptor() noexcept {
    return &descriptor;
}

extern "C" EM_EXPORT EmStatus EM_CALL EternalModule_Load(const EmHostContext* host) noexcept {
    if (!host) return EM_INVALID_ARGUMENT;
    if (!eternal::sdk::accepts(*host)) return EM_ABI_MISMATCH;
    if (!host->instance) return EM_INVALID_ARGUMENT;
    if ((host->capabilities & requiredHost) != requiredHost || !host->log || !host->publish_service)
        return EM_UNSUPPORTED;
    try {
        std::lock_guard lock(state.mutex);
        if (state.host.instance) return EM_CONFLICT;
        auto directory = eternal::presentation::plain(host->config_directory, 4096);
        state.directory = std::filesystem::u8path(directory);
        // Data is used only for an explicit login-poem opt-in. Keep the
        // default nonpersistent renderer compatible with ordinary consumers.
        const auto data=eternal::presentation::plain(host->data_directory,4096,true);
        state.dataDirectory=std::filesystem::u8path(data);
        state.host = *host;
        return EM_OK;
    } catch (const std::invalid_argument&) {
        return EM_INVALID_ARGUMENT;
    } catch (...) {
        return EM_INTERNAL_ERROR;
    }
}

extern "C" EM_EXPORT EmStatus EM_CALL EternalModule_Enable() noexcept {
    EmHostContext host{};
    try {
        bool loginEnabled=false, loginStorageUnavailable=false;
        {
            std::lock_guard lock(state.mutex);
            if (!state.host.instance) return EM_NOT_READY;
            if (state.model) return EM_CONFLICT;
            host = state.host;
            auto model=std::make_unique<Model>(Model::load(state.directory));
            loginEnabled=model->firstLoginPoemEnabled();
            if (loginEnabled) {
                try {
                    if (state.dataDirectory.empty()) throw std::invalid_argument("Missing login poem directory");
                    std::filesystem::create_directories(state.dataDirectory);
                    state.loginPoems=std::make_unique<LoginPoemLedger>(state.dataDirectory/"login-poem.sqlite3");
                } catch (...) {
                    loginEnabled=false;
                    loginStorageUnavailable=true;
                }
            }
            state.model=std::move(model);
            state.thread = std::this_thread::get_id();
        }
        if (loginStorageUnavailable)
            host.log(host.instance,EM_LOG_WARNING,view("Login poem storage unavailable; native sends disabled"));
        EmStatus published = host.publish_service(host.instance, &offer);
        if (published==EM_OK && loginEnabled) published=host.publish_service(host.instance,&loginOffer);
        std::lock_guard lock(state.mutex);
        if (published == EM_OK) state.ready = true;
        else { state.loginPoems.reset(); state.model.reset(); state.thread = {}; }
        return published;
    } catch (const std::invalid_argument&) {
        if (host.log) host.log(host.instance, EM_LOG_ERROR, view("Presentation configuration is invalid"));
        return EM_INVALID_ARGUMENT;
    } catch (const Json::exception&) {
        if (host.log) host.log(host.instance, EM_LOG_ERROR, view("Presentation configuration has invalid JSON or fields"));
        return EM_INVALID_ARGUMENT;
    } catch (...) {
        if (host.log) host.log(host.instance, EM_LOG_ERROR, view("Presentation could not open configuration or enable"));
        return EM_INTERNAL_ERROR;
    }
}

extern "C" EM_EXPORT EmStatus EM_CALL EternalModule_Disable() noexcept {
    try {
        std::lock_guard lock(state.mutex);
        state.ready = false;
        state.loginPoems.reset();
        state.model.reset();
        state.thread = {};
        return EM_OK;
    } catch (...) { return EM_INTERNAL_ERROR; }
}

extern "C" EM_EXPORT EmStatus EM_CALL EternalModule_Unload() noexcept {
    try {
        std::lock_guard lock(state.mutex);
        state.ready = false;
        state.loginPoems.reset();
        state.model.reset();
        state.thread = {};
        state.directory.clear();
        state.dataDirectory.clear();
        state.host = {};
        return EM_OK;
    } catch (...) { return EM_INTERNAL_ERROR; }
}
