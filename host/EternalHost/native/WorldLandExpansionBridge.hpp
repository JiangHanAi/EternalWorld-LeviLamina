#pragma once

#include "WorldLandExpansionRecovery.hpp"
#include "EternalSDK/Core/native_land_expansion_fare_abi.h"
#include <utility>

namespace eternal::adapter::world_expansion {
inline EwExpansionTerms wire(const Terms& t) noexcept {
    return {t.geometry,t.original.order,t.baseRevision};
}
inline Terms from(const EwExpansionTerms& t) noexcept {
    return {{t.geometry.owner,t.geometry.world_instance,t.order},t.geometry,t.base_revision};
}
inline EwExpansionWorldProof wire(const WorldRecord& r) noexcept {
    EwExpansionWorldProof out{sizeof(out),EW_EXPANSION_JOURNAL_VERSION,static_cast<uint32_t>(r.phase)+1,0};
    out.original=wire(r.terms);
    out.hold=r.hold;out.attempt=r.attempt;out.cancel_proof=r.cancelProof;out.capture_proof=r.captureProof;
    out.actual_world_revision=r.actualWorldRevision;
    return out;
}
inline bool sameState(const WorldRecord& a,const WorldRecord& b) noexcept {
    return same(a.terms,b.terms)&&a.phase==b.phase&&equal(a.hold,b.hold)&&equal(a.attempt,b.attempt)&&
        equal(a.cancelProof,b.cancelProof)&&equal(a.captureProof,b.captureProof)&&equal(a.actualWorldRevision,b.actualWorldRevision);
}
inline bool sameState(const WalletRecord& a,const WalletRecord& b) noexcept {
    return same(a.terms,b.terms)&&a.phase==b.phase&&equal(a.hold,b.hold)&&equal(a.attempt,b.attempt)&&
        equal(a.worldReceipt,b.worldReceipt)&&equal(a.finalProof,b.finalProof);
}
class NativeExpansionBridge final {
public:
    using Scope=std::function<bool(const OwnerKey&)>;
    using Feet=std::function<std::optional<EwLandExpansionQuery>()>;
    using Geometry=std::function<bool(const EwLandExpansionCandidate&)>;
    using WorldCall=std::function<EcStatus(const EwExpansionWorldRequest&,EwExpansionWorldProof&)>;
    using WalletCall=std::function<EcStatus(EcExpansionFareRequest&,EcExpansionFareProof&)>;
private:
    Scope scope_;
    Feet feet_;
    Geometry geometry_;
    WorldCall world_;
    WalletCall wallet_;
    bool explicitConsent_{};
    static EwExpansionWorldRequest worldRequest(const OwnerKey& k,uint32_t op) noexcept {
        EwExpansionWorldRequest q{sizeof(q),EW_EXPANSION_JOURNAL_VERSION,op,0};
        q.owner=k.owner;q.save=k.save;q.order=k.order;return q;
    }
    static EcExpansionFareRequest walletRequest(const OwnerKey& k,uint32_t op) noexcept {
        EcExpansionFareRequest q{sizeof(q),EC_EXPANSION_FARE_VERSION,op,0};
        q.owner=k.owner;q.save=k.save;q.order=k.order;return q;
    }
    Read<WorldRecord> readWorld(const OwnerKey& k) const {
        if(!scope_(k))return {};
        auto q=worldRequest(k,EW_EXPANSION_READ);
        EwExpansionWorldProof out{sizeof(out),EW_EXPANSION_JOURNAL_VERSION};
        const auto state=world_(q,out);
        if(state==EC_NOT_FOUND)return {true,{}};
        if(state!=EC_OK||out.struct_size!=sizeof(out)||out.struct_version!=EW_EXPANSION_JOURNAL_VERSION||
           out.reserved||out.state<EW_EXPANSION_RESERVED||out.state>EW_EXPANSION_SETTLED)return {};
        WorldRecord record{from(out.original),static_cast<WorldPhase>(out.state-1),
            out.hold,out.attempt,out.cancel_proof,out.capture_proof,out.actual_world_revision};
        return valid(record,k)?Read<WorldRecord>{true,record}:Read<WorldRecord>{};
    }
    Read<WalletRecord> readWallet(const OwnerKey& k) const {
        if(!scope_(k))return {};
        auto q=walletRequest(k,EC_EXPANSION_READ);
        EcExpansionFareProof out{sizeof(out),EC_EXPANSION_FARE_VERSION};
        const auto state=wallet_(q,out);
        if(state==EC_NOT_FOUND)return {true,{}};
        if(state!=EC_OK||out.struct_size!=sizeof(out)||out.struct_version!=EC_EXPANSION_FARE_VERSION||
           out.reserved||out.state<EC_EXPANSION_HELD||out.state>EC_EXPANSION_VOID)return {};
        WalletRecord record{from(out.original),static_cast<WalletPhase>(out.state-1),
            out.hold,out.attempt,out.world_receipt,out.terminal_proof};
        return valid(record,k)?Read<WalletRecord>{true,record}:Read<WalletRecord>{};
    }
    std::optional<Approved> inspect(const OwnerKey& intended,bool existing) const {
        if(!scope_(intended))return {};
        const auto alive=feet_();
        if(!alive)return {};
        auto q=worldRequest(intended,EW_EXPANSION_INSPECT);
        if(!existing)q.order={}; // only identify an existing reservation by the exact original.
        q.live=*alive;
        EwExpansionWorldProof out{sizeof(out),EW_EXPANSION_JOURNAL_VERSION};
        if(world_(q,out)!=EC_OK||out.struct_size!=sizeof(out)||out.struct_version!=EW_EXPANSION_JOURNAL_VERSION||
           out.reserved||out.state||!equal(out.original.order,q.order))return {};
        out.original.order=intended.order;
        const auto term=from(out.original);
        if(!sane(term)||!identity(term.original,intended)||!geometry_(term.geometry)||!scope_(intended))return {};
        return Approved{term,*alive};
    }
    LiveProof recheck(const Terms& t) const {
        if(!explicitConsent_||!scope_(t.original))return {};
        const auto original=readWorld(t.original);
        if(!original.authoritative||(original.row&&!same(t,original.row->terms)))return {};
        const auto fresh=inspect(t.original,original.row.has_value());
        const bool exact=fresh&&same(t,fresh->terms);
        return {exact,exact};
    }
    bool reserve(const Approved& a) const {
        if(!explicitConsent_||!scope_(a.terms.original))return false;
        const auto fresh=inspect(a.terms.original,false);
        if(!fresh||!same(a.terms,fresh->terms))return false;
        auto q=worldRequest(a.terms.original,EW_EXPANSION_RESERVE);
        q.live=fresh->livePosition;q.expected=wire(fresh->terms);
        EwExpansionWorldProof out{sizeof(out),EW_EXPANSION_JOURNAL_VERSION};
        return scope_(a.terms.original)&&world_(q,out)==EC_OK;
    }
    bool walletStep(uint32_t action,const WorldRecord& expected,const std::optional<WalletRecord>& old) const {
        const auto& k=expected.terms.original;
        const auto verifyWorld=readWorld(k);
        if(!verifyWorld.authoritative||!verifyWorld.row||!sameState(*verifyWorld.row,expected))return false;
        const auto verifyWallet=readWallet(k);
        if(!verifyWallet.authoritative||bool(verifyWallet.row)!=bool(old)||
           (old&&!sameState(*verifyWallet.row,*old)))return false;
        if(action==EC_EXPANSION_HOLD||action==EC_EXPANSION_BEGIN) {
            if(!recheck(expected.terms).geometryAndPolicy)return false;
        }
        auto q=walletRequest(k,action);
        q.world=wire(*verifyWorld.row);
        EcExpansionFareProof out{sizeof(out),EC_EXPANSION_FARE_VERSION};
        return scope_(k)&&wallet_(q,out)==EC_OK;
    }
    bool worldStep(uint32_t action,const WorldRecord& expected,const WalletRecord& wallet) const {
        const auto& k=expected.terms.original;
        const auto verifyWorld=readWorld(k);
        const auto verifyWallet=readWallet(k);
        if(!verifyWorld.authoritative||!verifyWallet.authoritative||!verifyWorld.row||!verifyWallet.row||
           !sameState(*verifyWorld.row,expected)||!sameState(*verifyWallet.row,wallet))return false;
        auto q=worldRequest(k,action);
        q.expected=wire(expected.terms);q.hold=wallet.hold;q.attempt=wallet.attempt;q.terminal_proof=wallet.finalProof;
        if(action==EW_EXPANSION_ARM||action==EW_EXPANSION_APPLY) {
            const auto fresh=inspect(k,true);
            if(!explicitConsent_||!fresh||!same(expected.terms,fresh->terms))return false;
            if(action==EW_EXPANSION_APPLY)q.live=fresh->livePosition;
        }
        EwExpansionWorldProof out{sizeof(out),EW_EXPANSION_JOURNAL_VERSION};
        return scope_(k)&&world_(q,out)==EC_OK;
    }
public:
    NativeExpansionBridge(Scope scope,Feet feet,Geometry geometry,WorldCall world,WalletCall wallet,bool explicitConsent)
        :scope_(std::move(scope)),feet_(std::move(feet)),geometry_(std::move(geometry)),world_(std::move(world)),
         wallet_(std::move(wallet)),explicitConsent_(explicitConsent) {}
    std::optional<Approved> newQuote(const OwnerKey& k) const {return inspect(k,false);}
    Read<WorldRecord> worldStatus(const OwnerKey& k) const {return readWorld(k);}
    Read<WalletRecord> walletStatus(const OwnerKey& k) const {return readWallet(k);}
    Bridge callbacks() const {
        return {scope_,[this](const auto& k){return readWorld(k);},[this](const auto& k){return readWallet(k);},
            [this](const auto& t){return recheck(t);},[this](const auto& a){return reserve(a);},
            [this](const auto& w){return walletStep(EC_EXPANSION_HOLD,w,{});},
            [this](const auto& w,const auto& p){return walletStep(EC_EXPANSION_BEGIN,w,p);},
            [this](const auto& w,const auto& p){return worldStep(EW_EXPANSION_ARM,w,p);},
            [this](const auto& w,const auto& p){return worldStep(EW_EXPANSION_APPLY,w,p);},
            [this](const auto& w,const auto& p){return walletStep(EC_EXPANSION_CAPTURE,w,p);},
            [this](const auto& w,const auto& p){return walletStep(EC_EXPANSION_CLOSE,w,p);},
            [this](const auto& w,const auto& p){return worldStep(EW_EXPANSION_CANCEL,w,p);},
            [this](const auto& w,const auto& p){return worldStep(EW_EXPANSION_SETTLE,w,p);}};
    }
};
} // namespace eternal::adapter::world_expansion
