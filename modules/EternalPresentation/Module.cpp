#include "EternalSDK/Module/Module.hpp"
#include "domain/Presentation.hpp"
#include <cstring>
#include <memory>
#include <mutex>
#include <thread>

namespace {
using eternal::presentation::Json;
using eternal::presentation::Model;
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
    std::filesystem::path directory;
    std::thread::id thread;
    std::unique_ptr<Model> model;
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
        {
            std::lock_guard lock(state.mutex);
            if (!state.host.instance) return EM_NOT_READY;
            if (state.model) return EM_CONFLICT;
            host = state.host;
            state.model = std::make_unique<Model>(Model::load(state.directory));
            state.thread = std::this_thread::get_id();
        }
        const EmStatus published = host.publish_service(host.instance, &offer);
        std::lock_guard lock(state.mutex);
        if (published == EM_OK) state.ready = true;
        else { state.model.reset(); state.thread = {}; }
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
        state.model.reset();
        state.thread = {};
        return EM_OK;
    } catch (...) { return EM_INTERNAL_ERROR; }
}

extern "C" EM_EXPORT EmStatus EM_CALL EternalModule_Unload() noexcept {
    try {
        std::lock_guard lock(state.mutex);
        state.ready = false;
        state.model.reset();
        state.thread = {};
        state.directory.clear();
        state.host = {};
        return EM_OK;
    } catch (...) { return EM_INTERNAL_ERROR; }
}
