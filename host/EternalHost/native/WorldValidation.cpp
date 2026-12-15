#include "WorldValidation.hpp"
#include "ll/api/event/EventBus.h"
#include "ll/api/event/player/PlayerDestroyBlockEvent.h"
#include "ll/api/event/player/PlayerPlaceBlockEvent.h"
#include "ll/api/service/Bedrock.h"
#include "mc/deps/core/file/PathBuffer.h"
#include "mc/world/level/Level.h"
#include "mc/world/level/dimension/DimensionType.h"
#include "mc/world/level/storage/LevelStorage.h"
#include <nlohmann/json.hpp>
#include <array>
#include <atomic>
#include <charconv>
#include <fstream>
#include <stdexcept>
#include <system_error>
#include <utility>

namespace eternal::adapter {
namespace {
constexpr char configName[] = "world-validation.json";
constexpr char markerName[] = ".eternalworld-validation-id";
namespace fs = std::filesystem;

std::string readBounded(const fs::path& path) {
    // Both files are provisioned by the operator, not by a player or module.
    if (fs::symlink_status(path).type() != fs::file_type::regular)
        throw std::runtime_error("Expected a regular file");
    std::array<char, 4097> data{};
    std::ifstream input(path, std::ios::binary);
    if (!input) throw std::runtime_error("Cannot read validation file");
    input.read(data.data(), static_cast<std::streamsize>(data.size()));
    const auto size = input.gcount();
    if (input.bad() || !input.eof() || size <= 0 || size >= static_cast<std::streamsize>(data.size()))
        throw std::runtime_error("Validation file exceeds its bound");
    return {data.data(),static_cast<std::size_t>(size)};
}

struct Settings {
    fs::path storage;
    std::string instanceText;
    EcId128 instance{};
};

std::optional<Settings> settings(const fs::path& modDirectory) {
    const auto file = modDirectory / "config" / configName;
    std::error_code error;
    const auto status = fs::symlink_status(file,error);
    if (status.type()==fs::file_type::not_found &&
        (!error || error==std::errc::no_such_file_or_directory)) return {};
    if (error) throw std::runtime_error("Cannot inspect World validation configuration");
    bool duplicate=false;
    std::array<bool,3> seen{};
    auto checkKeys = [&](int, nlohmann::json::parse_event_t event, nlohmann::json& value) {
        if (event==nlohmann::json::parse_event_t::key) {
            const auto& key=value.get_ref<const std::string&>();
            const auto index=key=="mode"?0u:key=="storage_path"?1u:key=="world_instance_id"?2u:3u;
            if (index>=seen.size() || seen[index]) duplicate=true;
            else seen[index]=true;
        }
        return true;
    };
    const auto json = nlohmann::json::parse(readBounded(file),checkKeys);
    if (duplicate || !json.is_object() || json.size()!=3 ||
        !json.contains("mode") || !json.contains("storage_path") || !json.contains("world_instance_id") ||
        !json["mode"].is_string() || json["mode"]!="isolated-test" ||
        !json["storage_path"].is_string() || !json["world_instance_id"].is_string())
        throw std::runtime_error("Invalid World validation configuration");
    Settings out;
    const auto& storage=json["storage_path"].get_ref<const std::string&>();
    if (storage.empty() || storage.size()>1024 || storage.find('\0')!=std::string::npos)
        throw std::runtime_error("Invalid World validation path");
    out.storage=fs::u8path(storage);
    if (!out.storage.is_absolute()) throw std::runtime_error("World validation path must be absolute");
    out.instanceText=json["world_instance_id"].get<std::string>();
    const auto& hex=out.instanceText;
    if (hex.size()!=32 || hex.find_first_not_of("0123456789abcdef")!=std::string::npos)
        throw std::runtime_error("Invalid World instance ID");
    const auto hi=std::from_chars(hex.data(),hex.data()+16,out.instance.high,16);
    const auto lo=std::from_chars(hex.data()+16,hex.data()+32,out.instance.low,16);
    if (hi.ec!=std::errc{} || lo.ec!=std::errc{} || (!out.instance.high && !out.instance.low))
        throw std::runtime_error("Invalid World instance ID");
    return out;
}

bool matchesMarker(const fs::path& storage,std::string_view id) {
    auto marker=readBounded(storage/markerName);
    if (!marker.empty() && marker.back()=='\n') {
        marker.pop_back();
        if (!marker.empty() && marker.back()=='\r') marker.pop_back();
    }
    return marker==id;
}

const EwNativeApi* findPolicy(eternal::host::Host& host) noexcept {
    const EmServiceRequest request{sizeof(EmServiceRequest),EM_STRUCT_VERSION,
        {EW_NATIVE_SERVICE,sizeof(EW_NATIVE_SERVICE)-1,0},EW_NATIVE_MAJOR,EW_NATIVE_MINOR,0,0};
    EmServiceReference reference{sizeof(EmServiceReference),EM_STRUCT_VERSION};
    if (host.queryService(request,reference)!=EM_OK || !reference.table ||
        reference.table_size<sizeof(EwNativeApi)) return nullptr;
    const auto* api=static_cast<const EwNativeApi*>(reference.table);
    if (api->struct_size<sizeof(*api) || api->struct_size>reference.table_size ||
        api->struct_version!=EW_NATIVE_STRUCT_VERSION || api->api_major!=EW_NATIVE_MAJOR ||
        !api->check) return nullptr;
    // EW_NATIVE_MINOR=0 in this release. Discovery enforces it before returning.
    return api;
}
} // namespace

struct WorldValidation::State {
    eternal::host::Host& host;
    eternal::host::LogSink log;
    ResolveActor actor;
    std::atomic_bool active{false};
    // Only written/read on Host's game thread. disable() merely revokes active;
    // the final LL stop callback can run before the server thread exits.
    Level* level{};
    std::string rawStorage;
    EcId128 instance{};
    ll::event::ListenerPtr destroy;
    ll::event::ListenerPtr place;

    State(eternal::host::Host& host_,eternal::host::LogSink log_,ResolveActor actor_)
        : host(host_),log(std::move(log_)),actor(std::move(actor_)) {}

    template<class Event>
    void enforce(Event& event,uint32_t action) noexcept {
        if (!active.load(std::memory_order_acquire) || event.isCancelled() || !host.onBoundThread()) return;
        // These two LL engine gameplay events run on the game thread. Without
        // that thread we cannot safely identify the save; do not make a broad
        // cancellation decision affecting another world.
        bool matched=false;
        try {
            auto& player=event.self();
            auto& eventLevel=player.getLevel();
            if (&eventLevel!=level || eventLevel.getLevelStorage().getFullPath().value!=rawStorage)
                return; // A different world was never authorized for these listeners.
            matched=true;
            auto dispatch=host.guardTrustedDispatch();
            if (!dispatch || (!instance.low && !instance.high)) { event.cancel(); return; }
            const auto live=actor(player);
            const auto* api=findPolicy(host);
            if (!live || !api) { event.cancel(); return; }
            const auto& target=event.pos();
            EwPolicyQuery query{};
            query.struct_size=sizeof(query);
            query.struct_version=EW_NATIVE_STRUCT_VERSION;
            query.action=action;
            query.actor=*live;
            query.at={instance,static_cast<int>(player.getDimensionId()),target.x,target.y,target.z};
            if (api->check(&query)!=EC_OK) event.cancel();
        } catch (...) { if (matched) event.cancel(); }
    }
};

WorldValidation::WorldValidation(eternal::host::Host& host,eternal::host::LogSink log,ResolveActor actor)
    : state_(std::make_shared<State>(host,std::move(log),std::move(actor))) {}
WorldValidation::~WorldValidation() { disable(); }
void WorldValidation::disable() noexcept {
    state_->active.store(false,std::memory_order_release);
}

bool WorldValidation::enable(const fs::path& modDirectory) {
    auto& state=*state_;
    disable();
    bool matchedStorage=false;
    try {
        const auto configured=settings(modDirectory);
        if (!configured) return true; // Production/default: no listeners, no behavior change.
        if (!state.host.onBoundThread()) throw std::runtime_error("World validation must bind on the game thread");
        auto live=ll::service::getLevel();
        if (!live) throw std::runtime_error("World validation could not resolve the live level");
        const auto storageText=live->getLevelStorage().getFullPath().value;
        if (storageText.empty()) throw std::runtime_error("Missing live storage path");
        const auto storage=fs::canonical(fs::u8path(storageText));
        // No seed/display-name comparisons, path creation, or file writes.
        std::error_code compareError;
        if (!fs::equivalent(configured->storage,storage,compareError) || compareError) {
            state.log(EM_LOG_WARNING,"World validation inactive: storage does not match the configured isolated save");
            return true;
        }
        matchedStorage=true;
        state.rawStorage=storageText;
        state.level=&*live;
        state.instance={}; // Exact path opted in, but deny edits until the marker proves the save identity.
        try {
            if (matchesMarker(storage,configured->instanceText)) state.instance=configured->instance;
        } catch (...) {
            // A missing/bad marker does not widen the scope to other worlds.
        }
        auto& bus=ll::event::EventBus::getInstance();
        // Same lifetime convention as LLAdapter: keep resident listeners across
        // disable/enable, with an atomic inactive gate and no dangling captures.
        const std::weak_ptr<State> access=state_;
        if (!state.destroy)
            state.destroy=bus.emplaceListener<ll::event::PlayerDestroyBlockEvent>(
                [access](auto& event) { if (auto owner=access.lock()) owner->enforce(event,EW_BREAK); },
                ll::event::EventPriority::Highest);
        if (!state.place)
            state.place=bus.emplaceListener<ll::event::PlayerPlacingBlockEvent>(
                [access](auto& event) { if (auto owner=access.lock()) owner->enforce(event,EW_PLACE); },
                ll::event::EventPriority::Highest);
        if (!state.destroy || !state.place) throw std::runtime_error("World validation listener registration failed");
        const bool identified=(state.instance.low || state.instance.high);
        if (identified && findPolicy(state.host))
            state.log(EM_LOG_INFO,"Isolated World validation: block break and place policies armed");
        else
            state.log(EM_LOG_WARNING,"Isolated World validation: block edits denied until identity and policy are ready");
        state.active.store(true,std::memory_order_release);
        return true;
    } catch (...) {
        state.log(EM_LOG_ERROR,"World validation refused to arm: check isolated configuration and listeners");
        // No matching save is known: do not deny play in an unrelated world.
        // Registration failure for an exact opted-in world fails Host Enable.
        return !matchedStorage;
    }
}
} // namespace eternal::adapter
