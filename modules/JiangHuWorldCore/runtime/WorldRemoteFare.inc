    static EcStatus EC_CALL applyWorldRemoteFare(EcNativeBridgeToken nonce,const EcWorldRemoteFareRequest* q,
                                                EcWorldRemoteFareResult* out) noexcept {
        return call([&](Impl& self)->EcStatus {
            const auto bound=self.bridge(nonce);
            if(bound!=EC_OK)return bound;
#ifndef ETERNAL_CORE_VALIDATION_BUILD
            return EC_UNSUPPORTED;
#else
            if(!self.core||!self.devValidation||!self.validatedAssets)return EC_UNSUPPORTED;
            if(!valid(q)||!valid(out)||!valid(&q->player)||!q->session_generation||zero(q->player_id)||
               zero(q->world_instance)||q->action>EC_WORLD_REMOTE_RELEASE)return EC_INVALID_ARGUMENT;
            const bool quote=q->action==EC_WORLD_REMOTE_QUOTE,read=q->action==EC_WORLD_REMOTE_READ,
                       release=q->action==EC_WORLD_REMOTE_RELEASE,capture=q->action==EC_WORLD_REMOTE_CAPTURE;
            const bool needsRule=!read&&!release;
            const auto flags=needsRule?EC_WORLD_REMOTE_EXACT_LANDING|(capture?EC_WORLD_REMOTE_ARRIVED:0u):0u;
            if(q->proof_flags!=flags||(quote&&!zero(q->order_id))||(!quote&&!read&&zero(q->order_id))||
               (capture?(zero(q->attempt_id)||zero(q->arrival_id)):(!zero(q->attempt_id)||!zero(q->arrival_id))))
                return EC_INVALID_ARGUMENT;
            const auto path=self.configDirectory/"world-remote-fares-validation.tsv";
            if(std::filesystem::symlink_status(path).type()!=std::filesystem::file_type::regular)return EC_DENIED;
            std::ifstream source(path,std::ios::binary);
            const auto scope=eternal::sdk::readRemoteLandmarks(source);
            if(!scope||scope->world!=id(q->world_instance))return EC_DENIED;
            Session* session{};
            if(const auto verified=self.extract(q->player,session);verified!=EC_OK)return verified;
            if(session->generation!=q->session_generation||!equal(playerId(session->actor.playerId()),q->player_id))
                return EC_REVOKED;
            const auto& wire=q->approved;
            if(wire.dimension||std::any_of(std::begin(wire.reserved),std::end(wire.reserved),[](uint8_t b){return b!=0;}))
                return EC_INVALID_ARGUMENT;
            const auto end=std::end(wire.key),nul=std::find(std::begin(wire.key),end,'\0');
            if(nul==end||!std::all_of(nul,end,[](char c){return c=='\0';}))return EC_INVALID_ARGUMENT;
            const eternal::sdk::RemoteLandmarkRule rule{std::string(std::begin(wire.key),nul),wire.revision,
                wire.minor,wire.x,wire.y,wire.z};
            if(needsRule) {
                if(!eternal::sdk::validRemoteLandmark(rule)||
                   std::find(scope->rules.begin(),scope->rules.end(),rule)==scope->rules.end())return EC_DENIED;
            }else if(rule!=eternal::sdk::RemoteLandmarkRule{})return EC_INVALID_ARGUMENT;
            auto answer=dto<EcWorldRemoteFareResult>();
            answer.player_id=q->player_id;answer.world_instance=q->world_instance;answer.order_id=q->order_id;
            if(quote){answer.approved=wire;*out=answer;return EC_OK;}
            if(read&&zero(answer.order_id)) {
                const auto [found,original]=self.core->latestWorldRemoteFare(session->actor,scope->world);
                if(found!=Status::Ok)return status(found);
                answer.order_id=parseId(original);
                if(zero(answer.order_id))return EC_STORAGE_FAILURE;
            }
            static_assert(static_cast<unsigned>(WorldRemoteAction::Release)==EC_WORLD_REMOTE_RELEASE);
            const WorldRemoteIntent intent{id(answer.order_id),scope->world,id(EcId128{self.epoch,0}),
                capture?id(q->attempt_id):std::string{},capture?id(q->arrival_id):std::string{},
                session->generation,self.now(),rule};
            const auto proof=self.core->worldRemoteFare(session->actor,static_cast<WorldRemoteAction>(q->action),intent);
            if(proof.status!=Status::Ok)return status(proof.status);
            const auto tx=[](std::string_view s)->EcId128 {
                return s.starts_with("tx_")&&eternal::sdk::remoteLandmarkId(s.substr(3))?parseId(s.substr(3)):EcId128{};
            };
            answer.hold_receipt=tx(proof.hold);answer.release_receipt=tx(proof.refund);
            if(!proof.attempt.empty())answer.attempt_id=parseId(proof.attempt);
            if(!proof.arrival.empty())answer.arrival_id=parseId(proof.arrival);
            answer.state=proof.state;answer.flags=proof.fresh?EC_WORLD_REMOTE_FRESH:0u;
            answer.opened_at_ms=proof.openedAt;answer.changed_at_ms=proof.changedAt;
            const bool attempted=proof.state==EC_WORLD_REMOTE_BEGUN||proof.state==EC_WORLD_REMOTE_CAPTURED;
            if(zero(answer.hold_receipt)||(zero(answer.attempt_id)==attempted)||
               (zero(answer.arrival_id)==(proof.state==EC_WORLD_REMOTE_CAPTURED))||
               (zero(answer.release_receipt)==(proof.state==EC_WORLD_REMOTE_RELEASED))||
               (proof.fresh&&(q->action!=EC_WORLD_REMOTE_BEGIN||!attempted)))return EC_STORAGE_FAILURE;
            const auto& actual=proof.rule;
            if(!eternal::sdk::validRemoteLandmark(actual)||(needsRule&&actual!=rule))return EC_STORAGE_FAILURE;
            std::copy(actual.key.begin(),actual.key.end(),answer.approved.key);
            answer.approved.revision=actual.revision;answer.approved.minor=actual.minor;
            answer.approved.x=actual.x;answer.approved.y=actual.y;answer.approved.z=actual.z;
            *out=answer;
            return EC_OK;
#endif
        });
    }
