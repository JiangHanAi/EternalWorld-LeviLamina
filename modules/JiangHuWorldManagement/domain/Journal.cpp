#include "Journal.hpp"
#include "Schema.hpp"
#include <sqlite3.h>
#include <algorithm>
#include <chrono>
#include <fstream>
#include <limits>
#include <string>

namespace eternal::management {
namespace {
[[noreturn]] void fail(int rc) {
    switch (rc & 255) {
    case SQLITE_BUSY: case SQLITE_LOCKED: throw Fault::Busy;
    case SQLITE_CONSTRAINT: throw Fault::Conflict;
    default: throw Fault::Storage;
    }
}
void check(int rc) { if (rc!=SQLITE_OK) fail(rc); }
void sql(sqlite3* db,const char* text) {
    check(sqlite3_exec(db,text,nullptr,nullptr,nullptr));
}
class Query {
    sqlite3_stmt* statement_{};
public:
    Query(sqlite3* db,const char* query) {
        check(sqlite3_prepare_v2(db,query,-1,&statement_,nullptr));
    }
    ~Query() { sqlite3_finalize(statement_); }
    Query(const Query&)=delete;
    Query& operator=(const Query&)=delete;
    void bind(int index, Number n) { check(sqlite3_bind_int64(statement_,index,n)); }
    void bind(int index, std::string_view s) {
        check(sqlite3_bind_text(statement_,index,s.empty()?"":s.data(),static_cast<int>(s.size()),SQLITE_TRANSIENT));
    }
    Number integer(int index) const { return sqlite3_column_int64(statement_,index); }
    std::string text(int index) const {
        const auto* bytes=sqlite3_column_text(statement_,index);
        if (!bytes) throw Fault::Storage;
        return {reinterpret_cast<const char*>(bytes),static_cast<size_t>(sqlite3_column_bytes(statement_,index))};
    }
    bool row() {
        const auto rc=sqlite3_step(statement_);
        if (rc==SQLITE_DONE) return false;
        if (rc==SQLITE_ROW) return true;
        fail(rc);
    }
    void execute() { if (row()) throw Fault::Storage; }
};
struct Write {
    sqlite3* db;
    explicit Write(sqlite3* p):db(p) { sql(db,"BEGIN IMMEDIATE"); }
    ~Write() { if (db) sqlite3_exec(db,"ROLLBACK",nullptr,nullptr,nullptr); }
    void commit() { sql(db,"COMMIT"); db=nullptr; }
};
bool idText(std::string_view value) {
    return value.size()==32 && value.find_first_not_of("0123456789abcdef")==value.npos &&
           value.find_first_not_of('0')!=value.npos;
}
void validate(const Event& e) {
    if (!idText(e.actor) || !idText(e.requestId) || !validReason(e.reason) || e.time<0)
        throw Fault::Invalid;
}
Case readCase(const Query& row) {
    return {row.integer(0),row.text(1),row.text(2),row.text(3),row.integer(4),row.text(5),row.integer(6),row.text(7)};
}
void append(sqlite3* db,const Event& e,Number id,std::string_view before,std::string_view after) {
    Query log(db,"INSERT INTO case_events(caseId,actor,requestId,verb,prior,result,reason,recordedAt) "
                 "VALUES(?,?,?,?,?,?,?,?)");
    log.bind(1,id); log.bind(2,e.actor); log.bind(3,e.requestId); log.bind(4,e.verb);
    log.bind(5,before); log.bind(6,after); log.bind(7,e.reason); log.bind(8,e.time);
    log.execute();
}
Change replay(sqlite3* db,const Event& e,std::optional<std::string_view> expectedPrior={}) {
    Query row(db,"SELECT caseId,verb,reason,result,prior FROM case_events WHERE actor=? AND requestId=?");
    row.bind(1,e.actor); row.bind(2,e.requestId);
    if (!row.row()) return {};
    if (row.text(1)!=e.verb || row.text(2)!=e.reason ||
        (expectedPrior && row.text(4)!=*expectedPrior)) throw Fault::Conflict;
    return {row.integer(0),row.text(3),true};
}

void verifyIntegrity(sqlite3* db) {
    Query checkDb(db,"PRAGMA integrity_check");
    if (!checkDb.row() || checkDb.text(0)!="ok" || checkDb.row()) throw Fault::Storage;
    Query checkFk(db,"PRAGMA foreign_key_check");
    if (checkFk.row()) throw Fault::Storage;
}

bool configure(sqlite3* db,bool existing) {
    check(sqlite3_busy_timeout(db,100));
    sql(db,"PRAGMA foreign_keys=ON;PRAGMA trusted_schema=OFF;");
    Number version{};
    {
        Query v(db,"PRAGMA user_version");
        if (!v.row()) throw Fault::Storage;
        version=v.integer(0);
    }
    if ((!existing && version!=0) || (existing && version!=1 && version!=2)) throw Fault::Storage;
    if (existing) {
        Query schemaRow(db,"SELECT version,checksum FROM schema_migration ORDER BY version");
        if (!schemaRow.row() || schemaRow.integer(0)!=1 || schemaRow.text(1)!=schema::sha256)
            throw Fault::Storage;
        if (version==2 && (!schemaRow.row() || schemaRow.integer(0)!=2 ||
                          schemaRow.text(1)!=schema::triageSha256)) throw Fault::Storage;
        if (schemaRow.row()) throw Fault::Storage;
        Query foreign(db,"SELECT name FROM sqlite_schema WHERE type='table' AND name NOT LIKE 'sqlite_%' "
                         "AND name NOT IN ('cases','schema_migration','case_events','audit_cursor') LIMIT 1");
        if (foreign.row()) throw Fault::Storage;
        Query cursor(db,"SELECT exported FROM audit_cursor WHERE id=1");
        if (!cursor.row()) throw Fault::Storage;
        if (version==2) {
            Query triageIndex(db,"SELECT 1 FROM sqlite_schema WHERE type='index' AND "
                                 "name='one_triage_per_reviewer_state' AND tbl_name='case_events'");
            if (!triageIndex.row()) throw Fault::Storage;
        }
    }
    { Query mode(db,"PRAGMA journal_mode=WAL"); if (!mode.row() || mode.text(0)!="wal") throw Fault::Storage; }
    sql(db,"PRAGMA synchronous=FULL;");
    if (!existing) {
        Write tx(db);
        sql(db,schema::sql);
        sql(db,schema::triageSql);
        const auto nowMs=std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();
        Query add(db,"INSERT INTO schema_migration VALUES(1,?,?),(2,?,?)");
        add.bind(1,schema::sha256);
        add.bind(2,nowMs);
        add.bind(3,schema::triageSha256);
        add.bind(4,nowMs);
        add.execute();
        verifyIntegrity(db);
        tx.commit();
        version=2;
    } else verifyIntegrity(db);
    // Opening a verified v1 remains supported without mutating its schema.
    return version==2;
}
} // namespace

bool validReason(std::string_view value) {
    // Core already validates UTF-8; additionally prevent fake formatting and
    // control/direction overrides both in player replies and in the audit mirror.
    if (value.empty() || value.size()>256 || value.front()==' ' || value.back()==' ') return false;
    bool visible=false;
    for (size_t i=0;i<value.size();) {
        const auto c=static_cast<unsigned char>(value[i++]);
        unsigned scalar=c, more=0, minimum=0;
        if (c<0x80) {}
        else if (c>=0xc2 && c<=0xdf) { more=1; scalar=c&31; minimum=0x80; }
        else if (c>=0xe0 && c<=0xef) { more=2; scalar=c&15; minimum=0x800; }
        else if (c>=0xf0 && c<=0xf4) { more=3; scalar=c&7; minimum=0x10000; }
        else return false;
        if (i+more>value.size()) return false;
        for (unsigned n=0;n<more;++n) {
            const auto x=static_cast<unsigned char>(value[i++]);
            if ((x&0xc0)!=0x80) return false;
            scalar=(scalar<<6)|(x&63);
        }
        if (scalar<minimum || scalar>0x10ffff || (scalar>=0xd800 && scalar<=0xdfff) ||
            scalar<32 || (scalar>=0x7f && scalar<=0x9f) || scalar==0xa7 ||
            (scalar>=0x200b && scalar<=0x200f) || (scalar>=0x2028 && scalar<=0x202e) ||
            (scalar>=0x2060 && scalar<=0x206f) || scalar==0xfeff) return false;
        if (scalar>32 && scalar!=0xa0 && scalar!=0x3000 && !(scalar>=0x2000 && scalar<=0x200a))
            visible=true;
    }
    return visible;
}
bool validKind(std::string_view kind,Number delta) {
    if (kind=="warning" || kind=="ban" || kind=="unban") return delta==0;
    return (kind=="coin" || kind=="reputation" || kind=="xp") &&
        delta!=0 && delta!=std::numeric_limits<Number>::min();
}

Journal::Journal(const std::filesystem::path& directory) {
    if (directory.empty()) throw Fault::Storage;
    std::filesystem::create_directories(directory/"logs");
    log_=directory/"logs"/"admin_actions.log";
    const auto file=directory/"management.sqlite3";
    const bool existing=std::filesystem::exists(file);
    const auto path=file.u8string();
    try {
        check(sqlite3_open_v2(reinterpret_cast<const char*>(path.c_str()),&db_,
             SQLITE_OPEN_READWRITE | (existing?0:SQLITE_OPEN_CREATE) | SQLITE_OPEN_FULLMUTEX | SQLITE_OPEN_NOFOLLOW,nullptr));
        triageAvailable_=configure(db_,existing);
    } catch (...) {
        if (db_) sqlite3_close_v2(db_);
        db_=nullptr;
        throw;
    }
}
Journal::~Journal() { if (db_) sqlite3_close_v2(db_); }

Case Journal::get(Number id) const {
    Query q(db_,"SELECT id,requester,player,kind,delta,reason,openedAt,state FROM cases WHERE id=?");
    q.bind(1,id);
    if (!q.row()) throw Fault::Missing;
    return readCase(q);
}
std::vector<Case> Journal::inbox(Inbox view, std::string_view subject, Number before, uint32_t limit) const {
    if (!idText(subject) || before<=0 || limit<1 || limit>9) throw Fault::Invalid;
    const auto* filter=view==Inbox::Personal ? "player=? AND kind='warning'" :
                       view==Inbox::Alerts ? "kind='warning' AND state IN ('unread','appealed','acknowledged')" :
                       view==Inbox::Decisions ? "state IN ('rejected','approved','withdrawn','upheld','dismissed')" :
                       "state='pending'";
    const std::string query=std::string("SELECT id,requester,player,kind,delta,reason,openedAt,state FROM cases WHERE id<? AND ")+filter+" ORDER BY id DESC LIMIT ?";
    Query q(db_,query.c_str());
    q.bind(1,before);
    if (view==Inbox::Personal) q.bind(2,subject);
    q.bind(view==Inbox::Personal?3:2,static_cast<Number>(limit));
    std::vector<Case> result;
    while (q.row()) result.push_back(readCase(q));
    return result;
}
std::string Journal::history(Number id,std::string_view viewer) const {
    Query q(db_,"SELECT verb,actor,reason,"
                "strftime('%Y-%m-%d %H:%M:%S',recordedAt/1000.0,'unixepoch','+8 hours') "
                "FROM case_events WHERE caseId=? AND verb<>'open' "
                "AND (verb<>'triage' OR seq IN (SELECT seq FROM case_events "
                "WHERE caseId=? AND verb='triage' ORDER BY seq DESC LIMIT 3)) ORDER BY seq LIMIT 8");
    q.bind(1,id);
    q.bind(2,id);
    std::string timeline;
    while (q.row()) {
        auto action=q.text(0);
        if (action=="triage") action="初核备注";
        timeline+=" ｜ "+q.text(3)+" "+action+(q.text(1)==viewer?"（本人）":"")+"："+q.text(2);
    }
    return timeline;
}
Number Journal::latestEvent(Number id) const {
    Query q(db_,"SELECT seq FROM case_events WHERE caseId=? ORDER BY seq DESC LIMIT 1");
    q.bind(1,id);
    if (!q.row() || q.integer(0)<=0) throw Fault::Storage;
    return q.integer(0);
}
QueueHealth Journal::queueHealth() const {
    // Count only as far as the display cap + 1; viewers must not scan an
    // unbounded audit history on the game thread. A missing cursor is a
    // storage error, not a reassuring zero.
    Query q(db_,"SELECT "
        "(SELECT count(*) FROM (SELECT 1 FROM cases WHERE state='pending' LIMIT ?)),"
        "(SELECT count(*) FROM (SELECT 1 FROM cases WHERE kind='warning' "
        "AND state IN ('unread','acknowledged','appealed') LIMIT ?)),"
        "(SELECT count(*) FROM (SELECT 1 FROM case_events WHERE seq>"
        "(SELECT exported FROM audit_cursor WHERE id=1) LIMIT ?)) "
        "FROM audit_cursor WHERE id=1");
    for (int i=1;i<=3;++i) q.bind(i,healthCountCap+1);
    if (!q.row()) throw Fault::Storage;
    return {q.integer(0),q.integer(1),q.integer(2)};
}

Change Journal::open(const Event& e,std::string_view target,std::string_view kind,Number delta) {
    validate(e);
    if (e.verb!="open" || !idText(target) || !validKind(kind,delta)) throw Fault::Invalid;
    if (target==e.actor) throw Fault::Forbidden;
    Write tx(db_);
    auto old=replay(db_,e);
    if (old.replay) {
        const auto prior=get(old.id);
        if (prior.player!=target || prior.kind!=kind || prior.delta!=delta) throw Fault::Conflict;
        return old;
    }
    Query add(db_,"INSERT INTO cases(requester,player,kind,delta,reason,openedAt,state) VALUES(?,?,?,?,?,?,?)");
    const std::string_view initial=kind=="warning"?"unread":"pending";
    add.bind(1,e.actor); add.bind(2,target); add.bind(3,kind); add.bind(4,delta);
    add.bind(5,e.reason); add.bind(6,e.time); add.bind(7,initial);
    add.execute();
    const auto id=sqlite3_last_insert_rowid(db_);
    append(db_,e,id,"",initial);
    tx.commit();
    return {id,std::string(initial),false};
}
Change Journal::transition(const Event& e, Number id,std::string_view expectedState,
                           std::optional<Number> expectedEvent) {
    validate(e);
    if (id<=0) throw Fault::Invalid;
    Write tx(db_);
    auto old=replay(db_,e,expectedState);
    if (old.replay) {
        if (old.id!=id) throw Fault::Conflict;
        return old;
    }
    const auto row=get(id);
    if (row.state!=expectedState || (expectedEvent && latestEvent(id)!=*expectedEvent))
        throw Fault::Conflict;
    std::string result;
    if (e.verb=="ack" || e.verb=="appeal") {
        if (row.player!=e.actor || row.kind!="warning") throw Fault::Forbidden;
        if (row.state!="unread" && !(e.verb=="appeal" && row.state=="acknowledged")) throw Fault::Conflict;
        result=e.verb=="ack"?"acknowledged":"appealed";
    } else if (e.verb=="withdraw") {
        if (row.requester!=e.actor) throw Fault::Forbidden;
        if (row.state!="pending") throw Fault::Conflict;
        result="withdrawn";
    } else if (e.verb=="dismiss" || e.verb=="uphold") {
        if (row.player==e.actor) throw Fault::Forbidden;
        if (row.kind!="warning" ||
            (row.state!="unread" && row.state!="acknowledged" && row.state!="appealed")) throw Fault::Conflict;
        result=e.verb=="dismiss"?"dismissed":"upheld";
    } else if (e.verb=="approve" || e.verb=="reject") {
        if (row.player==e.actor) throw Fault::Forbidden;
        if (row.state!="pending") throw Fault::Conflict;
        result=e.verb=="approve"?"approved":"rejected";
    } else throw Fault::Invalid;
    Query update(db_,"UPDATE cases SET state=? WHERE id=? AND state=?");
    update.bind(1,result); update.bind(2,id); update.bind(3,expectedState); update.execute();
    if (sqlite3_changes(db_)!=1) throw Fault::Conflict;
    append(db_,e,id,expectedState,result);
    tx.commit();
    return {id,result,false};
}

Change Journal::recordTriage(const Event& e,Number id,std::string_view expectedState) {
    if (!triageAvailable_) throw Fault::TriageUnavailable;
    validate(e);
    if (id<=0 || e.verb!="triage") throw Fault::Invalid;
    Write tx(db_);
    const auto row=get(id);
    if (row.requester==e.actor || row.player==e.actor) throw Fault::Forbidden;
    const auto old=replay(db_,e,expectedState);
    if (old.replay) {
        if (old.id!=id) throw Fault::Conflict;
        return old;
    }
    const bool open=row.kind=="warning" ?
        (row.state=="unread" || row.state=="acknowledged" || row.state=="appealed") : row.state=="pending";
    if (!open || row.state!=expectedState) throw Fault::Conflict;
    // No UPDATE on cases: the original state and terms stay intact.
    // The private partial unique index prevents repeated notes by the same
    // actor at this stage even if a fresh native request ID is used.
    append(db_,e,id,row.state,row.state);
    tx.commit();
    return {id,row.state,false};
}

std::optional<AuditMirrorBatch> Journal::flushAudit() noexcept {
    try {
        // JSON is generated by SQLite, not by string concatenation. Only one
        // writer handles a batch. A line's event ID is its de-duplication key.
        Write tx(db_);
        const auto previous=[&] {
            Query cursor(db_,"SELECT exported FROM audit_cursor WHERE id=1");
            if (!cursor.row()) throw Fault::Storage;
            return cursor.integer(0);
        }();
        constexpr Number batchSize=128;
        Query rows(db_,
            "SELECT e.seq,json_object('eventId',e.seq,'caseId',e.caseId,"
            "'at',strftime('%Y-%m-%dT%H:%M:%f+08:00',e.recordedAt/1000.0,'unixepoch','+8 hours'),"
            "'actor',e.actor,'requestId',e.requestId,'target',c.player,'type',c.kind,"
            "'requestedDelta',c.delta,'action',e.verb,'before',e.prior,'after',e.result,'reason',e.reason) "
            "FROM case_events e JOIN cases c ON e.caseId=c.id WHERE e.seq>? ORDER BY e.seq LIMIT ?");
        rows.bind(1,previous);
        rows.bind(2,batchSize+1);
        if (!rows.row()) return AuditMirrorBatch{0,true};
        std::ofstream output(log_,std::ios::binary|std::ios::app);
        if (!output) return {};
        Number last=previous, appended=0;
        bool more;
        do {
            last=rows.integer(0);
            output<<rows.text(1)<<'\n';
            ++appended;
            more=rows.row();
        } while (appended<batchSize && more);
        output.close();
        if (!output) return {};
        Query ack(db_,"UPDATE audit_cursor SET exported=? WHERE id=1 AND exported=?");
        ack.bind(1,last);
        ack.bind(2,previous);
        ack.execute();
        if (sqlite3_changes(db_)!=1) return {};
        tx.commit();
        return AuditMirrorBatch{appended,!more};
    } catch (...) { return {}; }
}
} // namespace eternal::management
