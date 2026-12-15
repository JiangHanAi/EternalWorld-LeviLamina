#pragma once

#include "PresentationTheme.hpp"
#include "mc/network/packet/SetTitlePacket.h"
#include "mc/world/actor/player/Player.h"
#include <chrono>
#include <optional>
#include <string>

namespace eternal::adapter::presentation {
inline EpFrame now(bool sampleAnimatedFrame=false) {
    const auto ms=std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    return {sizeof(EpFrame),EM_STRUCT_VERSION,ms>0?static_cast<uint64_t>(ms):0ull,
        sampleAnimatedFrame?EP_ANIMATIONS:0u,0};
}

// Only direct presentation packets to the already-selected live player.
// No raw packet bytes, command execution, title times or global broadcast.
inline bool sendNotice(Player& player,const EpPresentationApi& api,const EpFrame& frame,
                       uint32_t channel,std::string_view text) {
    if(channel!=EP_NOTICE_ACTIONBAR && channel!=EP_NOTICE_CENTER) return false;
    if(text.empty() || text.size()>320) return false;
    const EpNotice request{sizeof(EpNotice),EM_STRUCT_VERSION,frame,view(text),channel,0};
    Json notice;
    if(readObject([&](EpJsonBuffer* out) {return api.notice(&request,out);},notice)!=EM_OK)
        return false;
    const auto message=styled(label(notice,"text",320),label(notice.at("style"),"color",20));
    if(message.empty()) return false;
    const auto kind=channel==EP_NOTICE_CENTER?SetTitlePacketPayload::TitleType::Title:
                                             SetTitlePacketPayload::TitleType::Actionbar;
    SetTitlePacket packet(kind,message,std::optional<std::string>{});
    player.sendNetworkPacket(packet);
    return true;
}
} // namespace eternal::adapter::presentation
