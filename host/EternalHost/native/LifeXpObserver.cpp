#include "LifeXpObserver.hpp"
#include "NativePlayerXp.hpp"
#include "EternalSDK/Life/native_orb_xp_abi.h"
#include "ll/api/memory/Hook.h"
#include "ll/api/service/Bedrock.h"
#include "mc/deps/core/file/PathBuffer.h"
#include "mc/entity/components/ActorUniqueIDComponent.h"
#include "mc/world/actor/item/ExperienceOrb.h"
#include "mc/world/level/Level.h"
#include "mc/world/level/storage/LevelStorage.h"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <chrono>
#include <fstream>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace eternal::adapter {
namespace {
namespace fs=std::filesystem;
using Clock=std::chrono::steady_clock;
constexpr std::size_t maxBuffered=256;
int64_t wall() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
}
std::string privateFile(const fs::path& path) {
    if(fs::symlink_status(path).type()!=fs::file_type::regular)throw std::runtime_error("Expected a private XP file");
    std::array<char,4097> bytes{};
    std::ifstream input(path,std::ios::binary);
    if(!input)throw std::runtime_error("Unreadable XP file");
    input.read(bytes.data(),static_cast<std::streamsize>(bytes.size()));
    const auto length=input.gcount();
    if(input.bad()||!input.eof()||length<1||length>=static_cast<std::streamsize>(bytes.size()))
        throw std::runtime_error("Invalid XP file");
    return {bytes.data(),static_cast<std::size_t>(length)};
}
struct OptIn {fs::path canonical;std::string raw,marker;EcId128 world{};};
OptIn optIn(const fs::path& mod,Level& level) {
    bool malformed{};
    std::array<bool,3> seen{};
    const auto config=nlohmann::json::parse(privateFile(mod/"config"/"life"/"native-orb-xp.json"),
        [&](int,nlohmann::json::parse_event_t event,nlohmann::json& token) {
            if(event==nlohmann::json::parse_event_t::key) {
                const auto& name=token.get_ref<const std::string&>();
                const auto i=name=="mode"?0u:name=="storage_path"?1u:name=="world_instance_id"?2u:3u;
                if(i>=seen.size()||seen[i])malformed=true;
                else seen[i]=true;
            }
            return true;
        });
    if(malformed||!config.is_object()||config.size()!=3||config.at("mode")!="isolated-test")
        throw std::runtime_error("Invalid orb XP configuration");
    OptIn out{};
    out.marker=config.at("world_instance_id").get<std::string>();
    if(out.marker.size()!=32||out.marker.find_first_not_of("0123456789abcdef")!=out.marker.npos)
        throw std::runtime_error("Invalid orb XP world");
    const auto* ptr=out.marker.data();
    if(std::from_chars(ptr,ptr+16,out.world.high,16).ec!=std::errc{}||
       std::from_chars(ptr+16,ptr+32,out.world.low,16).ec!=std::errc{}||(!out.world.low&&!out.world.high))
        throw std::runtime_error("Invalid orb XP world");
    const auto configured=config.at("storage_path").get<std::string>();
    if(configured.empty()||configured.size()>1024||configured.find('\0')!=configured.npos)
        throw std::runtime_error("Invalid orb XP path");
    const auto path=fs::path(std::u8string(configured.begin(),configured.end()));
    out.raw=level.getLevelStorage().getFullPath().value;
    if(!path.is_absolute()||out.raw.empty())throw std::runtime_error("Unbound orb XP world");
    out.canonical=fs::canonical(fs::u8path(out.raw));
    if(!fs::equivalent(path,out.canonical))throw std::runtime_error("Wrong orb XP save");
    return out;
}
bool matchesMarker(const OptIn& selected) {
    auto actual=privateFile(selected.canonical/".eternalworld-native-orb-xp-id");
    if(!actual.empty()&&actual.back()==char(10)){
        actual.pop_back();
        if(!actual.empty()&&actual.back()==char(13))actual.pop_back();
    }
    return actual==selected.marker;
}
const ElOrbXpApi* service(eternal::host::Host& host,std::uint64_t& generation) {
    const EmServiceRequest request{sizeof(request),EM_STRUCT_VERSION,
        {EL_ORB_XP_SERVICE,sizeof(EL_ORB_XP_SERVICE)-1,0},EL_ORB_XP_MAJOR,EL_ORB_XP_MINOR,0,0};
    EmServiceReference ref{sizeof(ref),EM_STRUCT_VERSION};
    if(host.queryService(request,ref)!=EM_OK||!ref.table||ref.table_size<sizeof(ElOrbXpApi)||
       ref.api_major!=EL_ORB_XP_MAJOR||ref.api_minor<EL_ORB_XP_MINOR||ref.reserved||!ref.generation)return nullptr;
    const auto* api=static_cast<const ElOrbXpApi*>(ref.table);
    if(api->struct_size<sizeof(*api)||api->struct_size>ref.table_size||api->struct_version!=EL_ORB_XP_VERSION||
       api->api_major!=EL_ORB_XP_MAJOR||api->api_minor<EL_ORB_XP_MINOR||!api->bind_world||!api->submit)return nullptr;
    generation=ref.generation;
    return api;
}
bool same(LifeXpObserver::Session a,LifeXpObserver::Session b) {
    return a.id.low==b.id.low&&a.id.high==b.id.high&&a.generation==b.generation&&a.generation;
}
std::optional<ActorUniqueID> savedId(Actor& actor) {
    const auto* component=actor.getEntityContext().tryGetComponent<ActorUniqueIDComponent>();
    if(!component)return {};
    const auto id=component->mActorUniqueID.get();
    if(id==ActorUniqueID::INVALID_ID()||!id.rawID||id.rawID==-1)return {};
    return id;
}
bool eligible(Player& player,Level& world) {
    const auto mode=player.getPlayerGameType();
    return !player.isSimulated()&&player.isAlive()&&player.isPlayerInitialized()&&!player.isLoading()&&
        (mode==GameType::Survival||mode==GameType::Adventure)&& &player.getLevel()==&world;
}
struct Candidate {ElVerifiedOrbXp fact;Clock::time_point observed;};
struct Scope {
    eternal::host::Host& host;
    eternal::host::LogSink log;
    LifeXpObserver::LiveSession session;
    Level& level;
    OptIn config;
    std::uint64_t provider{};
    Clock::time_point lastFlush=Clock::now(),lastWarning=Clock::now()-std::chrono::minutes(1);
    std::atomic_bool accepting{true};
    std::vector<Candidate> pending;
    std::vector<ElVerifiedOrbXp> queued;

    bool world(Level& candidate) const {
        return &candidate==&level&&candidate.getLevelStorage().getFullPath().value==config.raw;
    }
    void warn(std::string_view message) noexcept {
        const auto now=Clock::now();
        if(now-lastWarning>=std::chrono::minutes(1)){
            lastWarning=now;
            try{log(EM_LOG_WARNING,message);}catch(...){}
        }
    }
    void finishConsumed() {
        const auto now=Clock::now();
        for(auto i=pending.begin();i!=pending.end();) {
            if(now-i->observed>std::chrono::seconds(2)){i=pending.erase(i);continue;}
            const auto raw=static_cast<std::int64_t>(i->fact.orb_id);
            auto* orb=level.fetchEntity(ActorUniqueID{raw},false);
            if(orb&&orb->isInWorld()&&orb->isAlive()){++i;continue;}
            if(queued.size()<maxBuffered)queued.push_back(i->fact);
            i=pending.erase(i);
        }
    }
    void save() {
        lastFlush=Clock::now();
        if(queued.empty())return;
        auto dispatch=host.guardTrustedDispatch();
        std::uint64_t current{};
        const auto* api=dispatch?service(host,current):nullptr;
        if(!api||current!=provider){warn("Orb XP storage service changed; batch not transferred");return;}
        if(!matchesMarker(config)){accepting.store(false);warn("Orb XP save marker changed; no batch transferred");return;}
        uint32_t conflicts{};
        if(api->submit(config.world,queued.data(),static_cast<uint32_t>(queued.size()),&conflicts)!=EC_OK) {
            warn("Orb XP batch not durably recorded; retaining bounded observations");return;
        }
        if(conflicts)warn("Duplicate/conflicting native orb evidence ignored");
        queued.clear();
    }
};
std::atomic<std::shared_ptr<Scope>> scope{};
struct Touch {
    Scope& owner;
    Player& player;  // Never retained beyond origin().
    ActorUniqueID playerId,orbId;
    LifeXpObserver::Session session;
    std::int64_t before{},credited{};
    std::uint64_t awardEpoch{};
    unsigned callbacks{};
    bool disputed{};
};
thread_local Touch* touch=nullptr;

LL_TYPE_INSTANCE_HOOK(ObserveNativeOrbAddXp,ll::memory::HookPriority::Lowest,
    Player,&Player::$addExperience,void,int argument) {
    auto* track=touch;
    if(!track)return origin(argument);
    if(&track->player!=this||track->callbacks++||argument<=0||argument>1000000||
       native_player_xp::directAwardEpoch()!=track->awardEpoch){
        track->disputed=true;return origin(argument);
    }
    std::optional<std::int64_t> before;
    try{before=native_player_xp::total(*this);}catch(...){track->disputed=true;}
    origin(argument);
    try{
        // Re-find the original engine entity before reading post-state.
        auto* afterActor=track->owner.level.fetchEntity(track->playerId,false);
        if(afterActor!=this||!afterActor->isPlayer()||!before||*before!=track->before){track->disputed=true;return;}
        const auto after=native_player_xp::total(static_cast<Player&>(*afterActor));
        if(!after||*after<=*before||*after-*before>argument){track->disputed=true;return;}
        track->credited=*after-*before; // Only the positive applied change, never nominal input.
    }catch(...){track->disputed=true;}
}
LL_TYPE_INSTANCE_HOOK(ObserveNativeOrbXpTouch,ll::memory::HookPriority::Lowest,
    ExperienceOrb,&ExperienceOrb::$playerTouch,void,Player& player) {
    const auto active=scope.load(std::memory_order_acquire);
    if(!active||!active->host.onBoundThread()||!active->accepting.load())return origin(player);
    if(touch){touch->disputed=true;return origin(player);}
    std::optional<Touch> observation;
    try{
        if(active->pending.size()+active->queued.size()>=maxBuffered)
            active->warn("Orb XP observation capacity reached; not counting further pickups until flush");
        else if(active->world(getLevel())&&eligible(player,active->level)&&isAlive()&&isInWorld()){
            const auto session=active->session(player);
            const auto source=savedId(*this),actor=savedId(player);
            const auto before=native_player_xp::total(player);
            if(session&&source&&actor&&before&&
               active->level.fetchEntity(*source,false)==this&&active->level.fetchEntity(*actor,false)==&player)
                observation.emplace(Touch{*active,player,*actor,*source,*session,*before,0,
                                          native_player_xp::directAwardEpoch(),0,false});
        }
    }catch(...){}
    if(!observation)return origin(player);
    struct Clear {~Clear(){touch=nullptr;}} clear;
    touch=&*observation;
    origin(player);
    try{
        auto& t=*observation;
        auto* actor=active->level.fetchEntity(t.playerId,false);
        if(!actor||actor!=&player||!actor->isPlayer()||!eligible(static_cast<Player&>(*actor),active->level)||
           t.disputed||t.callbacks!=1||t.credited<=0||native_player_xp::directAwardEpoch()!=t.awardEpoch||
           !active->accepting.load()||scope.load(std::memory_order_acquire)!=active)return;
        auto& confirmed=static_cast<Player&>(*actor);
        const auto now=active->session(confirmed);
        const auto after=native_player_xp::total(confirmed);
        const auto observed=wall();
        if(!now||!same(*now,t.session)||!after||*after!=t.before+t.credited||
           observed<259200000||observed>253402271999999LL)return;
        active->pending.push_back({{sizeof(ElVerifiedOrbXp),EL_ORB_XP_VERSION,t.session.id,
            static_cast<std::uint64_t>(t.orbId.rawID),observed,t.credited},Clock::now()});
    }catch(...){}
}
} // namespace

struct LifeXpObserver::Impl {
    eternal::host::Host& host;
    eternal::host::LogSink log;
    LiveSession session;
    std::shared_ptr<Scope> armed;
    bool addHook{},touchHook{};
    Impl(eternal::host::Host& h,eternal::host::LogSink sink,LiveSession actor)
        : host(h),log(std::move(sink)),session(std::move(actor)) {}
};
LifeXpObserver::LifeXpObserver(eternal::host::Host& host,eternal::host::LogSink log,LiveSession session)
    : impl_(std::make_unique<Impl>(host,std::move(log),std::move(session))) {}
LifeXpObserver::~LifeXpObserver(){disable();}
void LifeXpObserver::enable(const fs::path& mod) noexcept {
    disable();
    try {
        if(!impl_->host.onBoundThread())return;
        std::error_code error;
        const auto path=mod/"config"/"life"/"native-orb-xp.json";
        const auto state=fs::symlink_status(path,error);
        if(state.type()==fs::file_type::not_found&&(!error||error==std::errc::no_such_file_or_directory))return;
        if(error)throw std::runtime_error("Orb XP configuration unavailable");
        const auto level=ll::service::getLevel();
        if(!level)return;
        const auto config=optIn(mod,*level);
        if(!matchesMarker(config))throw std::runtime_error("Orb XP marker mismatch");
        auto dispatch=impl_->host.guardTrustedDispatch();
        std::uint64_t generation{};
        const auto* api=dispatch?service(impl_->host,generation):nullptr;
        if(!api||api->bind_world(config.world)!=EC_OK)return;
        auto active=std::shared_ptr<Scope>(new Scope{impl_->host,impl_->log,impl_->session,*level,config,generation});
        active->pending.reserve(maxBuffered);active->queued.reserve(maxBuffered);
        auto empty=std::shared_ptr<Scope>{};
        if(!scope.compare_exchange_strong(empty,active))return;
        impl_->armed=std::move(active);
        if(ObserveNativeOrbAddXp::hook()!=0)throw std::runtime_error("Could not attach native XP observation");
        impl_->addHook=true;
        if(ObserveNativeOrbXpTouch::hook()!=0)throw std::runtime_error("Could not attach native orb observation");
        impl_->touchHook=true;
        impl_->log(EM_LOG_INFO,"Isolated native orb XP observation enabled");
    }catch(...){
        disable();
        try{impl_->log(EM_LOG_WARNING,"Isolated native orb XP observation not enabled");}catch(...){}
    }
}
void LifeXpObserver::onTick(Level& level) noexcept {
    try {
        auto active=impl_->armed;
        if(!active||!active->host.onBoundThread()||!active->accepting.load()||!active->world(level))return;
        if(!active->pending.empty())active->finishConsumed();
        if(Clock::now()-active->lastFlush>=std::chrono::seconds(30))active->save();
    }catch(...){}
}
void LifeXpObserver::flush() noexcept {
    try {
        auto active=impl_->armed;
        if(!active||!active->host.onBoundThread()||!active->accepting.load())return;
        const auto level=ll::service::getLevel();
        if(!level||!active->world(*level))return;
        active->finishConsumed();
        active->save();
    }catch(...){}
}
void LifeXpObserver::disable() noexcept {
    flush();
    auto active=std::move(impl_->armed);
    if(active){
        active->accepting.store(false,std::memory_order_release);
        auto expected=active;
        scope.compare_exchange_strong(expected,std::shared_ptr<Scope>{});
    }
    if(impl_->touchHook){ObserveNativeOrbXpTouch::unhook();impl_->touchHook=false;}
    if(impl_->addHook){ObserveNativeOrbAddXp::unhook();impl_->addHook=false;}
}
}
