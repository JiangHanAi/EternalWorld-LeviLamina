#include "Encounters.hpp"
#include "Schema.hpp"
#include <limits>
#include <map>
#include <mutex>
#include <optional>
#include <sqlite3.h>
#include <stdexcept>
#include <utility>

namespace eternal::encounters {
namespace {
using I=std::int64_t;
constexpr I safeDamage=std::numeric_limits<I>::max()/1000;
constexpr I maxAt=253402300799999LL;
constexpr auto maxParticipants=64;
constexpr auto maxHitsPerBatch=256;
constexpr I maxOpenRounds=128;
constexpr I appId=1163349061;
bool id(std::string_view key) {
    if (key.size()!=32 || key=="00000000000000000000000000000000") return false;
    for (const auto c:key) if (!((c>='0'&&c<='9')||(c>='a'&&c<='f'))) return false;
    return true;
}
bool resourceKey(std::string_view value,bool namespaced=false) {
    if (value.empty() || value.size()>64) return false;
    const auto colon=value.find(':');
    if (namespaced && (colon==value.npos || !colon || colon+1==value.size())) return false;
    for (std::size_t i=0;i<value.size();++i) {
        const auto c=value[i];
        if ((c>='0'&&c<='9')||(c>='a'&&c<='z')||c=='_'||c=='-') continue;
        if (namespaced && (c=='.'||(c==':' && i==colon))) continue;
        return false;
    }
    return true;
}
bool timeValid(I time) {return time>0 && time<=maxAt;}
bool policyValid(const Template& t) {
    const bool final=t.mode==Mode::FinalHit, share=t.mode==Mode::DamageShare;
    const auto& r=t.reward;
    return resourceKey(t.key)&&t.revision>0&&resourceKey(t.entityType,true)&&t.entityType!="minecraft:player"&&
           t.minDamage>0&&t.minDamage<=safeDamage&&((final&&!t.minShare)||(share&&t.minShare>0&&t.minShare<=1000))&&
           t.cooldownMs>=0&&t.cooldownMs<=maxAt&&t.claimWindowMs>0&&t.claimWindowMs<=maxAt&&t.maxClaims>0&&
           r.coinMinor>=0&&r.reputation>=0&&((r.itemKey.empty()&&!r.itemCount)||
           (resourceKey(r.itemKey,true)&&r.itemCount>0&&r.itemCount<=INT32_MAX))&&
           (r.coinMinor||r.reputation||r.itemCount);
}
void check(sqlite3* db,int rc) {
    if (rc!=SQLITE_OK&&rc!=SQLITE_DONE&&rc!=SQLITE_ROW) throw std::runtime_error(sqlite3_errmsg(db));
}
void exec(sqlite3* db,const char* sql){check(db,sqlite3_exec(db,sql,nullptr,nullptr,nullptr));}
class Query final {
    sqlite3* db;
    sqlite3_stmt* s{};
public:
    Query(sqlite3* d,const char* sql):db(d){check(db,sqlite3_prepare_v2(d,sql,-1,&s,nullptr));}
    ~Query(){sqlite3_finalize(s);}
    void bind(int n,I v){check(db,sqlite3_bind_int64(s,n,v));}
    void bind(int n,std::string_view v){
        check(db,sqlite3_bind_text(s,n,v.empty()?"":v.data(),static_cast<int>(v.size()),SQLITE_TRANSIENT));
    }
    bool row(){const auto code=sqlite3_step(s);check(db,code);return code==SQLITE_ROW;}
    void done(){if(row())throw std::runtime_error("Unexpected SQLite row");}
    I integer(int n)const{return sqlite3_column_int64(s,n);}
    std::string text(int n)const{
        const auto* ptr=sqlite3_column_text(s,n);
        return ptr?std::string(reinterpret_cast<const char*>(ptr),sqlite3_column_bytes(s,n)):std::string{};
    }
};
struct Tx {
    sqlite3* db;
    bool active{true};
    explicit Tx(sqlite3* d):db(d){exec(db,"BEGIN IMMEDIATE");}
    ~Tx(){if(active)sqlite3_exec(db,"ROLLBACK",nullptr,nullptr,nullptr);}
    void commit(){exec(db,"COMMIT");active=false;}
};
Template readTemplate(Query& q) {
    return {q.text(0),q.integer(1),q.text(2),static_cast<Mode>(q.integer(3)),q.integer(4),q.integer(5),
            q.integer(6),q.integer(7),q.integer(8),{q.integer(9),q.integer(10),q.text(11),q.integer(12)}};
}
Template loadTemplate(sqlite3* db,std::string_view key,I rev) {
    Query q(db,"SELECT templateKey,revision,entityType,mode,minDamage,minShare,cooldown,claimWindow,maxClaims,"
               "coinMinor,reputation,itemKey,itemCount FROM bossTemplates WHERE templateKey=? AND revision=?");
    q.bind(1,key);q.bind(2,rev);
    if (!q.row()) throw std::runtime_error("Pinned template missing");
    auto result=readTemplate(q);
    if (!policyValid(result)) throw std::runtime_error("Invalid stored template");
    return result;
}
struct Round {
    std::string spawn,key,terminal,fatalHit;
    I rev{},start{},end{},total{},state{};
};
bool find(sqlite3* db,std::string_view id,Round& out) {
    Query q(db,"SELECT spawnKey,templateKey,revision,startedAt,state,terminalKey,fatalHit,endedAt,totalDamage "
               "FROM rounds WHERE roundKey=?");
    q.bind(1,id);
    if (!q.row()) return false;
    out={q.text(0),q.text(1),q.text(5),q.text(6),q.integer(2),q.integer(3),q.integer(7),
         q.integer(8),q.integer(4)};
    return true;
}
bool reserveAllowed(sqlite3* db,const Template& policy,std::string_view player,I at) {
    Query recent(db,"SELECT count(*),coalesce(max(queuedAt),0) FROM rewardRequests WHERE player=? AND templateKey=? AND queuedAt>?");
    recent.bind(1,player);recent.bind(2,policy.key);
    const auto cutoff=at-((policy.cooldownMs>policy.claimWindowMs)?policy.cooldownMs:policy.claimWindowMs);
    recent.bind(3,cutoff);
    if (!recent.row()) throw std::runtime_error("Incomplete reward history");
    if (recent.integer(0) && (recent.integer(1)>at-policy.cooldownMs || recent.integer(1)>at)) return false;
    Query window(db,"SELECT count(*) FROM rewardRequests WHERE player=? AND templateKey=? AND queuedAt>?");
    window.bind(1,player);window.bind(2,policy.key);window.bind(3,at-policy.claimWindowMs);
    if (!window.row()) throw std::runtime_error("Incomplete reward window");
    return window.integer(0)<policy.maxClaims;
}
} // namespace

struct Encounters::Impl {
    sqlite3* db{};
    mutable std::mutex mutex;
    std::map<std::pair<std::string,I>,Template> active;
    Impl(const std::string& filename,std::span<const Template> templates) {
        if (templates.size()>128) throw std::invalid_argument("Too many boss templates");
        for (const auto& t:templates)
            if (!policyValid(t)||!active.emplace(std::pair{t.key,t.revision},t).second)
                throw std::invalid_argument("Invalid or duplicate boss template policy");
        try {
            const auto code=sqlite3_open_v2(filename.c_str(),&db,SQLITE_OPEN_CREATE | SQLITE_OPEN_READWRITE |
                                                                        SQLITE_OPEN_FULLMUTEX,nullptr);
            check(db,code);
            check(db,sqlite3_busy_timeout(db,250));
            exec(db,"PRAGMA foreign_keys=ON");
            Tx tx(db);
            const auto scalar=[&](const char* sql){
                Query q(db,sql);if(!q.row())throw std::runtime_error("Encounters DB header missing");
                return q.integer(0);
            };
            const auto version=scalar("PRAGMA user_version"),owner=scalar("PRAGMA application_id");
            if (!version && !owner && !scalar("SELECT count(*) FROM sqlite_schema WHERE name NOT LIKE 'sqlite_%'"))
                exec(db,detail::initialSchema.data());
            else if ((version<1||version>12) || owner!=appId) throw std::runtime_error("Unsupported Encounters schema");
            if(version<2)exec(db,detail::isolatedSpawnSchema.data());
            if(version<3)exec(db,detail::operatorAbortSchema.data());
            if(version<4)exec(db,detail::rewardConsentSchema.data());
            if(version<5)exec(db,detail::rewardAuthorizationSchema.data());
            if(version<6)exec(db,detail::scopedRoundSchema.data());
            if(version<7)exec(db,detail::commissionHandoffSchema.data());
            if(version<8)exec(db,detail::rewardPreparationSchema.data());
            if(version<9)exec(db,detail::rewardPayoutSchema.data());
            if(version<10)exec(db,detail::rewardItemSchema.data());
            if(version<11)exec(db,detail::spawnHealthSchema.data());
            if(version<12)exec(db,detail::spawnShapeSchema.data());
            for (const auto& [key,t]:active) {
                Query q(db,"INSERT INTO bossTemplates VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?) ON CONFLICT(templateKey,revision) DO NOTHING");
                q.bind(1,t.key);q.bind(2,t.revision);q.bind(3,t.entityType);q.bind(4,static_cast<I>(t.mode));
                q.bind(5,t.minDamage);q.bind(6,t.minShare);q.bind(7,t.cooldownMs);q.bind(8,t.claimWindowMs);
                q.bind(9,t.maxClaims);q.bind(10,t.reward.coinMinor);q.bind(11,t.reward.reputation);
                q.bind(12,t.reward.itemKey);q.bind(13,t.reward.itemCount);q.done();
                if (loadTemplate(db,key.first,key.second)!=t)
                    throw std::runtime_error("Changed boss template requires a new revision");
            }
            tx.commit();
        } catch (...) {if(db)sqlite3_close(db);throw;}
    }
    ~Impl(){sqlite3_close(db);}
};
Encounters::Encounters(const std::string& filename,std::span<const Template> templates)
    :impl_(std::make_unique<Impl>(filename,templates)){}
Encounters::~Encounters()=default;

namespace {
bool validSpawn(const Spawn& s) {
    return id(s.roundKey)&&id(s.spawnKey)&&s.roundKey!=s.spawnKey&&resourceKey(s.templateKey)&&
           resourceKey(s.entityType,true)&&s.templateRevision>0&&timeValid(s.observedAt);
}
bool validSave(const SaveBinding& save) {
    return id(save.worldKey)&&!save.storagePath.empty()&&save.storagePath.size()<=4096&&
           save.storagePath.find('\0')==save.storagePath.npos;
}
bool validHealth(const SpawnHealthPlan& plan) {
    return plan.initial>=1&&plan.maximum>=plan.initial&&plan.maximum<=16777216;
}
bool validShape(const SpawnShapePlan& plan) {
    return plan.widthSixteenths>=1&&plan.widthSixteenths<=256&&plan.heightSixteenths>=1&&plan.heightSixteenths<=256;
}
bool validRuntime(std::string_view id) {
    return id.size()==16&&id!="0000000000000000"&&id.find_first_not_of("0123456789abcdef")==id.npos;
}
bool validCommissionHandoff(const CommissionHandoff& handoff) {
    return id(handoff.world)&&id(handoff.killer)&&handoff.victim.size()==16&&
        handoff.victim!="0000000000000000"&&handoff.victim.find_first_not_of("0123456789abcdef")==handoff.victim.npos&&
        !handoff.pins.empty()&&handoff.pins.size()<=8192&&timeValid(handoff.defeatedAt);
}
bool findHandoff(sqlite3* db,std::string_view roundKey,CommissionHandoff& handoff) {
    Query q(db,"SELECT worldKey,victimKey,killer,pins,defeatedAt FROM encounterCommissionHandoffs WHERE roundKey=?");
    q.bind(1,roundKey);
    if(!q.row())return false;
    handoff={q.text(0),q.text(1),q.text(2),q.text(3),q.integer(4)};
    if(!validCommissionHandoff(handoff))throw std::runtime_error("Invalid encounter commission handoff");
    return true;
}
bool namespacedClose(const Spawn& selection,std::string_view terminal) {
    return id(terminal)&&selection.roundKey.ends_with("0000")&&selection.spawnKey.ends_with("0001")&&
           terminal.ends_with("ffff")&&selection.roundKey.substr(0,28)==selection.spawnKey.substr(0,28)&&
           selection.roundKey.substr(0,28)==terminal.substr(0,28);
}
}
Result Encounters::reserveIsolatedSpawn(const Spawn& s,const SaveBinding* save,const SpawnHealthPlan* health,
                                        const SpawnShapePlan* shape) {
    if(!validSpawn(s)||(save!=nullptr)!=(health!=nullptr)||
       (health&&(!validHealth(*health)||!validSave(*save)||save->worldKey==s.roundKey))||
       (shape&&(!health||!validShape(*shape))))return Result::Invalid;
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;Tx tx(db);
        const auto t=impl_->active.find({std::string(s.templateKey),s.templateRevision});
        if(t==impl_->active.end()||t->second.entityType!=s.entityType)return Result::Denied;
        Query prior(db,"SELECT 1 FROM isolatedSpawnAttempts WHERE roundKey IN (?,?) OR spawnKey IN (?,?) "
                       "UNION ALL SELECT 1 FROM rounds WHERE roundKey IN (?,?) OR spawnKey IN (?,?) LIMIT 1");
        for(int i=1;i<=8;++i)prior.bind(i,i%2?s.roundKey:s.spawnKey);
        if(prior.row())return Result::Conflict;
        Query capacity(db,"SELECT count(*) FROM rounds WHERE state=0");
        if(!capacity.row())return Result::StorageError;
        if(capacity.integer(0)>=maxOpenRounds)return Result::Limit;
        Query lease(db,"INSERT INTO isolatedSpawnAttempts VALUES(?,?,?,?,?,?)");
        lease.bind(1,s.roundKey);lease.bind(2,s.spawnKey);lease.bind(3,s.templateKey);
        lease.bind(4,s.templateRevision);lease.bind(5,s.entityType);lease.bind(6,s.observedAt);
        lease.done();
        if(health) {
            Query pin(db,"INSERT INTO isolatedSpawnHealthPlans VALUES(?,?,?,?,?)");
            pin.bind(1,s.roundKey);pin.bind(2,save->worldKey);pin.bind(3,save->storagePath);
            pin.bind(4,health->initial);pin.bind(5,health->maximum);pin.done();
        }
        if(shape) {
            Query pin(db,"INSERT INTO isolatedSpawnShapePlans VALUES(?,?,?)");
            pin.bind(1,s.roundKey);pin.bind(2,shape->widthSixteenths);pin.bind(3,shape->heightSixteenths);pin.done();
        }
        tx.commit();return Result::Ok;
    } catch(const std::runtime_error&) {return Result::StorageError;}
}
Result Encounters::spawn(const Spawn& s,bool reservedIsolatedSpawn,const SaveBinding* save,const SpawnHealthProof* health,
                          const SpawnShapePlan* observedShape) {
    if(!validSpawn(s)||(save&&(!validSave(*save)||save->worldKey==s.roundKey))||
       (health&&(!save||!reservedIsolatedSpawn||!validHealth(health->actual)||!health->entity||
                 !validRuntime(health->runtime)))||
       (observedShape&&(!health||!validShape(*observedShape))))return Result::Invalid;
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;Tx tx(db);Round stored;
        Query lease(db,"SELECT roundKey,spawnKey,templateKey,revision,entityType,reservedAt FROM isolatedSpawnAttempts "
                       "WHERE roundKey IN (?,?) OR spawnKey IN (?,?)");
        lease.bind(1,s.roundKey);lease.bind(2,s.spawnKey);lease.bind(3,s.roundKey);lease.bind(4,s.spawnKey);
        const bool reserved=lease.row();
        if(reserved!=reservedIsolatedSpawn)return Result::Denied;
        if(reserved&&(lease.text(0)!=s.roundKey||lease.text(1)!=s.spawnKey||lease.text(2)!=s.templateKey||
            lease.integer(3)!=s.templateRevision||lease.text(4)!=s.entityType||lease.integer(5)>s.observedAt))
            return Result::Conflict;
        {
            Query configured(db,"SELECT initialHp,maximumHp,worldKey,storagePath FROM isolatedSpawnHealthPlans WHERE roundKey=?");
            configured.bind(1,s.roundKey);
            const auto pinned=configured.row();
            if(pinned!=(health!=nullptr))return Result::Denied;
            if(pinned&&(SpawnHealthPlan{configured.integer(0),configured.integer(1)}!=health->actual||
               configured.text(2)!=save->worldKey||configured.text(3)!=save->storagePath))return Result::Conflict;
        }
        {
            Query configured(db,"SELECT widthSixteenths,heightSixteenths FROM isolatedSpawnShapePlans WHERE roundKey=?");
            configured.bind(1,s.roundKey);
            const auto pinned=configured.row();
            if(pinned!=(observedShape!=nullptr))return Result::Denied;
            if(pinned&&SpawnShapePlan{configured.integer(0),configured.integer(1)}!=*observedShape)return Result::Conflict;
        }
        if (find(db,s.roundKey,stored)) {
            if (stored.spawn!=s.spawnKey||stored.key!=s.templateKey||stored.rev!=s.templateRevision||
                stored.start!=s.observedAt||loadTemplate(db,stored.key,stored.rev).entityType!=s.entityType)
                return Result::Conflict;
            Query binding(db,"SELECT 1 FROM isolatedRoundWorlds WHERE roundKey=?");
            binding.bind(1,s.roundKey);
            // Scoped monitors never take over a prior registration, even with
            // identical timestamps. Legacy paths cannot backfill or erase scope.
            if(save||binding.row())return Result::Conflict;
            return Result::Ok;
        }
        const auto t=impl_->active.find({std::string(s.templateKey),s.templateRevision});
        if (t==impl_->active.end()||t->second.entityType!=s.entityType) return Result::Denied;
        Query existing(db,"SELECT 1 FROM rounds WHERE spawnKey=?");
        existing.bind(1,s.spawnKey);if(existing.row())return Result::Conflict;
        Query capacity(db,"SELECT count(*) FROM rounds WHERE state=0");
        if (!capacity.row()) return Result::StorageError;
        if (capacity.integer(0)>=maxOpenRounds) return Result::Limit;
        Query q(db,"INSERT INTO rounds(roundKey,spawnKey,templateKey,revision,startedAt,state) VALUES(?,?,?,?,?,0)");
        q.bind(1,s.roundKey);q.bind(2,s.spawnKey);q.bind(3,s.templateKey);q.bind(4,s.templateRevision);
        q.bind(5,s.observedAt);q.done();
        if(save) {
            Query binding(db,"INSERT INTO isolatedRoundWorlds VALUES(?,?,?)");
            binding.bind(1,s.roundKey);binding.bind(2,save->worldKey);binding.bind(3,save->storagePath);binding.done();
        }
        if(health) {
            Query proof(db,"INSERT INTO isolatedSpawnHealthProofs VALUES(?,?,?,?,?,?,?) "
                           "ON CONFLICT(worldKey,entityId) DO NOTHING");
            proof.bind(1,s.roundKey);proof.bind(2,save->worldKey);proof.bind(3,health->entity);
            proof.bind(4,health->runtime);proof.bind(5,s.observedAt);proof.bind(6,health->actual.initial);
            proof.bind(7,health->actual.maximum);proof.done();
            if(sqlite3_changes(db)!=1)return Result::Conflict;
        }
        if(observedShape) {
            Query proof(db,"INSERT INTO isolatedSpawnShapeProofs VALUES(?,?,?)");
            proof.bind(1,s.roundKey);proof.bind(2,observedShape->widthSixteenths);
            proof.bind(3,observedShape->heightSixteenths);proof.done();
        }
        tx.commit();return Result::Ok;
    } catch (const std::runtime_error&) {return Result::StorageError;}
}
SpawnShapeAudit Encounters::auditSpawnShape(std::string_view roundKey) const {
    if(!id(roundKey))return {Result::Invalid};
    std::lock_guard lock(impl_->mutex);
    try {
        Query q(impl_->db,"SELECT p.widthSixteenths,p.heightSixteenths,pf.widthSixteenths,pf.heightSixteenths,"
                   "h.verifiedAt,r.startedAt FROM isolatedSpawnShapePlans p "
                   "LEFT JOIN isolatedSpawnShapeProofs pf USING(roundKey) "
                   "LEFT JOIN isolatedSpawnHealthProofs h USING(roundKey) LEFT JOIN rounds r USING(roundKey) "
                   "WHERE p.roundKey=?");
        q.bind(1,roundKey);
        if(!q.row())return {Result::NotFound};
        const SpawnShapePlan requested{q.integer(0),q.integer(1)};
        if(!validShape(requested))return {};
        const auto verified=q.integer(4);
        if(!verified)return q.integer(2)||q.integer(5)?SpawnShapeAudit{}:SpawnShapeAudit{Result::Ok,requested,0};
        if(!timeValid(verified)||verified!=q.integer(5)||
           SpawnShapePlan{q.integer(2),q.integer(3)}!=requested)return {};
        return {Result::Ok,requested,verified};
    } catch(const std::runtime_error&) {return {};}
}
SpawnHealthAudit Encounters::auditSpawnHealth(std::string_view roundKey) const {
    if(!id(roundKey))return {Result::Invalid};
    std::lock_guard lock(impl_->mutex);
    try {
        Query q(impl_->db,"SELECT p.initialHp,p.maximumHp,p.worldKey,p.storagePath,a.reservedAt,"
                   "r.startedAt,w.worldKey,w.storagePath,v.actualHp,v.actualMaximum,v.worldKey,"
                   "v.verifiedAt,v.entityId,v.runtimeId FROM isolatedSpawnHealthPlans p "
                   "JOIN isolatedSpawnAttempts a USING(roundKey) LEFT JOIN rounds r USING(roundKey) "
                   "LEFT JOIN isolatedRoundWorlds w USING(roundKey) LEFT JOIN isolatedSpawnHealthProofs v USING(roundKey) "
                   "WHERE p.roundKey=?");
        q.bind(1,roundKey);
        if(!q.row())return {Result::NotFound};
        const SpawnHealthPlan requested{q.integer(0),q.integer(1)};
        if(!validHealth(requested)||!validSave({q.text(2),q.text(3)})||!timeValid(q.integer(4)))return {};
        const auto verified=q.integer(11);
        if(!verified)return q.integer(5)?SpawnHealthAudit{}:SpawnHealthAudit{Result::Ok,requested,0};
        if(!timeValid(verified)||verified<q.integer(4)||verified!=q.integer(5)||q.text(2)!=q.text(6)||
           q.text(3)!=q.text(7)||q.text(2)!=q.text(10)||!q.integer(12)||!validRuntime(q.text(13))||
           SpawnHealthPlan{q.integer(8),q.integer(9)}!=requested)return {};
        return {Result::Ok,requested,verified};
    } catch(const std::runtime_error&) {return {};}
}
Result Encounters::hits(std::string_view roundKey,std::span<const Hit> events) {
    if (!id(roundKey)||events.empty()||events.size()>maxHitsPerBatch) return Result::Invalid;
    for (const auto& hit:events)
        if (!id(hit.eventKey)||!id(hit.player)||hit.damage<=0||hit.damage>safeDamage||!timeValid(hit.observedAt)||
            (hit.source!=DamageSource::Direct&&hit.source!=DamageSource::OwnedProjectile)) return Result::Invalid;
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;Tx tx(db);Round stored;
        if (!find(db,roundKey,stored)) return Result::NotFound;
        if (stored.total<0 || stored.total>safeDamage) return Result::StorageError;
        I total=stored.total;
        I latestAt=stored.start;
        {
            Query latest(db,"SELECT max(observedAt) FROM hits WHERE roundKey=?");
            latest.bind(1,roundKey);
            if (!latest.row()) return Result::StorageError;
            if (latest.integer(0)>latestAt) latestAt=latest.integer(0);
        }
        for (const auto& hit:events) {
            Query replay(db,"SELECT roundKey,player,observedAt,damage,source FROM hits WHERE eventKey=?");
            replay.bind(1,hit.eventKey);
            if (replay.row()) {
                if (replay.text(0)!=roundKey||replay.text(1)!=hit.player||replay.integer(2)!=hit.observedAt||
                    replay.integer(3)!=hit.damage||replay.integer(4)!=static_cast<I>(hit.source))return Result::Conflict;
                continue;
            }
            // Exact replays above remain legal; a new observation cannot be
            // inserted before the last committed observation of this round.
            if (stored.state||hit.observedAt<latestAt) return Result::Conflict;
            latestAt=hit.observedAt;
            if (hit.damage>safeDamage-total) return Result::Limit;
            Query participant(db,"SELECT 1 FROM participants WHERE roundKey=? AND player=?");
            participant.bind(1,roundKey);participant.bind(2,hit.player);
            if (!participant.row()) {
                Query count(db,"SELECT count(*) FROM participants WHERE roundKey=?");
                count.bind(1,roundKey);if(!count.row())return Result::StorageError;
                if (count.integer(0)>=maxParticipants) return Result::Limit;
            }
            Query event(db,"INSERT INTO hits VALUES(?,?,?,?,?,?)");
            event.bind(1,hit.eventKey);event.bind(2,roundKey);event.bind(3,hit.player);event.bind(4,hit.observedAt);
            event.bind(5,hit.damage);event.bind(6,static_cast<I>(hit.source));event.done();
            Query sum(db,"INSERT INTO participants VALUES(?,?,?) ON CONFLICT(roundKey,player) DO UPDATE SET damage=damage+excluded.damage");
            sum.bind(1,roundKey);sum.bind(2,hit.player);sum.bind(3,hit.damage);sum.done();
            total+=hit.damage;
        }
        if (total!=stored.total) {
            Query q(db,"UPDATE rounds SET totalDamage=? WHERE roundKey=?");
            q.bind(1,total);q.bind(2,roundKey);q.done();
        }
        tx.commit();return Result::Ok;
    } catch (const std::runtime_error&) {return Result::StorageError;}
}
Result Encounters::finish(std::string_view roundKey,const Terminal& event,std::string_view operatorSpawn,
                          const CommissionHandoff* handoff) {
    if (!id(roundKey)||!id(event.eventKey)||!timeValid(event.observedAt)) return Result::Invalid;
    const auto killed=event.state==TerminalState::Killed;
    if(handoff&&(!killed||!validCommissionHandoff(*handoff)||handoff->defeatedAt>event.observedAt))
        return Result::Invalid;
    const bool byOperator=!operatorSpawn.empty();
    if(byOperator&&(killed||!id(operatorSpawn)))return Result::Invalid;
    if ((killed&&!id(event.fatalHit))||(!killed&&(event.state!=TerminalState::Aborted||!event.fatalHit.empty())))
        return Result::Invalid;
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;Tx tx(db);Round round;
        if (!find(db,roundKey,round)) return Result::NotFound;
        if (event.observedAt<round.start||(byOperator&&round.spawn!=operatorSpawn))return Result::Conflict;
        if (round.total<0 || round.total>safeDamage) return Result::StorageError;
        if (round.state) {
            CommissionHandoff stored;
            const auto hasHandoff=findHandoff(db,roundKey,stored);
            if(hasHandoff!=(handoff!=nullptr)||(hasHandoff&&stored!=*handoff))return Result::Conflict;
            Query closed(db,"SELECT 1 FROM isolatedRoundClosures WHERE roundKey=?");
            closed.bind(1,roundKey);
            if(closed.row())return Result::Conflict; // Only the same recovery request can replay this disposition.
            Query cause(db,"SELECT spawnKey,terminalKey,observedAt FROM operatorAborts WHERE roundKey=?");
            cause.bind(1,roundKey);
            const bool recordedOperator=cause.row();
            if(recordedOperator!=byOperator||
               (recordedOperator&&(cause.text(0)!=operatorSpawn||cause.text(1)!=event.eventKey||
                                    cause.integer(2)!=event.observedAt)))return Result::Conflict;
            return round.state==static_cast<I>(event.state)&&round.terminal==event.eventKey&&
                   round.end==event.observedAt&&round.fatalHit==event.fatalHit ? Result::Ok:Result::Conflict;
        }
        Query replay(db,"SELECT 1 FROM rounds WHERE terminalKey=?");
        replay.bind(1,event.eventKey);if(replay.row())return Result::Conflict;
        // The worker applies hits in observation order. Equal millisecond
        // timestamps are ordered by their insertion sequence (SQLite rowid).
        Query last(db,"SELECT observedAt,eventKey FROM hits WHERE roundKey=? "
                      "ORDER BY observedAt DESC,rowid DESC LIMIT 1");
        last.bind(1,roundKey);
        const bool hasLast=last.row();
        const auto lastAt=hasLast?last.integer(0):0;
        const auto lastKey=hasLast?last.text(1):std::string{};
        if (lastAt>event.observedAt) return Result::Conflict;
        if (killed) {
            const auto policy=loadTemplate(db,round.key,round.rev);
            Query fatal(db,"SELECT player,observedAt,source FROM hits WHERE eventKey=? AND roundKey=?");
            fatal.bind(1,event.fatalHit);fatal.bind(2,roundKey);
            if (!fatal.row()||fatal.integer(1)!=lastAt||lastKey!=event.fatalHit||round.total<=0)
                return Result::Conflict;
            const auto killer=fatal.text(0);
            if(handoff) {
                Query world(db,"SELECT worldKey FROM isolatedRoundWorlds WHERE roundKey=?");
                world.bind(1,roundKey);
                if(!world.row()||world.text(0)!=handoff->world||handoff->killer!=killer||
                   handoff->defeatedAt<round.start||handoff->defeatedAt>fatal.integer(1)||
                   fatal.integer(2)!=static_cast<I>(DamageSource::Direct))return Result::Denied;
                Query insert(db,"INSERT INTO encounterCommissionHandoffs VALUES(?,?,?,?,?,?) "
                                "ON CONFLICT(worldKey,victimKey) DO NOTHING");
                insert.bind(1,roundKey);insert.bind(2,handoff->world);insert.bind(3,handoff->victim);
                insert.bind(4,handoff->killer);insert.bind(5,handoff->defeatedAt);insert.bind(6,handoff->pins);insert.done();
                if(sqlite3_changes(db)!=1)return Result::Conflict;
            }
            Query rows(db,"SELECT player,damage FROM participants WHERE roundKey=? ORDER BY player");
            rows.bind(1,roundKey);
            while (rows.row()) {
                const auto player=rows.text(0);
                const auto damage=rows.integer(1);
                if (damage<policy.minDamage||damage>round.total||
                    (policy.mode==Mode::FinalHit&&player!=killer)||
                    (policy.mode==Mode::DamageShare&&damage*1000<round.total*policy.minShare)||
                    !reserveAllowed(db,policy,player,event.observedAt)) continue;
                Query award(db,"INSERT INTO rewardRequests VALUES(?,?,?,?,?,?,?,?,'pending_authorization')");
                award.bind(1,roundKey);award.bind(2,player);award.bind(3,round.key);award.bind(4,event.observedAt);
                award.bind(5,policy.reward.coinMinor);award.bind(6,policy.reward.reputation);
                award.bind(7,policy.reward.itemKey);award.bind(8,policy.reward.itemCount);award.done();
                Query ref(db,"INSERT INTO rewardClaimRefs VALUES(?,?,lower(hex(randomblob(16))))");
                ref.bind(1,roundKey);ref.bind(2,player);ref.done();
            }
            Query terminal(db,"UPDATE rounds SET terminalKey=?,endedAt=?,state=1,fatalHit=? WHERE roundKey=?");
            terminal.bind(1,event.eventKey);terminal.bind(2,event.observedAt);
            terminal.bind(3,event.fatalHit);terminal.bind(4,roundKey);terminal.done();
        } else {
            Query terminal(db,"UPDATE rounds SET terminalKey=?,endedAt=?,state=2 WHERE roundKey=?");
            terminal.bind(1,event.eventKey);terminal.bind(2,event.observedAt);terminal.bind(3,roundKey);terminal.done();
            if(byOperator) {
                Query disposition(db,"INSERT INTO operatorAborts VALUES(?,?,?,?)");
                disposition.bind(1,roundKey);disposition.bind(2,operatorSpawn);disposition.bind(3,event.eventKey);
                disposition.bind(4,event.observedAt);disposition.done();
            }
        }
        tx.commit();return Result::Ok;
    } catch (const std::runtime_error&) {return Result::StorageError;}
}
Result Encounters::readCommissionHandoff(std::string_view roundKey,const SaveBinding& save,CommissionHandoff& out) const {
    if(!id(roundKey)||!validSave(save))return Result::Invalid;
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;
        Query q(db,"SELECT r.state,r.endedAt,w.worldKey,w.storagePath,h.player,r.startedAt,h.observedAt,h.source FROM rounds r "
                   "JOIN isolatedRoundWorlds w USING(roundKey) JOIN hits h ON h.eventKey=r.fatalHit "
                   "AND h.roundKey=r.roundKey WHERE r.roundKey=?");
        q.bind(1,roundKey);
        if(!q.row())return Result::NotFound;
        if(q.integer(0)!=static_cast<I>(TerminalState::Killed)||q.text(2)!=save.worldKey||
           q.text(3)!=save.storagePath)return Result::Denied;
        CommissionHandoff candidate;
        if(!findHandoff(db,roundKey,candidate))return Result::NotFound;
        if(candidate.world!=save.worldKey||candidate.killer!=q.text(4)||candidate.defeatedAt<q.integer(5)||
           candidate.defeatedAt>q.integer(6)||q.integer(6)>q.integer(1)||q.integer(7)!=static_cast<I>(DamageSource::Direct))
            return Result::StorageError;
        out=std::move(candidate);return Result::Ok;
    } catch(const std::runtime_error&) {return Result::StorageError;}
}
Result Encounters::closeUnmonitored(const Spawn& selection,const SaveBinding& save,std::string_view terminalKey) {
    if(!validSpawn(selection)||!validSave(save)||save.worldKey==selection.roundKey||
       !namespacedClose(selection,terminalKey))return Result::Invalid;
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;Tx tx(db);Round round;
        if(!find(db,selection.roundKey,round))return Result::NotFound; // Unbound reservations stay consumed.
        {
            Query binding(db,"SELECT worldKey,storagePath FROM isolatedRoundWorlds WHERE roundKey=?");
            binding.bind(1,selection.roundKey);
            if(!binding.row()||binding.text(0)!=save.worldKey||binding.text(1)!=save.storagePath)
                return Result::Denied;
        }
        if(round.spawn!=selection.spawnKey||round.key!=selection.templateKey||round.rev!=selection.templateRevision||
           loadTemplate(db,round.key,round.rev).entityType!=selection.entityType)return Result::Conflict;
        if(round.state) {
            Query recorded(db,"SELECT spawnKey,terminalKey,closedAt FROM isolatedRoundClosures WHERE roundKey=?");
            recorded.bind(1,selection.roundKey);
            return round.state==static_cast<I>(TerminalState::Aborted)&&round.fatalHit.empty()&&
                   round.terminal==terminalKey&&recorded.row()&&recorded.text(0)==round.spawn&&
                   recorded.text(1)==terminalKey&&recorded.integer(2)==round.end&&timeValid(round.end)
                   ?Result::Ok:Result::Conflict;
        }
        const auto at=selection.observedAt;
        if(!timeValid(round.start)||at<round.start||round.end||!round.terminal.empty()||!round.fatalHit.empty())
            return Result::Conflict;
        {
            Query conflicts(db,"SELECT 1 FROM rounds WHERE terminalKey=? UNION ALL "
                               "SELECT 1 FROM hits WHERE roundKey=? AND observedAt>? UNION ALL "
                               "SELECT 1 FROM rewardRequests WHERE roundKey=? UNION ALL "
                               "SELECT 1 FROM operatorAborts WHERE roundKey=? LIMIT 1");
            conflicts.bind(1,terminalKey);conflicts.bind(2,selection.roundKey);conflicts.bind(3,at);
            conflicts.bind(4,selection.roundKey);conflicts.bind(5,selection.roundKey);
            if(conflicts.row())return Result::Conflict;
        }
        Query close(db,"UPDATE rounds SET terminalKey=?,endedAt=?,state=2 WHERE roundKey=? AND state=0");
        close.bind(1,terminalKey);close.bind(2,at);close.bind(3,selection.roundKey);close.done();
        if(sqlite3_changes(db)!=1)return Result::Conflict;
        Query journal(db,"INSERT INTO isolatedRoundClosures VALUES(?,?,?,?)");
        journal.bind(1,selection.roundKey);journal.bind(2,round.spawn);journal.bind(3,terminalKey);journal.bind(4,at);journal.done();
        tx.commit();return Result::Ok;
    } catch(const std::runtime_error&) {return Result::StorageError;}
}
EncounterAudit Encounters::audit(std::string_view roundKey) const {
    if(!id(roundKey))return {Result::Invalid,{},0,0,0,0,{}};
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;
        Query lease(db,"SELECT spawnKey,templateKey,revision,entityType,reservedAt FROM isolatedSpawnAttempts WHERE roundKey=?");
        lease.bind(1,roundKey);
        const bool reserved=lease.row();
        Round round;
        const bool bound=find(db,roundKey,round);
        if(!reserved&&!bound)return {Result::NotFound,{},0,0,0,0,{}};
        const auto key=bound?round.key:lease.text(1);
        const auto revision=bound?round.rev:lease.integer(2);
        const auto policy=loadTemplate(db,key,revision);
        const auto reservedAt=reserved?lease.integer(4):0;
        if(reserved&&(!timeValid(reservedAt)||!id(lease.text(0))||lease.text(3)!=policy.entityType||
           (bound&&(round.spawn!=lease.text(0)||round.key!=lease.text(1)||round.rev!=lease.integer(2)||
                    round.start<reservedAt))))return {};
        if(!bound)return {Result::Ok,AuditState::ReservedUnbound,reservedAt,0,0,revision,policy.entityType};
        if(!id(round.spawn)||!timeValid(round.start))return {};
        Query disposition(db,"SELECT spawnKey,terminalKey,observedAt FROM operatorAborts WHERE roundKey=?");
        disposition.bind(1,roundKey);
        const bool explicitAbort=disposition.row();
        if(explicitAbort&&(round.state!=static_cast<I>(TerminalState::Aborted)||disposition.text(0)!=round.spawn||
           disposition.text(1)!=round.terminal||disposition.integer(2)!=round.end))return {};
        Query recovery(db,"SELECT c.spawnKey,c.terminalKey,c.closedAt,w.worldKey,w.storagePath "
                          "FROM isolatedRoundClosures c JOIN isolatedRoundWorlds w USING(roundKey) WHERE c.roundKey=?");
        recovery.bind(1,roundKey);
        const bool recovered=recovery.row();
        if(recovered&&(explicitAbort||round.state!=static_cast<I>(TerminalState::Aborted)||
           recovery.text(0)!=round.spawn||recovery.text(1)!=round.terminal||recovery.integer(2)!=round.end||
           !validSave({recovery.text(3),recovery.text(4)})))return {};
        if(!round.state) {
            if(round.end||!round.terminal.empty()||!round.fatalHit.empty())return {};
            return {Result::Ok,AuditState::Active,reservedAt,round.start,0,revision,policy.entityType};
        }
        if(!id(round.terminal)||!timeValid(round.end)||round.end<round.start)return {};
        auto state=AuditState::Aborted;
        if(round.state==static_cast<I>(TerminalState::Killed)) {
            Query fatal(db,"SELECT 1 FROM hits WHERE eventKey=? AND roundKey=? AND observedAt BETWEEN ? AND ?");
            fatal.bind(1,round.fatalHit);fatal.bind(2,roundKey);fatal.bind(3,round.start);fatal.bind(4,round.end);
            if(!id(round.fatalHit)||!fatal.row())return {};
            state=AuditState::Killed;
        } else if(round.state==static_cast<I>(TerminalState::Aborted)&&round.fatalHit.empty()) {
            if(recovered)state=AuditState::OperatorClosedUnmonitored;
            else if(explicitAbort)state=AuditState::OperatorAborted;
        } else return {};
        return {Result::Ok,state,reservedAt,round.start,round.end,revision,policy.entityType};
    } catch(const std::runtime_error&) {return {};}
}
namespace {
// Keep the listing and the write decision on the same authoritative evidence.
// LEFT JOINs deliberately expose a broken relation as failure rather than
// silently treating a row as absent or as confirmed.
constexpr const char* pendingFacts=
    "SELECT rr.queuedAt, r.endedAt, r.revision, t.mode, t.minDamage, t.minShare,"
    " p.damage, r.totalDamage, rr.coinMinor, rr.reputation, rr.itemCount,"
    " r.state=1 AND r.templateKey=rr.templateKey AND p.player IS NOT NULL AND h.eventKey IS NOT NULL,"
    " rr.coinMinor=t.coinMinor AND rr.reputation=t.reputation AND rr.itemKey=t.itemKey AND rr.itemCount=t.itemCount,"
    " h.player=rr.player, refs.claimRef, consent.confirmedAt, rr.roundKey,"
    " r.spawnKey,r.terminalKey,r.fatalHit,r.templateKey,rr.itemKey,consent.requestKey"
    " FROM rewardRequests rr"
    " LEFT JOIN rounds r ON r.roundKey=rr.roundKey"
    " LEFT JOIN bossTemplates t ON t.templateKey=r.templateKey AND t.revision=r.revision"
    " LEFT JOIN participants p ON p.roundKey=r.roundKey AND p.player=rr.player"
    " LEFT JOIN hits h ON h.eventKey=r.fatalHit AND h.roundKey=r.roundKey"
    " AND h.observedAt BETWEEN r.startedAt AND r.endedAt AND h.source IN (1,2)"
    " LEFT JOIN rewardClaimRefs refs ON refs.roundKey=rr.roundKey AND refs.player=rr.player"
    " LEFT JOIN rewardConsent consent ON consent.roundKey=rr.roundKey AND consent.player=rr.player"
    " WHERE rr.player=? AND rr.state='pending_authorization' AND (?='' OR refs.claimRef=?)"
    " ORDER BY rr.queuedAt DESC,rr.roundKey ASC LIMIT ?";
void arguments(Query& q,std::string_view player,std::string_view ref,I limit) {
    q.bind(1,player);q.bind(2,ref);q.bind(3,ref);q.bind(4,limit);
}
std::optional<PendingRewardView> verifiedReward(Query& rows) {
    const auto mode=static_cast<Mode>(rows.integer(3));
    const auto at=rows.integer(0),revision=rows.integer(2),damage=rows.integer(6),allDamage=rows.integer(7);
    const auto minimumDamage=rows.integer(4),minimumShare=rows.integer(5);
    const auto coin=rows.integer(8),rep=rows.integer(9),items=rows.integer(10);
    const auto ref=rows.text(14);
    const auto confirmed=rows.integer(15);
    if(!rows.integer(11)||!rows.integer(12)||!timeValid(at)||at!=rows.integer(1)||revision<=0||
       minimumDamage<=0||damage<minimumDamage||allDamage<damage||allDamage>safeDamage||
       coin<0||rep<0||items<0||(!coin&&!rep&&!items)||!id(ref)||
       (confirmed&&(!timeValid(confirmed)||confirmed<at)))return {};
    if(mode==Mode::FinalHit) {
        if(minimumShare!=0||!rows.integer(13))return {};
    } else if(mode==Mode::DamageShare) {
        if(minimumShare<1||minimumShare>1000||damage*1000<allDamage*minimumShare)return {};
    } else return {};
    return PendingRewardView{at,revision,damage,mode,coin,rep,items,ref,confirmed};
}
struct FrozenReward {
    PendingRewardView proof;
    std::string round,spawn,terminal,fatal,templateKey,confirmationKey;
    Reward amount;
};
FrozenReward frozenReward(Query& row,const PendingRewardView& proof) {
    FrozenReward facts{proof,row.text(16),row.text(17),row.text(18),row.text(19),row.text(20),
        row.text(22),{proof.coinMinor,proof.reputation,row.text(21),proof.itemCount}};
    const auto& item=facts.amount;
    if(!id(facts.round)||!id(facts.spawn)||!id(facts.terminal)||!id(facts.fatal)||
       !resourceKey(facts.templateKey)||
       (proof.confirmedAt?!id(facts.confirmationKey):!facts.confirmationKey.empty())||
       (item.itemCount?(!resourceKey(item.itemKey,true)||item.itemCount>INT32_MAX):!item.itemKey.empty()))
        throw std::runtime_error("Invalid frozen reward facts");
    return facts;
}
struct FoundReview {
    RewardReview view;
    std::string reviewer,approvalKey;
    I reviewedAt{},approvedAt{},approvalRoleRevision{};
};
FoundReview findReview(sqlite3* db,const FrozenReward& f,std::string_view player) {
    Query plan(db,"SELECT planKey,claimRef,spawnKey,terminalKey,fatalHit,templateKey,revision,coinMinor,reputation,"
                  "itemKey,itemCount,consentKey,confirmedAt,reviewer,reviewedAt FROM rewardPlans WHERE roundKey=? AND player=?");
    plan.bind(1,f.round);plan.bind(2,player);
    FoundReview out;
    out.view.status=Result::Ok;
    if(!plan.row())return out;
    out.view.planKey=plan.text(0);
    out.reviewer=plan.text(13);
    out.reviewedAt=plan.integer(14);
    if(!id(out.view.planKey)||!id(out.reviewer)||!timeValid(out.reviewedAt)||!f.proof.confirmedAt||
       out.reviewedAt<f.proof.confirmedAt||plan.text(1)!=f.proof.claimRef||plan.text(2)!=f.spawn||
       plan.text(3)!=f.terminal||plan.text(4)!=f.fatal||plan.text(5)!=f.templateKey||plan.integer(6)!=f.proof.templateRevision||
       Reward{plan.integer(7),plan.integer(8),plan.text(9),plan.integer(10)}!=f.amount||
       plan.text(11)!=f.confirmationKey||plan.integer(12)!=f.proof.confirmedAt)
        throw std::runtime_error("Reviewed reward is not the original confirmed plan");
    out.view.templateKey=f.templateKey;out.view.revision=f.proof.templateRevision;out.view.reward=f.amount;
    Query decisions(db,"SELECT decision,reviewer,requestKey,decidedAt,roleRevision FROM rewardDecisions "
                       "WHERE planKey=? ORDER BY decision");
    decisions.bind(1,out.view.planKey);
    auto previous=out.reviewedAt;
    while(decisions.row()) {
        const auto decision=decisions.integer(0),at=decisions.integer(3);
        if(decision!=static_cast<I>(out.view.decision)+1||decision>static_cast<I>(RewardDecision::Revoked)||
           decisions.text(1)!=out.reviewer||!id(decisions.text(2))||!timeValid(at)||at<previous||decisions.integer(4)<=0)
            throw std::runtime_error("Invalid reward decision history");
        out.view.decision=static_cast<RewardDecision>(decision);
        out.view.decidedAt=previous=at;
        if(out.view.decision==RewardDecision::Approved) {
            out.approvalKey=decisions.text(2);
            out.approvedAt=at;
            out.approvalRoleRevision=decisions.integer(4);
        }
    }
    return out;
}
RewardReview reviewFailure(Result status) {
    RewardReview result;
    result.status=status;
    return result;
}
RewardPreparation preparationFailure(Result status) {
    RewardPreparation result;
    result.status=status;
    return result;
}
RewardDispatch dispatchFailure(Result status) {
    RewardDispatch out;out.status=status;return out;
}
RewardItemDispatch itemFailure(Result status) {
    RewardItemDispatch out;out.status=status;return out;
}
bool digest(std::string_view hex) {
    return hex.size()==64&&hex.find_first_not_of("0123456789abcdef")==hex.npos;
}
RewardItemDispatch findItem(sqlite3* db,const FrozenReward& f,const FoundReview& r,std::string_view claimant) {
    auto out=itemFailure(Result::Ok);
    if(r.view.planKey.empty())return out;
    Query q(db,"SELECT p.orderKey,p.roundKey,p.worldKey,p.player,p.approvalKey,p.requestKey,p.preparedAt,p.itemKey,"
               "p.quantity,w.worldKey,w.storagePath,coalesce(d.deliveryId,0),coalesce(l.lockedAt,0),"
               "coalesce(s.attempt,0),coalesce(s.slot,0),coalesce(s.reviewedAt,0),s.beforeHash,s.afterHash,s.proofDigest "
               "FROM rewardItemPreparations p LEFT JOIN isolatedRoundWorlds w ON w.roundKey=p.roundKey "
               "LEFT JOIN rewardItemParcelLinks d USING(orderKey) LEFT JOIN rewardItemDispatchLocks l USING(orderKey) "
               "LEFT JOIN rewardItemSavedProofs s USING(orderKey) WHERE p.planKey=?");
    q.bind(1,r.view.planKey);
    if(!q.row())return out;
    out.orderKey=q.text(0);out.planKey=r.view.planKey;out.approvalKey=q.text(4);out.templateKey=f.templateKey;
    out.revision=f.proof.templateRevision;out.itemKey=q.text(7);out.quantity=q.integer(8);
    out.preparedAt=q.integer(6);
    out.requiresWallet=f.amount.coinMinor||f.amount.reputation;
    if(!id(out.orderKey)||q.text(1)!=f.round||q.text(2)!=q.text(9)||!validSave({q.text(9),q.text(10)})||
       q.text(3)!=claimant||!id(r.approvalKey)||out.approvalKey!=r.approvalKey||!id(q.text(5))||
       !timeValid(q.integer(6))||q.integer(6)<r.approvedAt||out.itemKey!=f.amount.itemKey||
       !out.itemKey.starts_with("minecraft:")||out.quantity!=f.amount.itemCount||out.quantity<1||out.quantity>64||
       r.view.decision==RewardDecision::None)throw std::runtime_error("Invalid original item reward");
    out.deliveryId=q.integer(11);out.lockedAt=q.integer(12);
    out.state=r.view.decision==RewardDecision::Revoked?PreparationState::Voided:PreparationState::Unposted;
    if(out.lockedAt) {
        if(out.state!=PreparationState::Unposted||out.deliveryId<=0||!timeValid(out.lockedAt)||out.lockedAt<q.integer(6))
            throw std::runtime_error("Invalid original item lock");
        out.state=PreparationState::Locked;
    }
    if(q.integer(13)) {
        out.proof={q.integer(13),q.integer(14),q.integer(15),q.text(16),q.text(17),q.text(18)};
        const auto& p=out.proof;
        if(out.state!=PreparationState::Locked||p.attempt!=1||p.slot<0||p.slot>35||
           !timeValid(p.reviewedAt)||p.reviewedAt<out.lockedAt||!digest(p.beforeHash)||!digest(p.afterHash)||
           !digest(p.digest)||p.beforeHash==p.afterHash)throw std::runtime_error("Invalid saved item receipt");
        out.state=PreparationState::Posted;
    }
    return out;
}
void findDispatchProof(sqlite3* db,std::string_view orderKey,RewardDispatch& d,I preparedAt) {
    Query q(db,"SELECT l.lockedAt,r.coreOrder,r.coreReceipt,r.postedAt,r.coinMinor,r.reputation "
               "FROM rewardDispatchLocks l LEFT JOIN rewardDispatchReceipts r USING(orderKey) WHERE l.orderKey=?");
    q.bind(1,orderKey);
    if(!q.row())return;
    d.lockedAt=q.integer(0);
    if(d.state!=PreparationState::Unposted||!timeValid(d.lockedAt)||d.lockedAt<preparedAt)
        throw std::runtime_error("Invalid original reward dispatch lock");
    d.state=PreparationState::Locked;
    if(q.text(1).empty())return;
    d.receipt={q.text(1),q.text(2),q.integer(3),q.integer(4),q.integer(5)};
    if(!id(d.receipt.orderKey)||!id(d.receipt.receiptKey)||!timeValid(d.receipt.postedAt)||
       d.receipt.postedAt<d.lockedAt||d.receipt.coinMinor!=d.coinMinor||d.receipt.reputation!=d.reputation)
        throw std::runtime_error("Invalid Core reward receipt");
    d.state=PreparationState::Posted;
}
RewardPreparation findPreparation(sqlite3* db,const FrozenReward& facts,const FoundReview& review,
                                  std::string_view player) {
    auto out=preparationFailure(Result::Ok);
    if(review.view.planKey.empty())return out;
    Query q(db,"SELECT p.orderKey,p.roundKey,p.worldKey,p.player,p.approvalKey,p.approvalRoleRevision,p.requestKey,"
               "p.preparedAt,p.coinMinor,p.reputation,w.worldKey,w.storagePath FROM rewardPreparations p "
               "LEFT JOIN isolatedRoundWorlds w ON w.roundKey=p.roundKey WHERE p.planKey=?");
    q.bind(1,review.view.planKey);
    if(!q.row())return out;
    out.orderKey=q.text(0);out.preparedAt=q.integer(7);
    if(!id(out.orderKey)||q.text(1)!=facts.round||q.text(2)!=q.text(10)||
       !validSave({q.text(10),q.text(11)})||q.text(3)!=player||!id(review.approvalKey)||
       q.text(4)!=review.approvalKey||q.integer(5)!=review.approvalRoleRevision||!id(q.text(6))||
       !timeValid(out.preparedAt)||out.preparedAt<review.approvedAt||
       q.integer(8)!=facts.amount.coinMinor||q.integer(9)!=facts.amount.reputation||
       review.view.decision==RewardDecision::None)
        throw std::runtime_error("Prepared order does not match its original reward authority");
    if(facts.amount.itemCount) {
        const auto items=findItem(db,facts,review,player);
        if(items.orderKey!=out.orderKey||!items.requiresWallet)
            throw std::runtime_error("Mixed reward lost its original item leg");
    }
    // No independent live flag can outlast a revoked approval.
    out.state=review.view.decision==RewardDecision::Revoked?PreparationState::Voided:PreparationState::Unposted;
    return out;
}
bool validSelection(const RewardDispatchSelection& s) {
    return id(s.player)&&id(s.claimRef)&&id(s.round)&&validSave(s.save);
}
RewardDispatch resolveDispatch(sqlite3* db,const RewardDispatchSelection& s) {
    FrozenReward facts;
    {
        Query rows(db,pendingFacts);arguments(rows,s.player,s.claimRef,1);
        if(!rows.row())return dispatchFailure(Result::NotFound);
        const auto proof=verifiedReward(rows);
        if(!proof||proof->claimRef!=s.claimRef)return {};
        facts=frozenReward(rows,*proof);
    }
    if(facts.round!=s.round)return dispatchFailure(Result::Denied);
    {
        Query scope(db,"SELECT worldKey,storagePath FROM isolatedRoundWorlds WHERE roundKey=?");
        scope.bind(1,facts.round);
        if(!scope.row()||scope.text(0)!=s.save.worldKey||scope.text(1)!=s.save.storagePath)return dispatchFailure(Result::Denied);
    }
    const auto review=findReview(db,facts,s.player);
    const auto prepared=findPreparation(db,facts,review,s.player);
    if(prepared.state!=PreparationState::Unposted)return dispatchFailure(Result::Denied);
    RewardDispatch result{Result::Ok,prepared.state,prepared.orderKey,review.view.planKey,facts.templateKey,
                          facts.proof.templateRevision,facts.amount.coinMinor,facts.amount.reputation,0,{}};
    result.requiresItem=facts.amount.itemCount>0;
    findDispatchProof(db,prepared.orderKey,result,prepared.preparedAt);
    return result;
}
RewardItemDispatch resolveItemDispatch(sqlite3* db,const RewardDispatchSelection& s) {
    FrozenReward facts;
    {
        Query rows(db,pendingFacts);arguments(rows,s.player,s.claimRef,1);
        if(!rows.row())return itemFailure(Result::NotFound);
        const auto proof=verifiedReward(rows);
        if(!proof||proof->claimRef!=s.claimRef)return {};
        facts=frozenReward(rows,*proof);
    }
    if(facts.round!=s.round)return itemFailure(Result::Denied);
    {
        Query scope(db,"SELECT worldKey,storagePath FROM isolatedRoundWorlds WHERE roundKey=?");
        scope.bind(1,facts.round);
        if(!scope.row()||scope.text(0)!=s.save.worldKey||scope.text(1)!=s.save.storagePath)return itemFailure(Result::Denied);
    }
    const auto review=findReview(db,facts,s.player);
    auto item=findItem(db,facts,review,s.player);
    if(item.state==PreparationState::None||item.state==PreparationState::Voided)return itemFailure(Result::Denied);
    if(item.requiresWallet) {
        const auto wallet=resolveDispatch(db,s);
        if(wallet.status!=Result::Ok||wallet.orderKey!=item.orderKey)return {};
        if(wallet.state==PreparationState::Posted)item.coreReceipt=wallet.receipt.receiptKey;
        else if(item.lockedAt)return {};
    }
    return item;
}
} // namespace

PendingRewards Encounters::pending(std::string_view player) const {
    if(!id(player))return {Result::Invalid,0,{}};
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;
        PendingRewards result{Result::Ok,0,{}};
        {
            Query total(db,"SELECT count(*) FROM rewardRequests WHERE player=? AND state='pending_authorization'");
            total.bind(1,player);
            if(!total.row())return {};
            result.total=total.integer(0);
        }
        if(!result.total)return result;
        Query rows(db,pendingFacts);
        arguments(rows,player,"",static_cast<I>(pendingRewardLimit));
        result.latest.reserve(pendingRewardLimit);
        while(rows.row()) {
            auto candidate=verifiedReward(rows);
            if(!candidate)return {};
            const auto facts=frozenReward(rows,*candidate);
            const auto review=findReview(db,facts,player);
            candidate->decision=review.view.decision;
            const auto prepared=findPreparation(db,facts,review,player);
            RewardDispatch payout;
            payout.state=prepared.state;payout.coinMinor=facts.amount.coinMinor;payout.reputation=facts.amount.reputation;
            if(!prepared.orderKey.empty())findDispatchProof(db,prepared.orderKey,payout,prepared.preparedAt);
            candidate->preparation=payout.state;
            candidate->itemPreparation=findItem(db,facts,review,player).state;
            result.latest.push_back(std::move(*candidate));
        }
        const auto expected=result.total<static_cast<I>(pendingRewardLimit)?
            result.total:static_cast<I>(pendingRewardLimit);
        if(static_cast<I>(result.latest.size())!=expected)return {};
        return result;
    } catch(const std::runtime_error&) {return {};}
}
RewardConsent Encounters::confirmReward(std::string_view player,std::string_view ref,
                                        std::string_view requestKey,I now) {
    if(!id(player)||!id(ref)||!id(requestKey)||!timeValid(now))return {Result::Invalid,0,false};
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;Tx tx(db);
        std::string roundKey;
        PendingRewardView qualified;
        {
            Query rows(db,pendingFacts);
            arguments(rows,player,ref,1);
            // A missing code and someone else's code give exactly the same result.
            if(!rows.row())return {Result::NotFound,0,false};
            auto candidate=verifiedReward(rows);
            if(!candidate||candidate->claimRef!=ref)return {};
            qualified=std::move(*candidate);
            roundKey=rows.text(16);
            if(!id(roundKey))return {};
        }
        {
            Query replay(db,"SELECT roundKey FROM rewardConsentActions WHERE player=? AND requestKey=?");
            replay.bind(1,player);replay.bind(2,requestKey);
            if(replay.row()) {
                if(replay.text(0)!=roundKey)return {Result::Conflict,0,false};
                if(!qualified.confirmedAt)return {};
                return {Result::Ok,qualified.confirmedAt,true};
            }
        }
        // Per qualified record, a fresh invocation confirming the same record
        // still returns the original receipt; remember what this key selected.
        const bool confirmed=qualified.confirmedAt!=0;
        if(!confirmed) {
            if(now<qualified.queuedAt)return {Result::Conflict,0,false};
            Query save(db,"INSERT INTO rewardConsent VALUES(?,?,?,?)");
            save.bind(1,roundKey);save.bind(2,player);save.bind(3,requestKey);save.bind(4,now);save.done();
        }
        Query request(db,"INSERT INTO rewardConsentActions VALUES(?,?,?)");
        request.bind(1,player);request.bind(2,requestKey);request.bind(3,roundKey);request.done();
        tx.commit();
        return {Result::Ok,confirmed?qualified.confirmedAt:now,confirmed};
    } catch(const std::runtime_error&) {return {};}
}
RewardReview Encounters::reviewReward(std::string_view owner,std::string_view ref,I now) {
    if(!id(owner)||!id(ref)||!timeValid(now))return reviewFailure(Result::Invalid);
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;Tx tx(db);
        std::string player;
        {
            Query lookup(db,"SELECT player FROM rewardClaimRefs WHERE claimRef=?");
            lookup.bind(1,ref);
            if(!lookup.row())return reviewFailure(Result::NotFound);
            player=lookup.text(0);
            if(!id(player))return {};
        }
        FrozenReward facts;
        {
            Query rows(db,pendingFacts);arguments(rows,player,ref,1);
            if(!rows.row())return {};
            const auto proof=verifiedReward(rows);
            if(!proof||proof->claimRef!=ref)return {};
            if(!proof->confirmedAt)return reviewFailure(Result::NotFound);
            if(now<proof->confirmedAt)return reviewFailure(Result::Conflict);
            facts=frozenReward(rows,*proof);
        }
        const auto existing=findReview(db,facts,player);
        if(!existing.view.planKey.empty()) {
            if(existing.reviewer!=owner)return reviewFailure(Result::Denied);
            return existing.view;
        }
        Query insert(db,"INSERT INTO rewardPlans(planKey,roundKey,player,claimRef,spawnKey,terminalKey,fatalHit,"
                        "templateKey,revision,coinMinor,reputation,itemKey,itemCount,consentKey,confirmedAt,reviewer,reviewedAt)"
                        " VALUES(lower(hex(randomblob(16))),?1,?2,?3,?4,?5,?6,?7,?8,?9,?10,?11,?12,?13,?14,?15,?16)");
        insert.bind(1,facts.round);insert.bind(2,player);insert.bind(3,ref);insert.bind(4,facts.spawn);
        insert.bind(5,facts.terminal);insert.bind(6,facts.fatal);insert.bind(7,facts.templateKey);
        insert.bind(8,facts.proof.templateRevision);insert.bind(9,facts.amount.coinMinor);insert.bind(10,facts.amount.reputation);
        insert.bind(11,facts.amount.itemKey);insert.bind(12,facts.amount.itemCount);insert.bind(13,facts.confirmationKey);
        insert.bind(14,facts.proof.confirmedAt);insert.bind(15,owner);insert.bind(16,now);insert.done();
        const auto saved=findReview(db,facts,player);
        if(saved.view.planKey.empty()||saved.reviewer!=owner)return {};
        tx.commit();
        return saved.view;
    } catch(const std::runtime_error&) {return {};}
}
RewardReview Encounters::decideReward(std::string_view owner,std::string_view planKey,std::string_view requestKey,
                                      RewardDecision decision,I roleRevision,I now) {
    if(!id(owner)||!id(planKey)||!id(requestKey)||roleRevision<=0||!timeValid(now)||
       (decision!=RewardDecision::Approved&&decision!=RewardDecision::Revoked))return reviewFailure(Result::Invalid);
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;Tx tx(db);
        std::string player,ref;
        {
            Query lookup(db,"SELECT player,claimRef FROM rewardPlans WHERE planKey=? AND reviewer=?");
            lookup.bind(1,planKey);lookup.bind(2,owner);
            if(!lookup.row())return reviewFailure(Result::NotFound);
            player=lookup.text(0);ref=lookup.text(1);
            if(!id(player)||!id(ref))return {};
        }
        FrozenReward facts;
        {
            Query rows(db,pendingFacts);arguments(rows,player,ref,1);
            if(!rows.row())return {};
            const auto proof=verifiedReward(rows);
            if(!proof||proof->claimRef!=ref||!proof->confirmedAt)return {};
            facts=frozenReward(rows,*proof);
        }
        const auto review=findReview(db,facts,player);
        if(review.view.planKey!=planKey||review.reviewer!=owner)return {};
        {
            Query replay(db,"SELECT planKey,decision FROM rewardDecisions WHERE reviewer=? AND requestKey=?");
            replay.bind(1,owner);replay.bind(2,requestKey);
            if(replay.row()) {
                if(replay.text(0)!=planKey||replay.integer(1)!=static_cast<I>(decision))
                    return reviewFailure(Result::Conflict);
                // Same action returns the current recorded state, even if an
                // approval was later revoked. Replays never restore approval.
                return review.view;
            }
        }
        if(static_cast<I>(decision)!=static_cast<I>(review.view.decision)+1||
           now<review.reviewedAt||now<review.view.decidedAt)return reviewFailure(Result::Conflict);
        if(decision==RewardDecision::Revoked) {
            Query locked(db,"SELECT 1 FROM rewardPreparations p JOIN rewardDispatchLocks l USING(orderKey) WHERE p.planKey=?");
            locked.bind(1,planKey);
            if(locked.row())return reviewFailure(Result::Conflict);
            Query itemLocked(db,"SELECT 1 FROM rewardItemPreparations p JOIN rewardItemDispatchLocks l USING(orderKey) WHERE p.planKey=?");
            itemLocked.bind(1,planKey);
            if(itemLocked.row())return reviewFailure(Result::Conflict);
        }
        Query save(db,"INSERT INTO rewardDecisions VALUES(?,?,?,?,?,?)");
        save.bind(1,planKey);save.bind(2,owner);save.bind(3,static_cast<I>(decision));
        save.bind(4,requestKey);save.bind(5,now);save.bind(6,roleRevision);save.done();
        auto outcome=findReview(db,facts,player);
        if(outcome.view.decision!=decision||outcome.view.decidedAt!=now)return {};
        tx.commit();
        return outcome.view;
    } catch(const std::runtime_error&) {return {};}
}
RewardPreparation Encounters::prepareReward(std::string_view player,std::string_view ref,std::string_view requestKey,I now) {
    if(!id(player)||!id(ref)||!id(requestKey)||!timeValid(now))return preparationFailure(Result::Invalid);
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;Tx tx(db);
        FrozenReward facts;
        {
            Query rows(db,pendingFacts);arguments(rows,player,ref,1);
            if(!rows.row())return preparationFailure(Result::NotFound);
            const auto proof=verifiedReward(rows);
            if(!proof||proof->claimRef!=ref)return {};
            facts=frozenReward(rows,*proof);
        }
        const auto review=findReview(db,facts,player);
        {
            Query replay(db,"SELECT planKey FROM rewardPreparations WHERE player=?1 AND requestKey=?2 UNION "
                            "SELECT planKey FROM rewardItemPreparations WHERE player=?1 AND requestKey=?2");
            replay.bind(1,player);replay.bind(2,requestKey);
            if(replay.row()&&replay.text(0)!=review.view.planKey)return preparationFailure(Result::Conflict);
        }
        const auto priorItem=findItem(db,facts,review,player);
        if(!priorItem.orderKey.empty())return {Result::Ok,priorItem.orderKey,priorItem.preparedAt,priorItem.state};
        auto prior=findPreparation(db,facts,review,player);
        if(!prior.orderKey.empty()) {
            RewardDispatch latest;
            latest.state=prior.state;latest.coinMinor=facts.amount.coinMinor;latest.reputation=facts.amount.reputation;
            findDispatchProof(db,prior.orderKey,latest,prior.preparedAt);
            prior.state=latest.state;
            return prior;
        }
        const bool items=facts.amount.itemCount>0,wallet=facts.amount.coinMinor||facts.amount.reputation;
        if(review.view.decision!=RewardDecision::Approved||!id(review.approvalKey)||
           !timeValid(review.approvedAt)||review.approvalRoleRevision<=0||
           (items&&(!facts.amount.itemKey.starts_with("minecraft:")||facts.amount.itemCount>64)))
            return preparationFailure(Result::Denied);
        if(now<review.approvedAt)return preparationFailure(Result::Conflict);
        std::string world;
        {
            Query scope(db,"SELECT worldKey,storagePath FROM isolatedRoundWorlds WHERE roundKey=?");
            scope.bind(1,facts.round);
            if(!scope.row())return preparationFailure(Result::Denied);
            world=scope.text(0);
            if(!validSave({world,scope.text(1)}))return {};
        }
        std::string order;
        {
            Query createKey(db,"SELECT lower(hex(randomblob(16)))");
            if(!createKey.row()||!id(order=createKey.text(0)))return {};
        }
        if(items) {
            Query create(db,"INSERT INTO rewardItemPreparations VALUES(?,?,?,?,?,?,?,?,?,?)");
            create.bind(1,order);create.bind(2,review.view.planKey);create.bind(3,facts.round);
            create.bind(4,world);create.bind(5,player);create.bind(6,review.approvalKey);create.bind(7,requestKey);
            create.bind(8,now);create.bind(9,facts.amount.itemKey);create.bind(10,facts.amount.itemCount);create.done();
        }
        if(wallet) {
        Query create(db,"INSERT INTO rewardPreparations(orderKey,planKey,roundKey,worldKey,player,approvalKey,"
                        "approvalRoleRevision,requestKey,preparedAt,coinMinor,reputation)"
                        " VALUES(?11,?1,?2,?3,?4,?5,?6,?7,?8,?9,?10)");
        create.bind(1,review.view.planKey);create.bind(2,facts.round);create.bind(3,world);create.bind(4,player);
        create.bind(5,review.approvalKey);create.bind(6,review.approvalRoleRevision);create.bind(7,requestKey);
        create.bind(8,now);create.bind(9,facts.amount.coinMinor);create.bind(10,facts.amount.reputation);
        create.bind(11,order);create.done();
        const auto prepared=findPreparation(db,facts,review,player);
        if(prepared.orderKey!=order||prepared.state!=PreparationState::Unposted||prepared.preparedAt!=now)return {};
        }
        if(items&&findItem(db,facts,review,player).orderKey!=order)return {};
        tx.commit();
        return {Result::Ok,order,now,PreparationState::Unposted};
    } catch(const std::runtime_error&) {return {};}
}
RewardDispatch Encounters::inspectDispatch(const RewardDispatchSelection& selection) const {
    if(!validSelection(selection))return dispatchFailure(Result::Invalid);
    std::lock_guard lock(impl_->mutex);
    try {return resolveDispatch(impl_->db,selection);}
    catch(const std::runtime_error&) {return {};}
}
RewardDispatch Encounters::lockDispatch(const RewardDispatchSelection& selection,std::string_view order,I now) {
    if(!validSelection(selection)||!id(order)||!timeValid(now))return dispatchFailure(Result::Invalid);
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;Tx tx(db);
        auto d=resolveDispatch(db,selection);
        if(d.status!=Result::Ok)return d;
        if(d.orderKey!=order||d.state!=PreparationState::Unposted)return dispatchFailure(Result::Conflict);
        if(d.requiresItem) {
            Query bound(db,"SELECT 1 FROM rewardItemParcelLinks WHERE orderKey=?");
            bound.bind(1,order);
            if(!bound.row())return dispatchFailure(Result::Denied);
        }
        Query q(db,"INSERT INTO rewardDispatchLocks SELECT orderKey,? FROM rewardPreparations "
                   "WHERE orderKey=? AND preparedAt<=?");
        q.bind(1,now);q.bind(2,order);q.bind(3,now);q.done();
        if(sqlite3_changes(db)!=1)return dispatchFailure(Result::Conflict);
        d=resolveDispatch(db,selection);
        if(d.status!=Result::Ok||d.state!=PreparationState::Locked||d.lockedAt!=now)return {};
        tx.commit();return d;
    } catch(const std::runtime_error&) {return {};}
}
RewardDispatch Encounters::linkDispatch(const RewardDispatchSelection& selection,std::string_view order,
                                        const RewardLedgerReceipt& receipt) {
    if(!validSelection(selection)||!id(order)||!id(receipt.orderKey)||!id(receipt.receiptKey)||
       !timeValid(receipt.postedAt))return dispatchFailure(Result::Invalid);
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;Tx tx(db);
        auto d=resolveDispatch(db,selection);
        if(d.status!=Result::Ok)return d;
        if(d.orderKey!=order||receipt.coinMinor!=d.coinMinor||receipt.reputation!=d.reputation||
           receipt.postedAt<d.lockedAt)return dispatchFailure(Result::Conflict);
        if(d.state==PreparationState::Posted)return d.receipt==receipt?d:dispatchFailure(Result::Conflict);
        if(d.state!=PreparationState::Locked)return dispatchFailure(Result::Conflict);
        Query q(db,"INSERT INTO rewardDispatchReceipts VALUES(?,?,?,?,?,?)");
        q.bind(1,order);q.bind(2,receipt.orderKey);q.bind(3,receipt.receiptKey);q.bind(4,receipt.postedAt);
        q.bind(5,receipt.coinMinor);q.bind(6,receipt.reputation);q.done();
        d=resolveDispatch(db,selection);
        if(d.status!=Result::Ok||d.state!=PreparationState::Posted||d.receipt!=receipt)return {};
        tx.commit();return d;
    } catch(const std::runtime_error&) {return {};}
}
RewardItemDispatch Encounters::itemDispatch(const RewardDispatchSelection& s,std::string_view order,
                                            I deliveryId,I lockAt,const RewardItemProof* proof) {
    if(!validSelection(s)||((deliveryId||lockAt||proof)&&(!id(order)||deliveryId<=0))||
       (lockAt&&(!timeValid(lockAt)||proof))||
       (proof&&(proof->attempt!=1||proof->slot<0||proof->slot>35||!timeValid(proof->reviewedAt)||
                !digest(proof->beforeHash)||!digest(proof->afterHash)||!digest(proof->digest)||
                proof->beforeHash==proof->afterHash)))return itemFailure(Result::Invalid);
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;Tx tx(db);
        const auto before=resolveItemDispatch(db,s);
        if(before.status!=Result::Ok||!deliveryId)return before;
        if(before.orderKey!=order||(before.deliveryId&&before.deliveryId!=deliveryId))return itemFailure(Result::Conflict);
        if(!before.deliveryId) {
            if(lockAt||proof)return itemFailure(Result::Denied);
            Query add(db,"INSERT INTO rewardItemParcelLinks VALUES(?,?)");
            add.bind(1,order);add.bind(2,deliveryId);add.done();
        }
        if(lockAt) {
            if(before.state!=PreparationState::Unposted||(before.requiresWallet&&before.coreReceipt.empty()))
                return itemFailure(Result::Denied);
            Query add(db,"INSERT INTO rewardItemDispatchLocks SELECT orderKey,? FROM rewardItemPreparations "
                         "WHERE orderKey=? AND preparedAt<=?");
            add.bind(1,lockAt);add.bind(2,order);add.bind(3,lockAt);add.done();
            if(sqlite3_changes(db)!=1)return itemFailure(Result::Conflict);
        }
        if(proof) {
            if(before.state==PreparationState::Posted)return before.proof==*proof?before:itemFailure(Result::Conflict);
            if(before.state!=PreparationState::Locked||proof->reviewedAt<before.lockedAt)return itemFailure(Result::Denied);
            Query add(db,"INSERT INTO rewardItemSavedProofs VALUES(?,?,?,?,?,?,?)");
            add.bind(1,order);add.bind(2,proof->attempt);add.bind(3,proof->slot);add.bind(4,proof->reviewedAt);
            add.bind(5,proof->beforeHash);add.bind(6,proof->afterHash);add.bind(7,proof->digest);add.done();
        }
        auto after=resolveItemDispatch(db,s);
        if(after.status!=Result::Ok||after.orderKey!=order||after.deliveryId!=deliveryId||
           (lockAt&&(after.state!=PreparationState::Locked||after.lockedAt!=lockAt))||
           (proof&&(after.state!=PreparationState::Posted||after.proof!=*proof)))return {};
        tx.commit();return after;
    } catch(const std::runtime_error&) {return {};}
}
} // namespace eternal::encounters
