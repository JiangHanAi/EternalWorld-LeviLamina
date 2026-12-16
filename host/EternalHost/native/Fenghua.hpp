#pragma once

#include "PresentationOverlay.hpp"
#include "EternalSDK/Core/native_fenghua_abi.h"
#include "EternalSDK/Presentation/fenghua.hpp"
#include "ll/api/service/Bedrock.h"
#include "mc/deps/core/resource/ResourceLocation.h"
#include "mc/network/packet/SpawnParticleEffectPacket.h"
#include "mc/resources/ResourcePackManager.h"
#include "mc/resources/ResourcePackStack.h"
#include "mc/world/Minecraft.h"
#include "mc/world/actor/player/Player.h"
#include "mc/world/level/BlockSource.h"
#include "mc/world/level/Level.h"
#include "mc/world/level/block/Block.h"
#include "mc/world/level/storage/LevelData.h"
#include "mc/world/level/PackInstanceId.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <shared_mutex>
#include <optional>
#include <string>
#include <string_view>

namespace eternal::adapter::fenghua {
namespace catalog=eternal::presentation::fenghua;
using Clock=std::chrono::steady_clock;
inline constexpr std::string_view kitUuid="7e611846-c2aa-4efc-97b0-bceee5112a71";
inline constexpr std::string_view kitVersion="1.0.0";
inline bool same(EcId128 a,EcId128 b) noexcept {return a.low==b.low&&a.high==b.high;}
inline bool nonzero(EcId128 a) noexcept {return a.low||a.high;}

inline ResourcePackManager* resourceManager(Level& level) {
    const auto live=ll::service::getLevel();
    const auto minecraft=ll::service::getMinecraft();
    if(!live||&*live!=&level||!minecraft||!*minecraft->mResourceLoader||
       !*level.getLevelData().mTexturePacksRequired)return nullptr;
    return (*minecraft->mResourceLoader).get();
}
inline bool exactKit(const PackIdVersion& id) {
    return *id.mPackType==PackType::Resources && id.mId->asString()==kitUuid && id.mVersion->asString()==kitVersion;
}
inline bool mandatoryKit(Level& level) noexcept {
    try {
        auto* loader=resourceManager(level);
        if(!loader)return false;
        std::shared_lock lock(*loader->mFullStackAccess,std::try_to_lock);
        if(!lock.owns_lock()||!*loader->mFullStack)return false;
        const auto ids=(*loader->mFullStack)->getStackAsIdentities();
        return ids.size()<=256&&std::count_if(ids.begin(),ids.end(),[](const PackInstanceId& id){
            return exactKit(*id.mPackId);
        })==1;
    }catch(...){return false;}
}
// Verify runtime resources on the explicit shop interaction, not per tick.
// Failed pack lookup, two providers for the path, or a substituted emitter
// never authorize a debit.
inline bool loadedStyle(Level& level,const catalog::Style& style) noexcept {
    try {
        if(!mandatoryKit(level))return false;
        auto* loader=resourceManager(level);
        if(!loader)return false;
        const auto path="particles/eternal_fenghua_"+std::string(style.key)+".json";
        const auto texture="textures/eternal_fenghua/"+std::string(style.key);
        const auto png=texture+".png";
        const ResourceLocation definition{Core::PathView(path),ResourceFileSystem::UserPackage};
        const ResourceLocation image{Core::PathView(png),ResourceFileSystem::UserPackage};
        const auto source=loader->findInPacks(definition), art=loader->findInPacks(image);
        if(source.size()!=1||art.size()!=1||!exactKit(source.front())||!exactKit(art.front()))return false;
        std::string bytes;
        if(!loader->loadText(definition,bytes)||bytes.empty()||bytes.size()>4096)return false;
        const auto json=presentation::Json::parse(bytes,nullptr,false);
        const auto& p=json.at("particle_effect");
        const auto& desc=p.at("description");
        const auto& render=desc.at("basic_render_parameters");
        const auto& c=p.at("components");
        return p.is_object()&&p.size()==2&&desc.value("identifier",std::string{})==style.effect&&
            render.value("material",std::string{})=="particles_alpha"&&render.value("texture",std::string{})==texture&&
            c.is_object()&&c.size()==7&&c.at("minecraft:emitter_lifetime_once").at("active_time")==0.1&&
            c.at("minecraft:emitter_rate_instant").at("num_particles")==1&&
            c.at("minecraft:particle_lifetime_expression").at("max_lifetime")==0.75&&
            c.at("minecraft:particle_initial_speed")==0&&c.contains("minecraft:particle_motion_dynamic")&&
            c.contains("minecraft:particle_appearance_billboard")&&c.contains("minecraft:particle_appearance_tinting");
    }catch(...){return false;}
}

inline const EcFenghuaApi* provider(eternal::host::Host& host) {
    constexpr std::string_view name=EC_FENGHUA_SERVICE;
    const EmServiceRequest request{sizeof(request),EM_STRUCT_VERSION,presentation::view(name),
        EC_FENGHUA_MAJOR,EC_FENGHUA_MINOR,0,0};
    EmServiceReference ref{sizeof(ref),EM_STRUCT_VERSION};
    if(host.queryService(request,ref)!=EM_OK||!ref.table||ref.struct_size!=sizeof(ref)||
       ref.struct_version!=EM_STRUCT_VERSION||ref.reserved||!ref.generation||
       ref.api_major!=EC_FENGHUA_MAJOR||ref.table_size<sizeof(EcFenghuaApi))return nullptr;
    const auto* api=static_cast<const EcFenghuaApi*>(ref.table);
    return api->struct_size>=sizeof(*api)&&api->struct_size<=ref.table_size&&api->struct_version==EC_FENGHUA_VERSION&&
        api->api_major==ref.api_major&&api->api_minor==ref.api_minor&&api->apply?api:nullptr;
}
inline EcStatus apply(eternal::host::Host& host,const EcNativeIngressApi& ingress,const EcNativePlayerIdentity& identity,
    EcPlayerId self,std::uint64_t generation,EcId128 world,std::uint32_t action,std::uint32_t style,std::uint32_t tier,
    EcFenghuaOriginal& out) noexcept {
    try {
        if(!host.onBoundThread()||!host.isDispatching()||!nonzero(ingress.bridge_nonce)||!ingress.instance_epoch||
           !nonzero(self)||!nonzero(world)||!generation)return EC_DENIED;
        const auto* api=provider(host);
        if(!api)return EC_UNSUPPORTED;
        EcFenghuaRequest req{sizeof(req),EC_FENGHUA_VERSION,action,style,tier,0,identity,self,world,generation};
        EcFenghuaOriginal proof{sizeof(proof),EC_FENGHUA_VERSION};
        const auto status=api->apply(ingress.bridge_nonce,&req,&proof);
        if(status!=EC_OK)return status;
        if(proof.struct_size!=sizeof(proof)||proof.struct_version!=EC_FENGHUA_VERSION||proof.reserved||
           !same(proof.player_id,self)||!same(proof.world_instance,world))return EC_STORAGE_FAILURE;
        if(proof.flags==EC_FENGHUA_INACTIVE) {
            if((action!=EC_FENGHUA_ACTIVE&&action!=EC_FENGHUA_OFF)||proof.style||proof.tier||proof.coin_minor||
               proof.committed_at_unix_ms||nonzero(proof.order_id)||nonzero(proof.receipt_id))return EC_STORAGE_FAILURE;
        } else {
            const auto when=std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::system_clock::now().time_since_epoch()).count();
            if(action==EC_FENGHUA_OFF||!catalog::style(proof.style)||!catalog::fee(proof.tier)||
               (action!=EC_FENGHUA_ACTIVE&&(proof.style!=style||proof.tier!=tier))||
               (proof.flags!=EC_FENGHUA_ORIGINAL&&(action!=EC_FENGHUA_BUY||proof.flags!=EC_FENGHUA_POSTED))||
               proof.coin_minor!=catalog::fee(proof.tier)||!nonzero(proof.order_id)||!nonzero(proof.receipt_id)||
               proof.committed_at_unix_ms<259200000||proof.committed_at_unix_ms>when)return EC_STORAGE_FAILURE;
        }
        out=proof;
        return EC_OK;
    }catch(...){return EC_INTERNAL_ERROR;}
}
class Cadence final {
    std::array<Clock::time_point,21> ticks_{};
    std::size_t cursor_{},used_{};
    Clock::time_point nextWork_{};
public:
    void reset() noexcept {cursor_=used_=0;nextWork_={};}
    bool observe(Clock::time_point when) noexcept {
        if(used_) {
            const auto last=ticks_[(cursor_+ticks_.size()-1)%ticks_.size()];
            if(when<=last||when-last>std::chrono::milliseconds(125))used_=0;
        }
        ticks_[cursor_]=when;
        cursor_=(cursor_+1)%ticks_.size();
        used_=std::min(used_+1,ticks_.size());
        if(used_!=ticks_.size()||when<nextWork_)return false;
        // 20 genuine LevelTick intervals / 1.25 live seconds = 16 TPS.
        // Unknown/stale ticks, clock discontinuities and <16 TPS render nothing.
        const auto elapsed=when-ticks_[cursor_];
        if(elapsed<=Clock::duration::zero()||elapsed>std::chrono::milliseconds(1250))return false;
        nextWork_=when+std::chrono::milliseconds(600);
        return true;
    }
};
inline bool finite(const Vec3& p) noexcept {
    return std::isfinite(p.x)&&std::isfinite(p.y)&&std::isfinite(p.z)&&std::abs(p.x)<29999990.0f&&
        std::abs(p.z)<29999990.0f&&std::abs(p.y)<2047.0f;
}
inline float distance2(const Vec3& a,const Vec3& b) noexcept {
    const auto x=a.x-b.x,y=a.y-b.y,z=a.z-b.z;
    return x*x+y*y+z*z;
}
// Already verified same-session Core original / mounted resource pack. This
// keeps every spawn client-only and introduces no actors or gameplay hooks.
inline void emit(Player& player,const EcFenghuaOriginal& current,const Vec3& position,bool moving) {
    const auto* style=catalog::style(current.style);
    if(!style||!catalog::fee(current.tier)||(!moving&&current.tier<3)||
       static_cast<int>(player.getDimensionId())!=0||!finite(position))return;
    const auto& blocks=player.getDimensionBlockSourceConst();
    const auto look=player.getViewVector();
    if(!finite(look))return;
    const auto count=moving?std::min<unsigned>(current.tier,5):1;
    for(unsigned i=0;i<count;++i){
        const auto lateral=(static_cast<float>(i)-static_cast<float>(count-1)*0.5f)*0.16f;
        const Vec3 p{position.x-look.x*0.45f+look.z*lateral,position.y+0.32f+0.06f*i,
                     position.z-look.z*0.45f-look.x*lateral};
        if(!finite(p))continue;
        const BlockPos at{static_cast<int>(std::floor(p.x)),static_cast<int>(std::floor(p.y)),
                          static_cast<int>(std::floor(p.z))};
        if(at.y<blocks.getMinHeight()||at.y>=blocks.getMaxHeight()||!blocks.areChunksFullyLoaded(at,at)||
           !blocks.getChunkAt(at)||!blocks.getBlock(at).isAir()||!blocks.getLiquidBlock(at).isAir())continue;
        const auto brightness=blocks.getBrightness(at);
        if(!std::isfinite(brightness)||brightness<0.65f||brightness>1.0f)continue;
        SpawnParticleEffectPacket packet(p,std::string(style->effect),std::uint8_t{0},std::optional<MolangVariableMap>{});
        player.sendNetworkPacket(packet);
    }
}
} // namespace eternal::adapter::fenghua
