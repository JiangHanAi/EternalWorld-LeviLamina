// Included in the trusted LifeLedgerBridge namespace after common scope/auth helpers.
EcStatus streakBundleLifecycle(eternal::host::Host& host,const fs::path& mod,Player& actor,
        const EcNativeIngressApi& ingress,const EcNativePlayerIdentity& identity,EcPlayerId player,
        std::uint64_t generation,std::int64_t month,std::uint32_t tier,StreakBundleAction action,EcId128 ticket,
        const StreakBundleOffer* expected,Streak15XpSessionProof session,void* sessionContext,
        StreakMaterialSessionProof materialSession,StreakPackagePrepare prepare,StreakPackageApply apply,
        void* inventory,StreakBundleProgress& state) noexcept {
    state={};
    try {
        using namespace eternal::sdk;
        const bool start=action==StreakBundleAction::Start;
        const bool check=action==StreakBundleAction::Preflight;
        if(!session||!sessionContext||!session(sessionContext)||!materialSession||!inventory||!generation||
           !present(player)||!ingress.instance_epoch||(tier!=3&&tier!=7)||!streakMaterialValidMonth(month)||
           start!=present(ticket)||start!=(expected!=nullptr)||((start||check)&&(!prepare||!apply)))
            return EC_INVALID_ARGUMENT;
        auto dispatch=host.guardTrustedDispatch();
        if(!dispatch)return EC_DENIED;
        auto& level=actor.getLevel();
        const auto world=isolatedWorld(mod,level,LedgerScope::StreakBundlePlayer);
        if(!world)return EC_DENIED;
        const auto current=[&] {
            if(!session(sessionContext)||!materialSession(inventory,actor,player)||&actor.getLevel()!=&level)
                return false;
            const auto real=isolatedWorld(mod,level,LedgerScope::StreakBundlePlayer);
            const auto material=isolatedWorld(mod,level,LedgerScope::StreakMaterial);
            return real&&material&&same(*real,*world)&&same(*material,*world)&&session(sessionContext);
        };
        const auto* originApi=service<ElStreakMaterialOriginalApi>(host,EL_STREAK_MATERIAL_ORIGINAL_SERVICE,
            EC_STREAK_MATERIAL_POLICY_VERSION,EC_STREAK_MATERIAL_POLICY_MAJOR,EC_STREAK_MATERIAL_POLICY_MINOR);
        const auto* life=service<ElStreakPackageLifecycleApi>(host,EL_STREAK_PACKAGE_CLOSE_SERVICE,
            EL_STREAK_PACKAGE_CLOSE_VERSION,EL_STREAK_PACKAGE_CLOSE_MAJOR,EL_STREAK_PACKAGE_CLOSE_MINOR);
        const auto* wallet=service<EcStreakPackageWalletApi>(host,EC_STREAK_PACKAGE_WALLET_SERVICE,
            EC_STREAK_PACKAGE_VERSION,EC_STREAK_PACKAGE_MAJOR,EC_STREAK_PACKAGE_MINOR);
        if(!originApi||!originApi->read||!life||!life->apply||!wallet||!wallet->apply)return EC_UNSUPPORTED;
        if(!current())return EC_REVOKED;
        ElStreakPackageLifecycleRequest lifecycle{};
        lifecycle.struct_size=sizeof(lifecycle);lifecycle.struct_version=EL_STREAK_PACKAGE_CLOSE_VERSION;
        lifecycle.original={sizeof(lifecycle.original),EC_STREAK_MATERIAL_POLICY_VERSION};
        const ElStreakMaterialQuery query{sizeof(query),EC_STREAK_MATERIAL_POLICY_VERSION,tier,0,player,*world,month};
        const auto found=originApi->read(&query,&lifecycle.original);
        if(found!=EC_OK)return found;
        const auto& original=lifecycle.original;
        if(!streakMaterialOriginalValid(original,static_cast<std::int64_t>(wall()))||!same(original.player_id,player)||
           !same(original.world_instance,*world)||original.calendar_month!=month||original.tier!=tier)
            return EC_CONFLICT;
        state.qualified=true;state.offer.original=original;
        const auto timeline=[&](std::uint32_t mode,ElStreakPackageLifecycleResult& result)->EcStatus {
            lifecycle.action=mode;result={sizeof(result),EL_STREAK_PACKAGE_CLOSE_VERSION};
            if(!current())return EC_REVOKED;
            const auto ec=life->apply(&lifecycle,&result);
            if(ec!=EC_OK)return ec;
            if(result.struct_size!=sizeof(result)||result.struct_version!=EL_STREAK_PACKAGE_CLOSE_VERSION||
               result.started>1||result.created>1||(!result.started&&(present(result.ticket)||result.started_at_unix_ms))||
               (result.started&&(!present(result.ticket)||result.started_at_unix_ms<original.earned_at_unix_ms||
               !streakMaterialHex({result.policy_digest,64},64)))||
               (present(result.completion)!=(result.closed_at_unix_ms>0)))return EC_CONFLICT;
            return EC_OK;
        };
        const auto walletAction=[&](std::uint32_t mode,EcStreakPackageWalletResult& out)->EcStatus {
            if(!current())return EC_REVOKED;
            EcStreakPackageWalletRequest q{sizeof(q),EC_STREAK_PACKAGE_VERSION,mode,0,identity,generation,original};
            out={sizeof(out),EC_STREAK_PACKAGE_VERSION};
            const auto ec=wallet->apply(ingress.bridge_nonce,&q,&out);
            if(ec!=EC_OK)return ec;
            if(out.struct_size!=sizeof(out)||out.struct_version!=EC_STREAK_PACKAGE_VERSION||out.reserved||
               !sameStreakMaterialOriginal(out.original,original)||
               out.coin_minor!=ec_streak_package_coin(tier,original.origin_kind)||
               out.reputation!=ec_streak_package_reputation(tier)||out.coin_after<0||out.reputation_after<0)
                return EC_CONFLICT;
            if(out.flags==EC_STREAK_PACKAGE_READY) {
                if(mode!=EC_STREAK_PACKAGE_CHECK||present(out.order_id)||present(out.receipt_id)||out.committed_at_unix_ms)
                    return EC_CONFLICT;
            } else if((out.flags!=EC_STREAK_PACKAGE_ORIGINAL&&
                       (mode!=EC_STREAK_PACKAGE_SETTLE||out.flags!=EC_STREAK_PACKAGE_POSTED))||
                     !present(out.order_id)||!present(out.receipt_id)||same(out.order_id,out.receipt_id)||
                     out.committed_at_unix_ms<original.earned_at_unix_ms||
                     static_cast<std::uint64_t>(out.committed_at_unix_ms)>wall())return EC_CONFLICT;
            return EC_OK;
        };
        ElStreakPackageLifecycleResult prior{};
        if(const auto status=timeline(EL_STREAK_PACKAGE_LIFECYCLE_READ,prior);status!=EC_OK)return status;
        state.started=prior.started!=0;
        state.closed=present(prior.completion);
        state.completion=prior.completion;
        if(state.closed)return EC_OK;
        if(start||check) {
            if(prior.started)return EC_PENDING;
            const auto exactAt=wall();
            EcStreakPackageXpReadyResult ready{};
            auto status=streakPackageXpReady(host,mod,actor,ingress,identity,player,generation,
                original,session,sessionContext,ready);
            if(status!=EC_OK)return status;
            if(!sameStreakMaterialOriginal(ready.original,original)||!current())return EC_REVOKED;
            EcStreakPackageWalletResult walletReadiness{};
            status=walletAction(EC_STREAK_PACKAGE_CHECK,walletReadiness);
            if(status!=EC_OK)return status;
            if(walletReadiness.flags!=EC_STREAK_PACKAGE_READY)return EC_CONFLICT;
            EcStreakPackageResult prepared{};
            status=streakPackage(host,mod,actor,player,month,tier,StreakPackageAction::Preflight,{},{},
                materialSession,prepare,nullptr,inventory,prepared);
            if(status!=EC_OK)return status;
            if(!prepared.stack_count||prepared.stack_count>EC_STREAK_MATERIAL_MAX_STACKS||
               prepared.saved_count||present(prepared.order_id)||
               !streakMaterialHex({prepared.original_policy_digest,64},64)||!current()||
               wall()<exactAt||wall()-exactAt>5000)return EC_CONFLICT;
            std::copy(std::begin(prepared.original_policy_digest),std::end(prepared.original_policy_digest),
                state.offer.policy.begin());
            const auto before=native_player_xp::total(actor);
            if(!before||*before<0||*before!=ready.before_xp||*before>1'000'000'000-ec_streak_package_xp(tier))return EC_DENIED;
            state.offer.beforeXp=*before;state.offer.stacks=prepared.stack_count;
            state.ready=true;
            if(check)return EC_OK;
            if(!sameStreakMaterialOriginal(expected->original,original)||expected->beforeXp!=*before||
               expected->policy!=state.offer.policy||expected->stacks!=state.offer.stacks)return EC_CONFLICT;
            lifecycle.ticket=ticket;lifecycle.core_epoch=ingress.instance_epoch;
            lifecycle.session_generation=generation;lifecycle.before_xp=*before;
            std::copy(state.offer.policy.begin(),state.offer.policy.end(),std::begin(lifecycle.policy_digest));
            ElStreakPackageLifecycleResult fresh{};
            status=timeline(EL_STREAK_PACKAGE_LIFECYCLE_START,fresh);
            if(status!=EC_OK||!fresh.started||!fresh.created||!same(fresh.ticket,ticket)||!current())return EC_PENDING;
            state.started=true;
            EcStreakPackageWalletResult submitted{};
            status=walletAction(EC_STREAK_PACKAGE_SETTLE,submitted);
            if(status!=EC_OK||!current())return EC_PENDING;
            if(walletAction(EC_STREAK_PACKAGE_READ,lifecycle.wallet)!=EC_OK||
               lifecycle.wallet.committed_at_unix_ms<fresh.started_at_unix_ms||!current())return EC_PENDING;
            state.wallet=true;
            EcStreakPackageResult items{};
            status=streakPackage(host,mod,actor,player,month,tier,StreakPackageAction::Advance,
                {state.offer.policy.data(),state.offer.policy.size()},ticket,materialSession,prepare,apply,inventory,items);
            if(status!=EC_OK&&status!=EC_PENDING)return EC_PENDING;
            if(!current())return EC_PENDING;
            ElStreakPackageXpProgress proof{};
            (void)streakPackageXp(host,mod,actor,ingress,identity,player,generation,original,true,session,sessionContext,
                proof,*before);
            return EC_PENDING;
        }
        if(!prior.started)return EC_NOT_FOUND;
        lifecycle.ticket=prior.ticket;
        std::copy(std::begin(prior.policy_digest),std::end(prior.policy_digest),std::begin(lifecycle.policy_digest));
        if(walletAction(EC_STREAK_PACKAGE_READ,lifecycle.wallet)!=EC_OK||!current())return EC_PENDING;
        state.wallet=true;
        if(streakPackageXp(host,mod,actor,ingress,identity,player,generation,original,false,session,sessionContext,
            lifecycle.xp)==EC_OK&&lifecycle.xp.flags==EL_STREAK_PACKAGE_XP_VERIFIED)state.xp=true;
        if(!current())return EC_REVOKED;
        if(streakPackage(host,mod,actor,player,month,tier,StreakPackageAction::Read,{prior.policy_digest,64},{},
                materialSession,nullptr,nullptr,inventory,lifecycle.material)==EC_OK&&
            same(lifecycle.material.order_id,prior.ticket))state.material=true;
        if(!state.xp||!state.material)return EC_PENDING;
        if(action==StreakBundleAction::Status)return EC_OK;
        if(action!=StreakBundleAction::Close||!current())return EC_DENIED;
        ElStreakPackageLifecycleResult done{};
        if(const auto status=timeline(EL_STREAK_PACKAGE_LIFECYCLE_CLOSE,done);status!=EC_OK)return status;
        if(!present(done.completion)||!same(done.ticket,prior.ticket))return EC_STORAGE_FAILURE;
        state.closed=true;state.justClosed=done.created!=0;state.completion=done.completion;
        return EC_OK;
    }catch(...){return EC_STORAGE_FAILURE;}
}
