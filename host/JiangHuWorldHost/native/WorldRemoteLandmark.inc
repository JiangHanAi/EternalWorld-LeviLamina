    const EcWorldRemoteFareApi* remoteWallet() noexcept {
        const EmServiceRequest request{sizeof(request),EM_STRUCT_VERSION,
            {EC_WORLD_REMOTE_FARE_SERVICE,sizeof(EC_WORLD_REMOTE_FARE_SERVICE)-1,0},
            EC_WORLD_REMOTE_FARE_MAJOR,EC_WORLD_REMOTE_FARE_MINOR,0,0};
        EmServiceReference ref{sizeof(ref),EM_STRUCT_VERSION};
        if(host.queryService(request,ref)!=EM_OK||!ref.table||!ref.generation||ref.table_size<sizeof(EcWorldRemoteFareApi))
            return nullptr;
        const auto* api=static_cast<const EcWorldRemoteFareApi*>(ref.table);
        if(api->struct_size<sizeof(*api)||api->struct_size>ref.table_size||api->struct_version!=EC_WORLD_REMOTE_FARE_VERSION||
           api->api_major!=EC_WORLD_REMOTE_FARE_MAJOR||api->api_minor<EC_WORLD_REMOTE_FARE_MINOR||!api->apply)return nullptr;
        return api;
    }
    static std::string remotePrice(std::int64_t minor) {
        const auto rest=std::to_string(minor%100);
        return std::to_string(minor/100)+"."+(rest.size()==1?"0":"")+rest;
    }
    static std::optional<eternal::sdk::RemoteLandmarkRule> remoteRule(const EcWorldRemoteLandmark& wire) {
        const auto end=std::end(wire.key),nul=std::find(std::begin(wire.key),end,'\0');
        if(nul==end||!std::all_of(nul,end,[](char c){return c=='\0';})||wire.dimension||
           std::any_of(std::begin(wire.reserved),std::end(wire.reserved),[](uint8_t x){return x!=0;}))return {};
        eternal::sdk::RemoteLandmarkRule r{std::string(std::begin(wire.key),nul),wire.revision,wire.minor,wire.x,wire.y,wire.z};
        return eternal::sdk::validRemoteLandmark(r)?std::optional<eternal::sdk::RemoteLandmarkRule>{std::move(r)}:std::nullopt;
    }
    std::optional<eternal::sdk::RemoteLandmarkRule> configuredRemote(Player& player,std::string_view key) {
        if(!eternal::sdk::remoteLandmarkKey(key)||!roamJournalScope(player)||!readyForFreeTravel(player)||
           remoteLandmarkFile.empty()||!travelJournalSave||
           fs::symlink_status(remoteLandmarkFile).type()!=fs::file_type::regular||
           !matchesMarkerFile(travelJournalSave->storage/".eternalworld-remote-landmarks-id",travelJournalSave->marker))
            return {};
        std::ifstream file(remoteLandmarkFile,std::ios::binary);
        const auto rules=eternal::sdk::readRemoteLandmarks(file);
        if(!rules||rules->world!=travelJournalSave->marker)return {};
        const auto rule=std::find_if(rules->rules.begin(),rules->rules.end(),[&](const auto& r){return r.key==key;});
        if(rule==rules->rules.end())return {};
        // Never put a charge in front of one of the original free routes.
        // Check the startup and live free configurations, including their
        // neighboring landing tiles; do not edit their claims or price.
        const auto overlaps=[&](const PublicLanding& p) {
            return std::abs(p.position.x-rule->x)<=2&&std::abs(p.position.z-rule->z)<=2;
        };
        for(std::size_t i=0;i<freeLandmarks.size();++i) {
            if(landings[i]&&overlaps(*landings[i]))return {};
            const auto recent=landmarkSettings(remoteLandmarkFile.parent_path().parent_path(),travelJournalSave->storage,
                                               travelJournalSave->marker,freeLandmarks[i]);
            if(recent&&overlaps(*recent))return {};
        }
        return *rule;
    }
    std::pair<bool,std::string> remoteCommand(Player& player,std::string_view request,
        const EcNativePlayerIdentity& identity,const EcNativeIngressApi& ingress) {
        using namespace eternal::sdk;
        auto dispatch=host.guardTrustedDispatch();
        if(!dispatch||!ingress.instance_epoch||!roamJournalScope(player)||request.empty()||request.size()>128)
            return {false,"当前不是已核验的隔离存档。此次未请求收费或传送。"};
        const auto who=actor(player);
        const auto* core=remoteWallet();
        if(!who||!who->generation||!core)return {false,"远方地标账本暂不可用。"};
        EcWorldRemoteFareRequest q{};
        q.struct_size=sizeof(q);q.struct_version=EC_WORLD_REMOTE_FARE_VERSION;q.player=identity;
        q.session_generation=who->generation;q.player_id=who->id;q.world_instance=instance;
        const auto submit=[&](uint32_t action,uint32_t flags,EcWorldRemoteFareResult& result) {
            q.action=action;q.proof_flags=flags;
            result={sizeof(result),EC_WORLD_REMOTE_FARE_VERSION};
            return core->apply(ingress.bridge_nonce,&q,&result);
        };
        const auto structural=[&](const EcWorldRemoteFareResult& r) {
            return r.struct_size==sizeof(r)&&r.struct_version==EC_WORLD_REMOTE_FARE_VERSION&&
                equalId(r.player_id,who->id)&&equalId(r.world_instance,instance)&&
                (!presentId(q.order_id)||equalId(r.order_id,q.order_id))&&remoteRule(r.approved);
        };
        const auto receipt=[&](const EcWorldRemoteFareResult& r,uint32_t state,uint32_t flags) {
            const bool attempted=state==EC_WORLD_REMOTE_BEGUN||state==EC_WORLD_REMOTE_CAPTURED;
            return structural(r)&&presentId(r.order_id)&&r.state==state&&r.flags==flags&&
                presentId(r.hold_receipt)&&r.opened_at_ms>0&&r.changed_at_ms>=r.opened_at_ms&&
                presentId(r.attempt_id)==attempted&&presentId(r.arrival_id)==(state==EC_WORLD_REMOTE_CAPTURED)&&
                presentId(r.release_receipt)==(state==EC_WORLD_REMOTE_RELEASED);
        };
        const auto sep=request.find(' ');
        const auto verb=request.substr(0,sep);
        auto tail=sep==request.npos?std::string_view{}:request.substr(sep+1);
        if(verb=="order"||verb=="release") {
            if(!tail.empty()||verb=="release") {
                if(!remoteLandmarkId(tail))return {false,"请输入本人完整远方地标原单号。"};
                (void)std::from_chars(tail.data(),tail.data()+16,q.order_id.high,16);
                (void)std::from_chars(tail.data()+16,tail.data()+32,q.order_id.low,16);
            }
            EcWorldRemoteFareResult r{};
            if(submit(verb=="release"?EC_WORLD_REMOTE_RELEASE:EC_WORLD_REMOTE_READ,0,r)!=EC_OK||
               !receipt(r,r.state,0))return {false,"未核验本人远方地标原单；没有确认结算或退回。"};
            const auto rule=remoteRule(r.approved);
            const auto label=rule->key+" 原单 "+orderText(r.order_id)+"：";
            const auto price=remotePrice(rule->minor)+" 两";
            switch(r.state) {
            case EC_WORLD_REMOTE_HELD:return {true,label+"仅托管 "+price+"，还未开始传送。"};
            case EC_WORLD_REMOTE_BEGUN:return {true,label+"已授权一次传送，尚未核验抵达。不会自动重传或退回。"};
            case EC_WORLD_REMOTE_CAPTURED:return {true,label+"已核验实际抵达并结算 "+price+"。"};
            case EC_WORLD_REMOTE_RELEASED:return {true,label+"未开始传送，原托管 "+price+" 已退回。"};
            default:return {false,"远方地标原单不可核验。"};
            }
        }
        if(verb!="quote"&&verb!="confirm")
            return {false,"用 /ecore remote-landmark quote <地标>、confirm <地标> <版本> <报价> 或 order [原单号]。"};
        const auto extra=tail.find(' ');
        const auto key=tail.substr(0,extra);
        const auto r=configuredRemote(player,key);
        if(!r)return {false,"该收费地标未获此隔离世界审核，或与免费地标相冲突。此次未收费。"};
        const auto price=remotePrice(r->minor);
        EcId128 proofId{};
        if(verb=="confirm") {
            if(extra==tail.npos)return {false,"请先报价，再明确确认地标、版本及银两价格。"};
            tail.remove_prefix(extra+1);
            const auto blank=tail.find(' ');
            if(blank==tail.npos||tail.substr(0,blank)!=std::to_string(r->revision))
                return {false,"地标版本或固定价格不匹配；请重新报价。此次未收费。"};
            tail.remove_prefix(blank+1);
            const auto last=tail.find(' ');
            if(last==tail.npos||tail.substr(0,last)!=price||!remoteLandmarkId(tail.substr(last+1)))
                return {false,"价格或原始报价编号不匹配；请重新报价。此次未收费。"};
            tail.remove_prefix(last+1);
            (void)std::from_chars(tail.data(),tail.data()+16,proofId.high,16);
            (void)std::from_chars(tail.data()+16,tail.data()+32,proofId.low,16);
        } else if(extra!=tail.npos)return {false,"报价只接受一个地标名。"};
        std::copy(r->key.begin(),r->key.end(),q.approved.key);
        q.approved.revision=r->revision;q.approved.minor=r->minor;q.approved.x=r->x;q.approved.y=r->y;q.approved.z=r->z;
        const BlockPos dest{r->x,r->y,r->z};
        const auto point=centered(dest);
        std::uint64_t provider{};
        const auto* policy=findPolicy(host,&provider);
        if(!policy||!provider||!allowed(*policy,who->id,0,EW_HUB_LANDING,dest)||
           !inspectLoadedOverworldLanding(player,dest)||atFreeTravelLanding(player,point))
            return {false,"落点权限、已载入安全净空未通过，或本人已在落点。此次未收费。"};
        const auto exact=[&] {
            const auto retained=actor(player);
            const auto fresh=configuredRemote(player,r->key);
            std::uint64_t generation{};
            const auto* world=findPolicy(host,&generation);
            return retained&&sameTravelSession(*who,*retained)&&fresh&&*fresh==*r&&world&&generation==provider&&
                allowed(*world,who->id,0,EW_HUB_LANDING,dest)&&inspectLoadedOverworldLanding(player,dest)&&
                !atFreeTravelLanding(player,point);
        };
        if(verb=="quote") {
            EcWorldRemoteFareResult approved{};
            if(submit(EC_WORLD_REMOTE_QUOTE,EC_WORLD_REMOTE_EXACT_LANDING,approved)!=EC_OK||!structural(approved)||
               remoteRule(approved.approved)!=r||approved.state||approved.flags||presentId(approved.order_id)||!exact())
                return {false,"Core 没有核验同地标、版本和固定价格。此次未收费。"};
            const auto now=std::chrono::steady_clock::now();
            auto slot=std::find_if(remoteQuotes.begin(),remoteQuotes.end(),[&](const RemoteQuote& q) {
                return q.expires>now&&sameTravelSession(q.who,*who);
            });
            if(slot==remoteQuotes.end())
                slot=std::find_if(remoteQuotes.begin(),remoteQuotes.end(),[&](const RemoteQuote& q){return q.expires<=now;});
            const auto id=issue();
            if(slot==remoteQuotes.end()||!presentId(id))return {false,"暂无可用报价窗口。此次未收费。"};
            *slot=RemoteQuote{*who,instance,id,ingress.instance_epoch,provider,*r,now+std::chrono::seconds(30)};
            return {true,"地标 "+r->key+"，固定 "+price+" 两。尚未收费。确认本人前往：/ecore remote-landmark confirm "+
                r->key+" "+std::to_string(r->revision)+" "+price+" "+orderText(id)};
        }
        auto* lane=freeTravelSlot(*who);
        if(!lane||!exact())return {false,"地标或本人当前状态不再满足条件。此次未收费。"};
        const auto now=std::chrono::steady_clock::now();
        const auto quoted=std::find_if(remoteQuotes.begin(),remoteQuotes.end(),[&](const RemoteQuote& q){
            return q.expires>now&&sameTravelSession(q.who,*who)&&equalId(q.world,instance)&&equalId(q.id,proofId)&&
                q.coreEpoch==ingress.instance_epoch&&q.worldProvider==provider&&q.rule==*r;
        });
        if(quoted==remoteQuotes.end())return {false,"本人原报价已过期、使用或变更；请重新报价。此次未收费。"};
        q.order_id=quoted->id;
        *quoted={}; // A synchronous confirmation is deliberately non-reissuable.
        const auto code=orderText(q.order_id);
        const auto pending=[&]{return std::pair<bool,std::string>{false,"远方地标原单 "+code+
            " 待核对。用 /ecore remote-landmark order 查询本人原单，不会自动重传或退款。"};};
        EcWorldRemoteFareResult held{};
        const auto opened=submit(EC_WORLD_REMOTE_HOLD,EC_WORLD_REMOTE_EXACT_LANDING,held);
        if(opened==EC_INSUFFICIENT_COIN)return {false,"银两不足 "+price+" 两。此次未传送或托管。"};
        if(opened==EC_CONFLICT)return {false,"已存在待核原单或地标变更；用 /ecore remote-landmark order 查验。"};
        if(opened!=EC_OK||!receipt(held,EC_WORLD_REMOTE_HELD,0)||remoteRule(held.approved)!=r||!exact())return pending();
        EcWorldRemoteFareResult begun{};
        if(submit(EC_WORLD_REMOTE_BEGIN,EC_WORLD_REMOTE_EXACT_LANDING,begun)!=EC_OK||
           !receipt(begun,EC_WORLD_REMOTE_BEGUN,EC_WORLD_REMOTE_FRESH)||remoteRule(begun.approved)!=r||
           !equalId(held.hold_receipt,begun.hold_receipt)||!exact())return pending();
        bool attempted=false;
        if(!performFreeMove(player,point,*who,*lane,attempted))return pending();
        // Native teleport is void. performFreeMove observes a current native
        // Player in the same saved Level and exact position. Do not use the
        // old Player reference again, including on error or receipt reporting.
        q.attempt_id=begun.attempt_id;q.arrival_id=issue();
        EcWorldRemoteFareResult charged{};
        if(!presentId(q.arrival_id)||
           submit(EC_WORLD_REMOTE_CAPTURE,EC_WORLD_REMOTE_EXACT_LANDING|EC_WORLD_REMOTE_ARRIVED,charged)!=EC_OK||
           !receipt(charged,EC_WORLD_REMOTE_CAPTURED,0)||remoteRule(charged.approved)!=r||
           !equalId(held.hold_receipt,charged.hold_receipt)||!equalId(q.attempt_id,charged.attempt_id)||
           !equalId(q.arrival_id,charged.arrival_id))return pending();
        return {true,"已核验抵达 "+r->key+"，原单结算 "+price+" 两："+code};
    }
