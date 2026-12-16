#pragma once

#include "PresentationOverlay.hpp"
#include "EternalSDK/Core/native_ingress_abi.h"
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <optional>
#include <string>
#include <string_view>

namespace eternal::adapter::self_ledger_hud {
enum class Asset { Money, Reputation };
using Value=std::optional<std::int64_t>;

inline bool matchesPlayer(std::string_view wire,EcPlayerId self) noexcept {
    if ((!self.high && !self.low) || wire.size()!=39 || !wire.starts_with("player_")) return false;
    wire.remove_prefix(7);
    EcPlayerId decoded{};
    const auto* begin=wire.data();
    const auto a=std::from_chars(begin,begin+16,decoded.high,16);
    const auto b=std::from_chars(begin+16,begin+32,decoded.low,16);
    return a.ec==std::errc{} && a.ptr==begin+16 && b.ec==std::errc{} && b.ptr==begin+32 &&
        decoded.high==self.high && decoded.low==self.low;
}

// Both calls reuse Core's authorized self balance command, not a data file,
// development-only path, diagnostic permission override, or user-supplied
// target. Never transfer, retry, or expose the raw server reply to the client.
inline Value read(const EcNativeIngressApi& core,const EcNativePlayerIdentity& identity,
                  EcPlayerId self,EcRequestId requestId,Asset asset) noexcept {
    try {
        const std::string_view verb=asset==Asset::Money?"balance self money":"balance self reputation";
        const std::string_view kind=asset==Asset::Money?"money":"reputation";
        EcNativeCommandRequest request{sizeof(request),EC_NATIVE_INGRESS_STRUCT_VERSION};
        request.origin=EC_NATIVE_ORIGIN_PLAYER;
        request.request_id=requestId;
        request.player=identity;
        request.command_text={verb.data(),static_cast<uint32_t>(verb.size()),0};
        std::array<char,512> storage{};
        EcUtf8Buffer text{storage.data(),static_cast<uint32_t>(storage.size()),0};
        EcNativeReply reply{sizeof(reply),EC_NATIVE_INGRESS_STRUCT_VERSION};
        if (core.native_command(core.bridge_nonce,&request,&reply,&text)!=EC_OK ||
            reply.struct_size!=sizeof(reply) || reply.struct_version!=EC_NATIVE_INGRESS_STRUCT_VERSION ||
            reply.result!=EC_OK || reply.flags || reply.pending_action.low || reply.pending_action.high ||
            reply.reserved || text.data!=storage.data() || text.capacity!=storage.size() ||
            text.required<2 || text.required>storage.size() || storage[text.required-1]!=0 ||
            std::memchr(storage.data(),0,text.required-1)) return {};
        const auto body=presentation::Json::parse(storage.data(),storage.data()+text.required-1,nullptr,false);
        if (!body.is_object() || body.size()!=4 || !body.at("asset").is_string() ||
            body.at("asset").get_ref<const std::string&>()!=kind || !body.at("playerId").is_string() ||
            !matchesPlayer(body.at("playerId").get_ref<const std::string&>(),self)) return {};
        const auto& revision=body.at("revision");
        if (!revision.is_number_integer() || (!revision.is_number_unsigned() && revision.get<int64_t>()<0))
            return {};
        const auto& amount=body.at("minorUnits");
        if (!amount.is_number_integer() || (amount.is_number_unsigned() &&
            amount.get<uint64_t>()>static_cast<uint64_t>(std::numeric_limits<int64_t>::max()))) return {};
        const auto value=amount.get<int64_t>();
        return value>=0 ? Value{value} : std::nullopt;
    } catch (...) {return {};}
}

inline std::string render(const EpPresentationApi& api,const EpFrame& time,std::string_view playerName,
                          Value balance,Value reputation) {
    const uint32_t fields=(balance ? EP_FIELD_BALANCE : 0u)|(reputation ? EP_FIELD_REPUTATION : 0u);
    if (!fields) return {};
    const EpPlayerView snapshot{sizeof(snapshot),EM_STRUCT_VERSION,time,presentation::view(playerName),{},
        balance.value_or(0),0,reputation.value_or(0),0,EP_ACTIONBAR,fields,fields,EP_PLAYER_HUD_ENABLED,0};
    presentation::Json model;
    if (presentation::readObject([&](EpJsonBuffer* out){return api.player(&snapshot,out);},model)!=EM_OK ||
        model.value("surface",0u)!=EP_ACTIONBAR) return {};
    const auto& lines=model.at("lines");
    if (!lines.is_array() || lines.size()!=static_cast<std::size_t>(bool(balance)+bool(reputation))) return {};
    std::string result="随身账本 · ";
    bool first=true;
    for (const auto& item:lines) {
        if (!item.is_string()) return {};
        auto line=presentation::label(presentation::Json{{"text",item}},"text",100);
        if (line.empty()) return {};
        if (!first) result+="  ｜  ";
        first=false;
        result+=line;
    }
    return result;
}
} // namespace eternal::adapter::self_ledger_hud
