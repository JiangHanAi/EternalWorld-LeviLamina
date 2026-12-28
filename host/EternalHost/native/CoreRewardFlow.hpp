#pragma once
#include "EternalSDK/Core/phase2_abi.h"
#include <array>
#include <cstdint>
#include <string>
#include <string_view>

namespace eternal::adapter::core_reward {
enum class Leg { NotAttempted, Proven, Pending, Blocked, Unsupported, Unknown, ReviewedMissing };
inline constexpr Leg classify(EcStatus code) noexcept {
    switch(code) {
    case EC_OK:return Leg::Proven;
    case EC_PENDING:return Leg::Pending;
    case EC_NOT_READY:return Leg::Blocked;
    case EC_UNSUPPORTED:return Leg::Unsupported;
    default:return Leg::Unknown;
    }
}
inline constexpr std::string_view label(Leg leg) noexcept {
    switch(leg) {
    case Leg::Proven:return "原单已核验";
    case Leg::Pending:return "原写入待存档核验";
    case Leg::Blocked:return "未就绪，保留原单";
    case Leg::Unsupported:return "无此分项或缺少已批准映射";
    case Leg::Unknown:return "未确认，停止本项";
    case Leg::ReviewedMissing:return "已核验未送达，须明确原尝试号";
    default:return "本次尚未处理";
    }
}
struct Starter { Leg handbook{},wallet{}; std::array<Leg,4> items{}; bool complete{}; };
// Callers provide existing, original-bound services; this is not a payout authority.
// No bypass of Commerce's single unsettled write lock; attempt number 0 means only
// an unused order. A verified no-delivery retry remains the explicit audit route.
template<class Alive,class Book,class Coin,class Batch>
Starter starter(Alive alive,Book book,Coin coin,Batch batch) {
    Starter result{};
    if(!alive())return result;
    result.handbook=classify(book());
    if(result.handbook!=Leg::Proven||!alive())return result;
    result.wallet=classify(coin());
    if(result.wallet!=Leg::Proven)return result;
    if(!alive())return result;
    result.items=batch();
    result.complete=true;
    for(auto item:result.items)if(item!=Leg::Proven)result.complete=false;
    return result;
}
struct Checkin { Leg wallet{},xp{},material{}; EcStatus closure{EC_PENDING}; bool complete{}; };
// Try closure first, so a confirmed historical order never stages a new grant.
// Receipt/day are authenticated and rechecked by the caller before this function.
// A historical view may ONLY close already-proven legs; no late payout is invented.
template<class Alive,class Finalize,class Wallet,class Xp,class Material>
Checkin checkin(bool today,Alive alive,Finalize finalize,Wallet wallet,Xp xp,Material material) {
    Checkin r{};
    if(!alive())return r;
    r.closure=finalize();
    if(r.closure==EC_OK){r.complete=true;return r;}
    if(!today || !alive() ||
       (r.closure!=EC_PENDING&&r.closure!=EC_NOT_FOUND))return r;
    r.wallet=classify(wallet());
    if(r.wallet!=Leg::Proven||!alive())return r;
    r.xp=classify(xp());
    // XP and material are different original legs; never reissue an ambiguous native
    // attempt. Each service is the sole source of its durable admission proof.
    if((r.xp==Leg::Pending||r.xp==Leg::Proven) && alive())
        r.material=classify(material());
    if(alive()) {
        r.closure=finalize();
        r.complete=r.closure==EC_OK;
    }
    return r;
}
struct Commission { Leg wallet{},xp{}; EcStatus closure{EC_PENDING}; bool complete{}; };
// prepare must return a verified existing wallet (or authoritative itemless wallet)
// and the exact bound receipt. Recovery is restricted to that receipt. Never
// automatically repeat a failed payout with a different id.
template<class Alive,class Finalize,class Xp>
Commission commission(EcStatus posted,Alive alive,Finalize finalize,Xp xp) {
    Commission r{};r.wallet=classify(posted);
    if(r.wallet!=Leg::Proven||!alive())return r;
    r.closure=finalize();
    if(r.closure==EC_OK){r.complete=true;return r;}
    if(r.closure!=EC_PENDING||!alive())return r;
    r.xp=classify(xp());
    if(alive()){r.closure=finalize();r.complete=r.closure==EC_OK;}
    return r;
}
}
