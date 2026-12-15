#include "WorldValidation.hpp"
#include "ll/api/command/CommandHandle.h"
#include "ll/api/command/CommandRegistrar.h"
#include "ll/api/event/EventBus.h"
#include "ll/api/event/player/PlayerDestroyBlockEvent.h"
#include "ll/api/event/player/PlayerPlaceBlockEvent.h"
#include "ll/api/service/Bedrock.h"
#include "mc/deps/core/file/PathBuffer.h"
#include "mc/server/commands/CommandOrigin.h"
#include "mc/server/commands/CommandOriginType.h"
#include "mc/server/commands/CommandOutput.h"
#include "mc/world/level/BlockSource.h"
#include "mc/world/level/Level.h"
#include "mc/world/level/dimension/DimensionType.h"
#include "mc/world/level/storage/LevelStorage.h"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <stdexcept>
#include <system_error>
#include <utility>
#include <vector>

namespace eternal::adapter {
namespace {
constexpr char configName[] = "world-validation.json";
constexpr char markerName[] = ".eternalworld-validation-id";
constexpr char claimsName[] = "world-claim-validation.json";
constexpr std::int32_t plotHalf = EW_FIRST_LAND_WIDTH / 2;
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

struct PlotCenter {
    std::int32_t dimension, x, z;
    bool operator==(const PlotCenter&) const = default;
};
struct Reserved {
    std::int32_t dimension, x0, z0, x1, z1;
};
struct ClaimPolicy {
    std::vector<PlotCenter> centers;
    std::vector<Reserved> reserved;
    bool permits(const PlotCenter& selected) const {
        if (std::find(centers.begin(),centers.end(),selected)==centers.end()) return false;
        return std::none_of(reserved.begin(),reserved.end(),[&](const Reserved& r) {
            return r.dimension==selected.dimension &&
                r.x0<selected.x+plotHalf && r.x1>selected.x-plotHalf &&
                r.z0<selected.z+plotHalf && r.z1>selected.z-plotHalf;
        });
    }
};

std::int32_t boundedInteger(const nlohmann::json& value) {
    if (!value.is_number_integer()) throw std::runtime_error("Expected integer coordinate");
    if (value.is_number_unsigned()) {
        const auto n=value.get<std::uint64_t>();
        if (n>static_cast<std::uint64_t>(EW_COORDINATE_LIMIT))
            throw std::runtime_error("Invalid coordinate");
        return static_cast<std::int32_t>(n);
    }
    const auto n=value.get<std::int64_t>();
    if (n < -EW_COORDINATE_LIMIT || n > EW_COORDINATE_LIMIT)
        throw std::runtime_error("Invalid coordinate");
    return static_cast<std::int32_t>(n);
}

std::optional<ClaimPolicy> claimSettings(const fs::path& modDirectory,std::string_view instance) {
    const auto file=modDirectory/"config"/claimsName;
    std::error_code error;
    const auto status=fs::symlink_status(file,error);
    if (status.type()==fs::file_type::not_found &&
        (!error || error==std::errc::no_such_file_or_directory)) return {};
    if (error) throw std::runtime_error("Cannot inspect verified claim configuration");

    // The two lists use tuples, with no object members nested inside. Reject
    // duplicate/unknown keys rather than allowing last-key-wins geometry.
    std::array<bool,3> seen{};
    bool badKeys=false;
    auto checkKeys=[&](int,nlohmann::json::parse_event_t event,nlohmann::json& value) {
        if (event==nlohmann::json::parse_event_t::key) {
            const auto& key=value.get_ref<const std::string&>();
            const auto index=key=="world_instance_id"?0u:key=="verified_centers"?1u:key=="reserved_bounds"?2u:3u;
            if (index>=seen.size() || seen[index]) badKeys=true;
            else seen[index]=true;
        }
        return true;
    };
    const auto json=nlohmann::json::parse(readBounded(file),checkKeys);
    if (badKeys || !json.is_object() || json.size()!=3 ||
        !json.contains("world_instance_id") || !json.contains("verified_centers") ||
        !json.contains("reserved_bounds") || !json["world_instance_id"].is_string() ||
        std::string_view(json["world_instance_id"].get_ref<const std::string&>())!=instance ||
        !json["verified_centers"].is_array() || json["verified_centers"].empty() ||
        json["verified_centers"].size()>64 || !json["reserved_bounds"].is_array() ||
        json["reserved_bounds"].size()>64) throw std::runtime_error("Invalid verified plot schema");

    ClaimPolicy policy;
    for (const auto& row:json["verified_centers"]) {
        if (!row.is_array() || row.size()!=3) throw std::runtime_error("Invalid plot tuple");
        const PlotCenter center{boundedInteger(row[0]),boundedInteger(row[1]),boundedInteger(row[2])};
        if (center.dimension<0 || center.x-plotHalf < -EW_COORDINATE_LIMIT ||
            center.x+plotHalf > EW_COORDINATE_LIMIT || center.z-plotHalf < -EW_COORDINATE_LIMIT ||
            center.z+plotHalf > EW_COORDINATE_LIMIT ||
            std::find(policy.centers.begin(),policy.centers.end(),center)!=policy.centers.end())
            throw std::runtime_error("Invalid or duplicate plot center");
        policy.centers.push_back(center);
    }
    for (const auto& row:json["reserved_bounds"]) {
        if (!row.is_array() || row.size()!=5) throw std::runtime_error("Invalid reserved tuple");
        const Reserved r{boundedInteger(row[0]),boundedInteger(row[1]),boundedInteger(row[2]),
                         boundedInteger(row[3]),boundedInteger(row[4])};
        if (r.dimension<0 || r.x0>=r.x1 || r.z0>=r.z1)
            throw std::runtime_error("Invalid reserved bounds");
        policy.reserved.push_back(r);
    }
    return policy;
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
    return api;
}
} // namespace

struct WorldValidation::State {
    eternal::host::Host& host;
    eternal::host::LogSink log;
    ResolveActor actor;
    IssueRequest issue;
    TravelValidation travel;
    std::atomic_bool active{false};
    // Only written/read on Host's game thread. disable() merely revokes active;
    // the final LL stop callback can run before the server thread exits.
    Level* level{};
    std::string rawStorage;
    EcId128 instance{};
    std::optional<ClaimPolicy> claims;
    bool claimCommandRegistered{};
    ll::event::ListenerPtr destroy;
    ll::event::ListenerPtr place;

    State(eternal::host::Host& host_,eternal::host::LogSink log_,ResolveActor actor_,IssueRequest issue_)
        : host(host_),log(std::move(log_)),actor(std::move(actor_)),issue(std::move(issue_)),
          travel(host,log,actor,issue) {}

    bool isBoundSave(Player& player) const {
        auto& resolved=player.getLevel();
        return &resolved==level && resolved.getLevelStorage().getFullPath().value==rawStorage;
    }

    void claimFirst(CommandOrigin const& origin,CommandOutput& output) {
        try {
            if (!active.load(std::memory_order_acquire) ||
                !host.onBoundThread() || !claims || (!instance.high && !instance.low) ||
                origin.getOriginType()!=CommandOriginType::Player) {
                output.error("此处未开放首块宅地申领。");
                return;
            }
            auto dispatch=host.guardTrustedDispatch();
            if (!dispatch) { output.error("宅地服务暂不可用。"); return; }
            auto* entity=origin.getEntity();
            if (!entity || !entity->isPlayer()) { output.error("请从已认证的玩家会话申领。"); return; }
            auto& player=static_cast<Player&>(*entity);
            if (!isBoundSave(player) || !player.isInWorld() || !player.isAlive() ||
                (player.getPlayerGameType()!=GameType::Survival &&
                 player.getPlayerGameType()!=GameType::Adventure)) {
                output.error("请在获准的隔离存档内以生存或冒险模式申领。");
                return;
            }
            const auto live=actor(player);
            const auto* api=findPolicy(host);
            if (!live || !api || !api->observe) { output.error("宅地服务暂不可用。"); return; }

            const auto& feet=player.getPosition();
            if (!std::isfinite(feet.x) || !std::isfinite(feet.y) || !std::isfinite(feet.z) ||
                feet.x < -EW_COORDINATE_LIMIT || feet.x >= EW_COORDINATE_LIMIT ||
                feet.z < -EW_COORDINATE_LIMIT || feet.z >= EW_COORDINATE_LIMIT) {
                output.error("当前位置不在可核验的范围。");
                return;
            }
            const auto& source=player.getDimensionBlockSourceConst();
            if (feet.y < source.getMinHeight() || feet.y >= source.getMaxHeight()) {
                output.error("当前位置高度不在可核验的范围。");
                return;
            }
            // Use floor, not truncation toward zero, for negative coordinates.
            const PlotCenter center{static_cast<int>(player.getDimensionId()),
                                    static_cast<int>(std::floor(feet.x)),
                                    static_cast<int>(std::floor(feet.z))};
            if (!claims->permits(center)) {
                output.error("请站在已核验的宅地中心；有禁区重叠的地块不能申领。");
                return;
            }
            const int y=static_cast<int>(std::floor(feet.y));
            const BlockPos min{center.x-plotHalf,y,center.z-plotHalf};
            const BlockPos max{center.x+plotHalf,y,center.z+plotHalf};
            // Pass the outer edge so neither a closed nor half-open chunk
            // query can omit the last plot column. At an aligned edge this
            // can conservatively require one extra neighboring chunk.
            // This is not operator verification of border/reservations.
            if (!source.areChunksFullyLoaded(min,max)) {
                output.error("宅地覆盖的区块尚未全部载入，请稍后再试。");
                return;
            }
            const auto id=issue();
            if (!id.high && !id.low) { output.error("宅地请求未能生成。"); return; }
            EwObservation event{};
            event.struct_size=sizeof(event);
            event.struct_version=EW_NATIVE_STRUCT_VERSION;
            event.operation=EW_OBS_FIRST_LAND;
            event.flags=EW_CHECKED_AREA;
            event.actor=live->id;
            event.event_id=id;
            event.position={instance,center.dimension,center.x,y,center.z};
            event.unix_ms=std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::system_clock::now().time_since_epoch()).count();
            const auto result=api->observe(&event);
            if (result==EC_OK) output.success("首块宅地已免费登记，使用 /ecore native invoke world land 查看。");
            else if (result==EC_CONFLICT) output.error("宅地与已登记地块重叠，未建立新宅地。");
            else if (result==EC_UNSUPPORTED || result==EC_LIMIT_EXCEEDED)
                output.error("首块免费宅地已申领；本入口不处理额外地块或扩建。");
            else output.error("宅地未确认登记。");
        } catch (...) { output.error("宅地未确认登记。"); }
    }

    template<class Event>
    void enforce(Event& event,uint32_t action) noexcept {
        if (!active.load(std::memory_order_acquire) || event.isCancelled() || !host.onBoundThread()) return;
        // These two LL engine gameplay events run on the game thread. Without
        // that thread we cannot safely identify the save; do not make a broad
        // cancellation decision affecting another world.
        bool matched=false;
        try {
            auto& player=event.self();
            if (!isBoundSave(player)) return; // Never affect a different world.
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
            query.actor=live->id;
            query.at={instance,static_cast<int>(player.getDimensionId()),target.x,target.y,target.z};
            if (api->check(&query)!=EC_OK) event.cancel();
        } catch (...) { if (matched) event.cancel(); }
    }
};

WorldValidation::WorldValidation(eternal::host::Host& host,eternal::host::LogSink log,ResolveActor actor,IssueRequest issue)
    : state_(std::make_shared<State>(host,std::move(log),std::move(actor),std::move(issue))) {}
WorldValidation::~WorldValidation() { disable(); }
void WorldValidation::disable() noexcept {
    state_->travel.disable();
    state_->active.store(false,std::memory_order_release);
}
void WorldValidation::onTravelTick(Level& level) noexcept { state_->travel.onTick(level); }
void WorldValidation::onTravelDisconnect(WorldTravelSession session) noexcept {
    state_->travel.onDisconnect(session);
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
        state.claims.reset();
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
        if (identified) {
            try {
                state.claims=claimSettings(modDirectory,configured->instanceText);
                if (state.claims && !state.claimCommandRegistered) {
                    ll::command::CommandRegistrar::getServerInstance().getOrCreateCommand(
                        "ecore","永恒核心：身份与权限诊断",CommandPermissionLevel::Any)
                        .overload().text("claim-first-plot")
                        .execute([access](CommandOrigin const& origin,CommandOutput& output) {
                            if (auto owner=access.lock()) owner->claimFirst(origin,output);
                            else output.error("宅地服务暂不可用。");
                        });
                    state.claimCommandRegistered=true;
                }
            } catch (...) {
                state.claims.reset();
                state.log(EM_LOG_WARNING,"Isolated World first-plot command inactive: verified geometry unavailable");
            }
        }
        if (identified && findPolicy(state.host))
            state.log(EM_LOG_INFO,"Isolated World validation: block break and place policies armed");
        else
            state.log(EM_LOG_WARNING,"Isolated World validation: block edits denied until identity and policy are ready");
        state.active.store(true,std::memory_order_release);
        if (identified) state.travel.enable(modDirectory,configured->instanceText,*live,state.rawStorage);
        return true;
    } catch (...) {
        state.log(EM_LOG_ERROR,"World validation refused to arm: check isolated configuration and listeners");
        // No matching save is known: do not deny play in an unrelated world.
        // Registration failure for an exact opted-in world fails Host Enable.
        return !matchedStorage;
    }
}
} // namespace eternal::adapter
