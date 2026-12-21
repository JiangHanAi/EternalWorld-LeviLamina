#include "World.hpp"
#include "Schema.hpp"
#include "LandExpansionSchema.hpp"
#include <sqlite3.h>
#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <filesystem>
#include <limits>
#include <iterator>
#include <stdexcept>
#include <utility>
#include <vector>

namespace eternal::world {
namespace {
using Text = std::string_view;
constexpr Time maxTime = 253402300799999LL;
constexpr Time blockLimit = EW_COORDINATE_LIMIT;
constexpr int cellSize = 32;
constexpr int maxInvitations = 2048;
constexpr int maxClaims = 4;
bool nonzero(EcId128 id) { return id.high || id.low; }
bool same(EcId128 a,EcId128 b) { return a.high==b.high && a.low==b.low; }
bool sameWorld(const EwBlock& a,const EwBlock& b) {
    return same(a.world_instance,b.world_instance) && a.dimension==b.dimension;
}
bool valid(const EwBlock& p) {
    return nonzero(p.world_instance) && p.dimension>=0 &&
           p.x>=-blockLimit && p.x<blockLimit && p.z>=-blockLimit && p.z<blockLimit;
}
bool validTime(Time now) { return now>=0 && now<=maxTime; }
int cell(int v) { return v/cellSize-(v%cellSize<0); } // Floor, including -1 and -33.
std::string key(EcId128 value) {
    constexpr char hex[]="0123456789abcdef";
    std::string out(32,'0');
    for (int n=0;n<16;++n) {
        out[n]=hex[(value.high>>(60-n*4))&15];
        out[n+16]=hex[(value.low>>(60-n*4))&15];
    }
    return out;
}
std::string nativeEventFingerprint(EcPlayerId actor,uint32_t operation,const EwBlock& point,
                                   uint32_t slot,EcRequestId revision) {
    return key(actor)+":"+std::to_string(operation)+":"+key(point.world_instance)+":"+
        std::to_string(point.dimension)+":"+std::to_string(point.x)+":"+std::to_string(point.y)+":"+
        std::to_string(point.z)+":"+std::to_string(slot)+":"+key(revision);
}
bool playerKey(Text value) {
    return value.size()==32 && value.find_first_not_of("0123456789abcdef")==Text::npos &&
           value.find_first_not_of('0')!=Text::npos;
}
bool positive(Text value,Time& n) {
    if (value.empty()) return false;
    const auto end=value.data()+value.size();
    const auto parsed=std::from_chars(value.data(),end,n);
    return parsed.ec==std::errc{} && parsed.ptr==end && n>0;
}
Text next(Text& value) {
    const auto at=value.find(' ');
    if (at==Text::npos) { const auto all=value; value={}; return all; }
    const auto token=value.substr(0,at);
    value.remove_prefix(at+1);
    return token;
}
void check(int result) {
    if (result!=SQLITE_OK) throw std::runtime_error("World store unavailable");
}
void exec(sqlite3* db,const char* sql) { check(sqlite3_exec(db,sql,nullptr,nullptr,nullptr)); }
struct Query {
    sqlite3_stmt* stmt{};
    Query(sqlite3* db,const char* sql) { check(sqlite3_prepare_v2(db,sql,-1,&stmt,nullptr)); }
    Query(const Query&)=delete;
    Query& operator=(const Query&)=delete;
    ~Query() { sqlite3_finalize(stmt); }
    void put(int pos,Time value) { check(sqlite3_bind_int64(stmt,pos,value)); }
    void put(int pos,Text value) {
        check(sqlite3_bind_text(stmt,pos,value.data(),static_cast<int>(value.size()),SQLITE_TRANSIENT));
    }
    void block(int first,const EwBlock& p) {
        put(first,key(p.world_instance)); put(first+1,p.dimension); put(first+2,p.x);
        put(first+3,p.y); put(first+4,p.z);
    }
    bool row() {
        int result=sqlite3_step(stmt);
        if (result==SQLITE_ROW) return true;
        if (result==SQLITE_DONE) return false;
        throw std::runtime_error("World query rejected");
    }
    void done() { if (row()) throw std::runtime_error("Unexpected world row"); }
    Time num(int column) const { return sqlite3_column_int64(stmt,column); }
    std::string str(int column) const {
        const auto* bytes=sqlite3_column_text(stmt,column);
        if (!bytes) throw std::runtime_error("Missing world value");
        return std::string(reinterpret_cast<const char*>(bytes),sqlite3_column_bytes(stmt,column));
    }
};
struct Tx {
    sqlite3* db;
    bool active{true};
    explicit Tx(sqlite3* database,bool write=true):db(database) {
        exec(db,write ? "BEGIN IMMEDIATE" : "BEGIN");
    }
    Tx(const Tx&)=delete;
    Tx& operator=(const Tx&)=delete;
    ~Tx() { if (active) sqlite3_exec(db,"ROLLBACK",nullptr,nullptr,nullptr); }
    void commit() { exec(db,"COMMIT"); active=false; }
};
Time scalar(sqlite3* db,const char* sql) {
    Query q(db,sql);
    if (!q.row()) throw std::runtime_error("Missing world scalar");
    return q.num(0);
}
void verifyWorldSchema(sqlite3* db,int version) {
    if (scalar(db,"PRAGMA application_id")!=1163349079 || scalar(db,"PRAGMA user_version")!=version)
        throw std::runtime_error("World database identity or version mismatch");
    {
        Query integrity(db,"PRAGMA integrity_check"),fk(db,"PRAGMA foreign_key_check");
        if (!integrity.row() || integrity.str(0)!="ok" || integrity.row() || fk.row())
            throw std::runtime_error("World database is inconsistent");
    }
    {
        Query history(db,"SELECT version,checksum FROM schema_migration ORDER BY version");
        if (!history.row() || history.num(0)!=1 || history.str(1)!=checksum ||
            (version==2 && (!history.row() || history.num(0)!=2 || history.str(1)!=expansionChecksum)) ||
            history.row()) throw std::runtime_error("World migration checksum mismatch");
    }
    if (scalar(db,"SELECT count(*) FROM sqlite_master WHERE type='table' AND name NOT LIKE 'sqlite_%'")!=
            (version==1?9:10) ||
        scalar(db,"SELECT count(*) FROM sqlite_master WHERE type='table' AND name IN "
                  "('schema_migration','known_players','native_events','lands','land_cells','members',"
                  "'member_changes','homes','deaths')")!=9 ||
        scalar(db,"SELECT count(*) FROM sqlite_master WHERE type='view'")!=0 ||
        scalar(db,"SELECT count(*) FROM sqlite_master WHERE type='trigger'")!=(version==1?0:4))
        throw std::runtime_error("World schema objects do not match");
    if (version==2 &&
        (scalar(db,"SELECT count(*) FROM sqlite_master WHERE type='table' AND name='land_expansion_orders'")!=1 ||
         scalar(db,"SELECT count(*) FROM sqlite_master WHERE type='trigger' AND name IN "
                   "('land_expansion_terms_immutable','land_expansion_keep_original',"
                   "'land_expansion_reserved_new_land','land_expansion_exact_shape')")!=4))
        throw std::runtime_error("World expansion schema is incomplete");
}
void backupWorldV1(sqlite3* source,const std::string& path,Time appliedAt) {
    auto dir=std::filesystem::u8path(path);
    dir+=std::filesystem::u8path(".pre-migration-002-"+std::to_string(appliedAt));
    if (!std::filesystem::create_directory(dir)) throw std::runtime_error("World backup target already exists");
    const auto utf8=(dir/"world.sqlite3").u8string();
    const std::string name(reinterpret_cast<const char*>(utf8.data()),utf8.size());
    struct Handle {
        sqlite3* db{};
        ~Handle(){if (db)sqlite3_close_v2(db);}
    } out;
    check(sqlite3_open_v2(name.c_str(),&out.db,SQLITE_OPEN_READWRITE|SQLITE_OPEN_CREATE,nullptr));
    check(sqlite3_busy_timeout(out.db,100));
    exec(out.db,"PRAGMA synchronous=FULL");
    auto* copy=sqlite3_backup_init(out.db,"main",source,"main");
    if (!copy) throw std::runtime_error("Cannot initialize World backup");
    const auto copied=sqlite3_backup_step(copy,-1);
    const auto finished=sqlite3_backup_finish(copy);
    if (copied!=SQLITE_DONE || finished!=SQLITE_OK) throw std::runtime_error("World backup did not finish");
    verifyWorldSchema(out.db,1);
}

void playerRecord(sqlite3* db,Text who) {
    Query q(db,"INSERT INTO known_players(player) VALUES(?) ON CONFLICT(player) DO NOTHING");
    q.put(1,who); q.done();
}
bool hasPlayer(sqlite3* db,Text who) {
    Query q(db,"SELECT 1 FROM known_players WHERE player=?");
    q.put(1,who); return q.row();
}
struct Land { Time id{}; std::string owner; };
Land findLand(sqlite3* db,const EwBlock& p) {
    Query q(db,"SELECT l.id,l.owner FROM land_cells c JOIN lands l ON l.id=c.land "
               "WHERE c.world=? AND c.dimension=? AND c.cx=? AND c.cz=? "
               "AND ? BETWEEN l.x0 AND l.x0+l.width-1 AND ? BETWEEN l.z0 AND l.z0+l.width-1");
    q.put(1,key(p.world_instance)); q.put(2,p.dimension); q.put(3,cell(p.x));
    q.put(4,cell(p.z)); q.put(5,p.x); q.put(6,p.z);
    if (!q.row()) return {};
    Land found{q.num(0),q.str(1)};
    if (q.row()) throw std::runtime_error("Ambiguous land coverage");
    return found;
}
enum Role { Visitor, Builder, Manager, Owner };
Role role(sqlite3* db,const Land& land,Text player) {
    if (land.owner==player) return Owner;
    Query q(db,"SELECT role FROM members WHERE land=? AND member=?");
    q.put(1,land.id); q.put(2,player);
    return q.row() ? static_cast<Role>(q.num(0)) : Visitor;
}
bool duelEnabled(sqlite3* db,Text player) {
    Query q(db,"SELECT duel FROM known_players WHERE player=?");
    q.put(1,player);
    return q.row() && q.num(0)==1;
}
// Caller holds a read snapshot, and the center has a full one-block margin.
bool permittedHomeFootprint(sqlite3* db,const EwBlock& center,Text owner) {
    for (int dx=-1;dx<=1;++dx) for (int dz=-1;dz<=1;++dz) {
        const EwBlock foot{center.world_instance,0,center.x+dx,center.y,center.z+dz};
        if (!valid(foot)) return false;
        const auto parcel=findLand(db,foot);
        if (parcel.id && role(db,parcel,owner)==Visitor) return false;
    }
    return true;
}
// A private builder's mark is not a licence to expose another estate.
bool ownsPublicFootprint(sqlite3* db,const EwBlock& center,Text owner) {
    if (!valid(center) || center.dimension!=0 ||
        center.x<=-blockLimit || center.x>=blockLimit-1 ||
        center.z<=-blockLimit || center.z>=blockLimit-1 ||
        center.y < -2048 || center.y>=2048) return false;
    const auto lot=findLand(db,center);
    if (!lot.id || lot.owner!=owner) return false;
    for (int dx=-1;dx<=1;++dx) for (int dz=-1;dz<=1;++dz) {
        const EwBlock foot{center.world_instance,0,center.x+dx,center.y,center.z+dz};
        if (findLand(db,foot).id!=lot.id) return false;
    }
    return true;
}
// Caller already holds the write transaction. Closed-open rectangles never
// reject merely touching edges. A 32-cell index allows non-grid-aligned plots.
EcStatus firstLand(sqlite3* db,const EwBlock& p,Text owner,Text event) {
    constexpr int width=EW_FIRST_LAND_WIDTH;
    static_assert(width==tiers[0].width);
    const int x=p.x-width/2, z=p.z-width/2;
    if (x < -blockLimit || z < -blockLimit || x+width>blockLimit || z+width>blockLimit)
        return EC_INVALID_ARGUMENT;
    Query count(db,"SELECT count(*) FROM lands WHERE owner=?");
    count.put(1,owner);
    if (!count.row() || count.num(0)>=maxClaims) return EC_LIMIT_EXCEEDED;
    if (count.num(0)>0) return EC_UNSUPPORTED; // No second free lot.
    const auto world=key(p.world_instance);
    const int cx0=cell(x), cx1=cell(x+width-1), cz0=cell(z), cz1=cell(z+width-1);
    Query overlap(db,"SELECT 1 FROM land_cells c JOIN lands l ON l.id=c.land "
        "WHERE c.world=? AND c.dimension=? AND c.cx BETWEEN ? AND ? AND c.cz BETWEEN ? AND ? "
        "AND l.x0<? AND l.x0+l.width>? AND l.z0<? AND l.z0+l.width>? LIMIT 1");
    overlap.put(1,world); overlap.put(2,p.dimension); overlap.put(3,cx0); overlap.put(4,cx1);
    overlap.put(5,cz0); overlap.put(6,cz1); overlap.put(7,x+width); overlap.put(8,x);
    overlap.put(9,z+width); overlap.put(10,z);
    if (overlap.row()) return EC_CONFLICT;
    Query reserved(db,"SELECT 1 FROM land_expansion_orders WHERE world=? AND dimension=? AND state IN (1,2,3) "
                      "AND centerX-newWidth/2<? AND centerX+newWidth/2>? "
                      "AND centerZ-newWidth/2<? AND centerZ+newWidth/2>? LIMIT 1");
    reserved.put(1,world);reserved.put(2,p.dimension);reserved.put(3,x+width);reserved.put(4,x);
    reserved.put(5,z+width);reserved.put(6,z);
    if (reserved.row()) return EC_CONFLICT;
    Query add(db,"INSERT INTO lands(owner,world,dimension,x0,z0,width,source) VALUES(?,?,?,?,?,?,?)");
    add.put(1,owner); add.put(2,world); add.put(3,p.dimension); add.put(4,x); add.put(5,z);
    add.put(6,width); add.put(7,event); add.done();
    const auto id=sqlite3_last_insert_rowid(db);
    for (int cx=cx0;cx<=cx1;++cx) for (int cz=cz0;cz<=cz1;++cz) {
        Query insert(db,"INSERT INTO land_cells(world,dimension,cx,cz,land) VALUES(?,?,?,?,?)");
        insert.put(1,world); insert.put(2,p.dimension); insert.put(3,cx);
        insert.put(4,cz); insert.put(5,id); insert.done();
    }
    return EC_OK;
}
std::string localTime(Time millis) {
    using namespace std::chrono;
    auto at=sys_time<milliseconds>{milliseconds{millis}}+hours{8};
    const auto date=floor<days>(at);
    const year_month_day ymd(date);
    const hh_mm_ss clock(at-date);
    auto two=[](auto n) { return std::string(n<10 ? "0" : "")+std::to_string(n); };
    return std::to_string(static_cast<int>(ymd.year()))+"-"+two(static_cast<unsigned>(ymd.month()))+
        "-"+two(static_cast<unsigned>(ymd.day()))+" "+two(clock.hours().count())+":"+
        two(clock.minutes().count())+":"+two(clock.seconds().count());
}
std::string position(const Query& q,int col) {
    return "维度 "+std::to_string(q.num(col))+" ("+std::to_string(q.num(col+1))+", "+
        std::to_string(q.num(col+2))+", "+std::to_string(q.num(col+3))+")";
}
} // namespace

struct World::State {
    sqlite3* db{};
    struct Invite {
        EcId128 token, sender, recipient;
        uint64_t senderSession, recipientSession;
        Time deadline, readyAt;
        bool accepted;
    };
    std::vector<Invite> invitations;
    ~State() { if (db) sqlite3_close_v2(db); }
};

World::World(const std::string& path,Time appliedAt):state(std::make_unique<State>()) {
    const bool existed=std::filesystem::exists(std::filesystem::u8path(path));
    check(sqlite3_open_v2(path.c_str(),&state->db,SQLITE_OPEN_READWRITE|SQLITE_OPEN_CREATE,nullptr));
    auto* db=state->db;
    check(sqlite3_busy_timeout(db,100));
    const auto version=scalar(db,"PRAGMA user_version");
    if (version==0) {
        if (existed || scalar(db,"SELECT count(*) FROM sqlite_master WHERE name NOT LIKE 'sqlite_%'"))
            throw std::runtime_error("Unrecognized World store");
    } else if (version!=1 && version!=2) throw std::runtime_error("Unsupported World schema");
    if (version) verifyWorldSchema(db,static_cast<int>(version));
    if (version==1) backupWorldV1(db,path,appliedAt);
    exec(db,"PRAGMA foreign_keys=ON; PRAGMA synchronous=FULL; PRAGMA trusted_schema=OFF");
    {
        Query mode(db,"PRAGMA journal_mode=WAL");
        if (!mode.row() || mode.str(0)!="wal") throw std::runtime_error("World WAL required");
    }
    if (version<2) {
        Tx tx(db);
        if (!version) {
            exec(db,schema);
            Query base(db,"INSERT INTO schema_migration(version,checksum,appliedAt) VALUES(1,?,?)");
            base.put(1,checksum);base.put(2,appliedAt);base.done();
        }
        exec(db,expansionSchema);
        Query add(db,"INSERT INTO schema_migration(version,checksum,appliedAt) VALUES(2,?,?)");
        add.put(1,expansionChecksum);add.put(2,appliedAt);add.done();
        verifyWorldSchema(db,2);
        tx.commit();
    }
}
World::~World()=default;

EcStatus World::observe(const EwObservation& e) {
    if (!nonzero(e.actor) || e.reserved) return EC_INVALID_ARGUMENT;
    const auto who=key(e.actor);
    auto* db=state->db;
    if (e.operation==EW_OBS_JOIN) {
        if (e.flags || e.home_slot || nonzero(e.home_revision)) return EC_INVALID_ARGUMENT;
        playerRecord(db,who);
        return EC_OK;
    }
    if (!nonzero(e.event_id) || !validTime(e.unix_ms) || !valid(e.position)) return EC_INVALID_ARGUMENT;
    if (e.operation==EW_OBS_FIRST_LAND) {
        if (e.flags!=EW_CHECKED_AREA || e.home_slot || nonzero(e.home_revision)) return EC_DENIED;
    } else if (e.operation==EW_OBS_SET_HOME || e.operation==EW_OBS_SHARE_HOME) {
        if (e.home_slot<1 || e.home_slot>4) return EC_INVALID_ARGUMENT;
        if (e.operation==EW_OBS_SET_HOME && (e.flags!=EW_SAFE_GROUND || nonzero(e.home_revision))) return EC_DENIED;
        if (e.operation==EW_OBS_SHARE_HOME && (e.flags!=EW_SHARE_CONFIRMED || !nonzero(e.home_revision))) return EC_DENIED;
    } else if (e.operation!=EW_OBS_DEATH || e.flags || e.home_slot || nonzero(e.home_revision))
        return EC_INVALID_ARGUMENT;
    const auto& p=e.position;
    const auto token=key(e.event_id);
    const auto fingerprint=nativeEventFingerprint(e.actor,e.operation,p,e.home_slot,e.home_revision);
    Tx tx(db);
    Query replay(db,"SELECT fingerprint,seenAt FROM native_events WHERE event=?");
    replay.put(1,token);
    if (replay.row()) return replay.str(0)==fingerprint && replay.num(1)==e.unix_ms ? EC_OK : EC_CONFLICT;
    playerRecord(db,who);
    Query event(db,"INSERT INTO native_events(event,fingerprint,seenAt) VALUES(?,?,?)");
    event.put(1,token); event.put(2,fingerprint); event.put(3,e.unix_ms); event.done();
    if (e.operation==EW_OBS_FIRST_LAND) {
        const auto status=firstLand(db,p,who,token);
        if (status!=EC_OK) return status;
    } else if (e.operation==EW_OBS_SET_HOME) {
        const auto land=findLand(db,p);
        if (land.id && role(db,land,who)==Visitor) return EC_DENIED;
        Query save(db,"INSERT INTO homes(owner,slot,world,dimension,x,y,z,revision) VALUES(?,?,?,?,?,?,?,?) "
            "ON CONFLICT(owner,slot) DO UPDATE SET world=excluded.world,dimension=excluded.dimension,"
            "x=excluded.x,y=excluded.y,z=excluded.z,revision=excluded.revision,shared=0");
        save.put(1,who); save.put(2,e.home_slot); save.block(3,p); save.put(8,token); save.done();
    } else if (e.operation==EW_OBS_SHARE_HOME) {
        if (!ownsPublicFootprint(db,p,who)) return EC_DENIED;
        Query expose(db,"UPDATE homes SET shared=1,revision=? WHERE owner=? AND slot=? AND revision=? "
            "AND shared=0 AND world=? AND dimension=? AND x=? AND y=? AND z=?");
        expose.put(1,token); expose.put(2,who); expose.put(3,e.home_slot);
        expose.put(4,key(e.home_revision)); expose.block(5,p);
        expose.done();
        if (sqlite3_changes(db)!=1) return EC_CONFLICT;
    } else {
        Query death(db,"INSERT INTO deaths(event,player,world,dimension,x,y,z,diedAt) VALUES(?,?,?,?,?,?,?,?)");
        death.put(1,token); death.put(2,who); death.block(3,p); death.put(8,e.unix_ms); death.done();
    }
    tx.commit();
    return EC_OK;
}

EcStatus World::policy(const EwPolicyQuery& q) {
    auto* db=state->db;
    if (q.action==EW_CONTAINER_AUTOMATION || q.action==EW_PISTON) {
        // Engine-only, verified endpoints in one exact save. No actor or
        // client flags can authorize moving material across parcel boundaries.
        if (q.flags || nonzero(q.actor) || nonzero(q.peer) || nonzero(q.death_event) || q.unix_ms ||
            !valid(q.at) || !valid(q.other) || q.at.dimension>2 || !sameWorld(q.at,q.other) ||
            q.at.y < -2048 || q.at.y >= 2048 || q.other.y < -2048 || q.other.y >= 2048)
            return EC_DENIED;
        return findLand(db,q.at).id==findLand(db,q.other).id ? EC_OK : EC_DENIED;
    }
    if (q.action==EW_FIRE_PLACEMENT) {
        if (q.flags || !valid(q.at) || q.at.dimension>2 || nonzero(q.actor) ||
            nonzero(q.peer) || nonzero(q.death_event) || q.unix_ms ||
            nonzero(q.other.world_instance) || q.other.dimension || q.other.x || q.other.y || q.other.z)
            return EC_DENIED;
        return findLand(db,q.at).id ? EC_DENIED : EC_OK;
    }
    if (q.action==EW_HUB_LANDING) {
        if (q.flags || !nonzero(q.actor) || !valid(q.at) || q.at.dimension!=0 ||
            q.at.x<=-blockLimit || q.at.x>=blockLimit-1 ||
            q.at.z<=-blockLimit || q.at.z>=blockLimit-1) return EC_DENIED;
        Tx view(db,false);
        if (!hasPlayer(db,key(q.actor))) return EC_DENIED;
        // A public Hub cannot land a visitor on a private claim, even when
        // the clicked player personally has builder or owner privileges.
        for (int dx=-1;dx<=1;++dx) for (int dz=-1;dz<=1;++dz) {
            auto cell=q.at;
            cell.x+=dx;
            cell.z+=dz;
            if (findLand(db,cell).id) return EC_DENIED;
        }
        view.commit();
        return EC_OK;
    }
    if (q.action>=EW_BOUND_ITEM_MOVE && q.action<=EW_BOUND_ITEM_DEATH) {
        // Host authenticates ownership against the issued record, never lore alone.
        if (q.flags!=EW_VERIFIED_BOUND_OWNER || !nonzero(q.actor)) return EC_DENIED;
        return q.action==EW_BOUND_ITEM_MOVE ? EC_OK : EC_DENIED;
    }
    if (q.action>=EW_LOOT_PICKUP && q.action<=EW_LOOT_DESPAWN) {
        if (q.flags || !nonzero(q.death_event) || !validTime(q.unix_ms) || !valid(q.at))
            return EC_INVALID_ARGUMENT;
        Query death(db,"SELECT player,world,dimension,diedAt FROM deaths WHERE event=?");
        death.put(1,key(q.death_event));
        if (!death.row() || death.str(1)!=key(q.at.world_instance) || death.num(2)!=q.at.dimension)
            return EC_DENIED;
        const auto expires=death.num(3)+600000;
        if (q.action==EW_LOOT_PICKUP)
            return nonzero(q.actor) && (q.unix_ms>=expires || death.str(0)==key(q.actor)) ? EC_OK : EC_DENIED;
        // A sweep sharing the expiry second must also skip this relic.
        if (q.action==EW_LOOT_CLEAN) return q.unix_ms/1000>expires/1000 ? EC_OK : EC_DENIED;
        return q.unix_ms>=expires ? EC_OK : EC_DENIED;
    }
    if (!valid(q.at) || !q.action || q.action>EW_DUEL) return EC_INVALID_ARGUMENT;
    if (q.action!=EW_DUEL && q.flags) return EC_INVALID_ARGUMENT;
    if (q.action==EW_MOVE || q.action==EW_TALK_NPC) return EC_OK;
    const auto land=findLand(db,q.at);
    if (q.action==EW_EXPLOSION) return land.id ? EC_DENIED : EC_OK;
    if (q.action==EW_FIRE || q.action==EW_DUEL) {
        if (!valid(q.other) || !sameWorld(q.at,q.other)) return EC_DENIED;
        const auto other=findLand(db,q.other);
        if (q.action==EW_FIRE) return !land.id && !other.id ? EC_OK : EC_DENIED;
        if (!nonzero(q.actor) || !nonzero(q.peer) || same(q.actor,q.peer) ||
            (q.flags & ~(EW_PRIMARY_SAFE_ZONE|EW_OTHER_SAFE_ZONE|EW_CURRENT_ARENA_EXCEPTION)))
            return EC_DENIED;
        if ((q.flags & (EW_PRIMARY_SAFE_ZONE|EW_OTHER_SAFE_ZONE)) &&
            !(q.flags & EW_CURRENT_ARENA_EXCEPTION)) return EC_DENIED;
        if (land.id || other.id) return EC_DENIED;
        return duelEnabled(db,key(q.actor)) && duelEnabled(db,key(q.peer)) ? EC_OK : EC_DENIED;
    }
    if (!nonzero(q.actor)) return EC_DENIED;
    if (!land.id) return EC_OK;
    const auto permission=role(db,land,key(q.actor));
    if (q.action==EW_OPEN || q.action==EW_TAKE) return permission>=Manager ? EC_OK : EC_DENIED;
    return permission>=Builder ? EC_OK : EC_DENIED;
}

EcStatus World::travel(const EwTravelAction& a,Time now,SocialCheck mayInvite) {
    if (!nonzero(a.actor) || !a.actor_session || now<0 ||
        now>std::numeric_limits<Time>::max()-60000) return EC_INVALID_ARGUMENT;
    using Invite=State::Invite;
    auto& pending=state->invitations;
    std::erase_if(pending,[&](const Invite& i){ return now>=i.deadline; });
    if (a.action==EW_TRAVEL_MOVED || a.action==EW_TRAVEL_DISCONNECT) {
        if (a.flags) return EC_INVALID_ARGUMENT;
        std::erase_if(pending,[&](const Invite& i) {
            const bool sender=same(i.sender,a.actor) && i.senderSession==a.actor_session;
            const bool target=same(i.recipient,a.actor) && i.recipientSession==a.actor_session;
            return a.action==EW_TRAVEL_MOVED ? (sender && i.accepted) : (sender || target);
        });
        return EC_OK;
    }
    if (!nonzero(a.peer) || !a.peer_session || same(a.actor,a.peer) || !nonzero(a.invitation))
        return EC_INVALID_ARGUMENT;
    if (a.flags!=0 && a.flags!=EW_VERIFIED_SOCIAL_ALLOWED) return EC_INVALID_ARGUMENT;
    if (a.action==EW_TRAVEL_INVITE) {
        if (!mayInvite || !mayInvite(a.actor,a.peer)) return EC_DENIED;
        if (pending.size()>=maxInvitations) return EC_LIMIT_EXCEEDED;
        for (const auto& i:pending) if (same(i.token,a.invitation) ||
            same(i.sender,a.actor) || same(i.recipient,a.peer)) return EC_CONFLICT;
        pending.push_back({a.invitation,a.actor,a.peer,a.actor_session,a.peer_session,now+60000,0,false});
        return EC_OK;
    }
    auto it=std::find_if(pending.begin(),pending.end(),[&](const Invite& i) {
        return same(i.token,a.invitation);
    });
    if (it==pending.end()) return EC_NOT_FOUND;
    if (a.action==EW_TRAVEL_CANCEL) {
        const auto senderMatch=same(it->sender,a.actor) && same(it->recipient,a.peer) &&
            it->senderSession==a.actor_session && it->recipientSession==a.peer_session;
        const auto recipientMatch=same(it->recipient,a.actor) && same(it->sender,a.peer) &&
            it->recipientSession==a.actor_session && it->senderSession==a.peer_session;
        if (!senderMatch && !recipientMatch) return EC_DENIED;
        pending.erase(it);
        return EC_OK;
    }
    if (a.action==EW_TRAVEL_READY || a.action==EW_TRAVEL_RECHECK) {
        if (!it->accepted || !same(it->sender,a.actor) || it->senderSession!=a.actor_session ||
            !same(it->recipient,a.peer) || it->recipientSession!=a.peer_session) return EC_DENIED;
        if (!mayInvite || !mayInvite(it->sender,it->recipient)) {
            pending.erase(it);
            return EC_DENIED;
        }
        if (now<it->readyAt) return EC_PENDING;
        if (a.action==EW_TRAVEL_READY) pending.erase(it);
        return EC_OK;
    }
    if (it->accepted || !same(it->recipient,a.actor) || it->recipientSession!=a.actor_session ||
        !same(it->sender,a.peer) || it->senderSession!=a.peer_session) return EC_DENIED;
    if (a.action==EW_TRAVEL_DECLINE) { pending.erase(it); return EC_OK; }
    if (a.action!=EW_TRAVEL_ACCEPT || now>std::numeric_limits<Time>::max()-65000) return EC_INVALID_ARGUMENT;
    if (!mayInvite || !mayInvite(it->sender,it->recipient)) {
        pending.erase(it);
        return EC_DENIED;
    }
    it->accepted=true;
    it->readyAt=now+5000;
    it->deadline=it->readyAt+60000; // Five seconds still, then bound an abandoned handoff.
    return EC_OK;
}

Result World::duel(EcPlayerId player,Text args) {
    if (!nonzero(player)) return {EC_DENIED,"未确认身份"};
    auto* db=state->db;
    const auto who=key(player);
    if (!args.empty()) {
        if (args!="on" && args!="off") return {EC_INVALID_ARGUMENT,"请选择开启或关闭比武切磋。"};
        Query q(db,"INSERT INTO known_players(player,duel) VALUES(?,?) "
                   "ON CONFLICT(player) DO UPDATE SET duel=excluded.duel");
        q.put(1,who); q.put(2,args=="on"?1:0); q.done();
    }
    return {EC_OK,duelEnabled(db,who) ? "比武切磋：开启，仍须双方同意。" : "比武切磋：关闭。"};
}

namespace {
bool sameExpansionGeometry(const EwLandExpansionCandidate& a,const EwLandExpansionCandidate& b) {
    return same(a.owner,b.owner) && same(a.world_instance,b.world_instance) && same(a.original_claim,b.original_claim) &&
        a.land_id==b.land_id && a.dimension==b.dimension && a.center_x==b.center_x && a.center_z==b.center_z &&
        a.x0==b.x0 && a.z0==b.z0 && a.next_x0==b.next_x0 && a.next_z0==b.next_z0 &&
        a.width==b.width && a.next_width==b.next_width && a.price_minor==b.price_minor &&
        a.reputation_threshold==b.reputation_threshold;
}
std::optional<EcId128> exactKey(Text wire) {
    if (!playerKey(wire)) return {};
    EcId128 id{};
    const auto h=std::from_chars(wire.data(),wire.data()+16,id.high,16);
    const auto l=std::from_chars(wire.data()+16,wire.data()+32,id.low,16);
    return h.ec==std::errc{} && l.ec==std::errc{} && nonzero(id)?std::optional<EcId128>{id}:std::nullopt;
}
bool correctLandCells(sqlite3* db,Time land,Text world,int dim,int x0,int z0,int width) {
    Query index(db,"SELECT world,dimension,cx,cz FROM land_cells WHERE land=? ORDER BY cx,cz");
    index.put(1,land);
    for (int x=cell(x0);x<=cell(x0+width-1);++x)
        for (int z=cell(z0);z<=cell(z0+width-1);++z)
            if (!index.row() || index.str(0)!=world || index.num(1)!=dim || index.num(2)!=x || index.num(3)!=z)
                return false;
    return !index.row();
}
EcStatus calculateExpansion(sqlite3* db,const EwLandExpansionQuery& q,EwLandExpansionCandidate& out,EcRequestId& revision) {
    if (!nonzero(q.actor) || !valid(q.at) || q.at.dimension!=0 ||
        q.at.y < -2048 || q.at.y>=2048) return EC_INVALID_ARGUMENT;
    const auto owner=key(q.actor),world=key(q.at.world_instance);
    if (!hasPlayer(db,owner)) return EC_DENIED;
    const auto lot=findLand(db,q.at);
    // A builder or manager may not view, quote or reserve another owner's expansion.
    if (!lot.id || lot.owner!=owner) return EC_NOT_FOUND;
    Query row(db,"SELECT owner,world,dimension,x0,z0,width,source,coalesce(expansionRevision,source) FROM lands WHERE id=?");
    row.put(1,lot.id);
    if (!row.row() || row.str(0)!=owner || row.str(1)!=world || row.num(2)!=0) return EC_CONFLICT;
    const auto x0=row.num(3),z0=row.num(4),width=row.num(5);
    const auto source=row.str(6),rev=row.str(7);
    if (row.row() || !playerKey(source) || x0 < -blockLimit || z0 < -blockLimit ||
        x0>=blockLimit || z0>=blockLimit) return EC_STORAGE_FAILURE;
    const auto current=std::find_if(std::begin(tiers),std::end(tiers),[&](const auto& t){return t.width==width;});
    if (current==std::end(tiers) || x0+width>blockLimit || z0+width>blockLimit ||
        q.at.x<x0 || q.at.x>=x0+width || q.at.z<z0 || q.at.z>=z0+width) return EC_STORAGE_FAILURE;
    const auto cx=static_cast<int>(x0+width/2),cz=static_cast<int>(z0+width/2);
    if (width==32 && source!=rev) return EC_STORAGE_FAILURE;
    if (width>32) {
        Query history(db,"SELECT 1 FROM land_expansion_orders WHERE orderId=? AND land=? "
                         "AND owner=? AND world=? AND firstSource=? AND dimension=0 AND state IN (3,5) "
                         "AND centerX=? AND centerZ=? AND newWidth=?");
        history.put(1,rev);history.put(2,lot.id);history.put(3,owner);history.put(4,world);history.put(5,source);
        history.put(6,cx);history.put(7,cz);history.put(8,width);
        if (!history.row()) return EC_STORAGE_FAILURE;
    }
    const auto stable=exactKey(rev);
    if (!stable) return EC_STORAGE_FAILURE;
    revision=*stable;
    // The immutable first-claim event supplies the original center. Recover its
    // elevation only from the stored exact fingerprint, not from current feet.
    EcId128 evidence{};
    const auto hi=std::from_chars(source.data(),source.data()+16,evidence.high,16);
    const auto lo=std::from_chars(source.data()+16,source.data()+32,evidence.low,16);
    if (hi.ec!=std::errc{} || lo.ec!=std::errc{} || !nonzero(evidence)) return EC_STORAGE_FAILURE;
    Query proof(db,"SELECT fingerprint,seenAt FROM native_events WHERE event=?");
    proof.put(1,source);
    if (!proof.row() || !validTime(proof.num(1))) return EC_STORAGE_FAILURE;
    const auto recorded=proof.str(0);
    const auto prefix=owner+":"+std::to_string(EW_OBS_FIRST_LAND)+":"+world+":0:"+std::to_string(cx)+":";
    const auto suffix=":"+std::to_string(cz)+":0:"+key({});
    if (!recorded.starts_with(prefix) || !recorded.ends_with(suffix) ||
        recorded.size()<=prefix.size()+suffix.size() || proof.row()) return EC_STORAGE_FAILURE;
    const std::string_view height(recorded.data()+prefix.size(),recorded.size()-prefix.size()-suffix.size());
    int originalY{};
    const auto nativeY=std::from_chars(height.data(),height.data()+height.size(),originalY);
    if (nativeY.ec!=std::errc{} || nativeY.ptr!=height.data()+height.size() ||
        originalY < -2048 || originalY>=2048 ||
        recorded!=nativeEventFingerprint(q.actor,EW_OBS_FIRST_LAND,{q.at.world_instance,0,cx,originalY,cz},0,{}))
        return EC_STORAGE_FAILURE;

    // Verify the candidate's existing index is complete, then compare the new
    // rectangle against the authoritative parcels (not only an index that
    // could have a missing entry). Closed-open sides may touch, never overlap.
    if (!correctLandCells(db,lot.id,world,0,static_cast<int>(x0),static_cast<int>(z0),static_cast<int>(width)))
        return EC_STORAGE_FAILURE;
    if (current+1==std::end(tiers)) return EC_LIMIT_EXCEEDED;
    const auto nextTier=*(current+1);
    const auto nx=cx-nextTier.width/2,nz=cz-nextTier.width/2;
    const auto x1=nx+nextTier.width,z1=nz+nextTier.width;
    if (nx < -blockLimit || nz < -blockLimit || x1>blockLimit || z1>blockLimit) return EC_DENIED;
    Query overlap(db,"SELECT 1 FROM lands WHERE id!=? AND world=? AND dimension=? "
                     "AND x0<? AND x0+width>? AND z0<? AND z0+width>? LIMIT 1");
    overlap.put(1,lot.id);overlap.put(2,world);overlap.put(3,0);
    overlap.put(4,x1);overlap.put(5,nx);overlap.put(6,z1);overlap.put(7,nz);
    if (overlap.row()) return EC_CONFLICT;
    out={sizeof(out),EW_LAND_EXPANSION_VERSION,q.actor,evidence,q.at.world_instance,lot.id,
        nextTier.requiredReputation,nextTier.priceMinor,0,cx,cz,static_cast<int>(x0),static_cast<int>(z0),
        nx,nz,static_cast<uint32_t>(width),static_cast<uint32_t>(nextTier.width),0};
    return EC_OK;
}

bool sameExpansionOriginal(const LandExpansionOriginal& a,const LandExpansionOriginal& b) {
    return same(a.order,b.order) && same(a.baseRevision,b.baseRevision) && sameExpansionGeometry(a.geometry,b.geometry);
}
bool overlappingReservation(sqlite3* db,const EwLandExpansionCandidate& c,EcRequestId excluded) {
    const auto w=static_cast<int>(c.next_width);
    Query other(db,"SELECT 1 FROM land_expansion_orders WHERE world=? AND dimension=? AND state IN (1,2,3) "
                   "AND orderId!=? AND centerX-newWidth/2<? AND centerX+newWidth/2>? "
                   "AND centerZ-newWidth/2<? AND centerZ+newWidth/2>? LIMIT 1");
    other.put(1,key(c.world_instance));other.put(2,c.dimension);other.put(3,key(excluded));
    other.put(4,c.next_x0+w);other.put(5,c.next_x0);
    other.put(6,c.next_z0+w);other.put(7,c.next_z0);
    return other.row();
}
EcStatus expansionRow(sqlite3* db,EcPlayerId actor,EcId128 world,EcRequestId order,LandExpansionOriginal& out) {
    if (!nonzero(actor) || !nonzero(world)) return EC_INVALID_ARGUMENT;
    std::string id;
    if (!nonzero(order)) {
        Query pending(db,"SELECT orderId FROM land_expansion_orders WHERE owner=? AND world=? AND state IN (1,2,3)");
        pending.put(1,key(actor));pending.put(2,key(world));
        if (!pending.row()) return EC_NOT_FOUND;
        id=pending.str(0);
        if (pending.row()) return EC_STORAGE_FAILURE;
    } else id=key(order);
    Query q(db,"SELECT land,firstSource,baseRevision,dimension,centerX,centerZ,oldWidth,newWidth,reqRep,priceMinor,"
               "state,coalesce(walletHold,''),coalesce(walletAttempt,''),coalesce(cancelProof,''),"
               "coalesce(captureProof,''),createdAt,updatedAt FROM land_expansion_orders WHERE orderId=? AND owner=? AND world=?");
    q.put(1,id);q.put(2,key(actor));q.put(3,key(world));
    if (!q.row()) return EC_NOT_FOUND;
    const auto canonical=exactKey(id),source=exactKey(q.str(1)),rev=exactKey(q.str(2));
    if (!canonical || !source || !rev || q.num(3)!=0 || q.num(0)<=0 || q.num(10)<1 || q.num(10)>5)
        return EC_STORAGE_FAILURE;
    const auto cx=static_cast<int>(q.num(4)),cz=static_cast<int>(q.num(5));
    const auto old=static_cast<int>(q.num(6)),next=static_cast<int>(q.num(7));
    const auto getId=[&](int i)->EcRequestId {
        const auto s=q.str(i);
        if (s.empty()) return {};
        const auto checked=exactKey(s);
        if (!checked) throw std::runtime_error("Invalid expansion receipt ID");
        return *checked;
    };
    out.geometry={sizeof(out.geometry),EW_LAND_EXPANSION_VERSION,actor,*source,world,q.num(0),
                  q.num(8),q.num(9),0,cx,cz,cx-old/2,cz-old/2,cx-next/2,cz-next/2,
                  static_cast<uint32_t>(old),static_cast<uint32_t>(next),0};
    out.order=*canonical;out.baseRevision=*rev;
    out.state=static_cast<LandExpansionState>(q.num(10));
    out.walletHold=getId(11);out.walletAttempt=getId(12);out.cancelProof=getId(13);out.captureProof=getId(14);
    out.createdAt=q.num(15);out.changedAt=q.num(16);
    if (q.row()) return EC_STORAGE_FAILURE;
    if (out.state==LandExpansionState::Applied) {
        // This is the only positive world-leg evidence allowed to reach Core.
        // Later settled-history lookups do not pretend to show present geometry.
        Query applied(db,"SELECT 1 FROM lands WHERE id=? AND owner=? AND world=? AND dimension=0 AND source=? "
                         "AND x0=? AND z0=? AND width=? AND expansionRevision=?");
        applied.put(1,out.geometry.land_id);applied.put(2,key(actor));applied.put(3,key(world));
        applied.put(4,key(*source));applied.put(5,out.geometry.next_x0);applied.put(6,out.geometry.next_z0);
        applied.put(7,next);applied.put(8,id);
        if (!applied.row() || !correctLandCells(db,out.geometry.land_id,key(world),0,
                out.geometry.next_x0,out.geometry.next_z0,next)) return EC_STORAGE_FAILURE;
    }
    return EC_OK;
}
} // namespace

EcStatus World::inspectLandExpansion(const EwLandExpansionQuery& q,EwLandExpansionCandidate& out) {
    EcRequestId revision{};
    return inspectLandExpansionRevision(q,nullptr,out,revision);
}
EcStatus World::inspectLandExpansionRevision(const EwLandExpansionQuery& q,const LandExpansionOriginal* exact,
                                              EwLandExpansionCandidate& out,EcRequestId& revision) {
    auto* db=state->db; Tx snapshot(db,false);
    const auto status=calculateExpansion(db,q,out,revision);
    if (status!=EC_OK) return status;
    EcRequestId exclude{};
    if (exact) {
        LandExpansionOriginal found{};
        if (!nonzero(exact->order) ||
            expansionRow(db,q.actor,q.at.world_instance,exact->order,found)!=EC_OK ||
            !sameExpansionOriginal(*exact,found) || !sameExpansionGeometry(out,found.geometry) ||
            !same(revision,found.baseRevision) ||
            (found.state!=LandExpansionState::Reserved && found.state!=LandExpansionState::Armed))
            return EC_CONFLICT;
        exclude=found.order;
    }
    if (overlappingReservation(db,out,exclude)) return EC_CONFLICT;
    snapshot.commit();
    return EC_OK;
}
EcStatus World::readLandExpansion(EcPlayerId actor,EcId128 world,EcRequestId order,LandExpansionOriginal& out) {
    auto* db=state->db; Tx snapshot(db,false);
    const auto status=expansionRow(db,actor,world,order,out);
    if (status==EC_OK) snapshot.commit();
    return status;
}
EcStatus World::reserveLandExpansion(const EwLandExpansionQuery& q,const EwLandExpansionCandidate& confirmed,
                                      EcRequestId expectedRevision,EcRequestId order,Time now,LandExpansionOriginal& out) {
    if (!nonzero(expectedRevision) || !nonzero(order) || !validTime(now) || now==0) return EC_INVALID_ARGUMENT;
    auto* db=state->db; Tx tx(db);
    const auto prior=expansionRow(db,q.actor,q.at.world_instance,order,out);
    if (prior==EC_OK) {
        if (!sameExpansionGeometry(confirmed,out.geometry) || !same(expectedRevision,out.baseRevision)) return EC_CONFLICT;
        tx.commit();return EC_OK;
    }
    if (prior!=EC_NOT_FOUND) return prior;
    EwLandExpansionCandidate current{};
    EcRequestId rev{};
    const auto status=calculateExpansion(db,q,current,rev);
    if (status!=EC_OK) return status;
    if (!sameExpansionGeometry(confirmed,current) || !same(expectedRevision,rev) || same(rev,order) || overlappingReservation(db,current,order))
        return EC_CONFLICT;
    Query existing(db,"SELECT 1 FROM land_expansion_orders WHERE orderId=? OR "
                      "(state IN (1,2,3) AND (land=? OR owner=?)) LIMIT 1");
    existing.put(1,key(order));existing.put(2,current.land_id);existing.put(3,key(q.actor));
    if (existing.row()) return EC_CONFLICT;
    Query add(db,"INSERT INTO land_expansion_orders(orderId,land,owner,world,dimension,firstSource,baseRevision,"
                  "centerX,centerZ,oldWidth,newWidth,reqRep,priceMinor,state,createdAt,updatedAt) "
                  "VALUES(?,?,?,?,0,?,?,?,?,?,?,?,?,1,?,?)");
    add.put(1,key(order));add.put(2,current.land_id);add.put(3,key(q.actor));add.put(4,key(q.at.world_instance));
    add.put(5,key(current.original_claim));add.put(6,key(rev));add.put(7,current.center_x);add.put(8,current.center_z);
    add.put(9,current.width);add.put(10,current.next_width);add.put(11,current.reputation_threshold);
    add.put(12,current.price_minor);add.put(13,now);add.put(14,now);add.done();
    if (expansionRow(db,q.actor,q.at.world_instance,order,out)!=EC_OK) return EC_STORAGE_FAILURE;
    tx.commit();return EC_OK;
}
EcStatus World::armLandExpansion(const LandExpansionOriginal& expected,EcRequestId hold,EcRequestId attempt,
                                 Time now,LandExpansionOriginal& out) {
    if (!nonzero(expected.order) || !nonzero(hold) || !nonzero(attempt) ||
        same(hold,attempt) || same(hold,expected.order) || same(attempt,expected.order) || !validTime(now))
        return EC_INVALID_ARGUMENT;
    auto* db=state->db; Tx tx(db);
    const auto& g=expected.geometry;
    const auto found=expansionRow(db,g.owner,g.world_instance,expected.order,out);
    if (found!=EC_OK) return found;
    if (!sameExpansionOriginal(expected,out)) return EC_CONFLICT;
    if (out.state==LandExpansionState::Armed || out.state==LandExpansionState::Applied ||
        out.state==LandExpansionState::Settled) {
        if (!same(hold,out.walletHold) || !same(attempt,out.walletAttempt)) return EC_CONFLICT;
        tx.commit();return EC_OK;
    }
    if (out.state!=LandExpansionState::Reserved) return EC_CONFLICT;
    Query update(db,"UPDATE land_expansion_orders SET state=2,walletHold=?,walletAttempt=?,updatedAt=? "
                    "WHERE orderId=? AND state=1");
    update.put(1,key(hold));update.put(2,key(attempt));update.put(3,std::max(now,out.changedAt));
    update.put(4,key(expected.order));update.done();
    if (sqlite3_changes(db)!=1 || expansionRow(db,g.owner,g.world_instance,expected.order,out)!=EC_OK) return EC_STORAGE_FAILURE;
    tx.commit();return EC_OK;
}
EcStatus World::applyLandExpansion(const EwLandExpansionQuery& q,const LandExpansionOriginal& expected,
                                   Time now,LandExpansionOriginal& out) {
    if (!nonzero(expected.order) || !validTime(now)) return EC_INVALID_ARGUMENT;
    auto* db=state->db; Tx tx(db);
    const auto found=expansionRow(db,q.actor,q.at.world_instance,expected.order,out);
    if (found!=EC_OK) return found;
    if (!sameExpansionOriginal(expected,out) || !same(expected.walletHold,out.walletHold) ||
        !same(expected.walletAttempt,out.walletAttempt)) return EC_CONFLICT;
    if (out.state==LandExpansionState::Applied || out.state==LandExpansionState::Settled) {tx.commit();return EC_OK;}
    if (out.state!=LandExpansionState::Armed) return EC_CONFLICT;
    EwLandExpansionCandidate g{};
    EcId128 revision{};
    const auto current=calculateExpansion(db,q,g,revision);
    if (current!=EC_OK || !sameExpansionGeometry(out.geometry,g) || !same(revision,out.baseRevision) ||
        overlappingReservation(db,g,expected.order)) return EC_CONFLICT;
    const auto newRev=key(expected.order),world=key(g.world_instance);
    Query update(db,"UPDATE lands SET x0=?,z0=?,width=?,expansionRevision=? "
                    "WHERE id=? AND owner=? AND world=? AND dimension=0 AND source=? "
                    "AND coalesce(expansionRevision,source)=? AND width=? AND x0=? AND z0=?");
    update.put(1,g.next_x0);update.put(2,g.next_z0);update.put(3,g.next_width);update.put(4,newRev);
    update.put(5,g.land_id);update.put(6,key(g.owner));update.put(7,world);update.put(8,key(g.original_claim));
    update.put(9,key(revision));update.put(10,g.width);update.put(11,g.x0);update.put(12,g.z0);update.done();
    if (sqlite3_changes(db)!=1) return EC_CONFLICT;
    Query clear(db,"DELETE FROM land_cells WHERE land=?");clear.put(1,g.land_id);clear.done();
    const auto w=static_cast<int>(g.next_width);
    for (int cx=cell(g.next_x0);cx<=cell(g.next_x0+w-1);++cx) for (int cz=cell(g.next_z0);cz<=cell(g.next_z0+w-1);++cz) {
        Query row(db,"INSERT INTO land_cells(world,dimension,cx,cz,land) VALUES(?,0,?,?,?)");
        row.put(1,world);row.put(2,cx);row.put(3,cz);row.put(4,g.land_id);row.done();
    }
    Query finish(db,"UPDATE land_expansion_orders SET state=3,updatedAt=? WHERE orderId=? AND state=2");
    finish.put(1,std::max(now,out.changedAt));finish.put(2,newRev);finish.done();
    if (sqlite3_changes(db)!=1 || expansionRow(db,q.actor,q.at.world_instance,expected.order,out)!=EC_OK)
        return EC_STORAGE_FAILURE;
    tx.commit();return EC_OK;
}
EcStatus World::cancelLandExpansion(const LandExpansionOriginal& expected,EcRequestId coreClosed,Time now,
                                    LandExpansionOriginal& out) {
    if (!nonzero(coreClosed) || !nonzero(expected.order) || same(coreClosed,expected.order) || !validTime(now))
        return EC_INVALID_ARGUMENT;
    auto* db=state->db; Tx tx(db);
    const auto& g=expected.geometry;
    const auto status=expansionRow(db,g.owner,g.world_instance,expected.order,out);
    if (status!=EC_OK) return status;
    if (!sameExpansionOriginal(expected,out)) return EC_CONFLICT;
    if (out.state==LandExpansionState::Cancelled) {
        if (!same(coreClosed,out.cancelProof)) return EC_CONFLICT;
        tx.commit();return EC_OK;
    }
    if (out.state!=LandExpansionState::Reserved) return EC_CONFLICT;
    // The future trusted adapter must have reread an exact unattempted Core
    // release OR no-hold tombstone; absence of a row is never a proof.
    Query change(db,"UPDATE land_expansion_orders SET state=4,cancelProof=?,updatedAt=? WHERE orderId=? AND state=1");
    change.put(1,key(coreClosed));change.put(2,std::max(now,out.changedAt));change.put(3,key(expected.order));
    change.done();
    if (sqlite3_changes(db)!=1 || expansionRow(db,g.owner,g.world_instance,expected.order,out)!=EC_OK)
        return EC_STORAGE_FAILURE;
    tx.commit();return EC_OK;
}
EcStatus World::settleLandExpansion(const LandExpansionOriginal& expected,EcRequestId coreCaptured,Time now,
                                    LandExpansionOriginal& out) {
    if (!nonzero(coreCaptured) || !nonzero(expected.order) || same(coreCaptured,expected.order) || !validTime(now))
        return EC_INVALID_ARGUMENT;
    auto* db=state->db; Tx tx(db);
    const auto& g=expected.geometry;
    const auto status=expansionRow(db,g.owner,g.world_instance,expected.order,out);
    if (status!=EC_OK) return status;
    if (!sameExpansionOriginal(expected,out) || !same(expected.walletHold,out.walletHold) ||
        !same(expected.walletAttempt,out.walletAttempt)) return EC_CONFLICT;
    if (out.state==LandExpansionState::Settled) {
        if (!same(coreCaptured,out.captureProof)) return EC_CONFLICT;
        tx.commit();return EC_OK;
    }
    if (out.state!=LandExpansionState::Applied) return EC_CONFLICT;
    Query change(db,"UPDATE land_expansion_orders SET state=5,captureProof=?,updatedAt=? WHERE orderId=? AND state=3");
    change.put(1,key(coreCaptured));change.put(2,std::max(now,out.changedAt));change.put(3,key(expected.order));
    change.done();
    if (sqlite3_changes(db)!=1 || expansionRow(db,g.owner,g.world_instance,expected.order,out)!=EC_OK)
        return EC_STORAGE_FAILURE;
    tx.commit();return EC_OK;
}

Result World::land(EcPlayerId player,EcRequestId request,Text args,Time now) {
    if (!nonzero(player) || !nonzero(request) || !validTime(now)) return {EC_DENIED,"未确认身份"};
    const auto who=key(player), requestKey=key(request);
    auto* db=state->db;
    if (args.empty() || args=="mine") {
        Query list(db,"SELECT id,dimension,x0,z0,width FROM lands WHERE owner=? ORDER BY id LIMIT 4");
        list.put(1,who);
        std::string result;
        while (list.row()) {
            result+=" ｜ "+std::to_string(list.num(0))+" 维度 "+std::to_string(list.num(1))+
                " 西北角 ("+std::to_string(list.num(2))+", "+std::to_string(list.num(3))+
                ") 边长 "+std::to_string(list.num(4));
        }
        return {EC_OK,result.empty() ? "尚未立下宅地，首块为三十二格见方。" : "我的宅地"+result};
    }
    const auto action=next(args);
    // A bounded, non-enumerating atlas: only owned parcels and active grants.
    // The home form supplies its already-verified world; no caller identity is accepted.
    if (action=="atlas") {
        const auto world=next(args);
        Time after{};
        if (!playerKey(world) || (!args.empty() && !positive(args,after)))
            return {EC_INVALID_ARGUMENT,"宅地图范围或页码无效。"};
        if (!hasPlayer(db,who)) return {EC_DENIED,"宅地身份未就绪。"};
        Query rows(db,"SELECT id,dimension,x0,z0,width,kind FROM ("
            "SELECT id,dimension,x0,z0,width,3 AS kind FROM lands WHERE owner=? AND world=? AND id>? "
            "UNION ALL SELECT l.id,l.dimension,l.x0,l.z0,l.width,CASE WHEN m.role IN (1,2) THEN m.role ELSE 0 END AS kind "
            "FROM members m JOIN lands l ON l.id=m.land WHERE m.member=? AND l.owner<>? AND l.world=? AND l.id>?) "
            "ORDER BY id LIMIT 5");
        rows.put(1,who); rows.put(2,world); rows.put(3,after);
        rows.put(4,who); rows.put(5,who); rows.put(6,world); rows.put(7,after);
        std::string result=R"({"v":1,"rows":[)";
        Time last=after; unsigned shown=0; bool more=false;
        while (rows.row()) {
            if (shown==4) {more=true;break;}
            const auto id=rows.num(0),dim=rows.num(1),x=rows.num(2),z=rows.num(3),
                       w=rows.num(4),grant=rows.num(5);
            if (id<=last || dim<0 || dim>2 || grant<Builder || grant>Owner ||
                std::none_of(std::begin(tiers),std::end(tiers),[&](auto t){return t.width==w;}) ||
                x < -blockLimit || z < -blockLimit || x > blockLimit-w || z > blockLimit-w)
                return {EC_STORAGE_FAILURE,"宅地边界无法核验。"};
            if (shown++) result+=',';
            // Inclusive final block, not the exclusive boundary of the next parcel.
            result+='['+std::to_string(id)+','+std::to_string(dim)+','+std::to_string(x)+','+
                std::to_string(z)+','+std::to_string(x+w-1)+','+std::to_string(z+w-1)+','+
                std::to_string(grant)+']';
            last=id;
        }
        return {EC_OK,result+R"(],"next":)"+std::to_string(more?last:0)+"}"};
    }
    if (action=="trusted") {
        Time after=0;
        if (!args.empty() && !positive(args,after)) return {EC_INVALID_ARGUMENT,"受托宅地分页游标无效。"};
        Query list(db,"SELECT l.id,l.dimension,l.x0,l.z0,l.width,m.role FROM members m JOIN lands l ON l.id=m.land "
                      "WHERE m.member=? AND l.id>? ORDER BY l.id LIMIT 9");
        list.put(1,who);list.put(2,after);
        std::string result;
        Time last=0;unsigned shown=0;
        while(list.row()) {
            if(shown==8) {result+=" ｜ 下一页：land trusted "+std::to_string(last);break;}
            const auto permission=list.num(5);
            if(permission!=Builder&&permission!=Manager)return {EC_STORAGE_FAILURE,"受托身份无法核验。"};
            last=list.num(0);++shown;
            result+=" ｜ "+std::to_string(last)+" 维度 "+std::to_string(list.num(1))+
                " 西北角 ("+std::to_string(list.num(2))+", "+std::to_string(list.num(3))+") 边长 "+
                std::to_string(list.num(4))+(permission==Builder?" 受托建造":"共同管理");
        }
        return {EC_OK,result.empty()?"暂无受托宅地。":"我的受托宅地"+result};
    }
    Time landId{};
    if (!positive(next(args),landId)) return {EC_INVALID_ARGUMENT,"请指定宅地。"};
    Tx tx(db);
    Query claim(db,"SELECT owner,width FROM lands WHERE id=?");
    claim.put(1,landId);
    if (!claim.row()) return {EC_NOT_FOUND,"未找到宅地。"};
    const Land area{landId,claim.str(0)};
    const auto actor=role(db,area,who);
    if (actor<Manager) return {EC_DENIED,"无权管理此宅地。"};
    if (action=="members") {
        if (!args.empty() && !playerKey(args)) return {EC_INVALID_ARGUMENT,"信任名册分页游标无效。"};
        Query list(db,"SELECT member,role FROM members WHERE land=? AND member>? ORDER BY member LIMIT 9");
        list.put(1,landId);list.put(2,args.empty()?Text{""}:args);
        std::string result,last;unsigned shown=0;
        while(list.row()){
            if(shown==8){result+=" ｜ 下一页：land members "+std::to_string(landId)+" "+last;break;}
            const auto member=list.str(0);const auto permission=list.num(1);
            if(!playerKey(member)||(permission!=Builder&&permission!=Manager))
                return {EC_STORAGE_FAILURE,"信任名册无法核验。"};
            last=member;++shown;
            result+=" ｜ "+member+(permission==Builder?" 受托建造":" 共同管理");
        }
        return {EC_OK,result.empty()?"此宅地暂无受托成员。":"宅地信任名册（仅管理者可见）"+result};
    }
    if (action=="quote" && args.empty()) {
        if (actor!=Owner) return {EC_DENIED,"只有庄主可查看扩建报价。"};
        for (const auto& tier:tiers) if (tier.width>claim.num(1)) return {EC_OK,
            "下一级边长 "+std::to_string(tier.width)+"，需江湖声望 "+
            std::to_string(tier.requiredReputation)+"，扩建需 "+
            std::to_string(tier.priceMinor/100)+" 银两。仅报价，不扣费。"};
        return {EC_OK,"已达最大宅地规格。"};
    }
    const auto target=next(args);
    if (!playerKey(target) || target==area.owner || target==who || !hasPlayer(db,target))
        return {EC_INVALID_ARGUMENT,"请选择已确认身份的其他成员。"};
    int wanted=Visitor;
    if (action=="grant" && args=="builder") wanted=Builder;
    else if (action=="grant" && args=="manager") wanted=Manager;
    else if (action!="revoke" || !args.empty()) return {EC_INVALID_ARGUMENT,"请指定受托身份。"};
    Query prior(db,"SELECT land,member,role FROM member_changes WHERE actor=? AND request=?");
    prior.put(1,who); prior.put(2,requestKey);
    if (prior.row()) {
        if (prior.num(0)!=landId || prior.str(1)!=target || prior.num(2)!=wanted)
            return {EC_CONFLICT,"请求已用于其他操作。"};
        return {EC_OK,"该次变更已登记。"};
    }
    const auto existing=role(db,area,target);
    // Managers may invite only a new builder. They cannot promote themselves,
    // remove existing members or downgrade a fellow manager.
    if (actor!=Owner && (wanted!=Builder || existing!=Visitor))
        return {EC_DENIED,"此操作须由庄主确认。"};
    if (wanted) {
        Query grant(db,"INSERT INTO members(land,member,role) VALUES(?,?,?) "
                       "ON CONFLICT(land,member) DO UPDATE SET role=excluded.role");
        grant.put(1,landId); grant.put(2,target); grant.put(3,wanted); grant.done();
    } else {
        if (existing==Visitor) return {EC_NOT_FOUND,"对方不在信任名册中。"};
        Query revoke(db,"DELETE FROM members WHERE land=? AND member=?");
        revoke.put(1,landId); revoke.put(2,target); revoke.done();
    }
    Query log(db,"INSERT INTO member_changes(actor,request,land,member,role,changedAt) VALUES(?,?,?,?,?,?)");
    log.put(1,who); log.put(2,requestKey); log.put(3,landId); log.put(4,target); log.put(5,wanted);
    log.put(6,now); log.done(); tx.commit();
    return {EC_OK,"宅地信任名册已更新。"};
}

namespace {
Result homePanel(sqlite3* db,Text owner,Text args) {
    const auto world=next(args);
    if (!playerKey(world)) return {EC_INVALID_ARGUMENT,"居所范围不明。"};
    if (args.empty()) {
        Query rows(db,"SELECT slot,main,shared,revision FROM homes WHERE owner=? AND world=? ORDER BY slot");
        rows.put(1,owner); rows.put(2,world);
        std::string output=R"({"v":1,"view":"homes","slots":[)";
        bool first=true;
        while (rows.row()) {
            const auto revision=rows.str(3);
            if (!playerKey(revision)) return {EC_STORAGE_FAILURE,"居所版本不可读。"};
            if (!first) output+=',';
            first=false;
            output+="["+std::to_string(rows.num(0))+','+std::to_string(rows.num(1)+2*rows.num(2))+
                ",\""+revision+"\"]";
        }
        output+="]}";
        return {EC_OK,std::move(output)};
    }

    const auto operation=next(args);
    Time slot{};
    if ((operation!="main" && operation!="private" && operation!="remove") ||
        !positive(next(args),slot) || slot>4) return {EC_INVALID_ARGUMENT,"居所操作无效。"};
    const auto revision=next(args);
    if (!playerKey(revision) || args.size()!=1 || args.front()<'0' || args.front()>'3')
        return {EC_INVALID_ARGUMENT,"居所确认版本无效。"};
    const int flags=args.front()-'0';
    Tx tx(db);
    {
        Query expected(db,"SELECT main,shared,revision FROM homes WHERE owner=? AND world=? AND slot=?");
        expected.put(1,owner); expected.put(2,world); expected.put(3,slot);
        if (!expected.row() || expected.str(2)!=revision || expected.num(0)+2*expected.num(1)!=flags)
            return {EC_CONFLICT,"居所已变更，请重新确认。"};
    }
    if (operation=="main") {
        Query elsewhere(db,"SELECT 1 FROM homes WHERE owner=? AND main=1 AND world<>? LIMIT 1");
        elsewhere.put(1,owner); elsewhere.put(2,world);
        if (elsewhere.row()) return {EC_CONFLICT,"不能从此处变更其他存档的主居所。"};
        Query clear(db,"UPDATE homes SET main=0 WHERE owner=? AND world=? AND main=1");
        clear.put(1,owner); clear.put(2,world); clear.done();
    }
    Query update(db,operation=="main" ? "UPDATE homes SET main=1 WHERE owner=? AND world=? AND slot=? AND revision=?" :
        operation=="private" ? "UPDATE homes SET shared=0 WHERE owner=? AND world=? AND slot=? AND revision=?" :
                              "DELETE FROM homes WHERE owner=? AND world=? AND slot=? AND revision=?");
    update.put(1,owner); update.put(2,world); update.put(3,slot); update.put(4,revision);
    update.done();
    if (sqlite3_changes(db)!=1) return {EC_CONFLICT,"居所已变更，请重新确认。"};
    tx.commit();
    return {EC_OK,"居所已更新。"};
}
} // namespace

Result World::homes(EcPlayerId player,Text args) {
    if (!nonzero(player)) return {EC_DENIED,"未确认身份"};
    auto* db=state->db;
    const auto who=key(player);
    if (args.starts_with("panel ")) return homePanel(db,who,args.substr(6));
    if (args.empty()) {
        Query q(db,"SELECT slot,dimension,x,y,z,main,shared FROM homes WHERE owner=? ORDER BY slot");
        q.put(1,who);
        std::string text;
        while (q.row()) text+=" ｜ "+std::to_string(q.num(0))+" "+position(q,1)+
            (q.num(5)?" 主居所，免费":" 归返需五两")+(q.num(6)?" 已公开":" 未公开");
        return {EC_OK,text.empty() ? "尚未标记居所。" : "我的居所"+text};
    }
    const auto action=next(args);
    Time slot{};
    if (!positive(args,slot) || slot>4) return {EC_INVALID_ARGUMENT,"请选择一至四号居所。"};
    Tx tx(db);
    Query exists(db,"SELECT 1 FROM homes WHERE owner=? AND slot=?");
    exists.put(1,who); exists.put(2,slot);
    if (!exists.row()) return {EC_NOT_FOUND,"此处尚未标记居所。"};
    if (action=="main") {
        Query clear(db,"UPDATE homes SET main=0 WHERE owner=? AND main=1");
        clear.put(1,who); clear.done();
        Query set(db,"UPDATE homes SET main=1 WHERE owner=? AND slot=?");
        set.put(1,who); set.put(2,slot); set.done();
    } else if (action=="remove" || action=="private") {
        Query update(db,action=="remove" ? "DELETE FROM homes WHERE owner=? AND slot=?" :
                                         "UPDATE homes SET shared=0 WHERE owner=? AND slot=?");
        update.put(1,who); update.put(2,slot); update.done();
    } else return {EC_INVALID_ARGUMENT,"可设置主居所、撤销公开或拆除标记。"};
    tx.commit();
    return {EC_OK,"居所已更新。"};
}

EcStatus World::resolvePrivateHome(const EwPrivateHomeQuery& input,EwBlock& candidate,bool ordinaryOnly) {
    if (!nonzero(input.actor) || !nonzero(input.world_instance) || !nonzero(input.expected_revision) ||
        input.slot<1 || input.slot>4 || input.reserved) return EC_INVALID_ARGUMENT;
    const auto owner=key(input.actor);
    const auto world=key(input.world_instance);
    const auto revision=key(input.expected_revision);
    Tx read(state->db,false); // Consistent read snapshot, no writer reservation.
    int x{},y{},z{};
    {
        Query exact(state->db,ordinaryOnly
            ?"SELECT dimension,x,y,z FROM homes WHERE owner=? AND world=? AND slot=? AND revision=? AND shared=0 AND main=0"
            :"SELECT dimension,x,y,z FROM homes WHERE owner=? AND world=? AND slot=? AND revision=? AND shared=0");
        exact.put(1,owner); exact.put(2,world); exact.put(3,input.slot); exact.put(4,revision);
        if (!exact.row()) return EC_CONFLICT; // Stale, missing, public or not this owner's slot.
        if (exact.num(0)!=0) return EC_DENIED; // Isolated inspection supports only the Overworld.
        const auto rx=exact.num(1), ry=exact.num(2), rz=exact.num(3);
        if (rx<=-blockLimit || rx>=blockLimit-1 || rz<=-blockLimit || rz>=blockLimit-1 ||
            ry<=std::numeric_limits<int32_t>::min() || ry>=std::numeric_limits<int32_t>::max())
            return EC_DENIED;
        x=static_cast<int>(rx); y=static_cast<int>(ry); z=static_cast<int>(rz);
    }
    const EwBlock point{input.world_instance,0,x,y,z};
    if (!permittedHomeFootprint(state->db,point,owner)) return EC_DENIED;
    read.commit();
    candidate=point;
    return EC_OK;
}

EcStatus World::resolvePrimaryHome(const EwPrimaryHomeQuery& input,EwPrimaryHomeLocation& output) {
    if (input.reserved || !nonzero(input.actor) || !nonzero(input.world_instance))
        return EC_INVALID_ARGUMENT;
    const auto owner=key(input.actor);
    const auto world=key(input.world_instance);
    auto* db=state->db;
    Tx read(db,false);
    EwBlock point{input.world_instance,0,0,0,0};
    EcRequestId mark{};
    std::uint32_t slot{};
    {
        Query home(db,"SELECT slot,revision,dimension,x,y,z FROM homes "
                      "WHERE owner=? AND world=? AND main=1 AND shared=0");
        home.put(1,owner); home.put(2,world);
        if (!home.row()) return EC_CONFLICT;
        const auto rowSlot=home.num(0);
        const auto revision=home.str(1);
        const auto x=home.num(3), y=home.num(4), z=home.num(5);
        if (rowSlot<1 || rowSlot>4 || !playerKey(revision) || home.num(2)!=0 ||
            x<=-blockLimit || x>=blockLimit-1 || z<=-blockLimit || z>=blockLimit-1 ||
            y<=std::numeric_limits<int32_t>::min() || y>=std::numeric_limits<int32_t>::max())
            return EC_DENIED;
        const auto first=revision.data(), mid=first+16, last=first+32;
        const auto high=std::from_chars(first,mid,mark.high,16);
        const auto low=std::from_chars(mid,last,mark.low,16);
        if (high.ec!=std::errc{} || high.ptr!=mid || low.ec!=std::errc{} ||
            low.ptr!=last || !nonzero(mark) || home.row()) return EC_DENIED;
        slot=static_cast<std::uint32_t>(rowSlot);
        point.x=static_cast<int>(x); point.y=static_cast<int>(y); point.z=static_cast<int>(z);
    }
    // A historic home marker does not restore access to another parcel.
    if (!permittedHomeFootprint(db,point,owner)) return EC_DENIED;
    read.commit();
    output.candidate=point;
    output.revision=mark;
    output.slot=slot;
    return EC_OK;
}

EcStatus World::listPublicHomes(const EwPublicHomeQuery& input,EwPublicHomeList& output) {
    if (output.count || output.reserved || input.reserved || !nonzero(input.visitor) || !nonzero(input.publisher) ||
        !nonzero(input.world_instance)) return EC_INVALID_ARGUMENT;
    const auto owner=key(input.publisher);
    auto* db=state->db;
    Tx read(db,false);
    if (!hasPlayer(db,key(input.visitor)) || !hasPlayer(db,owner)) return EC_DENIED;
    {
        Query matches(db,"SELECT h.slot,h.dimension,h.x,h.y,h.z,e.fingerprint FROM homes h "
                         "JOIN native_events e ON e.event=h.revision "
                         "WHERE h.owner=? AND h.world=? AND h.shared=1 ORDER BY h.slot LIMIT 4");
        matches.put(1,owner); matches.put(2,key(input.world_instance));
        while (matches.row()) {
            const auto slot=matches.num(0), dim=matches.num(1);
            const auto x=matches.num(2), y=matches.num(3), z=matches.num(4);
            if (slot<1 || slot>4 || dim || x<=-blockLimit || x>=blockLimit-1 ||
                z<=-blockLimit || z>=blockLimit-1 || y < -2048 || y>=2048) continue;
            const EwBlock point{input.world_instance,0,static_cast<int32_t>(x),
                                static_cast<int32_t>(y),static_cast<int32_t>(z)};
            // Legacy shared=1 rows still refer to a SET_HOME event, not
            // newly confirmed publication of these exact coordinates.
            const auto consent=matches.str(5);
            const auto prefix=owner+":"+std::to_string(EW_OBS_SHARE_HOME)+":"+key(input.world_instance)+
                ":0:"+std::to_string(x)+":"+std::to_string(y)+":"+std::to_string(z)+":"+std::to_string(slot)+":";
            if (consent.starts_with(prefix) && playerKey(Text(consent).substr(prefix.size())) &&
                ownsPublicFootprint(db,point,owner))
                output.rows[output.count++]={point,static_cast<uint32_t>(slot),0};
        }
    }
    read.commit();
    return EC_OK;
}

EcStatus World::resolveDeathReturn(const EwDeathReturnQuery& request,EwDeathReturnCandidate& output,Time now) {
    if (request.reserved || !nonzero(request.actor) || !nonzero(request.world_instance) || !validTime(now))
        return EC_INVALID_ARGUMENT;
    auto* db=state->db;
    const auto player=key(request.actor);
    Tx read(db,false);
    if (!hasPlayer(db,player)) return EC_DENIED;
    std::string event;
    Time died{};
    EwBlock point{};
    {
        // Select latest first, before looking up provenance or scope. Never
        // fall back to an older death just because the newest is elsewhere or unsafe.
        Query newest(db,"SELECT event,world,dimension,x,y,z,diedAt FROM deaths "
                        "WHERE player=? ORDER BY diedAt DESC,event LIMIT 2");
        newest.put(1,player);
        if (!newest.row()) return EC_NOT_FOUND;
        event=newest.str(0);
        const auto x=newest.num(3),y=newest.num(4),z=newest.num(5);
        died=newest.num(6);
        if (!playerKey(event) || died<=0 || !validTime(died) || died>now ||
            newest.str(1)!=key(request.world_instance) || newest.num(2)!=0 ||
            x<=-blockLimit || x>=blockLimit-1 || z<=-blockLimit || z>=blockLimit-1 ||
            y < -2048 || y>=2048) return EC_DENIED;
        if (newest.row() && newest.num(6)==died) return EC_CONFLICT;
        point={request.world_instance,0,static_cast<int32_t>(x),static_cast<int32_t>(y),static_cast<int32_t>(z)};
    }
    if (nonzero(request.expected_death) && key(request.expected_death)!=event) return EC_CONFLICT;
    EcRequestId original{};
    const auto begin=event.data(),mid=begin+16,end=mid+16;
    const auto hi=std::from_chars(begin,mid,original.high,16),lo=std::from_chars(mid,end,original.low,16);
    if (hi.ec!=std::errc{} || lo.ec!=std::errc{} || hi.ptr!=mid || lo.ptr!=end || !nonzero(original))
        return EC_STORAGE_FAILURE;
    {
        Query fact(db,"SELECT fingerprint,seenAt FROM native_events WHERE event=?");
        fact.put(1,event);
        if (!fact.row() || fact.num(1)!=died ||
            fact.str(0)!=nativeEventFingerprint(request.actor,EW_OBS_DEATH,point,0,{}))
            return EC_DENIED;
    }
    if (!permittedHomeFootprint(db,point,player)) return EC_DENIED;
    read.commit();
    output.at=point;
    output.actor=request.actor;
    output.original_death=original;
    output.observed_at_unix_ms=died;
    return EC_OK;
}

Result World::deaths(EcPlayerId player) {
    if (!nonzero(player)) return {EC_DENIED,"未确认身份"};
    Query q(state->db,"SELECT diedAt,dimension,x,y,z FROM deaths WHERE player=? ORDER BY diedAt DESC,event LIMIT 10");
    q.put(1,key(player));
    std::string text;
    while (q.row()) text+=" ｜ "+localTime(q.num(0))+" "+position(q,1);
    return {EC_OK,text.empty() ? "暂无死亡记录。" : "死亡记录（北京时间）"+text};
}
} // namespace eternal::world
