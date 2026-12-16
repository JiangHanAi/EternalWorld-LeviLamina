#include "WorldDeathValidation.hpp"
#include "ll/api/event/EventBus.h"
#include "ll/api/event/player/PlayerDieEvent.h"
#include "ll/api/service/Bedrock.h"
#include "mc/deps/core/file/PathBuffer.h"
#include "mc/world/actor/player/Player.h"
#include "mc/world/level/Level.h"
#include "mc/world/level/dimension/DimensionType.h"
#include "mc/world/level/storage/LevelStorage.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <stdexcept>
#include <string>
#include <utility>

namespace eternal::adapter {
namespace {
using Clock=std::chrono::steady_clock;
using namespace std::chrono_literals;
constexpr auto proofWindow=3s;
constexpr auto retryDelay=250ms;
constexpr std::size_t maxObservations=128, writesPerTick=4;

bool present(EcId128 id) noexcept {return id.low || id.high;}
bool same(const WorldTravelSession& a,const WorldTravelSession& b) noexcept {
    return a.generation && a.generation==b.generation && a.id.low==b.id.low && a.id.high==b.id.high;
}
struct Provider {
    const EwNativeApi* api{};
    std::uint64_t generation{};
};
Provider provider(eternal::host::Host& host) noexcept {
    const EmServiceRequest request{sizeof(request),EM_STRUCT_VERSION,
        {EW_NATIVE_SERVICE,sizeof(EW_NATIVE_SERVICE)-1,0},EW_NATIVE_MAJOR,EW_NATIVE_MINOR,0,0};
    EmServiceReference out{sizeof(out),EM_STRUCT_VERSION};
    if (host.queryService(request,out)!=EM_OK || !out.table || !out.generation ||
        out.api_major!=EW_NATIVE_MAJOR || out.api_minor<EW_NATIVE_MINOR ||
        out.table_size<sizeof(EwNativeApi)) return {};
    const auto* api=static_cast<const EwNativeApi*>(out.table);
    if (api->struct_size<sizeof(*api) || api->struct_size>out.table_size ||
        api->struct_version!=EW_NATIVE_STRUCT_VERSION || api->api_major!=EW_NATIVE_MAJOR ||
        api->api_minor<EW_NATIVE_MINOR || !api->observe) return {};
    return {api,out.generation};
}
std::optional<EwBlock> deathPoint(Player& player,EcId128 world) {
    const auto dim=static_cast<int>(player.getDimensionId());
    const auto point=player.getFeetPos();
    if (dim<0 || dim>2 || !std::isfinite(point.x) || !std::isfinite(point.y) || !std::isfinite(point.z))
        return {};
    const double x=std::floor(point.x), y=std::floor(point.y), z=std::floor(point.z);
    if (x < -EW_COORDINATE_LIMIT || x>=EW_COORDINATE_LIMIT ||
        z < -EW_COORDINATE_LIMIT || z>=EW_COORDINATE_LIMIT ||
        y < -2048.0 || y>=2048.0) return {};
    return EwBlock{world,dim,static_cast<int32_t>(x),static_cast<int32_t>(y),static_cast<int32_t>(z)};
}
} // namespace

struct WorldDeathValidation::Impl {
    struct Entry {
        WorldTravelSession session{};
        EwObservation observation{};
        std::uint64_t providerGeneration{};
        Clock::time_point expires{}, nextTry{};
        bool closed{}, seen{};
    };
    // Game-thread-owned state. Off-thread stop can only revoke the gate.
    std::atomic_bool active{false};
    eternal::host::Host* host{};
    Level* level{};
    std::string raw;
    EcId128 world{};
    TravelValidation::Resolve resolve;
    TravelValidation::Issue issue;
    ll::event::ListenerPtr death;
    std::array<Entry,maxObservations> entries{};
    struct Proof { WorldTravelSession session{}; EcRequestId original{}; };
    std::array<Proof,maxObservations> confirmed{};

    void revokeOriginal(WorldTravelSession who) noexcept {
        for (auto& proof:confirmed) if (same(proof.session,who)) proof={};
    }
    void commitOriginal(WorldTravelSession who,EcRequestId original) noexcept {
        revokeOriginal(who);
        for (auto& proof:confirmed) if (!proof.session.generation) {
            proof={who,original};
            return;
        }
    }

    bool bound() const noexcept {
        return active.load(std::memory_order_acquire) && host && host->onBoundThread();
    }
    bool inScope(Level& current) const {
        const auto live=ll::service::getLevel();
        return live && &current==level && &*live==level && current.getLevelStorage().getFullPath().value==raw;
    }
    auto find(WorldTravelSession who) {
        return std::find_if(entries.begin(),entries.end(),[&](const Entry& e){return same(e.session,who);});
    }
    void capture(Player& player) {
        if (!bound() || player.isSimulated() || !inScope(player.getLevel())) return;
        // Even a new event that cannot be recorded must not leave a prior
        // death available for a charged return in this session.
        const auto who=resolve(player);
        if (!who || !present(who->id) || !who->generation) {confirmed={};return;}
        revokeOriginal(*who);
        auto guard=host->guardTrustedDispatch();
        if (!guard || !player.isPlayerInitialized() || !player.isInWorld() || find(*who)!=entries.end()) return;
        const auto free=std::find_if(entries.begin(),entries.end(),
            [](const Entry& e){return !e.session.generation;});
        if (free==entries.end()) return; // No eviction that could log a death twice.
        const auto point=deathPoint(player,world);
        const auto module=provider(*host);
        if (!point || !module.api) return;
        const auto key=issue();
        if (!present(key)) return;
        const auto wall=std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();
        if (wall<0) return;
        EwObservation event{};
        event.struct_size=sizeof(event);
        event.struct_version=EW_NATIVE_STRUCT_VERSION;
        event.operation=EW_OBS_DEATH;
        event.actor=who->id;
        event.event_id=key;
        event.position=*point;
        event.unix_ms=wall;
        const auto now=Clock::now();
        // PlayerDieEvent is before the engine's original die implementation.
        // Capture geometry now, but never persist merely from this callback.
        *free={*who,event,module.generation,now+proofWindow,now,false,false};
    }
    void verify(Level& current) {
        if (std::none_of(entries.begin(),entries.end(),[](const Entry& e){return e.session.generation;})) return;
        if (!inScope(current)) {
            const auto live=ll::service::getLevel();
            if (!live || !inScope(*live)) {entries={};confirmed={};}
            return;
        }
        auto guard=host->guardTrustedDispatch();
        if (!guard) return;
        const auto module=provider(*host);
        const auto now=Clock::now();
        for (auto& e:entries) e.seen=false;
        std::size_t remaining=writesPerTick;
        current.forEachPlayer([&](Player& player) {
            if (player.isSimulated() || !player.isPlayerInitialized() ||
                &player.getLevel()!=level) return true;
            const auto who=resolve(player);
            if (!who) return true;
            const auto it=find(*who);
            if (it==entries.end() || it->seen) return true;
            auto& e=*it;
            e.seen=true;
            if (e.closed) {
                // Hold through the entire death screen. Only a confirmed
                // live return or a changed/ended session can rearm this life.
                if (player.isInWorld() && player.isAlive() && !player.isDead()) e={};
                return true;
            }
            if (now>=e.expires || module.generation!=e.providerGeneration ||
                static_cast<int>(player.getDimensionId())!=e.observation.position.dimension) {
                e.closed=true;
                e.observation={};
                return true;
            }
            if (!active.load(std::memory_order_acquire) || !remaining || now<e.nextTry || !module.api ||
                !player.isInWorld() || !player.isDead() || player.isAlive()) return true;
            --remaining;
            const auto result=module.api->observe(&e.observation);
            if (result==EC_OK) commitOriginal(e.session,e.observation.event_id);
            if (result==EC_STORAGE_FAILURE) {
                // Retry only the same event key, coordinates and timestamp.
                // An uncertain write is never retried as a new death.
                e.nextTry=now+retryDelay;
            } else {
                // EC_OK wrote the owner record. All other results close
                // without claiming recording or causing a gameplay action.
                e.closed=true;
                e.observation={};
            }
            return true;
        });
        for (auto& e:entries) if (e.session.generation && !e.seen) e={};
    }
};

WorldDeathValidation::WorldDeathValidation():impl_(std::make_shared<Impl>()) {}
WorldDeathValidation::~WorldDeathValidation() {disable();}
void WorldDeathValidation::enable(eternal::host::Host& host,Level& level,std::string_view storage,EcId128 instance,
                                  TravelValidation::Resolve resolve,TravelValidation::Issue issue) {
    disable();
    if (!host.onBoundThread() || storage.empty() || !present(instance) || !resolve || !issue)
        throw std::runtime_error("Death log requires a verified isolated save");
    impl_->host=&host;
    impl_->level=&level;
    impl_->raw.assign(storage);
    impl_->world=instance;
    impl_->entries={};
    impl_->confirmed={};
    impl_->resolve=std::move(resolve);
    impl_->issue=std::move(issue);
    if (!impl_->death) {
        const std::weak_ptr<Impl> access=impl_;
        impl_->death=ll::event::EventBus::getInstance().emplaceListener<ll::event::PlayerDieEvent>(
            [access](ll::event::PlayerDieEvent& event) {
                if (const auto live=access.lock()) {
                    try {live->capture(event.self());}
                    catch (...) {
                        if (live->bound()) live->confirmed={};
                    }
                }
            },ll::event::EventPriority::Highest);
    }
    if (!impl_->death) throw std::runtime_error("Could not attach isolated player death observer");
    impl_->active.store(true,std::memory_order_release);
}
void WorldDeathValidation::disable() noexcept {impl_->active.store(false,std::memory_order_release);}
void WorldDeathValidation::onTick(Level& level) noexcept {
    if (!impl_->bound()) return;
    try {impl_->verify(level);} catch (...) {}
}
void WorldDeathValidation::onDisconnect(WorldTravelSession who) noexcept {
    if (!impl_->bound()) return;
    const auto entry=impl_->find(who);
    if (entry!=impl_->entries.end()) *entry={};
    impl_->revokeOriginal(who);
}
std::optional<EcRequestId> WorldDeathValidation::confirmedOriginal(WorldTravelSession who) noexcept {
    if (!impl_->bound()) return {};
    for (const auto& proof:impl_->confirmed)
        if (same(proof.session,who) && present(proof.original)) return proof.original;
    return {};
}
} // namespace eternal::adapter
