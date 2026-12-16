// Included within eternal::core: reuse the private ledger transaction,
// authenticated Actor and repository money/audit implementation.
namespace {
constexpr std::string_view remoteModule="core.world-remote-landmark";
constexpr std::string_view remoteHold="world_remote_landmark_hold",remoteRelease="world_remote_landmark_release";
struct RemoteRow {
    std::string owner,world,epoch;
    std::int64_t session{};
    std::uint64_t openedTick{},changedTick{};
    WorldRemoteProof proof;
};
std::optional<RemoteRow> remoteRow(sqlite3* db,std::string_view order) {
    Statement q(db,R"SQL(
SELECT playerUuid,worldId,epoch,session,openedTick,changedTick,state,key,revision,minor,x,y,z,
       holdTx,coalesce(releaseTx,''),coalesce(attempt,''),coalesce(arrival,''),openedAt,changedAt
 FROM world_remote_landmark_holds WHERE orderId=?
)SQL");
    q.text(1,order);
    if(!q.row())return {};
    return RemoteRow{q.string(0),q.string(1),q.string(2),q.integer(3),
        static_cast<uint64_t>(q.integer(4)),static_cast<uint64_t>(q.integer(5)),
        {Status::Ok,static_cast<uint32_t>(q.integer(6)),false,
         {q.string(7),q.integer(8),q.integer(9),static_cast<int32_t>(q.integer(10)),
          static_cast<int32_t>(q.integer(11)),static_cast<int32_t>(q.integer(12))},
         q.string(13),q.string(14),q.string(15),q.string(16),q.integer(17),q.integer(18)}};
}
std::string remoteFingerprint(std::string_view order,const RemoteRow& row) {
    const auto& r=row.proof.rule;
    return detail::sha256(fields({"world-remote-landmark-v1",order,row.owner,row.world,row.epoch,
        std::to_string(row.session),r.key,std::to_string(r.revision),std::to_string(r.minor),
        std::to_string(r.x),std::to_string(r.y),std::to_string(r.z),std::to_string(row.openedTick)}));
}
std::string remoteTerms(std::string_view op,std::string_view seal,std::string_view original,std::int64_t delta) {
    return fields({op,seal,original,std::to_string(delta)});
}
std::string remoteReceipt(std::string_view tx,std::string_view req,std::string_view hash,
    std::string_view op,std::string_view seal,std::string_view original,std::int64_t delta) {
    return "{\"transactionId\":"+quote(tx)+",\"idempotencyKey\":"+quote(req)+",\"requestHash\":"+quote(hash)+
        ",\"operation\":"+quote(op)+",\"status\":\"committed\",\"remoteFingerprint\":"+quote(seal)+
        ",\"originalHold\":"+quote(original)+",\"deltaMinor\":"+std::to_string(delta)+"}";
}
bool remoteLeg(sqlite3* db,std::string_view actor,std::string_view tx,std::string_view op,
    std::string_view req,std::string_view seal,std::string_view original,std::int64_t delta) {
    if(!giftIdValid(tx))return false;
    const auto term=remoteTerms(op,seal,op==remoteRelease?original:std::string_view{},delta);
    const auto hash=detail::sha256(term);
    Statement q(db,R"SQL(
SELECT r.payload FROM transactions t JOIN receipts r ON r.transactionId=t.transactionId
WHERE t.transactionId=? AND t.actorUuid=? AND t.operation=? AND t.executorScope=? AND t.moduleId=?
 AND t.idempotencyKey=? AND t.requestId=? AND t.payload=? AND t.requestHash=?
 AND r.requestHash=t.requestHash AND t.status='committed' AND t.resultCode=0
)SQL");
    q.text(1,tx);q.text(2,actor);q.text(3,op);q.text(4,requestScope({std::string(remoteModule)}));
    q.text(5,remoteModule);q.text(6,req);q.text(7,req);q.text(8,term);q.text(9,hash);
    auto expected=remoteReceipt(tx,req,hash,op,seal,original,delta);
    expected.pop_back();
    expected+=",\"moduleId\":"+quote(remoteModule)+",\"requestId\":"+quote(req)+"}";
    if(!q.row()||q.string(0)!=expected||q.row())return false;
    Statement entry(db,"SELECT uuid,asset,delta FROM entries WHERE transactionId=? LIMIT 2");
    entry.text(1,tx);
    return entry.row()&&entry.string(0)==actor&&entry.string(1)=="coin"&&entry.integer(2)==delta&&!entry.row();
}
}
std::pair<Status,std::string> Core::latestWorldRemoteFare(const Actor& actor,std::string_view world) const {
    if(!rewardId(world))return {Status::Invalid,{}};
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;
        if(!authenticated(db,actor)||!impl_->permits(actor,Permission::MoneyRead))return {Status::PermissionDenied,{}};
        Statement q(db,"SELECT orderId FROM world_remote_landmark_holds WHERE playerUuid=? AND worldId=? "
                       "ORDER BY (state IN (1,2)) DESC,openedAt DESC,orderId LIMIT 1");
        q.text(1,actor.uuid());q.text(2,world);
        if(!q.row())return {Status::NotFound,{}};
        auto order=q.string(0);
        if(!rewardId(order))return {Status::StorageError,{}};
        return {Status::Ok,std::move(order)};
    }catch(const SqlError& e){return {sqlStatus(e),{}};}
}
WorldRemoteProof Core::worldRemoteFare(const Actor& actor,WorldRemoteAction action,const WorldRemoteIntent& f) {
    using A=WorldRemoteAction;
    const bool newTerms=action!=A::Read&&action!=A::Release;
    if(action<A::Read||action>A::Release||!rewardId(f.order)||!rewardId(f.world)||!rewardId(f.epoch)||
       !f.session||f.session>INT64_MAX||f.tick>INT64_MAX||
       (newTerms&&!eternal::sdk::validRemoteLandmark(f.rule)))return {Status::Invalid};
    if(action==A::Capture) {
        if(!rewardId(f.attempt)||!rewardId(f.arrival)||f.attempt==f.arrival||f.arrival==f.order)
            return {Status::Invalid};
    }else if(!f.attempt.empty()||!f.arrival.empty())return {Status::Invalid};
    auto* db=impl_->db;
    std::lock_guard lock(impl_->mutex);
    try {
        if(!authenticated(db,actor)||!impl_->permits(actor,Permission::MoneyRead))return {Status::PermissionDenied};
        if(!sqlite3_get_autocommit(db))return {Status::Busy};
        std::optional<Transaction> tx;
        if(action!=A::Read)tx.emplace(db);
        const auto holdKey="remote-hold:"+f.order,releaseKey="remote-release:"+f.order;
        const auto row=remoteRow(db,f.order);
        const auto stamp=now();
        if(stamp<=0)return {Status::StorageError};
        if(!row) {
            if(action!=A::Hold)return {Status::NotFound};
            Statement active(db,"SELECT 1 FROM world_remote_landmark_holds WHERE playerUuid=? AND state IN (1,2)");
            active.text(1,actor.uuid());
            if(active.row())return {Status::Conflict};
            Statement orphan(db,"SELECT 1 FROM transactions WHERE actorUuid=? AND executorScope=? AND idempotencyKey IN (?,?)");
            orphan.text(1,actor.uuid());orphan.text(2,requestScope({std::string(remoteModule)}));
            orphan.text(3,holdKey);orphan.text(4,releaseKey);
            if(orphan.row())return {Status::StorageError};
            const auto before=amount(db,actor.uuid(),Asset::Coin);
            if(before<f.rule.minor)return {Status::InsufficientFunds};
            if(accountRevision(db,actor.uuid(),Asset::Coin)>=INT64_MAX-1)return {Status::Overflow};
            const auto id=randomId(db);
            const RemoteRow made{actor.uuid(),f.world,f.epoch,static_cast<int64_t>(f.session),f.tick,f.tick,
                {Status::Ok,1,false,f.rule,id,{},{},{},stamp,stamp}};
            const auto seal=remoteFingerprint(f.order,made);
            const auto payload=remoteTerms(remoteHold,seal,{},-f.rule.minor),hash=detail::sha256(payload);
            const DomainRequestMetadata meta{std::string(remoteModule),"world.remote-landmark.held",holdKey};
            impl_->record(id,holdKey,hash,payload,remoteHold,actor,"Exact isolated paid remote landmark",stamp,meta,actor.uuid());
            Statement pin(db,R"SQL(
INSERT INTO world_remote_landmark_holds(orderId,playerUuid,worldId,key,revision,minor,x,y,z,epoch,session,
 state,holdTx,openedAt,changedAt,openedTick,changedTick) VALUES(?,?,?,?,?,?,?,?,?,?,?,1,?,?,?,?,?)
)SQL");
            pin.text(1,f.order);pin.text(2,actor.uuid());pin.text(3,f.world);pin.text(4,f.rule.key);
            pin.number(5,f.rule.revision);pin.number(6,f.rule.minor);pin.number(7,f.rule.x);pin.number(8,f.rule.y);
            pin.number(9,f.rule.z);pin.text(10,f.epoch);pin.number(11,made.session);pin.text(12,id);
            pin.number(13,stamp);pin.number(14,stamp);pin.number(15,static_cast<int64_t>(f.tick));
            pin.number(16,static_cast<int64_t>(f.tick));pin.done();
            const auto after=before-f.rule.minor;
            writeBalance(db,actor.uuid(),Asset::Coin,after);
            impl_->inject(FaultPoint::AfterDebit);
            if(impl_->entry(id,actor.uuid(),Asset::Coin,-f.rule.minor,after,stamp)<=0)return {Status::StorageError};
            const auto posted=impl_->complete(*tx,id,hash,remoteReceipt(id,holdKey,hash,remoteHold,seal,id,-f.rule.minor),
                stamp,Status::Ok,meta);
            return posted.status==Status::Ok?made.proof:WorldRemoteProof{posted.status};
        }
        if(row->owner!=actor.uuid()||row->world!=f.world)return {Status::NotFound};
        auto proof=row->proof;
        if(!eternal::sdk::validRemoteLandmark(proof.rule)||proof.openedAt<=0||proof.changedAt<proof.openedAt||
           row->changedTick<row->openedTick||proof.state<1||proof.state>4)return {Status::StorageError};
        if(newTerms&&proof.rule!=f.rule)return {Status::Conflict};
        const auto seal=remoteFingerprint(f.order,*row);
        if(!remoteLeg(db,actor.uuid(),proof.hold,remoteHold,holdKey,seal,proof.hold,-proof.rule.minor)||
           (proof.state==4&&!remoteLeg(db,actor.uuid(),proof.refund,remoteRelease,releaseKey,seal,proof.hold,proof.rule.minor)))
            return {Status::StorageError};
        if(action==A::Read)return proof;
        const bool sameEpoch=row->epoch==f.epoch;
        const bool sameSession=sameEpoch&&row->session==static_cast<int64_t>(f.session);
        const auto at=std::max(stamp,proof.changedAt);
        if(action==A::Hold) {
            if(!sameSession)return {Status::Conflict};
            tx->commit();return proof; // Existing original never grants a fresh attempt.
        }
        if(action==A::Release) {
            if(proof.state==4){tx->commit();return proof;}
            if(proof.state!=1)return {Status::Conflict}; // After BEGIN even a disconnected session cannot refund.
            const auto before=amount(db,actor.uuid(),Asset::Coin),delta=proof.rule.minor;
            if(before>INT64_MAX-delta||accountRevision(db,actor.uuid(),Asset::Coin)==INT64_MAX)
                return {Status::Overflow};
            const auto refund=randomId(db);
            const auto payload=remoteTerms(remoteRelease,seal,proof.hold,delta),hash=detail::sha256(payload);
            const DomainRequestMetadata meta{std::string(remoteModule),"world.remote-landmark.released",releaseKey};
            impl_->record(refund,releaseKey,hash,payload,remoteRelease,actor,"Release of the exact unstarted remote fare",at,meta,actor.uuid());
            Statement set(db,"UPDATE world_remote_landmark_holds SET state=4,releaseTx=?,changedAt=? WHERE orderId=? AND state=1");
            set.text(1,refund);set.number(2,at);set.text(3,f.order);set.done();
            if(sqlite3_changes(db)!=1)return {Status::Conflict};
            const auto after=before+delta;
            writeBalance(db,actor.uuid(),Asset::Coin,after);
            if(impl_->entry(refund,actor.uuid(),Asset::Coin,delta,after,at)<=0)return {Status::StorageError};
            const auto posted=impl_->complete(*tx,refund,hash,remoteReceipt(refund,releaseKey,hash,remoteRelease,seal,
                proof.hold,delta),at,Status::Ok,meta);
            if(posted.status!=Status::Ok)return {posted.status};
            proof.state=4;proof.refund=refund;proof.changedAt=at;return proof;
        }
        if(!sameSession||f.tick<row->changedTick)return {Status::Conflict};
        if(action==A::Begin) {
            if(proof.state==2){tx->commit();return proof;}
            if(proof.state!=1||f.tick-row->openedTick>=15000)return {Status::Conflict};
            const auto attempt=randomId(db).substr(3);
            if(!rewardId(attempt))return {Status::StorageError};
            Statement set(db,"UPDATE world_remote_landmark_holds SET state=2,attempt=?,changedAt=?,changedTick=? "
                             "WHERE orderId=? AND state=1");
            set.text(1,attempt);set.number(2,at);set.number(3,static_cast<int64_t>(f.tick));set.text(4,f.order);set.done();
            if(sqlite3_changes(db)!=1)return {Status::Conflict};
            impl_->inject(FaultPoint::BeforeCommit);tx->commit();impl_->inject(FaultPoint::AfterCommit);
            proof.state=2;proof.attempt=attempt;proof.changedAt=at;proof.fresh=true;return proof;
        }
        if(proof.attempt!=f.attempt)return {Status::Conflict};
        if(proof.state==3) {
            if(proof.arrival!=f.arrival)return {Status::Conflict};
            tx->commit();return proof;
        }
        if(proof.state!=2||f.tick-row->changedTick>=15000)return {Status::Conflict};
        Statement set(db,"UPDATE world_remote_landmark_holds SET state=3,arrival=?,changedAt=?,changedTick=? "
                         "WHERE orderId=? AND state=2");
        set.text(1,f.arrival);set.number(2,at);set.number(3,static_cast<int64_t>(f.tick));set.text(4,f.order);set.done();
        if(sqlite3_changes(db)!=1)return {Status::Conflict};
        impl_->inject(FaultPoint::BeforeCommit);tx->commit();impl_->inject(FaultPoint::AfterCommit);
        proof.state=3;proof.arrival=f.arrival;proof.changedAt=at;return proof;
    }catch(const SqlError& e){return {sqlStatus(e)};}
    catch(...){return {Status::StorageError};}
}
