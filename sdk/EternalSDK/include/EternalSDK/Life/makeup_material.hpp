#pragma once
#include "EternalSDK/Life/native_makeup_material_abi.h"
#include "EternalSDK/Life/makeup_draw_v1.hpp"
#include "EternalSDK/Life/checkin_material.hpp"
#include <algorithm>
#include <iterator>
#include <string>

namespace eternal::sdk {
inline constexpr std::string_view makeupMaterialPrefix="makeup-material-v1:";
inline bool makeupIdEqual(EcId128 a,EcId128 b) {return a.low==b.low&&a.high==b.high;}
inline bool makeupId(EcId128 a) {return a.low||a.high;}
inline std::string makeupHexId(EcId128 a) {
    constexpr char alphabet[]="0123456789abcdef";
    std::string id(32,'0');
    for(unsigned i=0;i<16;++i) {
        id[i]=alphabet[(a.high>>((15-i)*4))&15];
        id[i+16]=alphabet[(a.low>>((15-i)*4))&15];
    }
    return id;
}
inline bool makeupValidTime(std::int64_t t) {return t>=259200000&&t<=253402271999999LL;}
inline std::int64_t makeupCycle(std::int64_t t) {return makeupValidTime(t)?(t+14400000)/86400000:-1;}
struct MakeupMaterialOriginal {
    std::string player,world,reservation,feeOrder,feeReceipt;
    std::int64_t missed{},charged{},feeAt{},frozenAt{},baseCoin{},xp{},reputation{},extraCoin{};
    std::uint32_t code{},count{};
};
inline std::string makeupMaterialSealInput(const MakeupMaterialOriginal& o) {
    std::string out="historical-makeup-material-original-v1";
    const auto add=[&](std::string_view f) {
        out+=':';out+=std::to_string(f.size());out+=':';out+=f;
    };
    add(o.player);add(o.world);add(o.reservation);add(o.feeOrder);add(o.feeReceipt);
    add(std::to_string(o.missed));add(std::to_string(o.charged));add(std::to_string(o.feeAt));
    add(std::to_string(o.frozenAt));add(std::to_string(o.baseCoin));add(std::to_string(o.xp));
    add(std::to_string(o.reputation));add(std::to_string(o.extraCoin));add(std::to_string(o.code));
    add(std::to_string(o.count));
    return out;
}
inline std::optional<MakeupMaterialOriginal> makeupMaterialOriginal(const EcMakeupMaterialRoute& r) {
    const auto& f=r.original_fee;const auto& d=r.original_draw;
    if(r.struct_size!=sizeof(r)||r.struct_version!=EC_MAKEUP_MATERIAL_VERSION||r.reserved||
       r.original_id<0||r.expected_attempt<0||r.expected_attempt>1||r.admitted_at_ms<0||
       f.struct_size!=sizeof(f)||f.struct_version!=EC_MAKEUP_FEE_VERSION||f.flags!=EC_MAKEUP_FEE_ORIGINAL||
       f.reserved||f.fee_minor!=EC_MAKEUP_FEE_MINOR_UNITS||f.coin_after<0||
       !makeupId(f.player_id)||!makeupId(f.world_instance)||!makeupId(f.reservation_id)||
       !makeupId(f.order_id)||!makeupId(f.receipt_id)||makeupIdEqual(f.order_id,f.receipt_id)||
       f.missed_day<0||f.charged_day<=f.missed_day||f.charged_day-f.missed_day>7||
       !makeupValidTime(f.committed_at_unix_ms)||makeupCycle(f.committed_at_unix_ms)!=f.charged_day||
       d.struct_size!=sizeof(d)||d.struct_version!=EL_MAKEUP_DRAW_VERSION||d.flags||d.reserved||d.plan_version!=1||
       !makeupIdEqual(f.player_id,d.player_id)||!makeupIdEqual(f.world_instance,d.world_instance)||
       !makeupIdEqual(f.reservation_id,d.reservation_id)||!makeupIdEqual(f.order_id,d.fee_order_id)||
       !makeupIdEqual(f.receipt_id,d.fee_receipt_id)||d.charged_day!=f.charged_day||d.missed_day!=f.missed_day||
       d.fee_committed_at_unix_ms!=f.committed_at_unix_ms||d.frozen_at_unix_ms<f.committed_at_unix_ms||
       !makeupValidTime(d.frozen_at_unix_ms))return {};
    const auto end=std::end(d.item_key),nul=std::find(std::begin(d.item_key),end,'\0');
    if(nul==end||!std::all_of(nul,end,[](char c){return c=='\0';}))return {};
    const std::string_view item(d.item_key,static_cast<std::size_t>(nul-std::begin(d.item_key)));
    const auto receipt=makeupHexId(f.receipt_id);
    // Independently reproduce v1 from the original Core-generated entropy. No
    // injected item, reseed, reroll, level alias or ordinary-day schema fallback.
    const auto exact=decodeOriginalMakeupV1(receipt);
    if(!exact||exact->item!=item||exact->itemCount!=d.item_count||exact->extraCoinMinor!=d.extra_coin_minor||
       exact->baseCoinMinor!=d.base_coin_minor||exact->xp!=d.xp||exact->reputation!=d.reputation)return {};
    std::uint32_t code=0;
    for(std::uint32_t c=1;c<=checkinMaterials.size();++c) {
        const auto* spec=checkinMaterial(c,d.item_count);
        if(spec&&spec->item==item){code=c;break;}
    }
    if(item.empty()?bool(code||d.item_count||r.original_id||r.expected_attempt||
                         makeupId(r.admission_id)||r.admitted_at_ms):!code)return {};
    return MakeupMaterialOriginal{makeupHexId(f.player_id),makeupHexId(f.world_instance),
        makeupHexId(f.reservation_id),makeupHexId(f.order_id),receipt,f.missed_day,f.charged_day,
        f.committed_at_unix_ms,d.frozen_at_unix_ms,d.base_coin_minor,d.xp,d.reputation,d.extra_coin_minor,
        code,d.item_count};
}
inline std::string makeupMaterialInstruction(std::uint32_t code,std::uint32_t quantity) {
    return checkinMaterial(code,quantity)?std::string(makeupMaterialPrefix)+std::to_string(code)+
        ":"+std::to_string(quantity):std::string{};
}
inline std::optional<CheckinNativeStack> makeupNativeStack(std::string_view item,std::string_view instruction) {
    if(!instruction.starts_with(makeupMaterialPrefix)||instruction.size()>makeupMaterialPrefix.size()+5)return {};
    const auto fields=instruction.substr(makeupMaterialPrefix.size());
    const auto split=fields.find(':');if(split==fields.npos)return {};
    const auto parse=[](std::string_view value,std::uint32_t& out) {
        if(value.empty()||value[0]<'1'||value[0]>'9')return false;
        const auto p=std::from_chars(value.data(),value.data()+value.size(),out);
        return p.ec==std::errc{}&&p.ptr==value.data()+value.size();
    };
    std::uint32_t code{},count{};
    if(!parse(fields.substr(0,split),code)||!parse(fields.substr(split+1),count))return {};
    const auto* spec=checkinMaterial(code,count);
    if(!spec||spec->stackItem()!=item)return {};
    return CheckinNativeStack{code,count,spec->aux};
}
}
