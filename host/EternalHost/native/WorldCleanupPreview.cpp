#include "WorldCleanupPreview.hpp"
#include "WorldRemainsValidation.hpp"
#include "NativeOrbMergeWatch.hpp"
#include "ll/api/service/Bedrock.h"
#include "mc/deps/core/file/PathBuffer.h"
#include "mc/entity/components/ActorUniqueIDComponent.h"
#include "mc/world/actor/ActorType.h"
#include "mc/world/actor/item/ItemActor.h"
#include "mc/world/actor/player/Player.h"
#include "mc/world/level/BlockSource.h"
#include "mc/world/level/BlockPos.h"
#include "mc/world/level/Level.h"
#include "mc/world/level/Tick.h"
#include "mc/world/level/dimension/DimensionType.h"
#include "mc/world/level/storage/LevelStorage.h"
#include "mc/world/phys/AABB.h"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <utility>
#include <vector>

namespace eternal::adapter {
namespace {
namespace fs=std::filesystem;
using Clock=std::chrono::steady_clock;
using namespace std::chrono_literals;
constexpr auto cadence=900s,lowCooldown=450s,lowDuration=10s,maxGap=1s;
constexpr std::size_t inspectionCap=512;
constexpr std::array<std::string_view,3> shortlist{"minecraft:dirt","minecraft:stone","minecraft:cobblestone"};

std::string read(const fs::path& path) {
    if(fs::symlink_status(path).type()!=fs::file_type::regular)throw std::runtime_error("Preview file is not regular");
    std::ifstream file(path,std::ios::binary);
    if(!file)throw std::runtime_error("Preview file unreadable");
    std::array<char,4097> bytes{};
    file.read(bytes.data(),static_cast<std::streamsize>(bytes.size()));
    if(file.bad()||!file.eof()||file.gcount()<1||file.gcount()>=static_cast<std::streamsize>(bytes.size()))
        throw std::runtime_error("Preview file outside byte bounds");
    return {bytes.data(),static_cast<std::size_t>(file.gcount())};
}
bool worldMarker(const fs::path& candidate,std::string_view id) {
    auto value=read(candidate);
    if(value.ends_with('\n')){
        value.pop_back();
        if(value.ends_with('\r'))value.pop_back();
    }
    return value==id;
}
struct Config {
    std::string instance,source;
    fs::path marker;
    int dimension{},minimumNativeAge{};
    AABB box{};
    std::vector<std::string> types;
    bool contains(Vec3 const& p) const {
        return p.x>=box.min.x&&p.x<box.max.x&&p.y>=box.min.y&&p.y<box.max.y&&p.z>=box.min.z&&p.z<box.max.z;
    }
};
int number(const nlohmann::json& v,int minimum,int maximum) {
    if(!v.is_number_integer()||
       (v.is_number_unsigned()&&v.get<std::uint64_t>()>static_cast<std::uint64_t>(maximum)))
        throw std::runtime_error("Preview needs exact bounded integer");
    const auto n=v.get<std::int64_t>();
    if(n<minimum||n>maximum)throw std::runtime_error("Preview coordinate or age outside scope");
    return static_cast<int>(n);
}
Config settings(const fs::path& file,const fs::path& storage,std::string_view raw,std::string_view id) {
    if(id.size()!=32||id.find_first_not_of("0123456789abcdef")!=id.npos||id.find_first_not_of('0')==id.npos)
        throw std::runtime_error("Unknown preview world");
    bool foreign{};
    std::array<std::string,5> keys{};
    std::size_t count=0;
    const auto parsed=nlohmann::json::parse(read(file),[&](int depth,nlohmann::json::parse_event_t e,nlohmann::json& v) {
        if(e==nlohmann::json::parse_event_t::object_start&&depth!=0)foreign=true;
        if(e==nlohmann::json::parse_event_t::key){
            if(depth!=1||count>=keys.size()){foreign=true;return true;}
            const auto key=v.get<std::string>();
            if(std::find(keys.begin(),keys.end(),key)!=keys.end())foreign=true;
            keys[count++]=key;
        }
        return true;
    });
    if(foreign||!parsed.is_object()||parsed.size()!=keys.size()||parsed.at("mode")!="isolated-preview-only"||
       !parsed.at("world_instance_id").is_string()||
       parsed.at("world_instance_id").get_ref<const std::string&>()!=id)throw std::runtime_error("Preview scope not approved");
    const auto marker=storage/".eternalworld-cleanup-preview-id";
    if(!worldMarker(marker,id))throw std::runtime_error("Unmatched preview marker");
    const auto& b=parsed.at("box");
    if(!b.is_array()||b.size()!=7)throw std::runtime_error("Missing preview region");
    constexpr int limit=10000000; // Integer coordinates remain exactly representable as native floats.
    const auto x0=number(b[1],-limit,limit),y0=number(b[2],-2048,2048),z0=number(b[3],-limit,limit);
    const auto x1=number(b[4],-limit,limit),y1=number(b[5],-2048,2048),z1=number(b[6],-limit,limit);
    if(x1<=x0||y1<=y0||z1<=z0||x1-x0>64||y1-y0>64||z1-z0>64)
        throw std::runtime_error("Preview box exceeds isolated bound");
    Config out{std::string(id),std::string(raw),marker,number(b[0],0,2),
        number(parsed.at("minimum_native_age"),1,6000),
        AABB{Vec3{static_cast<float>(x0),static_cast<float>(y0),static_cast<float>(z0)},
             Vec3{static_cast<float>(x1),static_cast<float>(y1),static_cast<float>(z1)}},{}};
    const auto& types=parsed.at("observe_types");
    if(!types.is_array()||types.empty()||types.size()>shortlist.size())throw std::runtime_error("Unknown preview type set");
    for(const auto& row:types){
        const auto value=row.get<std::string>();
        if(std::find(shortlist.begin(),shortlist.end(),value)==shortlist.end()||
           std::find(out.types.begin(),out.types.end(),value)!=out.types.end())
            throw std::runtime_error("Preview type not hard-allowed");
        out.types.push_back(value);
    }
    return out;
}

struct Meter {
    bool initialized{},freshLow{};
    std::uint64_t lastTick{};
    unsigned ticks{};
    Clock::time_point last{},window{},assessed{};
    Clock::duration low{};
    double lastTps{};
    void reset(Clock::time_point now,std::uint64_t native) {
        initialized=true;lastTick=native;ticks=0;last=window=now;assessed={};low={};freshLow=false;lastTps=0;
    }
    bool update(Clock::time_point now,std::uint64_t native) {
        if(!initialized){reset(now,native);return true;}
        if(native==lastTick)return false; // Never invent ticks for duplicate callbacks.
        if(lastTick==std::numeric_limits<std::uint64_t>::max()||native!=lastTick+1||now<=last||now-last>maxGap) {
            reset(now,native);return true; // Discontinuity is not evidence of slow TPS.
        }
        lastTick=native;last=now;++ticks;
        const auto elapsed=now-window;
        if(elapsed<1s)return true;
        if(elapsed>2s){reset(now,native);return true;}
        const auto ns=std::chrono::duration_cast<std::chrono::nanoseconds>(elapsed).count();
        if(ns<=0){reset(now,native);return true;}
        lastTps=static_cast<double>(ticks)*1000000000.0/static_cast<double>(ns);
        // Strict < 15 over consecutive, non-overlapping real tick windows;
        // the value shown to operators is never used after rounding.
        freshLow=static_cast<std::int64_t>(ticks)*1000000000LL<15*ns;
        low=freshLow?std::min(low+elapsed,Clock::duration(lowDuration)):Clock::duration::zero();
        assessed=now;window=now;ticks=0;
        return true;
    }
    bool slow(Clock::time_point now) const {
        return freshLow&&low>=lowDuration&&now>=assessed&&now-assessed<=2s;
    }
};
enum class Reason { None, Regular, LowTps };
struct Round {
    Reason reason{Reason::None};
    Clock::time_point ten{},due{};
    bool announcedTen{};
};
struct Report {
    std::uint32_t exactRelics{},uncertainRelics{},sourceMarked{},keep{},observeUnresolved{},experience{},items{};
    std::string_view skipped;
};

struct Run {
    eternal::host::Host& host;
    eternal::host::LogSink log;
    Level& level;
    Config config;
    TravelValidation::Resolve resolve;
    std::atomic_bool enabled{true};
    Meter meter;
    Round round;
    Clock::time_point nextRegular, nextEmergency;
    NativeOrbMergeWatch orbMerge;
    fs::path orbMarker;
    Clock::time_point nextOrbMarkerCheck{};

    bool bound(Level& source) const {
        const auto live=ll::service::getLevel();
        return enabled.load(std::memory_order_acquire)&&host.onBoundThread()&&live&& &source==&level&& &*live==&level&&
            level.getLevelStorage().getFullPath().value==config.source;
    }
    bool eligible(Player& player) const {
        if(player.isSimulated()||!player.isInWorld()||!player.isAlive()||!player.isPlayerInitialized()||player.isLoading()||
           &player.getLevel()!=&level||static_cast<int>(player.getDimensionId())!=config.dimension||
           !config.contains(player.getPosition()))return false;
        const auto person=resolve(player);
        return person&&person->generation&&(person->id.low||person->id.high);
    }
    bool approved() noexcept {
        try{if(worldMarker(config.marker,config.instance))return true;}catch(...){}
        // Fail closed once, not one file error on every native tick.
        enabled.store(false,std::memory_order_release);
        orbMerge.disable();
        round={};
        try{log(EM_LOG_WARNING,"隔离清扫预演停用：无法复核实际存档标记。实际删除 0。");}catch(...){}
        return false;
    }
    void announce(std::string_view text) {
        if(!bound(level))return;
        try{log(EM_LOG_INFO,text);}catch(...){}
        if(!bound(level))return;
        level.forEachPlayer([&](Player& player) {
            try{if(eligible(player)&&bound(level))player.sendMessage(std::string(text));}catch(...){}
            return true;
        });
    }
    Report preview(const WorldRemainsValidation& remains) const {
        Player* witness=nullptr;
        level.forEachPlayer([&](Player& p) {
            if(!eligible(p))return true;
            witness=&p;return false;
        });
        if(!witness||!eligible(*witness))return Report{.skipped="无已认证现场玩家，未读取区域"};
        auto& source=witness->getDimensionBlockSource();
        const BlockPos minimum{static_cast<int>(config.box.min.x),static_cast<int>(config.box.min.y),
            static_cast<int>(config.box.min.z)};
        const BlockPos maximum{static_cast<int>(config.box.max.x)-1,static_cast<int>(config.box.max.y)-1,
            static_cast<int>(config.box.max.z)-1};
        if(&source.getLevel()!=&level||static_cast<int>(source.getDimensionId())!=config.dimension||
           minimum.y<source.getMinHeight()||maximum.y>=source.getMaxHeight()||
           !source.areChunksFullyLoaded(minimum,maximum)||!source.hasChunksAt(config.box,true))
            return Report{.skipped="核准范围未完整加载"};
        const auto select=[&](Actor* actor){
            return actor&&actor->isInWorld()&& &actor->getLevel()==&level&&
                static_cast<int>(actor->getDimensionId())==config.dimension&&config.contains(actor->getPosition());
        };
        // Each span is consumed before the next query of the region's native
        // scratch list. Only item/orb categories in this box are requested.
        const auto items=source.fetchEntities(ActorType::ItemEntity,config.box,nullptr,select);
        if(items.size()>inspectionCap)return Report{.skipped="掉落样本超出预演上限"};
        Report out{};
        for(const auto& ref:items){
            auto* actor=ref.get();
            if(!select(actor))continue;
            auto* native=ItemActor::tryGetFromEntity(actor->getEntityContext(),false);
            if(!native)continue;
            ++out.items;
            switch(remains.cleanupEvidence(*native)){
            case WorldRemainsValidation::CleanupEvidence::ExactOriginal: ++out.exactRelics;continue;
            case WorldRemainsValidation::CleanupEvidence::ChangedOrUnresolved: ++out.uncertainRelics;continue;
            default:break;
            }
            const auto owner=native->getSourceUniqueID();
            if(owner.rawID&&owner.rawID!=-1&&owner!=ActorUniqueID::INVALID_ID()){
                ++out.sourceMarked; continue;
            }
            const auto& item=native->item();
            // Soft allowlist is for counting only; metadata, non-singles,
            // gear and all other types stay out of the shortlist.
            if(item.isNull()||item.mCount!=1||item.getAuxValue()!=0||item.mUserData||item.isEnchanted()||
               !item.getCustomName().empty()||!item.getCustomLore().empty()||native->isInItemFrame()||
               native->isFromFishing()||native->age()<config.minimumNativeAge||
               std::find(config.types.begin(),config.types.end(),item.getTypeName())==config.types.end()){
                ++out.keep;continue;
            }
            ++out.observeUnresolved; // Missing source is NOT proof of being unowned.
        }
        const auto experience=source.fetchEntities(ActorType::Experience,config.box,nullptr,select);
        if(experience.size()>inspectionCap-items.size())return Report{.skipped="实体样本超出预演上限"};
        for(const auto& ref:experience)if(select(ref.get()))++out.experience;
        return out;
    }
    void reviewOrbOptIn(Clock::time_point now) {
        if(orbMarker.empty()||now<nextOrbMarkerCheck)return;
        nextOrbMarkerCheck=now+30s;
        try{if(worldMarker(orbMarker,config.instance))return;}catch(...){}
        orbMerge.disable();
        orbMarker.clear();
        try{log(EM_LOG_INFO,"隔离原生经验球合并观测已停用；原版行为未改。");}catch(...){}
    }
    void reportOrbOutcomes() {
        if(const auto metrics=orbMerge.read(level)){
            // Operator-only cumulative outcomes. No XP amount/merge count,
            // player identity, bank evidence or performance savings claim.
            auto message="清扫预演附记：本次启用以来，隔离盒中原生经验球合并函数累计观测调用 "+std::to_string(metrics->attempts)+
                " 次，返回 true "+std::to_string(metrics->reportedTrue)+" 次；不是 XP、实体合并数或守恒证明。";
            if(metrics->saturated)message+="计数达到上限。";
            try{log(EM_LOG_INFO,message);}catch(...){}
        }
    }
    void tick(Level& levelTick,const WorldRemainsValidation& remains) {
        if(!bound(levelTick))return;
        const auto now=Clock::now();
        const auto native=level.getCurrentServerTick().tickID;
        if(!meter.update(now,native))return;
        reviewOrbOptIn(now);
        if(round.reason==Reason::LowTps&&!meter.slow(now)){
            round={};
            if(!approved())return;
            announce("清扫预演已取消：低 TPS 未持续或样本中断。实际删除 0。");
        }
        if(round.reason==Reason::None){
            const auto reason=now+30s>=nextRegular?Reason::Regular:
                (now>=nextEmergency&&now+60s<nextRegular&&meter.slow(now)?Reason::LowTps:Reason::None);
            if(reason==Reason::None)return;
            auto trusted=host.guardTrustedDispatch();
            if(!trusted||!approved())return;
            round={reason,now+20s,now+30s,false};
            if(reason==Reason::LowTps)nextEmergency=now+lowCooldown; // Also throttle cancelled warnings.
            announce(reason==Reason::Regular?"定时清扫预演：约 30 秒后只读盘点，实际删除 0。":
                                            "低 TPS 清扫预演：约 30 秒后只读盘点，实际删除 0。");
            return;
        }
        if(now<round.ten)return;
        auto trusted=host.guardTrustedDispatch();
        if(!trusted||!approved())return;
        if(!round.announcedTen){
            round.announcedTen=true;
            round.due=std::max(round.due,now+10s); // A stalled tick never collapses the second notice.
            announce("清扫预演：约 10 秒后只读盘点，实际删除 0。");
            return;
        }
        if(now<round.due)return;
        const auto reason=round.reason;
        round={};
        if(reason==Reason::Regular)nextRegular=now+cadence;
        else nextEmergency=now+lowCooldown;
        if(!bound(levelTick))return;
        reportOrbOutcomes();
        const auto result=preview(remains);
        if(!result.skipped.empty()){
            announce("清扫预演跳过："+std::string(result.skipped)+"。实际删除 0。");return;
        }
        const auto prefix=reason==Reason::Regular?std::string("定时清扫预演："):
            "低 TPS 清扫预演（最新完整样本 "+std::to_string(meter.lastTps).substr(0,5)+" TPS）：";
        announce(prefix+"掉落 "+std::to_string(result.items)+"，已识别遗物 "+std::to_string(result.exactRelics)+
            "，原件变化或证据不足 "+std::to_string(result.uncertainRelics)+
            "，带来源 "+std::to_string(result.sourceMarked)+
            "，其他保留 "+std::to_string(result.keep)+"，归属未核实的名单物品 "+std::to_string(result.observeUnresolved)+
            "，经验球 "+std::to_string(result.experience)+"。实际删除 0，预演没有合并经验球。");
    }
};
} // namespace

struct WorldCleanupPreview::Impl { std::atomic<std::shared_ptr<Run>> active; };
WorldCleanupPreview::WorldCleanupPreview():impl_(std::make_unique<Impl>()){}
WorldCleanupPreview::~WorldCleanupPreview(){disable();}
void WorldCleanupPreview::enable(eternal::host::Host& host,eternal::host::LogSink log,const fs::path& mod,
        const fs::path& storage,Level& level,std::string_view raw,std::string_view world,
        TravelValidation::Resolve actor) noexcept {
    disable();
    try{
        if(!host.onBoundThread()||raw.empty()||!actor)return;
        const auto path=mod/"config"/"world-cleanup-preview.json";
        std::error_code error;
        if(fs::symlink_status(path,error).type()==fs::file_type::not_found&&
           (!error||error==std::errc::no_such_file_or_directory))return;
        if(error)throw std::runtime_error("Could not inspect preview opt-in");
        const auto now=Clock::now();
        auto run=std::shared_ptr<Run>(new Run{host,log,level,settings(path,storage,raw,world),std::move(actor),true,
            {},{},now+cadence,now,{},{},{}});
        if(!run->bound(level))return;
        impl_->active.store(run,std::memory_order_release);
        try {
            const auto marker=storage/".eternalworld-native-orb-merge-watch-id";
            if(fs::symlink_status(marker).type()==fs::file_type::regular&&worldMarker(marker,world)){
                run->orbMarker=marker;
                run->nextOrbMarkerCheck=now+30s;
                run->orbMerge.enable(host,log,level,raw,run->config.dimension,run->config.box);
            }
        }catch(...){run->orbMerge.disable();run->orbMarker.clear();}
        log(EM_LOG_INFO,"隔离清扫预演已启用；该入口不删除实体、不合并经验球。");
    }catch(...){
        disable();
        try{log(EM_LOG_WARNING,"隔离清扫预演未启用：配置或存档证据未通过。");}catch(...){}
    }
}
void WorldCleanupPreview::disable() noexcept {
    if(auto run=impl_->active.exchange({},std::memory_order_acq_rel)){
        run->enabled.store(false,std::memory_order_release);
        run->orbMerge.disable();
    }
}
void WorldCleanupPreview::onTick(Level& level,const WorldRemainsValidation& remains) noexcept {
    try{
        if(auto run=impl_->active.load(std::memory_order_acquire))run->tick(level,remains);
    }catch(...){}
}
}
