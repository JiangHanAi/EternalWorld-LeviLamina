#include "EternalSDK/Core/Phase2Client.hpp"
#include "EternalSDK/Life/native_life_abi.h"
#include "domain/Life.hpp"
#include <atomic>
#include <iterator>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <memory>
#include <string>

namespace {
using namespace eternal::sdk;
using namespace eternal::life;
constexpr uint64_t caps=EC_MODULE_CAP_PLAYER_READ|EC_MODULE_CAP_REPUTATION;
constexpr uint64_t op(uint32_t code){return UINT64_C(1)<<(code-1);}
const EmDependency dependencies[]{
    {sizeof(EmDependency),EM_STRUCT_VERSION,view("core"),{0,1,0,0},caps,0,0},
};
const EmModuleDescriptor descriptor{
    sizeof(EmModuleDescriptor),EM_STRUCT_VERSION,view("life"),view("EternalLife"),{0,1,0,0},
    EM_ABI_MAJOR,EM_ABI_MINOR,EM_HOST_LOGGING|EM_HOST_SERVICES,0,0,dependencies,1,0,{0,0},
};
EmHostContext host{};
Phase2Client client;
std::unique_ptr<Life> life;
bool loaded{}, enabled{};
thread_local const unsigned char thisThread{};
std::atomic<const void*> nativeOwner{};

std::string playerKey(EcPlayerId id) {
    constexpr char hex[]="0123456789abcdef";
    std::string value(32,'0');
    for (int i=0;i<16;++i) {
        value[i]=hex[(id.high>>((15-i)*4))&15];
        value[i+16]=hex[(id.low>>((15-i)*4))&15];
    }
    return value;
}
std::int64_t wall() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch()).count();
}
EcStatus replyText(EcUtf8Buffer* output,std::string_view message,EcStatus status=EC_OK) {
    const auto bytes=static_cast<uint32_t>(message.size()+1);
    if (!output->data || output->capacity<bytes) return EC_BUFFER_TOO_SMALL;
    std::memcpy(output->data,message.data(),message.size());
    output->data[message.size()]=0; output->required=bytes;
    return status;
}
EcStatus ec(Status status) {
    switch (status) {
    case Status::Ok: return EC_OK;
    case Status::Invalid: return EC_INVALID_ARGUMENT;
    case Status::Conflict: return EC_CONFLICT;
    default: return EC_STORAGE_FAILURE;
    }
}
EcStatus EC_CALL onAuthenticatedJoin(const ElNativeJoin* input) noexcept {
    const auto* owner=nativeOwner.load(std::memory_order_acquire);
    if (!owner) return EC_NOT_READY;
    if (owner!=&thisThread) return EC_WRONG_THREAD;
    if (!input || input->struct_size!=sizeof(*input) || input->struct_version!=EL_NATIVE_VERSION ||
        input->reserved || input->created>1 || (!input->player_id.low && !input->player_id.high))
        return EC_INVALID_ARGUMENT;
    try {
        return ec(life->recordVerifiedJoin(playerKey(input->player_id),input->created==1,wall()));
    } catch (...) {return EC_INTERNAL_ERROR;}
}
const ElNativeApi native{sizeof(ElNativeApi),EL_NATIVE_VERSION,EL_NATIVE_MAJOR,EL_NATIVE_MINOR,onAuthenticatedJoin};
EcStatus authorizeSelf(const EcPhase2Invocation& invocation,uint32_t operation,EcPhase2InvocationGrant& grant) {
    EcPhase2InvocationAuthorization request{};
    request.invocation=invocation.invocation; request.target=invocation.subject; request.operation=operation;
    request.asset=operation==EC_P2_OP_ASSET_READ?EC_P2_ASSET_REPUTATION:EC_P2_ASSET_NONE;
    const auto status=client.authorize(request,grant);
    if (status!=EC_OK) return status;
    return (grant.subject.low==invocation.subject.low && grant.subject.high==invocation.subject.high)?EC_OK:EC_DENIED;
}
std::string_view checkinLabel(CheckinState state) {
    if (state==CheckinState::Unrequested) return "今日签到尚未领取";
    if (state==CheckinState::Settled) return "今日已签到";
    return "今日签到已登记，奖励尚未结算";
}

enum class Action { Profile, Welcome, Checkin, Makeup, Progress, Titles };
template<Action action>
EcStatus EM_CALL run(void*,const EcPhase2Invocation* input,EcUtf8Buffer* output) noexcept {
    try {
        if (!input || !output || !enabled || !life) return EC_NOT_READY;
        if (input->struct_size!=sizeof(*input) || input->struct_version!=EC_PHASE2_STRUCT_VERSION ||
            (input->arguments.length && !input->arguments.data)) return EC_INVALID_ARGUMENT;
        if constexpr(action!=Action::Makeup) if (input->arguments.length) return EC_INVALID_ARGUMENT;
        EcPhase2InvocationGrant self{};
        auto status=authorizeSelf(*input,EC_P2_OP_IDENTITY_READ,self);
        if (status!=EC_OK) return status;
        const auto player=playerKey(self.subject);
        const auto now=wall();

        if constexpr(action==Action::Welcome) {
            // Acknowledge onboarding, never infer authenticated first-seen or starter eligibility.
            status=ec(life->acknowledgeWelcome(player,now));
            return replyText(output,status==EC_OK?"欢迎来到永恒世界。江湖引导已确认；未发放新手行囊。":"暂无法保存江湖引导记录",status);
        } else if constexpr(action==Action::Checkin) {
            const auto result=life->requestCheckin(player,now);
            status=ec(result.status);
            return replyText(output,status==EC_OK?checkinLabel(result.state):"签到暂不可用",status);
        } else if constexpr(action==Action::Makeup) {
            if (input->arguments.length!=1 || input->arguments.data[0]<'1' || input->arguments.data[0]>'7')
                return replyText(output,"请输入 1 到 7，查看对应往日前的补签资格。",EC_INVALID_ARGUMENT);
            const auto days=static_cast<unsigned>(input->arguments.data[0]-'0');
            status=ec(life->canRequestMakeup(player,days,now));
            if (status==EC_CONFLICT) return replyText(output,"该日已经登记或完成签到，不可重复补签。",status);
            return replyText(output,status==EC_OK?"该日尚未签到；补签结算尚未开放，未扣除 150 两。":"补签资格暂不可用",status);
        } else if constexpr(action==Action::Progress) {
            const auto result=life->currentTasks(player,now);
            status=ec(result.status);
            if (status!=EC_OK) return replyText(output,"江湖悬赏进度暂不可用",status);
            if (result.tasks.empty()) return replyText(output,"当前周期尚无经核验的悬赏进度。");
            unsigned daily{}, dailyDone{}, weekly{}, weeklyDone{};
            for (const auto& task:result.tasks) {
                if (task.period==Period::Daily) { ++daily; if(task.done==task.target)++dailyDone; }
                if (task.period==Period::Weekly) { ++weekly; if(task.done==task.target)++weeklyDone; }
            }
            return replyText(output,"江湖悬赏 · 已记录进度的任务：日常 "+std::to_string(dailyDone)+"/"+
                std::to_string(daily)+" 项完成 ｜ 周常 "+std::to_string(weeklyDone)+"/"+
                std::to_string(weekly)+" 项完成。奖励未接入。");
        } else if constexpr(action==Action::Titles) {
            status=authorizeSelf(*input,EC_P2_OP_ASSET_READ,self);
            EcPhase2AssetSnapshot reputation{};
            if (status==EC_OK) {
                EcPhase2AssetRequest request{};
                request.meta.capability=self.capability; request.target=self.subject;
                request.asset=EC_P2_ASSET_REPUTATION;
                status=client.asset(request,reputation);
            }
            if (status!=EC_OK && status!=EC_UNSUPPORTED)
                return replyText(output,"称号阁暂不可用",status);
            std::string text="称号阁 · 声望只用于判断资格，不扣除。";
            if (status==EC_OK && reputation.minor_units>=0)
                text+=" 当前声望 "+std::to_string(reputation.minor_units)+"；知己容量上限 "+
                    std::to_string(friendCapacity(reputation.minor_units))+" 人。";
            else text+=" 声望资格暂不可核验。";
            for (const auto& title:titles())
                text+=" ｜ "+std::string(title.name)+"：声望 "+std::to_string(title.reputation)+"，"+
                    (title.costMinor?std::to_string(title.costMinor/100)+" 两":"免费");
            return replyText(output,text);
        } else {
            const auto row=life->summary(player,now);
            status=ec(row.status);
            if (status!=EC_OK) return replyText(output,"江湖档案暂不可用",status);
            std::string text=row.welcomeAcknowledged?"江湖档案":"初入江湖：欢迎来到永恒世界";
            text+=" ｜ 累计已记录经验 "+std::to_string(row.xpEarned)+" ｜ "+std::string(checkinLabel(row.checkin))+
                " ｜ 已结算签到 "+std::to_string(row.lifetimeCheckins)+" 日，连续 "+std::to_string(row.streak)+" 日";
            if (row.starterPending) text+=" ｜ 新手行囊已登记，尚未发放";
            if (row.streak>=30) text+=" ｜ 风雨无阻";
            if (row.lifetimeCheckins>=100) text+=" ｜ 百日故人";
            return replyText(output,text);
        }
    } catch (...) {return EC_INTERNAL_ERROR;}
}

struct Route { const char* name; uint64_t operations; EcPhase2CommandCallback callback; };
constexpr auto identity=op(EC_P2_OP_IDENTITY_READ);
constexpr Route routes[]{
    {"profile",identity,run<Action::Profile>}, {"welcome",identity,run<Action::Welcome>},
    {"check-in",identity,run<Action::Checkin>}, {"makeup-window",identity,run<Action::Makeup>},
    {"progress",identity,run<Action::Progress>}, {"titles",identity|op(EC_P2_OP_ASSET_READ),run<Action::Titles>},
};
void removeRoutes(size_t count) noexcept {
    while (count) {
        const std::string_view name(routes[--count].name);
        EcPhase2RouteRemovalRequest request{};
        request.route_id={name.data(),static_cast<uint32_t>(name.size()),0};
        // Host may already have revoked the complete binding before this callback.
        (void)client.unregisterRoute(request);
    }
}
} // namespace

extern "C" EM_EXPORT const EmModuleDescriptor* EM_CALL EternalModule_GetDescriptor() noexcept {return &descriptor;}
extern "C" EM_EXPORT EmStatus EM_CALL EternalModule_Load(const EmHostContext* value) noexcept {
    if (loaded) return EM_CONFLICT;
    if (!value || !accepts(*value) || !value->instance || !value->query_service || !value->publish_service || !value->log)
        return EM_ABI_MISMATCH;
    if ((value->capabilities & descriptor.required_host_capabilities)!=descriptor.required_host_capabilities)
        return EM_UNSUPPORTED;
    host=*value; loaded=true; return EM_OK;
}
extern "C" EM_EXPORT EmStatus EM_CALL EternalModule_Enable() noexcept {
    if (!loaded) return EM_NOT_READY;
    if (enabled) return EM_CONFLICT;
    size_t registered{};
    try {
        const auto discovered=Phase2Client::discover(host,caps,client);
        if (discovered!=EM_OK) return discovered;
        const auto directory=std::filesystem::u8path(text(host.data_directory));
        std::filesystem::create_directories(directory);
        const auto path=(directory/"life.sqlite3").u8string();
        life=std::make_unique<Life>(std::string(reinterpret_cast<const char*>(path.data()),path.size()));
        for (const auto& route:routes) {
            const std::string_view name(route.name);
            EcPhase2CommandRouteRequest request{};
            request.route_id={name.data(),static_cast<uint32_t>(name.size()),0};
            request.operation_mask=route.operations;request.callback=route.callback;
            if (const auto status=client.registerRoute(request);status!=EC_OK) {
                removeRoutes(registered);life.reset();client.reset();
                return status==EC_DENIED?EM_UNSUPPORTED:EM_INTERNAL_ERROR;
            }
            ++registered;
        }
        const EmServiceOffer offer{sizeof(EmServiceOffer),EM_STRUCT_VERSION,view(EL_NATIVE_SERVICE_ID),
            EL_NATIVE_MAJOR,EL_NATIVE_MINOR,0,&native,sizeof(native),0};
        if (const auto status=host.publish_service(host.instance,&offer);status!=EM_OK) {
            removeRoutes(registered); life.reset(); client.reset(); return status;
        }
        enabled=true;
        nativeOwner.store(&thisThread,std::memory_order_release);
        host.log(host.instance,EM_LOG_INFO,view("Life enabled; private progression only"));
        return EM_OK;
    } catch (...) {
        removeRoutes(registered); life.reset(); client.reset(); return EM_INTERNAL_ERROR;
    }
}
extern "C" EM_EXPORT EmStatus EM_CALL EternalModule_Disable() noexcept {
    if (enabled) removeRoutes(std::size(routes));
    nativeOwner.store(nullptr,std::memory_order_release);
    enabled=false; life.reset(); client.reset(); return EM_OK;
}
extern "C" EM_EXPORT EmStatus EM_CALL EternalModule_Unload() noexcept {
    if (enabled) return EM_CONFLICT;
    loaded=false; host={}; return EM_OK;
}
