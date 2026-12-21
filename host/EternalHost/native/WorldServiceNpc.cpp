#include "WorldServiceNpc.hpp"
#include "ContentHandbook.hpp"
#include "ll/api/form/SimpleForm.h"
#include "ll/api/memory/Hook.h"
#include "mc/deps/core/file/PathBuffer.h"
#include "mc/legacy/ActorUniqueID.h"
#include "mc/world/actor/player/Player.h"
#include "mc/world/gamemode/SurvivalMode.h"
#include "mc/world/item/HandSlot.h"
#include "mc/world/item/ItemStack.h"
#include "mc/world/level/BlockPos.h"
#include "mc/world/level/BlockSource.h"
#include "mc/world/level/Level.h"
#include "mc/world/level/ShapeType.h"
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
namespace fs=std::filesystem;
using Clock=std::chrono::steady_clock;
constexpr auto configName="world-service-npcs-validation.json";
constexpr auto repeatWindow=std::chrono::milliseconds(800);
constexpr std::int32_t coordLimit=30000000;

enum class Service { Handbook, Bank, Inn, Station, Commissions, Market, Stalls, Reputation, Fenghua, Arena };
struct Binding {
    ActorUniqueID actor{};
    std::string tag;
    int dimension{};
    BlockPos cell{};
    Service service{};
};

std::string readBounded(const fs::path& path) {
    if (fs::symlink_status(path).type()!=fs::file_type::regular)
        throw std::runtime_error("Expected a regular isolated NPC binding file");
    std::array<char,4097> buffer{};
    std::ifstream input(path,std::ios::binary);
    if (!input) throw std::runtime_error("Cannot open isolated NPC binding file");
    input.read(buffer.data(),static_cast<std::streamsize>(buffer.size()));
    const auto used=input.gcount();
    if (input.bad() || !input.eof() || used<1 || used>=static_cast<std::streamsize>(buffer.size()))
        throw std::runtime_error("Isolated NPC binding file length invalid");
    return {buffer.data(),static_cast<std::size_t>(used)};
}
int integer(const nlohmann::json& value,int low,int high) {
    if (!value.is_number_integer() ||
        (value.is_number_unsigned()&&value.get<std::uint64_t>()>static_cast<std::uint64_t>(high)))
        throw std::runtime_error("Invalid NPC binding coordinate");
    const auto n=value.get<std::int64_t>();
    if (n<low||n>high) throw std::runtime_error("NPC binding coordinate out of range");
    return static_cast<int>(n);
}
std::vector<Binding> settings(const fs::path& directory,std::string_view marker) {
    const auto file=directory/"config"/configName;
    std::error_code error;
    const auto state=fs::symlink_status(file,error);
    if (state.type()==fs::file_type::not_found&&(!error||error==std::errc::no_such_file_or_directory)) return {};
    if (error) throw std::runtime_error("Cannot inspect isolated NPC binding configuration");
    constexpr std::array<std::string_view,3> keys{"schema_version","world_instance_id","bindings"};
    std::array<bool,keys.size()> seen{};
    auto validateKey=[&](int depth,nlohmann::json::parse_event_t ev,nlohmann::json& value) {
        if (depth>4) throw std::runtime_error("NPC config nesting exceeds bound");
        if (ev==nlohmann::json::parse_event_t::key) {
            const auto& key=value.get_ref<const std::string&>();
            const auto found=std::find(keys.begin(),keys.end(),key);
            if (depth!=1 || found==keys.end() || seen[static_cast<std::size_t>(found-keys.begin())])
                throw std::runtime_error("Unknown or duplicate NPC binding configuration key");
            seen[static_cast<std::size_t>(found-keys.begin())]=true;
        }
        return true;
    };
    const auto json=nlohmann::json::parse(readBounded(file),validateKey);
    if (!json.is_object()||json.size()!=keys.size()||
        !std::all_of(seen.begin(),seen.end(),[](bool present){return present;})||
        integer(json.at("schema_version"),1,1)!=1||
        !json.at("world_instance_id").is_string()||
        json.at("world_instance_id").get_ref<const std::string&>()!=marker)
        throw std::runtime_error("NPC binding not for this verified isolated save");
    const auto& entries=json.at("bindings");
    if (!entries.is_array()||entries.empty()||entries.size()>10)
        throw std::runtime_error("Isolated NPC bindings require one to ten rows");
    std::vector<Binding> result;
    for (const auto& row:entries) {
        if (!row.is_array()||row.size()!=4||!row[0].is_string()||!row[1].is_string()||
            !row[2].is_array()||row[2].size()!=4||!row[3].is_string())
            throw std::runtime_error("Malformed NPC binding");
        Binding binding;
        const auto& id=row[0].get_ref<const std::string&>();
        const auto parsed=std::from_chars(id.data(),id.data()+id.size(),binding.actor.rawID);
        if (parsed.ec!=std::errc{} || parsed.ptr!=id.data()+id.size() || !binding.actor.rawID ||
            binding.actor==ActorUniqueID::INVALID_ID() || id!=std::to_string(binding.actor.rawID))
            throw std::runtime_error("Invalid NPC actor unique ID");
        binding.tag=row[1].get<std::string>();
        if (binding.tag.size()<16||binding.tag.size()>48||!binding.tag.starts_with("ew_service_")||
            binding.tag.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_")!=std::string::npos)
            throw std::runtime_error("Invalid operator NPC identity tag");
        const auto& cell=row[2];
        binding.dimension=integer(cell[0],0,2);
        binding.cell={integer(cell[1],-coordLimit,coordLimit),integer(cell[2],-2048,2047),
                      integer(cell[3],-coordLimit,coordLimit)};
        const auto& service=row[3].get_ref<const std::string&>();
        if (service=="handbook") binding.service=Service::Handbook;
        else if (service=="bank") binding.service=Service::Bank;
        else if (service=="inn") binding.service=Service::Inn;
        else if (service=="station") binding.service=Service::Station;
        else if (service=="commissions") binding.service=Service::Commissions;
        else if (service=="market") binding.service=Service::Market;
        else if (service=="stalls") binding.service=Service::Stalls;
        else if (service=="reputation") binding.service=Service::Reputation;
        else if (service=="fenghua") binding.service=Service::Fenghua;
        else if (service=="arena") binding.service=Service::Arena;
        else throw std::runtime_error("Unknown isolated NPC service");
        for (const auto& other:result) {
            if (other.actor==binding.actor || other.tag==binding.tag ||
                (other.dimension==binding.dimension && other.cell.x==binding.cell.x &&
                 other.cell.y==binding.cell.y && other.cell.z==binding.cell.z))
                throw std::runtime_error("Duplicate isolated NPC identity or position");
        }
        result.push_back(std::move(binding));
    }
    return result;
}
bool same(const WorldTravelSession& a,const WorldTravelSession& b) noexcept {
    return a.generation==b.generation && a.id.low==b.id.low && a.id.high==b.id.high;
}
bool finite(const Vec3& p) noexcept {
    return std::isfinite(p.x)&&std::isfinite(p.y)&&std::isfinite(p.z);
}
std::atomic<std::shared_ptr<WorldServiceNpc::Scope>> activeNpc{};
} // namespace

struct WorldServiceNpc::Scope {
    eternal::host::Host& host;
    Level& level;
    std::string storage;
    TravelValidation::Resolve resolve;
    OpenPanel bank;
    OpenPanel inn,station,commissions,market,stalls,reputation,fenghua,arena;
    std::vector<Binding> bindings;
    fs::path markerFile;
    std::string marker;
    struct Gesture {
        WorldTravelSession session{};
        ActorUniqueID npc{};
        Clock::time_point until{};
        bool handled{};
    };
    std::array<Gesture,64> recent{};

    const Binding* find(Actor& target) const {
        if (target.isPlayer()||!target.isInWorld()||target.isDead()||
            &target.getLevel()!=&level||target.getTypeName()!="minecraft:npc"||!target.hasUniqueID())
            return nullptr;
        const auto id=target.getOrCreateUniqueID(); // hasUniqueID() above: never allocate an identity.
        const auto binding=std::find_if(bindings.begin(),bindings.end(),
            [id](const Binding& entry){return entry.actor==id;});
        if (binding==bindings.end()||!target.hasTag(binding->tag)||
            level.fetchEntity(id,false)!=&target ||
            static_cast<int>(target.getDimensionId())!=binding->dimension) return nullptr;
        const auto feet=target.getFeetPos();
        const auto& p=binding->cell;
        if (!finite(feet)||std::floor(feet.x)!=p.x||std::floor(feet.y)!=p.y||std::floor(feet.z)!=p.z)
            return nullptr;
        const auto& region=target.getDimensionBlockSourceConst();
        return p.y>=region.getMinHeight()&&p.y<region.getMaxHeight()&&region.getChunkAt(p)?&*binding:nullptr;
    }

    bool markerValid() const noexcept {
        try {
            auto value=readBounded(markerFile);
            if (value.ends_with('\n')) {
                value.pop_back();
                if (value.ends_with('\r')) value.pop_back();
            }
            return value==marker;
        } catch (...) { return false; }
    }
    bool playerReady(Player& player) const {
        return markerValid() && !player.isSimulated() && player.isPlayerInitialized() && !player.isLoading() &&
            player.isAlive() && player.isInWorld() && &player.getLevel()==&level &&
            level.getLevelStorage().getFullPath().value==storage;
    }
    bool near(Player& player,Actor& target,const Binding& binding) const {
        const auto mode=player.getPlayerGameType();
        if (mode!=GameType::Survival && mode!=GameType::Adventure) return false;
        if (static_cast<int>(player.getDimensionId())!=binding.dimension) return false;
        const auto eye=player.getEyePos(), goal=target.getHeadPos();
        if (!finite(eye)||!finite(goal)) return false;
        const double dx=static_cast<double>(eye.x)-goal.x,dy=static_cast<double>(eye.y)-goal.y,
                     dz=static_cast<double>(eye.z)-goal.z;
        return dx*dx+dy*dy+dz*dz<=25.0 && player.canSee(goal,ShapeType::Collision);
    }
    bool handle(Player& player,Actor& target,HandSlot hand,std::weak_ptr<Scope> weak) {
        if (hand!=HandSlot::Mainhand || !playerReady(player) || player.isSneaking() ||
            !player.getCarriedItem().isNull()) return false;
        const auto* binding=find(target);
        if (!binding || !near(player,target,*binding)) return false;
        const auto session=resolve(player);
        if (!session||!session->generation) return false;
        const auto now=Clock::now();
        const auto duplicate=std::find_if(recent.begin(),recent.end(),[&](const Gesture& g){
            return g.until>now&&same(g.session,*session);
        });
        if (duplicate!=recent.end()) return duplicate->handled&&duplicate->npc==binding->actor;
        auto oldest=std::min_element(recent.begin(),recent.end(),
            [](const Gesture& a,const Gesture& b){return a.until<b.until;});
        if (oldest->until>now) return false; // Do not evict someone else's active cooldown.
        *oldest={*session,binding->actor,now+repeatWindow,false};
        bool opened=false;
        const auto service=binding->service;
        auto lease=[weak=std::move(weak),owner=*session,id=binding->actor,service,
                    expires=now+std::chrono::minutes(2)](Player& sender) noexcept {
            try {
                const auto current=weak.lock();
                if (!current || activeNpc.load(std::memory_order_acquire)!=current ||
                    Clock::now()>=expires || !current->host.onBoundThread() ||
                    !current->playerReady(sender)) return false;
                const auto live=current->resolve(sender);
                if (!live || !same(*live,owner)) return false;
                auto* actor=current->level.fetchEntity(id,false);
                const auto* attached=actor?current->find(*actor):nullptr;
                return attached && attached->actor==id && attached->service==service &&
                    current->near(sender,*actor,*attached);
            } catch (...) { return false; }
        };
        if (service==Service::Handbook) opened=handbook::home(host,player,std::move(lease));
        else {
            const auto& open=service==Service::Bank?bank:service==Service::Inn?inn:
                service==Service::Station?station:service==Service::Commissions?commissions:
                service==Service::Market?market:service==Service::Stalls?stalls:
                service==Service::Reputation?reputation:service==Service::Arena?arena:fenghua;
            if (open) opened=open(player,std::move(lease));
        }
        oldest->handled=opened;
        return opened;
    }
};
namespace {
// Hook the actual SurvivalMode override, not the GameMode base thunk.
// The engine-resolved Actor is the only target; the click vector is not proof.
LL_TYPE_INSTANCE_HOOK(
    IsolatedWorldServiceNpcInteract,ll::memory::HookPriority::Normal,
    SurvivalMode,&SurvivalMode::$interact,bool,Actor& target,Vec3 const& location,HandSlot hand
) {
    const auto scope=activeNpc.load(std::memory_order_acquire);
    if (scope && scope->host.onBoundThread()) {
        auto dispatch=scope->host.guardTrustedDispatch();
        if (dispatch && activeNpc.load(std::memory_order_acquire)==scope) {
            try { if (scope->handle(this->mPlayer,target,hand,scope)) return true; }
            catch (...) { /* Do not consume unrelated native interaction on error. */ }
        }
    }
    return origin(target,location,hand);
}
} // namespace

WorldServiceNpc::WorldServiceNpc(eternal::host::Host& host,TravelValidation::Resolve resolve,
                                 OpenPanel bank,OpenPanel inn,OpenPanel commissions,
                                 OpenPanel market,OpenPanel stalls,OpenPanel reputation,OpenPanel fenghua)
    :host_(host),resolve_(std::move(resolve)),bank_(std::move(bank)),inn_(std::move(inn)),
     commissions_(std::move(commissions)),market_(std::move(market)),stalls_(std::move(stalls)),
     reputation_(std::move(reputation)),fenghua_(std::move(fenghua)) {}
WorldServiceNpc::~WorldServiceNpc(){disable();}
void WorldServiceNpc::enable(Level& level,std::string_view storage,EcId128 world,std::string_view marker,
                             const fs::path& modDirectory,OpenPanel station,OpenPanel arena) {
    disable();
    if (!host_.onBoundThread()||storage.empty()||marker.empty()||(!world.low&&!world.high)||!resolve_)
        throw std::runtime_error("NPC service requires an identified isolated save");
    auto bindings=settings(modDirectory,marker);
    if (bindings.empty()) return;
    const auto markerFile=fs::canonical(fs::u8path(storage))/".eternalworld-validation-id";
    auto proposed=std::make_shared<Scope>(Scope{host_,level,std::string(storage),resolve_,bank_,inn_,
        std::move(station),commissions_,market_,stalls_,reputation_,fenghua_,std::move(arena),std::move(bindings),markerFile,std::string(marker)});
    if (!proposed->markerValid()) throw std::runtime_error("NPC save marker no longer matches");
    std::shared_ptr<Scope> expected;
    if (!activeNpc.compare_exchange_strong(expected,proposed,std::memory_order_acq_rel))
        throw std::runtime_error("NPC service hook is already in use");
    try {
        if (IsolatedWorldServiceNpcInteract::hook()!=0)
            throw std::runtime_error("NPC interaction hook unavailable");
        hooked_=true;
        scope_=std::move(proposed);
    } catch (...) {
        (void)activeNpc.compare_exchange_strong(proposed,{},std::memory_order_acq_rel);
        throw;
    }
}
void WorldServiceNpc::disable() noexcept {
    if (scope_) {
        auto old=scope_;
        (void)activeNpc.compare_exchange_strong(old,{},std::memory_order_acq_rel);
        scope_.reset();
    }
    if (hooked_) {
        (void)IsolatedWorldServiceNpcInteract::unhook();
        hooked_=false;
    }
}
} // namespace eternal::adapter
