#pragma once

#include "EternalSDK/World/native_land_expansion_abi.h"
#include <cstdint>
#include <functional>
#include <optional>

namespace eternal::adapter::world_expansion {
// Staged contract for a Host-owned, private bridge. No wiring, service
// publication, command or constructor can manufacture these backend reads.
// Each write callback must itself re-match the immutable original and CAS
// its expected state; this runner only supplies workflow and recovery order.
enum class WorldPhase { Reserved, Armed, Applied, Cancelled, Settled };
enum class WalletPhase { Held, Begun, Captured, Released, Void };
enum class Outcome { Pending, Reserved, Settled, Cancelled };
template<class T> struct Read {
    bool authoritative{}; // true+empty means a verified same-owner exact NOT_FOUND
    std::optional<T> row;
};
struct OwnerKey {
    EcPlayerId owner{};
    EcId128 save{};
    EcRequestId order{};
};
struct Terms {
    OwnerKey original;
    EwLandExpansionCandidate geometry{};
    EcRequestId baseRevision{};
};
struct WorldRecord {
    Terms terms;
    WorldPhase phase{};
    EcRequestId hold{},attempt{},cancelProof{},captureProof{};
    // The World store must freshly verify actual parcel AND cell index for
    // Applied; only then may its exact applied revision be returned here.
    EcRequestId actualWorldRevision{};
};
struct WalletRecord {
    Terms terms;
    WalletPhase phase{};
    EcRequestId hold{},attempt{},worldReceipt{},finalProof{};
};
struct Approved {
    // Captured only on an explicit, still-valid authenticated confirmation of
    // this exact displayed shape, save, pre-change revision and step.
    Terms terms;
    EwLandExpansionQuery livePosition{};
};
struct LiveProof {
    bool exactConsent{};
    bool geometryAndPolicy{};
};
struct Bridge {
    // A real implementation must check exact authenticated live owner +
    // current marked isolated save + trusted thread/registry on EVERY call.
    std::function<bool(const OwnerKey&)> currentOwnerScope;
    std::function<Read<WorldRecord>(const OwnerKey&)> readWorld;
    std::function<Read<WalletRecord>(const OwnerKey&)> readWallet;
    // Must refresh verified native feet, all loaded chunks, current public/
    // reserved regions and actual World ownership just before reserve/apply.
    // It must not cache a former check to turn a failed/absent check positive.
    std::function<LiveProof(const Terms&)> recheck;
    std::function<bool(const Approved&)> reserveWorld;
    std::function<bool(const WorldRecord&)> holdWallet;
    std::function<bool(const WorldRecord&,const WalletRecord&)> beginWallet;
    std::function<bool(const WorldRecord&,const WalletRecord&)> armWorld;
    std::function<bool(const WorldRecord&,const WalletRecord&)> applyWorld;
    std::function<bool(const WorldRecord&,const WalletRecord&)> captureWallet;
    std::function<bool(const WorldRecord&,const std::optional<WalletRecord>&)> closeWalletBeforeAttempt;
    std::function<bool(const WorldRecord&,const WalletRecord&)> closeWorldBeforeAttempt;
    std::function<bool(const WorldRecord&,const WalletRecord&)> acknowledgeSettlement;
};

inline bool present(EcId128 k) noexcept {return k.low || k.high;}
inline bool equal(EcId128 a,EcId128 b) noexcept {return a.low==b.low&&a.high==b.high;}
inline bool identity(const OwnerKey& a,const OwnerKey& b) noexcept {
    return equal(a.owner,b.owner)&&equal(a.save,b.save)&&equal(a.order,b.order);
}
inline bool wellFormed(const OwnerKey& k) noexcept {return present(k.owner)&&present(k.save)&&present(k.order);}
inline bool sane(const Terms& t) noexcept {
    const auto& c=t.geometry;
    constexpr auto limit=1048573;
    if (!wellFormed(t.original) || !present(t.baseRevision) || !present(c.original_claim) ||
        equal(t.original.order,t.baseRevision) || equal(t.original.order,c.original_claim) ||
        !equal(t.original.owner,c.owner) || !equal(t.original.save,c.world_instance) ||
        c.struct_size!=sizeof(c) || c.struct_version!=EW_LAND_EXPANSION_VERSION || c.reserved ||
        c.dimension!=0 || c.land_id<=0 || c.center_x < -limit || c.center_x>limit || c.center_z < -limit || c.center_z>limit)
        return false;
    const bool step=(c.width==32&&c.next_width==48&&c.reputation_threshold==100&&c.price_minor==80000) ||
                    (c.width==48&&c.next_width==64&&c.reputation_threshold==300&&c.price_minor==200000) ||
                    (c.width==64&&c.next_width==96&&c.reputation_threshold==800&&c.price_minor==500000);
    return step && c.x0==c.center_x-static_cast<int>(c.width)/2 &&
        c.z0==c.center_z-static_cast<int>(c.width)/2 && c.next_x0==c.center_x-static_cast<int>(c.next_width)/2 &&
        c.next_z0==c.center_z-static_cast<int>(c.next_width)/2;
}
inline bool same(const Terms& a,const Terms& b) noexcept {
    const auto& x=a.geometry;const auto& y=b.geometry;
    return sane(a)&&sane(b)&&identity(a.original,b.original)&&equal(a.baseRevision,b.baseRevision)&&
        equal(x.original_claim,y.original_claim)&&x.land_id==y.land_id&&x.width==y.width&&
        x.next_width==y.next_width&&x.center_x==y.center_x&&x.center_z==y.center_z;
}
inline bool valid(const WorldRecord& r,const OwnerKey& k) noexcept {
    if (!sane(r.terms)||!identity(r.terms.original,k)) return false;
    const bool armed=present(r.hold)&&present(r.attempt)&&!equal(r.hold,r.attempt)&&
        !equal(r.hold,k.order)&&!equal(r.attempt,k.order);
    const bool unmoved=!present(r.actualWorldRevision);
    switch (r.phase) {
    case WorldPhase::Reserved:return !present(r.hold)&&!present(r.attempt)&&!present(r.cancelProof)&&!present(r.captureProof)&&unmoved;
    case WorldPhase::Armed:return armed&&!present(r.cancelProof)&&!present(r.captureProof)&&unmoved;
    case WorldPhase::Applied:return armed&&!present(r.cancelProof)&&!present(r.captureProof)&&equal(r.actualWorldRevision,k.order);
    case WorldPhase::Cancelled:return !present(r.hold)&&!present(r.attempt)&&
        present(r.cancelProof)&&!equal(r.cancelProof,k.order)&&!present(r.captureProof)&&unmoved;
    case WorldPhase::Settled:return armed&&!present(r.cancelProof)&&present(r.captureProof)&&!equal(r.captureProof,k.order)&&
        (unmoved||equal(r.actualWorldRevision,k.order)); // retained history is not live proof.
    }
    return false;
}
inline bool valid(const WalletRecord& r,const OwnerKey& k) noexcept {
    if (!sane(r.terms)||!identity(r.terms.original,k)) return false;
    const bool held=present(r.hold)&&!equal(r.hold,k.order);
    const bool attempt=present(r.attempt)&&!equal(r.attempt,k.order)&&!equal(r.hold,r.attempt);
    const bool terminal=present(r.finalProof)&&!equal(r.finalProof,k.order)&&!equal(r.finalProof,r.attempt)&&!equal(r.finalProof,r.hold);
    switch (r.phase) {
    case WalletPhase::Held:return held&&!present(r.attempt)&&!present(r.worldReceipt)&&!present(r.finalProof);
    case WalletPhase::Begun:return held&&attempt&&!present(r.worldReceipt)&&!present(r.finalProof);
    case WalletPhase::Captured:return held&&attempt&&equal(r.worldReceipt,k.order)&&terminal;
    case WalletPhase::Released:return held&&!present(r.attempt)&&!present(r.worldReceipt)&&terminal;
    case WalletPhase::Void:return !present(r.hold)&&!present(r.attempt)&&!present(r.worldReceipt)&&terminal;
    }
    return false;
}

class Recovery final {
    const Bridge& api_;
    bool scoped(const OwnerKey& k) const {return wellFormed(k)&&api_.currentOwnerScope&&api_.currentOwnerScope(k);}
    template<class T> static bool stable(const Read<T>& r,const OwnerKey& k) noexcept {
        return r.authoritative&&(!r.row||valid(*r.row,k));
    }
    bool consent(const Terms& original) const {
        if (!scoped(original.original)||!api_.recheck)return false;
        const auto fresh=api_.recheck(original);
        return fresh.exactConsent&&fresh.geometryAndPolicy;
    }
    static bool paired(const WorldRecord& world,const WalletRecord& wallet) noexcept {
        return same(world.terms,wallet.terms)&&equal(world.hold,wallet.hold)&&equal(world.attempt,wallet.attempt);
    }
    static bool closed(const WalletRecord& wallet) noexcept {
        return wallet.phase==WalletPhase::Released||wallet.phase==WalletPhase::Void;
    }
    Outcome run(const OwnerKey& k,const Terms* displayed) const {
        if (!api_.readWorld||!api_.readWallet)return Outcome::Pending;
        // One explicit recovery may traverse successive known stages. There
        // are no background retries. A single ambiguous write stops this call.
        enum class Expected { Any, WalletHeld, WalletBegun, WorldArmed, WorldApplied, WalletCaptured, WorldSettled };
        auto expect=Expected::Any;
        for (unsigned transitions=0;transitions<8;++transitions) {
            if (!scoped(k))return Outcome::Pending;
            const auto world=api_.readWorld(k);
            if (!stable(world,k)||!world.row)return Outcome::Pending;
            const auto& w=*world.row;
            if (displayed&&!same(*displayed,w.terms))return Outcome::Pending;
            if (!scoped(k))return Outcome::Pending;
            const auto wallet=api_.readWallet(k);
            if (!stable(wallet,k))return Outcome::Pending;
            if (!scoped(k))return Outcome::Pending;
            // A positive write response is not itself progress. If the next
            // authority read does not show the exact expected next state,
            // stop rather than retry a seemingly lost write in this call.
            switch (expect) {
            case Expected::Any:break;
            case Expected::WalletHeld:
                if (!wallet.row||wallet.row->phase!=WalletPhase::Held||w.phase!=WorldPhase::Reserved)return Outcome::Pending;
                break;
            case Expected::WalletBegun:
                if (!wallet.row||wallet.row->phase!=WalletPhase::Begun||w.phase!=WorldPhase::Reserved)return Outcome::Pending;
                break;
            case Expected::WorldArmed:
                if (!wallet.row||wallet.row->phase!=WalletPhase::Begun||w.phase!=WorldPhase::Armed)return Outcome::Pending;
                break;
            case Expected::WorldApplied:
                if (!wallet.row||wallet.row->phase!=WalletPhase::Begun||w.phase!=WorldPhase::Applied)return Outcome::Pending;
                break;
            case Expected::WalletCaptured:
                if (!wallet.row||wallet.row->phase!=WalletPhase::Captured||w.phase!=WorldPhase::Applied)return Outcome::Pending;
                break;
            case Expected::WorldSettled:
                if (!wallet.row||wallet.row->phase!=WalletPhase::Captured||w.phase!=WorldPhase::Settled)return Outcome::Pending;
                break;
            }
            if (!wallet.row) {
                if (w.phase!=WorldPhase::Reserved||!api_.holdWallet||!consent(w.terms)||!api_.holdWallet(w))
                    return Outcome::Pending;
                expect=Expected::WalletHeld;
                continue; // Independently reread both after the side effect.
            }
            const auto& c=*wallet.row;
            if (!same(w.terms,c.terms))return Outcome::Pending;
            switch (w.phase) {
            case WorldPhase::Cancelled:
                return closed(c)&&equal(w.cancelProof,c.finalProof)?Outcome::Cancelled:Outcome::Pending;
            case WorldPhase::Settled:
                return c.phase==WalletPhase::Captured&&paired(w,c)&&equal(w.captureProof,c.finalProof)
                    ?Outcome::Settled:Outcome::Pending;
            case WorldPhase::Reserved:
                if (c.phase==WalletPhase::Held) {
                    if (!api_.beginWallet||!consent(w.terms)||!api_.beginWallet(w,c))return Outcome::Pending;
                    expect=Expected::WalletBegun;
                } else if (c.phase==WalletPhase::Begun) {
                    if (!api_.armWorld||!consent(w.terms)||!api_.armWorld(w,c))return Outcome::Pending;
                    expect=Expected::WorldArmed;
                } else return Outcome::Pending;
                break;
            case WorldPhase::Armed:
                if (c.phase!=WalletPhase::Begun||!paired(w,c)||!api_.applyWorld||
                    !consent(w.terms)||!api_.applyWorld(w,c))return Outcome::Pending;
                expect=Expected::WorldApplied;
                break;
            case WorldPhase::Applied:
                if (!paired(w,c)||!equal(w.actualWorldRevision,k.order))return Outcome::Pending;
                // The effect already happened. Do not turn a later chunk or
                // permission change into release of proven committed land.
                if (c.phase==WalletPhase::Begun) {
                    if (!api_.captureWallet||!api_.captureWallet(w,c))return Outcome::Pending;
                    expect=Expected::WalletCaptured;
                } else if (c.phase==WalletPhase::Captured) {
                    if (!api_.acknowledgeSettlement||!api_.acknowledgeSettlement(w,c))return Outcome::Pending;
                    expect=Expected::WorldSettled;
                } else return Outcome::Pending;
                break;
            }
        }
        return Outcome::Pending;
    }
public:
    explicit Recovery(const Bridge& api):api_(api) {}
    Recovery(Bridge&&)=delete;
    // Only an explicit freshly confirmed, exact action may create a World
    // reservation. A transport failure never authorizes a second call.
    Outcome reserve(const Approved& confirmation) const noexcept {
        try {
            const auto& t=confirmation.terms;
            const auto& live=confirmation.livePosition;
            if (!sane(t)||live.struct_size!=sizeof(live)||live.struct_version!=EW_LAND_EXPANSION_VERSION||
                !equal(live.actor,t.original.owner)||!equal(live.at.world_instance,t.original.save)||
                live.at.dimension!=0||live.at.x<t.geometry.x0||live.at.z<t.geometry.z0||
                live.at.x>=t.geometry.x0+static_cast<int>(t.geometry.width)||
                live.at.z>=t.geometry.z0+static_cast<int>(t.geometry.width)||
                !api_.readWorld||!api_.reserveWorld||!scoped(t.original)||!consent(t))return Outcome::Pending;
            const auto before=api_.readWorld(t.original);
            if (!stable(before,t.original))return Outcome::Pending;
            if (before.row)return before.row->phase==WorldPhase::Reserved&&same(before.row->terms,t)
                ?Outcome::Reserved:Outcome::Pending;
            if (!scoped(t.original)||!api_.reserveWorld(confirmation))return Outcome::Pending;
            if (!scoped(t.original))return Outcome::Pending;
            const auto after=api_.readWorld(t.original);
            return stable(after,t.original)&&after.row&&after.row->phase==WorldPhase::Reserved&&same(after.row->terms,t)
                ?Outcome::Reserved:Outcome::Pending;
        } catch(...) {return Outcome::Pending;}
    }
    Outcome settleConfirmed(const Approved& confirmation) const noexcept {
        try {
            if (!sane(confirmation.terms))return Outcome::Pending;
            return run(confirmation.terms.original,&confirmation.terms);
        } catch(...) {return Outcome::Pending;}
    }
    // Call only for the explicitly requested original. No unknown-resend or
    // auto retry. Pre-apply stages still require real native proof+consent.
    Outcome recoverExplicitly(const OwnerKey& k) const noexcept {
        try {return run(k,nullptr);}catch(...){return Outcome::Pending;}
    }
    Outcome cancelExplicitly(const OwnerKey& k) const noexcept {
        try {
            if (!scoped(k)||!api_.readWorld||!api_.readWallet)return Outcome::Pending;
            const auto world=api_.readWorld(k);
            if (!stable(world,k)||!world.row)return Outcome::Pending;
            const auto& w=*world.row;
            if (w.phase!=WorldPhase::Reserved&&w.phase!=WorldPhase::Cancelled)return Outcome::Pending;
            if (!scoped(k))return Outcome::Pending;
            const auto before=api_.readWallet(k);
            if (!stable(before,k)||(before.row&&!same(w.terms,before.row->terms)))return Outcome::Pending;
            if (w.phase==WorldPhase::Cancelled)
                return before.row&&closed(*before.row)&&equal(w.cancelProof,before.row->finalProof)
                    ?Outcome::Cancelled:Outcome::Pending;
            if (before.row&&!closed(*before.row)&&before.row->phase!=WalletPhase::Held)return Outcome::Pending;
            if (!scoped(k))return Outcome::Pending;
            if (!before.row||!closed(*before.row)) {
                // A verified NOT_FOUND still needs a durable no-debit tombstone.
                if (!api_.closeWalletBeforeAttempt||!api_.closeWalletBeforeAttempt(w,before.row))return Outcome::Pending;
            }
            if (!scoped(k))return Outcome::Pending;
            const auto proof=api_.readWallet(k);
            if (!stable(proof,k)||!proof.row||!closed(*proof.row)||!same(proof.row->terms,w.terms))
                return Outcome::Pending;
            if (!scoped(k))return Outcome::Pending;
            const auto still=api_.readWorld(k);
            if (!stable(still,k)||!still.row||still.row->phase!=WorldPhase::Reserved||!same(still.row->terms,w.terms)||
                !api_.closeWorldBeforeAttempt||!scoped(k)||!api_.closeWorldBeforeAttempt(*still.row,*proof.row))
                return Outcome::Pending;
            if (!scoped(k))return Outcome::Pending;
            const auto after=api_.readWorld(k);
            return stable(after,k)&&after.row&&after.row->phase==WorldPhase::Cancelled&&
                same(after.row->terms,w.terms)&&equal(after.row->cancelProof,proof.row->finalProof)
                ?Outcome::Cancelled:Outcome::Pending;
        }catch(...){return Outcome::Pending;}
    }
};
} // namespace eternal::adapter::world_expansion
