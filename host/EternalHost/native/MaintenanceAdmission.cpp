#include "MaintenanceAdmission.hpp"
#include "runtime/Host.hpp"
#include "ll/api/memory/Hook.h"
#include "ll/api/service/Bedrock.h"
#include "mc/certificates/identity/PlayerAuthenticationInfo.h"
#include "mc/deps/identity/edu_common/MessToken.h"
#include "mc/network/AsyncJoinAllow.h"
#include "mc/network/AsyncJoinDeny.h"
#include "mc/network/ConnectionRequest.h"
#include "mc/network/SubClientConnectionRequest.h"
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
#include <variant>

namespace eternal::adapter {
namespace maintenance {
using Clock=std::chrono::steady_clock;
struct Scope {
    const ServerNetworkHandler* handler;
    Clock::time_point until;
    std::vector<std::string> allowed;
    std::string message;
};
}
namespace {
namespace fs=std::filesystem;
using maintenance::Clock;
using Scope=maintenance::Scope;
std::atomic<std::shared_ptr<const Scope>> current{};
using Request=std::variant<std::reference_wrapper<const ConnectionRequest>,
                           std::reference_wrapper<const SubClientConnectionRequest>>;
using Verdict=nonstd::expected<AsyncJoinAllow,AsyncJoinDeny>;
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
std::shared_ptr<const Scope> settings(const fs::path& path,std::string_view instance,
                                      const ServerNetworkHandler* handler) {
    std::vector<std::string> seen;
    const auto json=nlohmann::json::parse(read(path),[&](int depth,nlohmann::json::parse_event_t ev,nlohmann::json& v){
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
    return std::make_shared<const Scope>(Scope{handler,Clock::now()+std::chrono::milliseconds(end-now),
        std::move(approved),"服务器维护中："+reason+"。预计结束时间（UTC 毫秒）："+std::to_string(end)});
}
LL_TYPE_INSTANCE_HOOK(IsolatedMaintenanceVerdict,ll::memory::HookPriority::Normal,
    ServerNetworkHandler,&ServerNetworkHandler::_handleFinalVerdict,void,
    const Request& request,const PlayerAuthenticationInfo& info,const NetworkIdentifier& source,
    SubClientId subClient,std::optional<MessToken> mess,Verdict verdict) {
    const auto active=current.load(std::memory_order_acquire);
    if(active&&active->handler==this&&Clock::now()<active->until&&verdict.has_value()){
        bool allowed=false;
        try{
            const bool full=std::visit([](const auto& ref){
                return ref.get().mAuthenticationType==PlayerAuthenticationType::Full;
            },request);
            const auto& xuid=info.Xuid.get();
            allowed=full&&canonicalXuid(xuid)&&
                std::find(active->allowed.begin(),active->allowed.end(),xuid)!=active->allowed.end();
        }catch(...){}
        if(!allowed){
            AsyncJoinDeny deny{};
            deny.denyReason=AsyncJoinDenyReason::NoExplicitAllow;
            deny.customDisconnectionString.get()=active->message;
            // Preserve native cleanup: change only an allow verdict, never
            // promote a native denial or construct a player/session.
            return origin(request,info,source,subClient,std::move(mess),nonstd::make_unexpected(std::move(deny)));
        }
    }
    origin(request,info,source,subClient,std::move(mess),std::move(verdict));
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
    auto candidate=settings(path,instance,&*handler);
    if(!candidate)return;
    std::shared_ptr<const Scope> empty;
    if(!current.compare_exchange_strong(empty,candidate))throw std::runtime_error("Maintenance already active");
    scope_=candidate;
    try{
        if(IsolatedMaintenanceVerdict::hook()!=0)throw std::runtime_error("Maintenance verdict hook unavailable");
        hooked_=true;
    }catch(...){disable();throw;}
}
void MaintenanceAdmission::disable() noexcept{
    if(scope_){auto old=scope_;current.compare_exchange_strong(old,{});scope_.reset();}
    if(hooked_){IsolatedMaintenanceVerdict::unhook();hooked_=false;}
}
}
