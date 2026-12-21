// REAL_DLL. Test all eight production images under a private, restrictive policy,
// then replace three with isolated validation variants. Synthetic identities only.
#include "Host.hpp"
#include "Config.hpp"
#include "../../host/EternalHost/native/MaintenanceRole.hpp"
#include "EternalSDK/Core/native_ingress_abi.h"
#include "EternalSDK/UI/presentation_abi.h"
#include "EternalSDK/World/native_remains_abi.h"
#include "EternalSDK/Life/native_life_abi.h"
#include "EternalSDK/Content/content_abi.h"
#include "EternalSDK/Content/commissions_abi.h"
#include "EternalSDK/Content/event_ticket_abi.h"
#include "EternalSDK/Content/commission_rewards_abi.h"
#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {
namespace fs=std::filesystem;
using namespace eternal::host;
void check(bool ok,const std::string& reason){if(!ok)throw std::runtime_error(reason);}
EmUtf8View name(std::string_view v){return {v.data(),static_cast<uint32_t>(v.size()),0};}
EcUtf8View input(std::string_view v){return {v.data(),static_cast<uint32_t>(v.size()),0};}
struct Scratch {
    fs::path root=fs::temp_directory_path()/("EternalJointTests-"+std::to_string(
        std::chrono::steady_clock::now().time_since_epoch().count()));
    Scratch(){check(fs::create_directory(root),"Cannot create private fixture");}
    ~Scratch(){std::error_code ignored;fs::remove_all(root,ignored);}
};
struct Module {const char* id;const char* binary;bool validation;};
constexpr Module modules[]{
    {"core","EternalCore",true},{"commerce","EternalCommerce",true},
    {"life","EternalLife",false},{"world","EternalWorld",false},{"content","EternalContent",false},
    {"management","EternalManagement",true},{"presentation","EternalPresentation",false},
    {"encounters","EternalEncounters",false}
};
std::vector<ModuleConfig> prepare(const fs::path& root,const fs::path& production,const fs::path& validation,bool isolated){
    fs::create_directories(root/"modules");
    fs::create_directories(root/"config"/"core");
    std::vector<ModuleConfig> configs;
    for(const auto& m:modules){
        const auto path=fs::path("modules")/(std::string(m.binary)+".dll");
        const auto source=isolated&&m.validation?validation/(std::string(m.binary)+"Validation.dll"):production/path;
        fs::copy_file(source,root/path);
        // Production Core does not advertise roles. Management must reject
        // activation, leaving all unrelated providers available.
        configs.push_back({m.id,path,true,isolated||std::string_view(m.id)!="management"});
    }
    std::ofstream file(root/"config"/"core"/"core.json");
    file<<R"({"ownerXuid":"1000","developmentValidation":)"<<(isolated?"true":"false")<<R"(,"validatedAssets":false,"moduleCapabilities":{
        "core":["core.player.read.v1","core.permission.check.v1","core.transaction.money.v1","core.transaction.reputation.v1","core.audit.write.v1","core.events.v1"],
        "commerce":["core.player.read.v1","core.permission.check.v1","core.transaction.money.v1","core.transaction.reputation.v1","core.audit.write.v1","core.events.v1"],
        "life":["core.player.read.v1","core.transaction.reputation.v1"],"world":["core.player.read.v1"],
        "content":["core.player.read.v1","core.permission.check.v1"],"management":["core.player.read.v1"],
        "encounters":["core.player.read.v1"]}})";
    file.close();
    check(!file.fail(),"Cannot write isolated policy");
    return configs;
}
EmServiceReference service(Host& host,std::string_view id){
    EmServiceRequest req{sizeof(req),EM_STRUCT_VERSION,name(id),1,0,0,0};
    EmServiceReference result{sizeof(result),EM_STRUCT_VERSION};
    check(host.queryService(req,result)==EM_OK&&result.table&&result.generation,
          "Missing enabled service "+std::string(id));
    return result;
}
struct Actor {
    EcNativePlayerIdentity identity{sizeof(identity),EC_NATIVE_INGRESS_STRUCT_VERSION};
    std::string key;
    Actor(const EcNativeIngressApi& api,const ElNativeApi& life,unsigned char n,std::string_view label){
        identity.trusted_uuid.bytes[0]=n;
        identity.trusted_uuid.bytes[15]=1;
        identity.client_uuid=identity.trusted_uuid;
        identity.trusted_xuid=1000+n;
        identity.display_name=input(label);
        identity.is_fully_authenticated=1;
        EcNativeJoinResult joined{sizeof(joined),EC_NATIVE_INGRESS_STRUCT_VERSION};
        check(api.authenticated_player(api.bridge_nonce,&identity,&joined)==EC_OK,"Synthetic identity failed");
        const ElNativeJoin join{sizeof(join),EL_NATIVE_VERSION,joined.player_id,joined.created,0};
        check(life.on_authenticated_join&&life.on_authenticated_join(&join)==EC_OK,"Life join failed");
        for(auto part:{joined.player_id.high,joined.player_id.low})
            for(int i=60;i>=0;i-=4)key.push_back("0123456789abcdef"[(part>>i)&15]);
    }
};
void exercise(Host& host,unsigned iteration,bool isolated){
    auto guard=host.guardTrustedDispatch();
    check(static_cast<bool>(guard),"No trusted dispatch");
    for(auto id:{ETERNAL_CONTENT_SERVICE_ID,ETERNAL_COMMISSIONS_SERVICE_ID,ETERNAL_COMMISSION_REWARDS_SERVICE_ID})
        (void)service(host,id);
    const auto remainsRef=service(host,EW_REMAINS_SERVICE);
    check(remainsRef.table_size==sizeof(EwRemainsApi),"Remains service size");
    const auto& claims=*static_cast<const EwRemainsApi*>(remainsRef.table);
    check(claims.keep&&claims.load&&claims.struct_version==EW_REMAINS_VERSION,"Remains service layout");
    const auto now=std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    const EcId128 save{101,102};
    EwRemainsOriginal original{{17,19},12,9,now,0,3,{3,0,1}};
    if(!iteration)check(claims.keep(save,&original,1)==EC_OK,"Death evidence missing");
    uint32_t restored{};
    check(claims.load(save,&original,1,&restored)==EC_OK&&restored==1&&
          original.entity_id==12&&original.length==3&&original.nbt[2]==1,"Death evidence lost on reload");
    const auto render=service(host,EP_SERVICE_ID);
    check(render.table_size>=sizeof(EpPresentationApi),"Presentation contract size");
    const auto* ui=static_cast<const EpPresentationApi*>(render.table);
    EpJsonBuffer json{sizeof(json),EM_STRUCT_VERSION};
    check(ui->theme&&ui->theme(&json)==EM_LIMIT_EXCEEDED&&json.required>1,"Theme not available");
    const auto ref=service(host,EC_NATIVE_INGRESS_SERVICE_ID);
    check(ref.table_size>=sizeof(EcNativeIngressApi),"Ingress contract size");
    const auto& api=*static_cast<const EcNativeIngressApi*>(ref.table);
    const auto lifeRef=service(host,EL_NATIVE_SERVICE_ID);
    check(lifeRef.table_size>=sizeof(ElNativeApi),"Life ingress contract size");
    const auto& life=*static_cast<const ElNativeApi*>(lifeRef.table);
    const Actor a(api,life,1,"SyntheticVisitor"),b(api,life,2,"SyntheticNeighbor");
    check(a.key!=b.key,"Identity collision");
    uint64_t serial{};
    auto command=[&](const Actor& who,std::string_view text,EcStatus expected=EC_OK){
        EcNativeCommandRequest req{sizeof(req),EC_NATIVE_INGRESS_STRUCT_VERSION};
        req.request_id={++serial,iteration+1};
        req.player=who.identity;req.origin=EC_NATIVE_ORIGIN_PLAYER;req.command_text=input(text);
        std::array<char,16384> bytes{};
        EcUtf8Buffer out{bytes.data(),static_cast<uint32_t>(bytes.size()),0};
        EcNativeReply reply{sizeof(reply),EC_NATIVE_INGRESS_STRUCT_VERSION};
        const auto rc=api.native_command(api.bridge_nonce,&req,&reply,&out);
        check(rc==expected&&reply.result==expected&&out.required>1&&out.required<=bytes.size()&&
              bytes[out.required-1]==0,"Unexpected route result "+std::to_string(rc)+" expected "+std::to_string(expected)+" for "+std::string(text));
        return std::string(bytes.data(),out.required-1);
    };
    using eternal::adapter::maintenance::currentStaff;
    const auto staffRef=service(host,EC_MAINTENANCE_SERVICE);
    check(staffRef.table_size==sizeof(EcMaintenanceApi),"Maintenance ABI");
    const auto* staff=static_cast<const EcMaintenanceApi*>(staffRef.table);
    check(staff->check_staff({},1000)==EC_DENIED,"Missing bridge token accepted");
    check(currentStaff(host,"1000")&&!currentStaff(host,"01000")&&!currentStaff(host,"1000x")&&
          !currentStaff(host,"1001")&&!currentStaff(host,"9999"),"Incorrect maintenance principals");
    if(isolated&&!iteration){
        const Actor owner(api,life,0,"SyntheticOwner");
        command(owner,"role SyntheticVisitor Administrator on maintenance-grant staff-test");
        check(currentStaff(host,"1001")&&!currentStaff(host,"1002"),"Incorrect maintenance role");
        command(owner,"role SyntheticVisitor Administrator off maintenance-revoke staff-test");
        check(!currentStaff(host,"1001"),"Staff revocation was cached");
    }
    command(a,"invoke commerce balance",isolated?EC_OK:EC_UNSUPPORTED);
    command(a,"invoke content read");
#include "event_ticket_dll.inc"
    command(a,"invoke encounters pending-rewards");
    command(a,"invoke management cases mine",isolated?EC_OK:EC_NOT_FOUND);
    command(a,"invoke management cases pending",isolated?EC_DENIED:EC_NOT_FOUND);
    const auto visible="invoke life friends discover player:"+b.key;
    command(a,visible,iteration?EC_DENIED:EC_OK);
    if(!iteration){
        command(b,"invoke life friends hide on");
        command(a,visible,EC_DENIED);
        command(a,"invoke world duel on");
    }
    check(command(a,"invoke world duel").find("开启")!=std::string::npos,"Lost duel preference");
    check(command(b,"invoke world duel").find("关闭")!=std::string::npos,"Cross-account preference leak");
}
void runModules(const fs::path& production,const fs::path& validation,bool isolated,bool staged=false){
    Scratch scratch;
    std::vector<ModuleConfig> config;
    if(staged){
        // Copy only code and generated synthetic configuration, never runtime data.
        fs::copy(production/"modules",scratch.root/"modules",fs::copy_options::recursive);
        fs::copy(production/"config",scratch.root/"config",fs::copy_options::recursive);
        std::string error;
        check(loadConfig(scratch.root/"config"/"modules.json",config,error),error);
        check(config.size()==std::size(modules),"Missing staged module");
        for(const auto& m:config)check(m.enabled&&m.required,"Incomplete staged policy");
    }else config=prepare(scratch.root,production,validation,isolated);
    for(unsigned restart=0;restart<2;++restart){
        Host host;
        std::vector<Candidate> list;
        std::string error;
        check(Host::discover(scratch.root,config,list,error),error);
        check(host.load(list,error),error);
        uint64_t priorGeneration{};
        for(unsigned pass=0;pass<2;++pass){
            check(host.enable(error),error);
            const auto state=host.snapshot();
            check(state.enabled&&!state.quarantined&&state.modules.size()==std::size(modules),"Incomplete enable");
            for(const auto& m:state.modules){
                if(!isolated&&m.id=="management"){
                    check(m.state==ModuleState::Failed&&
                          m.diagnostic=="Enable failed ("+std::to_string(EM_UNSUPPORTED)+")",
                          "Management must fail closed without Core roles");
                }else check(m.state==ModuleState::Enabled,"Inactive "+m.id+" "+m.diagnostic);
            }
            const auto generation=service(host,EP_SERVICE_ID).generation;
            check(generation>priorGeneration,"Stale service generation");
            priorGeneration=generation;
            exercise(host,2*restart+pass,isolated);
            check(host.disable(error),error);
            check(!eternal::adapter::maintenance::currentStaff(host,"1000"),"Disabled Core admitted staff");
            const auto disabled=host.snapshot();
            check(!disabled.enabled&&!disabled.service_count&&!disabled.subscription_count,"Leaked services");
            std::cout<<(isolated?"PASS validation: eight enabled modules, ":
                                  "PASS production: seven enabled modules, protected management rejected, ")
                     <<state.service_count<<" services, two synthetic users, clean disable\n";
        }
        check(host.shutdown(error),error);
        check(!host.snapshot().loaded&&!host.snapshot().quarantined,"Incomplete unload");
    }
}
}
int main(int argc,char** argv){
    try{
        check(argc==3,"Expected production package and validation directories");
        if(std::string_view(argv[1])=="--staged"){
            runModules(argv[2],{},true,true);
            std::cout<<"PASS staged isolated ZIP, 4 enable cycles with two Host instances\n";
            return 0;
        }
        runModules(argv[1],argv[2],false);
        runModules(argv[1],argv[2],true);
        std::cout<<"EightModuleTests: 8 groups passed. Production and validation DLLs, no BDS or real clients.\n";
        return 0;
    }catch(const std::exception& error){std::cerr<<"FAIL "<<error.what()<<'\n';return 1;}
}
