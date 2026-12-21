#include "MaintenanceAdmission.hpp"
#include "runtime/Host.hpp"
#include "MaintenanceRole.hpp"
#include <thread>
#include "ll/api/memory/Hook.h"
#include "ll/api/service/Bedrock.h"
#include "mc/certificates/identity/PlayerAuthenticationInfo.h"
#include "mc/deps/identity/edu_common/MessToken.h"
// PayloadPacket instantiates the owning payload destructor immediately.
// Both request types must already be complete before including the packets.
#include "mc/network/ConnectionRequest.h"
#include "mc/network/SubClientConnectionRequest.h"
#include "mc/network/packet/LoginPacket.h"
#include "mc/network/packet/SubClientLoginPacket.h"
#include "mc/network/connection/DisconnectFailReason.h"
#include "mc/network/ServerNetworkHandler.h"
#include "mc/server/ServerInstance.h"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <chrono>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>
#include <optional>
#include <utility>

namespace eternal::adapter {
namespace maintenance {
using Clock=std::chrono::steady_clock;
struct Scope {
    const ServerNetworkHandler* handler;
    eternal::host::Host& host;
    std::thread::id thread;
    Clock::time_point until;
    std::vector<std::string> allowed;
    std::string message;
    std::filesystem::path policy;
    std::string world;
};
}
namespace {
namespace fs=std::filesystem;
using maintenance::Clock;
using Scope=maintenance::Scope;
std::atomic<std::shared_ptr<const Scope>> current{};
bool canonicalXuid(std::string_view s) {
    std::uint64_t n{};
    const auto r=std::from_chars(s.data(),s.data()+s.size(),n);
    return r.ec==std::errc{}&&r.ptr==s.data()+s.size()&&n&&std::to_string(n)==s;
}
std::string read(const fs::path& file) {
    if(fs::symlink_status(file).type()!=fs::file_type::regular)
        throw std::runtime_error("Maintenance configuration is not a regular file");
    std::array<char,8193> bytes{};
    std::ifstream in(file,std::ios::binary);
    in.read(bytes.data(),static_cast<std::streamsize>(bytes.size()));
    if(in.bad()||!in.eof()||in.gcount()<1||in.gcount()>=static_cast<std::streamsize>(bytes.size()))
        throw std::runtime_error("Invalid maintenance configuration length");
    return {bytes.data(),static_cast<std::size_t>(in.gcount())};
}
std::shared_ptr<const Scope> settings(eternal::host::Host& host,const fs::path& path,std::string_view instance,
                                      const ServerNetworkHandler* handler) {
    std::vector<std::string> seen;
    const auto json=nlohmann::json::parse(read(path),[&](int depth,nlohmann::json::parse_event_t ev,nlohmann::json& v){
        if(depth>3)throw std::runtime_error("Maintenance configuration nesting limit");
        if(ev==nlohmann::json::parse_event_t::key){
            const auto key=v.get<std::string>();
            if(depth!=1||std::find(seen.begin(),seen.end(),key)!=seen.end())throw std::runtime_error("Duplicate maintenance key");
            seen.push_back(key);
        }
        return true;
    });
    if(!json.is_object()||json.size()!=5||json.at("mode")!="isolated-maintenance"||
       !json.at("world_instance_id").is_string()||
       json.at("world_instance_id").get_ref<const std::string&>()!=instance||!json.at("until_unix_ms").is_number_integer()||
       !json.at("reason").is_string()||!json.at("approved_xuids").is_array())
        throw std::runtime_error("Invalid maintenance configuration");
    const auto now=std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    const auto& expiry=json.at("until_unix_ms");
    if(expiry.is_number_unsigned()&&expiry.get<std::uint64_t>()>253402271999999ULL)
        throw std::runtime_error("Invalid maintenance expiry");
    const auto end=expiry.get<std::int64_t>();
    if(end<=now)return {};
    if(end-now>7*86400000LL)throw std::runtime_error("Maintenance exceeds seven days");
    auto reason=json.at("reason").get<std::string>();
    if(reason.empty()||reason.size()>256||reason.find("§")!=reason.npos||
       std::any_of(reason.begin(),reason.end(),[](unsigned char c){return c<32||c==127;}))
        throw std::runtime_error("Invalid maintenance reason");
    const auto& rows=json.at("approved_xuids");
    if(rows.empty()||rows.size()>32)throw std::runtime_error("Missing approved maintenance principals");
    std::vector<std::string> approved;
    for(const auto& row:rows){
        if(!row.is_string())throw std::runtime_error("Invalid maintenance principal");
        auto id=row.get<std::string>();
        if(!canonicalXuid(id)||std::find(approved.begin(),approved.end(),id)!=approved.end())
            throw std::runtime_error("Invalid or duplicate maintenance principal");
        approved.push_back(std::move(id));
    }
    using namespace std::chrono;
    const auto local=sys_time<milliseconds>{milliseconds{end}}+hours{8};
    const auto date=floor<days>(local);
    const year_month_day ymd{date};
    const hh_mm_ss time{local-date};
    const auto two=[](auto n){return (n<10?"0":"")+std::to_string(n);};
    auto message="服务器维护中："+reason+"。预计结束（北京时间）"+
        std::to_string(static_cast<int>(ymd.year()))+"-"+two(static_cast<unsigned>(ymd.month()))+"-"+
        two(static_cast<unsigned>(ymd.day()))+" "+two(time.hours().count())+":"+two(time.minutes().count());
    return std::make_shared<const Scope>(Scope{handler,host,std::this_thread::get_id(),Clock::now()+milliseconds(end-now),
        std::move(approved),std::move(message),path,std::string(instance)});
}
// Do not interpose _handleFinalVerdict: its by-value optional needs
// MessToken copy/destruction symbols unavailable on the dedicated server.
// Both authenticated entry points below preserve native checks on success.
template<class PacketT>
bool refused(ServerNetworkHandler& handler,const NetworkIdentifier& source,const PlayerAuthenticationInfo& info,
             const std::shared_ptr<PacketT>& packet,SubClientId slot) {
    const auto active=current.load(std::memory_order_acquire);
    if(!active||active->handler!=&handler||Clock::now()>=active->until)return false;
    try {
        const auto& xuid=info.Xuid.get();
        if(active->thread==std::this_thread::get_id()&&packet&&packet->mConnectionRequest.get()&&
           packet->mConnectionRequest.get()->mAuthenticationType==PlayerAuthenticationType::Full&&
           canonicalXuid(xuid)&&std::find(active->allowed.begin(),active->allowed.end(),xuid)!=active->allowed.end()){
            // A removed account cannot use stale startup approval. Newly added
            // accounts require re-enable. Only previous members trigger file I/O.
            const auto live=settings(active->host,active->policy,active->world,&handler);
            if(live&&current.load(std::memory_order_acquire)==active&&
               std::find(live->allowed.begin(),live->allowed.end(),xuid)!=live->allowed.end()&&
               maintenance::currentStaff(active->host,xuid))return false;
        }
    } catch(...) {}
    handler.disconnectClientWithMessage(source,slot,Connection::DisconnectFailReason::Kicked,
                                        active->message,std::nullopt);
    return true;
}
LL_TYPE_INSTANCE_HOOK(IsolatedMaintenancePrimary,ll::memory::HookPriority::Normal,
    ServerNetworkHandler,&ServerNetworkHandler::_processValidatedLoginPacket,void,
    const NetworkIdentifier& source,std::shared_ptr<LoginPacket> packet,const PlayerAuthenticationInfo& info,
    const std::optional<MessToken>& hostToken) {
    if(!refused(*this,source,info,packet,SubClientId::PrimaryClient))
        origin(source,std::move(packet),info,hostToken);
}
LL_TYPE_INSTANCE_HOOK(IsolatedMaintenanceSecondary,ll::memory::HookPriority::Normal,
    ServerNetworkHandler,&ServerNetworkHandler::_onSubClientAuthenticated,void,
    const NetworkIdentifier& source,std::shared_ptr<SubClientLoginPacket> packet,const PlayerAuthenticationInfo& info) {
    if(!packet)return origin(source,std::move(packet),info);
    if(!refused(*this,source,info,packet,packet->mSenderSubId))
        origin(source,std::move(packet),info);
}
}
MaintenanceAdmission::~MaintenanceAdmission(){disable();}
void MaintenanceAdmission::enable(eternal::host::Host& host,const fs::path& mod,std::string_view instance){
    disable();
    const auto path=mod/"config"/"world-maintenance-validation.json";
    std::error_code error;
    const auto type=fs::symlink_status(path,error).type();
    if(type==fs::file_type::not_found&&(!error||error==std::errc::no_such_file_or_directory))return;
    if(error||!host.onBoundThread())throw std::runtime_error("Cannot inspect maintenance configuration");
    const auto server=ll::service::getServerInstance();
    const auto handler=ll::service::getServerNetworkHandler();
    if(!server||!server->mIsDedicatedServer||!handler)throw std::runtime_error("Maintenance requires dedicated network handler");
    auto candidate=settings(host,path,instance,&*handler);
    if(!candidate)return;
    std::shared_ptr<const Scope> empty;
    if(!current.compare_exchange_strong(empty,candidate))throw std::runtime_error("Maintenance already active");
    scope_=candidate;
    try{
        if(IsolatedMaintenanceSecondary::hook()!=0)throw std::runtime_error("Maintenance secondary hook unavailable");
        secondary_=true;
        if(IsolatedMaintenancePrimary::hook()!=0)throw std::runtime_error("Maintenance primary hook unavailable");
        primary_=true;
    }catch(...){disable();throw;}
}
void MaintenanceAdmission::disable() noexcept{
    if(scope_){auto old=scope_;current.compare_exchange_strong(old,{});scope_.reset();}
    if(primary_){IsolatedMaintenancePrimary::unhook();primary_=false;}
    if(secondary_){IsolatedMaintenanceSecondary::unhook();secondary_=false;}
}
}
