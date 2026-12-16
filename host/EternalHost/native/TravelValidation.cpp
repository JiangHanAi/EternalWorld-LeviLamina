#include "TravelValidation.hpp"
#include "ll/api/command/CommandHandle.h"
#include "ll/api/command/CommandRegistrar.h"
#include "ll/api/service/Bedrock.h"
#include "ll/api/event/EventBus.h"
#include "ll/api/event/player/PlayerDieEvent.h"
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
namespace {
using Clock=std::chrono::steady_clock;
using namespace std::chrono_literals;
constexpr std::size_t maxTickets=64, maxBursts=128;
constexpr auto answerWindow=60s, warmupWindow=5s, invitationInterval=10s;
constexpr std::string_view unavailable="邀约暂不可用或已结束。";
struct Params { CommandRawText request; };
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
struct Ticket {
    EcRequestId id;
    WorldTravelSession sender, recipient;
    Clock::time_point end;
    std::optional<Pose> senderStart, recipientStart; // Only set after both consent.
};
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
    std::vector<Rate> rate;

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
    void invite(Player& player,WorldTravelSession sender,std::string_view target,
                const EwNativeApi* api,CommandOutput& output,Clock::time_point now) {
        if (!permittedName(target) || tickets.size()>=maxTickets || rate.size()>=maxBursts ||
            std::any_of(rate.begin(),rate.end(),[&](const Rate& e){return same(e.sender,sender.id);})) {
            output.error(unavailable); return;
        }
        const auto recipient=findPeer(player.getLevel(),[&](Player& candidate,const WorldTravelSession&) {
            return candidate.getRealName()==target;
        });
        if (!recipient || same(recipient->session.id,sender.id) ||
            std::any_of(rate.begin(),rate.end(),[&](const Rate& e){return same(e.recipient,recipient->session.id);})) {
            output.error(unavailable); return;
        }
        const auto senderName=player.getRealName();
        if (!permittedName(senderName)) { output.error(unavailable); return; }
        const auto token=issue();
        if (!present(token) || route(api,EW_TRAVEL_INVITE,sender,recipient->session,token)!=EC_OK) {
            output.error(unavailable); return;
        }
        tickets.push_back({token,sender,recipient->session,now+answerWindow,{},{}});
        rate.push_back({sender.id,recipient->session.id,now+invitationInterval});
        try {
            const auto key=code(token);
            recipient->player->sendMessage(senderName+" 递来同行书帖。六十秒内使用 /ecore travel accept "+key+
                " 接受，或 /ecore travel decline "+key+" 婉拒。验证模式不会传送或扣费。");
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
        if (!from || !to || route(api,EW_TRAVEL_ACCEPT,recipient,ticket.sender,ticket.id)!=EC_OK) {
            (void)route(api,EW_TRAVEL_CANCEL,recipient,ticket.sender,ticket.id);
            tickets.erase(it);
            output.error(unavailable); return;
        }
        // Do not expose READY in this adapter. Server samples can show motion,
        // but never prove there was no motion between two game ticks.
        it->senderStart=from;
        it->recipientStart=to;
        it->end=Clock::now()+warmupWindow;
        output.success("已接受，开始五秒预备观察。可用 /ecore travel cancel <书帖码> 退出。验证模式不会传送或扣费。");
        try { sender->player->sendMessage("对方已接受同行书帖。观察到移动即取消；你也可以用 /ecore travel cancel 撤回。验证模式不会传送。"); }
        catch (...) {}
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

    void command(CommandOrigin const& origin,CommandOutput& output,const Params& params) {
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
            if (action=="invite") invite(player,*session,args,api,output,now);
            else if (action=="accept" || action=="decline") reply(player,*session,args,action=="accept",api,output);
            else if (action=="cancel") {
                const auto token=decode(args);
                if (!token) {output.error(unavailable); return;}
                cancel(player,*session,token,api,output);
            } else output.error("未知的同行书帖操作。");
        } catch (...) { output.error(unavailable); }
    }
    void invalidate(WorldTravelSession session,bool acceptedOnly) {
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
            if (!enabled() || tickets.empty() || player.isSimulated() || !inScope(player.getLevel())) return;
            // Pinned PlayerDieEvent is emitted by Player::die itself, before
            // the original. Death revokes even not-yet-accepted invitations.
            // Do not route this through validPlayer's alive-state gate.
            const auto session=resolve(player);
            if (session && present(session->id) && session->generation) invalidate(*session,false);
        } catch (...) {}
    }
    void disconnect(WorldTravelSession session) {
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
    void tick(Level& level) {
        if (tickets.empty()) return;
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
            if (!sender || !recipient || !ticket.recipientStart || *recipient!=*ticket.recipientStart) {
                (void)route(api,EW_TRAVEL_CANCEL,ticket.sender,ticket.recipient,ticket.id);
                return true;
            }
            if (*sender!=*ticket.senderStart) {
                (void)route(api,EW_TRAVEL_MOVED,ticket.sender);
                return true;
            }
            return false;
        });
    }
};

TravelValidation::TravelValidation(eternal::host::Host& host,eternal::host::LogSink log,Resolve resolve,Issue issue)
    : impl_(std::make_shared<Impl>(host,std::move(log),std::move(resolve),std::move(issue))) {}
TravelValidation::~TravelValidation() { disable(); }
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
                .overload<Params>().text("travel").required("request")
                .execute([access](CommandOrigin const& origin,CommandOutput& output,const Params& params) {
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
        impl_->log(EM_LOG_INFO,"Isolated travel validation: invitations only; no movement or payments");
        impl_->active.store(true,std::memory_order_release);
    } catch (...) {
        try { impl_->log(EM_LOG_WARNING,"Isolated travel validation inactive"); } catch (...) {}
    }
}
void TravelValidation::disable() noexcept {
    if (!impl_->active.exchange(false,std::memory_order_acq_rel) || !impl_->host.onBoundThread()) return;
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
