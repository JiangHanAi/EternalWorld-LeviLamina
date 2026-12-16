#include "TravelValidation.hpp"
#include "ll/api/command/CommandHandle.h"
#include "ll/api/command/CommandRegistrar.h"
#include "ll/api/service/Bedrock.h"
#include "ll/api/event/EventBus.h"
#include "ll/api/event/player/PlayerDieEvent.h"
#include "ll/api/memory/Hook.h"
#include "mc/common/Globals.h"
#include "mc/entity/components/ActorOwnerComponent.h"
#include "mc/entity/components/MoveInputComponent.h"
#include "mc/entity/components/MobHurtTimeComponent.h"
#include "mc/entity/components/PlayerPreMobTravelComponent.h"
#include "mc/server/commands/standard/TeleportCommand.h"
#include "mc/server/commands/standard/TeleportTarget.h"
#include "mc/util/rotation_command_utils/RotationData.h"
#include "mc/world/actor/player/PlayerMovementSettings.h"
#include "mc/world/actor/provider/PlayerMovement.h"
#include "mc/world/level/Tick.h"
#include "mc/network/NetworkIdentifier.h"
#include "mc/deps/core/file/PathBuffer.h"
#include "mc/server/commands/CommandOrigin.h"
#include "mc/server/commands/CommandOriginType.h"
#include "mc/server/commands/CommandOutput.h"
#include "mc/server/commands/CommandRawText.h"
#include "mc/world/actor/player/Player.h"
#include "mc/world/level/Level.h"
#include "mc/world/level/dimension/DimensionType.h"
#include "mc/world/level/storage/LevelStorage.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <stdexcept>
#include <utility>
#include <vector>

namespace eternal::adapter {
// LeviLamina reflects command fields via Boost.PFR; these types need linkage.
struct TravelValidationArgs { CommandRawText request; };
namespace {
using Clock=std::chrono::steady_clock;
using namespace std::chrono_literals;
constexpr std::size_t maxTickets=64, maxBursts=128;
constexpr auto answerWindow=60s, warmupWindow=5s, invitationInterval=10s;
constexpr auto maximumCycleGap=200ms;
constexpr auto acceptedBudget=7s;
constexpr std::string_view unavailable="邀约暂不可用或已结束。";
bool present(EcId128 id) {return id.high || id.low;}
bool same(EcId128 a,EcId128 b) {return a.high==b.high && a.low==b.low;}
bool sameSession(const WorldTravelSession& a,const WorldTravelSession& b) {
    return same(a.id,b.id) && a.generation==b.generation;
}
std::string code(EcRequestId id) {
    constexpr char digits[]="0123456789abcdef";
    std::string out(32,'0');
    for (int i=0;i<16;++i) {
        out[i]=digits[(id.high>>(60-i*4))&15]; out[16+i]=digits[(id.low>>(60-i*4))&15];
    }
    return out;
}
std::optional<EcRequestId> decode(std::string_view token) {
    if (token.size()!=32 || token.find_first_not_of("0123456789abcdef")!=std::string_view::npos) return {};
    EcRequestId id{};
    const auto a=std::from_chars(token.data(),token.data()+16,id.high,16);
    const auto b=std::from_chars(token.data()+16,token.data()+32,id.low,16);
    if (a.ec!=std::errc{} || b.ec!=std::errc{} || !present(id)) return {};
    return id;
}
bool permittedName(std::string_view name) {
    return !name.empty() && name.size()<=96 && name.front()!=' ' && name.back()!=' ' &&
        std::none_of(name.begin(),name.end(),[](unsigned char c){ return c<32 || c==127; });
}
bool optIn(const std::filesystem::path& root,std::string_view instance) {
    const auto file=root/"config"/"world-invite-validation.id";
    std::error_code error;
    const auto status=std::filesystem::symlink_status(file,error);
    if (status.type()==std::filesystem::file_type::not_found &&
        (!error || error==std::errc::no_such_file_or_directory)) return false;
    if (error || status.type()!=std::filesystem::file_type::regular)
        throw std::runtime_error("Invalid travel validation marker");
    std::array<char,35> data{};
    std::ifstream input(file,std::ios::binary);
    if (!input) throw std::runtime_error("Cannot read travel validation marker");
    input.read(data.data(),static_cast<std::streamsize>(data.size()));
    if (input.bad() || !input.eof() || input.gcount()<32)
        throw std::runtime_error("Invalid travel validation marker length");
    std::string_view id(data.data(),static_cast<std::size_t>(input.gcount()));
    if (id.ends_with("\n")) id.remove_suffix(1);
    if (id.ends_with("\r")) id.remove_suffix(1);
    if (id!=instance) throw std::runtime_error("Travel validation marker does not match bound save");
    return true;
}
struct BorrowedPolicy {const EwNativeApi* api{}; std::uint64_t generation{};};
BorrowedPolicy policy(eternal::host::Host& host) noexcept {
    const EmServiceRequest request{sizeof(request),EM_STRUCT_VERSION,
        {EW_NATIVE_SERVICE,sizeof(EW_NATIVE_SERVICE)-1,0},EW_NATIVE_MAJOR,2,0,0};
    EmServiceReference out{sizeof(out),EM_STRUCT_VERSION};
    if (host.queryService(request,out)!=EM_OK || !out.generation || !out.table ||
        out.table_size<sizeof(EwNativeApi)) return {};
    const auto* api=static_cast<const EwNativeApi*>(out.table);
    return api->struct_size>=sizeof(*api) && api->struct_size<=out.table_size &&
        api->struct_version==EW_NATIVE_STRUCT_VERSION && api->api_major==EW_NATIVE_MAJOR &&
        api->api_minor>=2 && api->travel ? BorrowedPolicy{api,out.generation} : BorrowedPolicy{};
}
struct Pose {
    int dimension;
    float x,y,z;
    bool operator==(const Pose&) const = default;
};
std::optional<Pose> pose(Player& p) {
    const auto& at=p.getPosition();
    if (!std::isfinite(at.x) || !std::isfinite(at.y) || !std::isfinite(at.z)) return {};
    return Pose{static_cast<int>(p.getDimensionId()),at.x,at.y,at.z};
}
struct ObservedStillness {
    std::uint64_t tick{};
    Clock::time_point first{},last{};
    unsigned samples{};
    bool observe(std::uint64_t current,Clock::time_point now) noexcept {
        if (samples && current==tick) return now-last<maximumCycleGap; // repeated same tick does not forward the window
        if (samples && (current!=tick+1 || now-last>=maximumCycleGap)) return false;
        if (!samples) first=now;
        tick=current;last=now;++samples;
        return true;
    }
    bool settled(Clock::time_point accepted,Clock::time_point now) const noexcept {
        return samples>=20 && first>=accepted && first-accepted<maximumCycleGap &&
            last-first>=warmupWindow && now-last<maximumCycleGap;
    }
};
struct Ticket {
    EcRequestId id;
    WorldTravelSession sender, recipient;
    Clock::time_point end;
    std::optional<Pose> senderStart, recipientStart; // Only set after both consent.
    Clock::time_point accepted{};
    ObservedStillness senderStill{},recipientStill{};
    bool pay{},broken{};
};
bool groundedStrict(Player& player) {
    if (player.isClientSide() || static_cast<int>(player.getDimensionId())!=0 || player.isLoading() ||
        !player.isOnGround() || player.isSleeping() || player.getVehicle() || player.hasPassenger() ||
        player.isSwimming() || player.isGliding() || player.isCrawling() || player.isSneaking() ||
        player.isFlying() || player.isJumping() || player.onClimbableBlock() || player.isInWater()) return false;
    const auto mode=player.getPlayerGameType();
    if (mode!=GameType::Survival && mode!=GameType::Adventure) return false;
    const auto& settings=player.getMovementSettings();
    const auto& context=player.getEntityContext();
    const auto hurt=context.tryGetComponent<MobHurtTimeComponent>();
    return settings.mPlayerTickConfig.get().mIsStrictMovement &&
        settings.mReplay.get().mMode!=ReplayStateMode::Off &&
        PlayerMovement::getPositionMode(context)==PlayerPositionModeComponent::PositionMode::Normal &&
        (!hurt || hurt->mValue<=0);
}
using ObserveCycle = std::function<void(Player&,const Vec3*)>;
std::atomic<std::shared_ptr<const ObserveCycle>> activeCycle{};
LL_STATIC_HOOK(ObserveTravelNativeCycle,ll::memory::HookPriority::Normal,
    &doPlayerMovementStatsEventSystem,void,StrictEntityContext& context,ActorOwnerComponent& owner,
    PlayerPreMobTravelComponent const& pre,StateVectorComponent const& state) {
    if (const auto fn=activeCycle.load(std::memory_order_acquire)) {
        try {
            auto* who=owner.mActor.get();
            // Same active server actor state pointer as the pinned Life
            // move observer. A detached simulation/replay cannot sign a cycle.
            if (who && !who->isClientSide() && who->isPlayer() && &state.mPos.get()==&who->getPosition())
                (*fn)(static_cast<Player&>(*who),&pre.mPos.get());
        } catch (...) {}
    }
    origin(context,owner,pre,state);
}
// Invalidate when the native command computes a target, even if application
// is later cancelled. TeleportTarget is not copyable on this pinned server.
LL_STATIC_HOOK(InvalidateTravelNativeTeleport,ll::memory::HookPriority::Normal,&TeleportCommand::computeTarget,TeleportTarget,
    Actor& who,Vec3 destination,Vec3* facing,DimensionType dimension,
    std::optional<RotationCommandUtils::RotationData> const& rotation,int commandVersion) {
    if (const auto fn=activeCycle.load(std::memory_order_acquire)) {
        try {
            if (!who.isClientSide() && who.isPlayer()) (*fn)(static_cast<Player&>(who),nullptr);
        } catch (...) {}
    }
    return origin(who,destination,facing,dimension,rotation,commandVersion);
}
EcStatus route(const EwNativeApi* api,std::uint32_t operation,const WorldTravelSession& actor,
               const WorldTravelSession& peer={},EcRequestId invitation={}) noexcept {
    if (!api) return EC_NOT_READY;
    const EwTravelAction data{sizeof(data),EW_NATIVE_STRUCT_VERSION,operation,0,
        actor.id,peer.id,actor.generation,peer.generation,invitation};
    return api->travel(&data);
}
} // namespace

struct TravelValidation::Impl {
    eternal::host::Host& host;
    eternal::host::LogSink log;
    Resolve resolve;
    Issue issue;
    std::atomic_bool active{false};
    Level* bound{};
    std::string raw;
    bool registered{};
    ll::event::ListenerPtr playerDeath;
    std::uint64_t policyGeneration{};
    struct Rate {EcPlayerId sender,recipient;Clock::time_point until;};
    std::vector<Ticket> tickets;
    Ticket* executing{}; // bound-thread stack only; never owns an engine object
    std::vector<Rate> rate;
    PaidAvailable paidAvailable;
    PaidPreflight paidPreflight;
    PaidExecute paidExecute;
    std::atomic_bool movementHooks{false};

    Impl(eternal::host::Host& h,eternal::host::LogSink l,Resolve r,Issue i)
        : host(h),log(std::move(l)),resolve(std::move(r)),issue(std::move(i)) {}

    bool enabled() const noexcept { return active.load(std::memory_order_acquire) && host.onBoundThread(); }
    bool inScope(Level& live) const {
        return &live==bound && live.getLevelStorage().getFullPath().value==raw;
    }
    std::optional<WorldTravelSession> validPlayer(Player& p) {
        if (p.isSimulated() || !p.isPlayerInitialized() || !p.isInWorld() ||
            !p.isAlive() || p.isDead() || !inScope(p.getLevel())) return {};
        const auto session=resolve(p);
        return session && present(session->id) && session->generation ? session : std::nullopt;
    }
    const EwNativeApi* currentPolicy() noexcept {
        const auto current=policy(host);
        if (current.generation!=policyGeneration) {
            tickets.clear();
            rate.clear();
            policyGeneration=current.generation;
        }
        return current.api;
    }
    void reap(const EwNativeApi* api,Clock::time_point now) {
        std::erase_if(tickets,[&](const Ticket& ticket) {
            if (now<ticket.end) return false;
            // No continuous movement proof or teleport authorization. End the
            // isolated handoff, even after apparently stationary samples.
            (void)route(api,EW_TRAVEL_CANCEL,ticket.sender,ticket.recipient,ticket.id);
            return true;
        });
        std::erase_if(rate,[&](const Rate& entry){return now>=entry.until;});
    }
    struct Peer {
        Player* player{};
        WorldTravelSession session{};
    };
    template<class Match>
    std::optional<Peer> findPeer(Level& level,Match match) {
        std::optional<Peer> out;
        bool ambiguous=false;
        level.forEachPlayer([&](Player& candidate) {
            const auto verified=validPlayer(candidate);
            if (!verified || !match(candidate,*verified)) return true;
            if (out) { ambiguous=true; return false; }
            out=Peer{&candidate,*verified}; // Only borrowed until this command returns.
            return true;
        });
        return ambiguous ? std::optional<Peer>{} : out;
    }
    bool canPay(const EwNativeApi* api) const {
        return movementHooks.load(std::memory_order_acquire) && paidAvailable && paidPreflight && paidExecute &&
            api && api->api_minor>=EW_NATIVE_PAIR_RECHECK_MINOR && paidAvailable();
    }
    void invite(Player& player,WorldTravelSession sender,std::string_view target,
                const EwNativeApi* api,CommandOutput& output,Clock::time_point now,bool pay) {
        if (pay && (!canPay(api) || !groundedStrict(player))) {output.error(unavailable);return;}

        if (!permittedName(target) || tickets.size()>=maxTickets || rate.size()>=maxBursts ||
            std::any_of(rate.begin(),rate.end(),[&](const Rate& e){return same(e.sender,sender.id);})) {
            output.error(unavailable); return;
        }
        const auto recipient=findPeer(player.getLevel(),[&](Player& candidate,const WorldTravelSession&) {
            return candidate.getRealName()==target;
        });
        if (!recipient || (pay && (!groundedStrict(*recipient->player) || !paidPreflight(player,*recipient->player))) ||
            same(recipient->session.id,sender.id) ||
            std::any_of(tickets.begin(),tickets.end(),[&](const Ticket& t) {
                return sameSession(t.sender,sender) || sameSession(t.recipient,sender) ||
                    sameSession(t.sender,recipient->session) || sameSession(t.recipient,recipient->session);
            }) ||
            std::any_of(rate.begin(),rate.end(),[&](const Rate& e){return same(e.recipient,recipient->session.id);})) {
            output.error(unavailable); return;
        }
        const auto senderName=player.getRealName();
        if (!permittedName(senderName)) { output.error(unavailable); return; }
        const auto token=issue();
        if (!present(token) || route(api,EW_TRAVEL_INVITE,sender,recipient->session,token)!=EC_OK) {
            output.error(unavailable); return;
        }
        Ticket created{token,sender,recipient->session,now+answerWindow};
        created.pay=pay;
        tickets.push_back(created);
        rate.push_back({sender.id,recipient->session.id,now+invitationInterval});
        try {
            const auto key=code(token);
            recipient->player->sendMessage(senderName+" 递来同行书帖。六十秒内使用 /ecore travel accept "+key+
                " 接受，或 /ecore travel decline "+key+" 婉拒。"+
                (pay ? "双方需站稳不移，最终仅发起者支付 5 银两。" : "验证模式不会传送或扣费。"));
        } catch (...) {
            (void)route(api,EW_TRAVEL_CANCEL,sender,recipient->session,token);
            std::erase_if(tickets,[&](const Ticket& entry){return same(entry.id,token);});
            output.error(unavailable);
            return;
        }
        output.success("同行书帖已送出，六十秒内可答复。可用 /ecore travel cancel 撤回。");
    }
    void reply(Player& player,WorldTravelSession recipient,std::string_view value,bool accept,
               const EwNativeApi* api,CommandOutput& output) {
        const auto token=decode(value);
        if (!token) { output.error(unavailable); return; }
        const auto it=std::find_if(tickets.begin(),tickets.end(),[&](const Ticket& ticket){
            return same(ticket.id,*token) && sameSession(ticket.recipient,recipient);
        });
        if (it==tickets.end() || it->senderStart) { output.error(unavailable); return; }
        const auto ticket=*it;
        const auto sender=findPeer(player.getLevel(),[&](Player&,const WorldTravelSession& target) {
            return sameSession(target,ticket.sender);
        });
        if (!sender) {
            (void)route(api,EW_TRAVEL_CANCEL,recipient,ticket.sender,ticket.id);
            tickets.erase(it);
            output.error(unavailable); return;
        }
        if (!accept) {
            const auto status=route(api,EW_TRAVEL_DECLINE,recipient,sender->session,ticket.id);
            tickets.erase(it);
            if (status==EC_OK) output.success("已婉拒同行书帖。");
            else output.error(unavailable);
            return;
        }
        const auto from=pose(*sender->player);
        const auto to=pose(player);
        if (!from || !to || (ticket.pay && (!canPay(api) || !groundedStrict(player) ||
            !groundedStrict(*sender->player) || !paidPreflight(*sender->player,player))) || route(api,EW_TRAVEL_ACCEPT,recipient,ticket.sender,ticket.id)!=EC_OK) {
            (void)route(api,EW_TRAVEL_CANCEL,recipient,ticket.sender,ticket.id);
            tickets.erase(it);
            output.error(unavailable); return;
        }
        it->senderStart=from;
        it->recipientStart=to;
        it->accepted=Clock::now();
        it->end=it->accepted+(it->pay?acceptedBudget:warmupWindow);
        if (it->pay) {
            const std::string caution="正在准备同行，山路崎岖，请勿移步。";
            output.success(caution);
            try {sender->player->sendMessage(caution);} catch (...) {}
        } else {
            output.success("已接受，开始五秒预备观察。可用 /ecore travel cancel <书帖码> 退出。验证模式不会传送或扣费。");
            try {sender->player->sendMessage("对方已接受同行书帖。观察到移动即取消。验证模式不会传送。");} catch (...) {}
        }
    }

    void cancel(Player& player,const WorldTravelSession& who,std::optional<EcRequestId> token,
                const EwNativeApi* api,CommandOutput& output) {
        // A bare command only withdraws the caller's own outgoing ticket.
        // Tokens are locators; the authenticated actor AND session authorize.
        const auto entry=std::find_if(tickets.begin(),tickets.end(),[&](const Ticket& t) {
            if (!token) return sameSession(t.sender,who);
            return same(t.id,*token) && (sameSession(t.sender,who) || sameSession(t.recipient,who));
        });
        if (entry==tickets.end()) {output.error(unavailable); return;}
        const auto t=*entry;
        const auto& other=sameSession(t.sender,who) ? t.recipient : t.sender;
        const auto result=route(api,EW_TRAVEL_CANCEL,who,other,t.id);
        // Never allow an old local copy to be accepted after a cancellation
        // attempt. A provider denial is not reported as confirmed cancellation.
        tickets.erase(entry);
        if (result!=EC_OK) {output.error(unavailable); return;}
        output.success("同行书帖已取消，没有传送或扣费。");
        // Only the other exact session, still present in the same save; no
        // reason, position, privacy state or name is disclosed.
        try {
            const auto peer=findPeer(player.getLevel(),[&](Player&,const WorldTravelSession& candidate) {
                return sameSession(candidate,other);
            });
            if (peer) peer->player->sendMessage("与你有关的同行书帖已取消。");
        } catch (...) {}
    }

    void command(CommandOrigin const& origin,CommandOutput& output,const TravelValidationArgs& params) {
        try {
            if (!enabled() || origin.getOriginType()!=CommandOriginType::Player) {
                output.error(unavailable); return;
            }
            auto dispatch=host.guardTrustedDispatch();
            if (!dispatch) { output.error(unavailable); return; }
            auto* entity=origin.getEntity();
            if (!entity || !entity->isPlayer()) { output.error(unavailable); return; }
            auto& player=static_cast<Player&>(*entity);
            if (!(origin.getSourceId()==player.getNetworkIdentifier()) ||
                origin.getSourceSubId()!=player.getClientSubId()) {
                output.error(unavailable); return;
            }
            const auto session=validPlayer(player);
            const auto* api=currentPolicy();
            if (!session || !api) { output.error(unavailable); return; }
            const std::string_view input(params.request.mText);
            const auto now=Clock::now();
            reap(api,now);
            if (input=="cancel") {cancel(player,*session,{},api,output); return;}
            const auto separator=input.find(' ');
            if (separator==std::string_view::npos) {
                output.error("操作：invite <在线角色名>、accept / decline <书帖码>、cancel [书帖码]。"); return;
            }
            const auto action=input.substr(0,separator), args=input.substr(separator+1);
            if (action=="invite" && permittedName(args) && canPay(api))
                output.success("邀约同行：抵达后发起者结算 5 银两。确认请执行 /ecore travel invite-paid "+std::string(args));
            else if (action=="invite" || action=="invite-paid") invite(player,*session,args,api,output,now,action=="invite-paid");
            else if (action=="accept" || action=="decline") reply(player,*session,args,action=="accept",api,output);
            else if (action=="cancel") {
                const auto token=decode(args);
                if (!token) {output.error(unavailable); return;}
                cancel(player,*session,token,api,output);
            } else output.error("未知的同行书帖操作。");
        } catch (...) { output.error(unavailable); }
    }
    void invalidate(WorldTravelSession session,bool acceptedOnly) {
        if (executing && (sameSession(executing->sender,session) || sameSession(executing->recipient,session)))
            executing->broken=true;
        if (tickets.empty()) return;
        auto dispatch=host.guardTrustedDispatch();
        const auto* api=dispatch ? currentPolicy() : nullptr;
        std::erase_if(tickets,[&](const Ticket& t) {
            if (acceptedOnly && !t.senderStart) return false;
            const bool sender=sameSession(t.sender,session);
            if (!sender && !sameSession(t.recipient,session)) return false;
            (void)route(api,EW_TRAVEL_CANCEL,session,sender ? t.recipient : t.sender,t.id);
            return true;
        });
    }
    void beforeDeath(Player& player) noexcept {
        try {
            if (!enabled() || (tickets.empty() && !executing) || player.isSimulated() || !inScope(player.getLevel())) return;
            // Pinned PlayerDieEvent is emitted by Player::die itself, before
            // the original. Death revokes even not-yet-accepted invitations.
            // Do not route this through validPlayer's alive-state gate.
            const auto session=resolve(player);
            if (session && present(session->id) && session->generation) invalidate(*session,false);
        } catch (...) {}
    }
    void disconnect(WorldTravelSession session) {
        if (executing && (sameSession(executing->sender,session) || sameSession(executing->recipient,session)))
            executing->broken=true;
        auto dispatch=host.guardTrustedDispatch();
        const auto* api=dispatch ? currentPolicy() : nullptr;
        if (std::any_of(tickets.begin(),tickets.end(),[&](const Ticket& t){
                return sameSession(t.sender,session) || sameSession(t.recipient,session); }))
            (void)route(api,EW_TRAVEL_DISCONNECT,session);
        std::erase_if(tickets,[&](const Ticket& t) {
            return sameSession(t.sender,session) || sameSession(t.recipient,session);
        });
    }
    void cancelAll() noexcept {
        auto dispatch=host.guardTrustedDispatch();
        const auto* api=dispatch ? currentPolicy() : nullptr;
        for (const auto& ticket:tickets)
            (void)route(api,EW_TRAVEL_CANCEL,ticket.sender,ticket.recipient,ticket.id);
        tickets.clear();
    }
    void onCycle(Player& player,const Vec3* before) {
        if (!enabled() || (tickets.empty() && !executing) || !inScope(player.getLevel())) return;
        const auto who=resolve(player);
        if (!who || !who->generation) return;
        const auto now=Clock::now();
        auto record=[&](Ticket& ticket) {
            if (!ticket.pay || !ticket.senderStart || !ticket.recipientStart || ticket.broken) return;
            const bool source=sameSession(ticket.sender,*who);
            if (!source && !sameSession(ticket.recipient,*who)) return;
            if (!before || !groundedStrict(player)) {ticket.broken=true;return;}
            const auto& start=source?*ticket.senderStart:*ticket.recipientStart;
            const auto after=pose(player);
            const auto input=player.getEntityContext().tryGetComponent<MoveInputComponent>();
            if (!after || *after!=start || before->x!=start.x || before->y!=start.y || before->z!=start.z ||
                !input || input->mMove.get().x!=0 || input->mMove.get().y!=0) {
                ticket.broken=true;return;
            }
            auto& proof=source?ticket.senderStill:ticket.recipientStill;
            if (!proof.observe(player.getLevel().getCurrentTick().tickID,now)) ticket.broken=true;
        };
        for (auto& ticket:tickets) record(ticket);
        if (executing) record(*executing);
    }

    void tick(Level& level) {
        if (tickets.empty() || executing) return;
        if (!inScope(level)) {
            const auto live=ll::service::getLevel();
            if (!live || !inScope(*live)) cancelAll();
            return;
        }
        auto dispatch=host.guardTrustedDispatch();
        if (!dispatch) return;
        const auto* api=currentPolicy();
        if (!api) { tickets.clear(); return; }
        reap(api,Clock::now());
        if (std::none_of(tickets.begin(),tickets.end(),[](const Ticket& t){return t.senderStart.has_value();}))
            return;
        struct Sample {WorldTravelSession session;Pose position;};
        std::array<Sample,2*maxTickets> positions{};
        std::size_t count{};
        level.forEachPlayer([&](Player& player) {
            const auto session=validPlayer(player);
            if (!session || !std::any_of(tickets.begin(),tickets.end(),[&](const Ticket& ticket) {
                    return ticket.senderStart && (sameSession(ticket.sender,*session)||sameSession(ticket.recipient,*session));
                })) return true;
            const auto at=pose(player);
            if (at && count<positions.size()) positions[count++]={*session,*at};
            return true;
        });
        auto sample=[&](WorldTravelSession session)->const Pose* {
            const auto found=std::find_if(positions.begin(),positions.begin()+count,[&](const Sample& v) {
                return sameSession(v.session,session);
            });
            return found==positions.begin()+count ? nullptr : &found->position;
        };
        std::erase_if(tickets,[&](const Ticket& ticket) {
            if (!ticket.senderStart) return false;
            const auto* sender=sample(ticket.sender);
            const auto* recipient=sample(ticket.recipient);
            if (ticket.broken || !sender || !recipient || !ticket.recipientStart || *recipient!=*ticket.recipientStart) {
                (void)route(api,EW_TRAVEL_CANCEL,ticket.sender,ticket.recipient,ticket.id);
                return true;
            }
            if (*sender!=*ticket.senderStart) {
                (void)route(api,EW_TRAVEL_MOVED,ticket.sender);
                return true;
            }
            return false;
        });
        // Detach the local ticket before any external call or engine move.
        // The World copy remains tied to both exact native session keys.
        if (!canPay(api)) return;
        for (auto it=tickets.begin();it!=tickets.end();++it) {
            const auto instant=Clock::now();
            if (!it->pay || !it->senderStart || !it->recipientStart || it->broken ||
                !it->senderStill.settled(it->accepted,instant) || !it->recipientStill.settled(it->accepted,instant)) continue;
            auto ready=*it;
            struct ClearActive {Ticket*& active; ~ClearActive(){active=nullptr;}} clear{executing};
            executing=&ready;
            auto a=findPeer(level,[&](Player&,const WorldTravelSession& s){return sameSession(s,ready.sender);});
            auto b=findPeer(level,[&](Player&,const WorldTravelSession& s){return sameSession(s,ready.recipient);});
            tickets.erase(it);
            const auto generation=policyGeneration;
            bool consumed=false;
            const PaidHandoff handoff{ready.id,ready.sender,ready.recipient,[&](bool consume) {
                const auto* fresh=currentPolicy();
                const auto at=Clock::now();
                if (consumed || ready.broken || !fresh || policyGeneration!=generation || !canPay(fresh) ||
                    at>=ready.end || !ready.senderStill.settled(ready.accepted,at) ||
                    !ready.recipientStill.settled(ready.accepted,at) || !a || !b) return false;
                const auto source=findPeer(level,[&](Player& p,const WorldTravelSession& k) {
                    return &p==a->player && sameSession(k,ready.sender);
                });
                const auto target=findPeer(level,[&](Player& p,const WorldTravelSession& k) {
                    return &p==b->player && sameSession(k,ready.recipient);
                });
                if (!source || !target || !groundedStrict(*source->player) || !groundedStrict(*target->player) ||
                    pose(*source->player)!=ready.senderStart || pose(*target->player)!=ready.recipientStart) return false;
                const auto status=route(fresh,consume?EW_TRAVEL_READY:EW_TRAVEL_RECHECK,source->session,target->session,ready.id);
                if (consume && status==EC_OK) consumed=true;
                return status==EC_OK;
            }};
            if (a && b && handoff.prepare(false)) paidExecute(*a->player,*b->player,handoff);
            if (!consumed && policyGeneration==generation)
                (void)route(currentPolicy(),EW_TRAVEL_CANCEL,ready.sender,ready.recipient,ready.id);
            return; // at most one handoff per game tick
        }
    }
};

TravelValidation::TravelValidation(eternal::host::Host& host,eternal::host::LogSink log,Resolve resolve,Issue issue)
    : impl_(std::make_shared<Impl>(host,std::move(log),std::move(resolve),std::move(issue))) {}
TravelValidation::~TravelValidation() { disable(); }
void TravelValidation::configurePaid(PaidAvailable available,PaidPreflight preflight,PaidExecute execute) {
    impl_->paidAvailable=std::move(available);
    impl_->paidPreflight=std::move(preflight);
    impl_->paidExecute=std::move(execute);
}
void TravelValidation::enable(const std::filesystem::path& modDirectory,std::string_view instance,
                              Level& level,std::string_view rawPath) noexcept {
    disable();
    try {
        if (!impl_->host.onBoundThread() || !optIn(modDirectory,instance)) return;
        impl_->bound=&level;
        impl_->raw.assign(rawPath);
        impl_->tickets.clear(); impl_->tickets.reserve(maxTickets);
        impl_->rate.clear(); impl_->rate.reserve(maxBursts);
        impl_->policyGeneration=0;
        if (!impl_->registered) {
            const std::weak_ptr<Impl> access=impl_;
            ll::command::CommandRegistrar::getServerInstance().getOrCreateCommand(
                "ecore","永恒核心：身份与权限诊断",CommandPermissionLevel::Any)
                .overload<TravelValidationArgs>().text("travel").required("request")
                .execute([access](CommandOrigin const& origin,CommandOutput& output,const TravelValidationArgs& params) {
                    if (auto live=access.lock()) live->command(origin,output,params);
                    else output.error(unavailable);
                });
            impl_->registered=true;
        }
        if (!impl_->playerDeath) {
            const std::weak_ptr<Impl> access=impl_;
            impl_->playerDeath=ll::event::EventBus::getInstance().emplaceListener<ll::event::PlayerDieEvent>(
                [access](auto& event) { if (auto live=access.lock()) live->beforeDeath(event.self()); },
                ll::event::EventPriority::Highest);
        }
        if (!impl_->playerDeath) throw std::runtime_error("Travel lifecycle listener unavailable");
        if (impl_->paidAvailable && impl_->paidPreflight && impl_->paidExecute && impl_->paidAvailable()) {
            const std::weak_ptr<Impl> access=impl_;
            auto watch=std::make_shared<const ObserveCycle>([access](Player& p,const Vec3* before) {
                if (const auto live=access.lock()) live->onCycle(p,before);
            });
            if (ObserveTravelNativeCycle::hook()==0) {
                if (InvalidateTravelNativeTeleport::hook()==0) {
                    activeCycle.store(std::move(watch),std::memory_order_release);
                    impl_->movementHooks.store(true,std::memory_order_release);
                } else (void)ObserveTravelNativeCycle::unhook();
            }
        }
        impl_->log(EM_LOG_INFO,"Isolated travel validation: paid handoff requires all native observers and a scoped wallet");
        impl_->active.store(true,std::memory_order_release);
    } catch (...) {
        try { impl_->log(EM_LOG_WARNING,"Isolated travel validation inactive"); } catch (...) {}
    }
}
void TravelValidation::disable() noexcept {
    const bool active=impl_->active.exchange(false,std::memory_order_acq_rel);
    if (impl_->movementHooks.exchange(false,std::memory_order_acq_rel)) {
        activeCycle.store({},std::memory_order_release);
        (void)InvalidateTravelNativeTeleport::unhook();
        (void)ObserveTravelNativeCycle::unhook();
    }
    if (!active || !impl_->host.onBoundThread()) return;
    // Ordinary disable occurs on the bound thread with the registry still
    // available. Terminal off-thread stop only revokes the gate; World owns
    // and destroys its own pending rows at module shutdown.
    impl_->cancelAll();
}
void TravelValidation::onTick(Level& level) noexcept {
    if (!impl_->enabled()) return;
    try { impl_->tick(level); } catch (...) {
        // No operation can be executed from retained invitation tickets.
        impl_->cancelAll();
    }
}
void TravelValidation::onDisconnect(WorldTravelSession session) noexcept {
    if (!impl_->enabled()) return;
    try { impl_->disconnect(session); } catch (...) {}
}
void TravelValidation::onConfirmedMove(WorldTravelSession session) noexcept {
    if (!impl_->enabled()) return;
    try { impl_->invalidate(session,true); } catch (...) {}
}
} // namespace eternal::adapter
