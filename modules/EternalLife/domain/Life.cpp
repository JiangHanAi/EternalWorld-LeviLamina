#include "Life.hpp"
#include "Schema.hpp"
#include <algorithm>
#include <array>
#include <charconv>
#include <limits>
#include <mutex>
#include <random>
#include <sqlite3.h>
#include <stdexcept>
#include <utility>

namespace eternal::life {
namespace {
using I = std::int64_t;
constexpr I cutoffOffset = 4 * 3600000; // UTC+08:00 then subtract the local 04:00 reset.
constexpr I maxTime = 253402271999999LL;
constexpr I maxCounter = std::numeric_limits<I>::max();
constexpr I appId = 1163349068;
bool validTime(I now) { return now >= 3 * msPerDay && now <= maxTime; }
bool hexKey(std::string_view key) {
    if (key.size() != 32 || key == "00000000000000000000000000000000") return false;
    for (auto c : key) if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    return true;
}
bool definition(std::string_view key) {
    if (key.empty() || key.size() > 64) return false;
    for (auto c : key)
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || c == '_' || c == '-')) return false;
    return true;
}
void check(sqlite3* db, int rc) {
    if (rc != SQLITE_OK && rc != SQLITE_ROW && rc != SQLITE_DONE)
        throw std::runtime_error(sqlite3_errmsg(db));
}
void execute(sqlite3* db, const char* sql) { check(db, sqlite3_exec(db, sql, nullptr, nullptr, nullptr)); }
struct Statement {
    sqlite3* db;
    sqlite3_stmt* stmt{};
    Statement(sqlite3* d, const char* sql) : db(d) {
        check(d, sqlite3_prepare_v2(d, sql, -1, &stmt, nullptr));
    }
    ~Statement() { sqlite3_finalize(stmt); }
    void bind(int pos, I v) { check(db, sqlite3_bind_int64(stmt, pos, v)); }
    void bind(int pos, std::string_view v) {
        check(db, sqlite3_bind_text(stmt, pos, v.empty() ? "" : v.data(), static_cast<int>(v.size()), SQLITE_TRANSIENT));
    }
    bool row() {
        const int rc = sqlite3_step(stmt);
        check(db, rc);
        return rc == SQLITE_ROW;
    }
    void done() { if (row()) throw std::runtime_error("Unexpected SQLite result"); }
    I integer(int col) const { return sqlite3_column_int64(stmt, col); }
    std::string string(int col) const {
        const auto* data = sqlite3_column_text(stmt, col);
        return data ? std::string(reinterpret_cast<const char*>(data), sqlite3_column_bytes(stmt, col))
                    : std::string{};
    }
};
struct Transaction {
    sqlite3* db;
    bool active{true};
    explicit Transaction(sqlite3* db) : db(db) { execute(db, "BEGIN IMMEDIATE"); }
    ~Transaction() { if (active) sqlite3_exec(db, "ROLLBACK", nullptr, nullptr, nullptr); }
    void commit() { execute(db, "COMMIT"); active = false; }
};
void ensurePlayer(sqlite3* db, std::string_view player) {
    Statement q(db, "INSERT INTO profiles(player) VALUES(?) ON CONFLICT(player) DO NOTHING");
    q.bind(1,player); q.done();
}
CheckinState state(sqlite3* db, std::string_view player, I day) {
    Statement q(db, "SELECT settledAt IS NOT NULL FROM checkins WHERE player=? AND day=?");
    q.bind(1,player); q.bind(2,day);
    if (!q.row()) return CheckinState::Unrequested;
    return q.integer(0) ? CheckinState::Settled : CheckinState::AwaitingSettlement;
}
struct Drop { std::string_view id; int min, max; };
constexpr std::array drops{
    Drop{"minecraft:bread",3,6}, Drop{"minecraft:cooked_beef",2,4}, Drop{"minecraft:torch",8,16},
    Drop{"minecraft:arrow",8,16}, Drop{"minecraft:iron_ingot",1,3}, Drop{"",50,100},
    Drop{"healing_potion",1,1}, Drop{"night_vision_potion",1,1}, Drop{"minecraft:paper",4,8},
    Drop{"minecraft:emerald",1,2},
};
constexpr std::array titleTable{
    Title{"初入江湖",0,0}, Title{"江湖新秀",100,30000}, Title{"小有名气",300,80000},
    Title{"一方侠客",800,200000}, Title{"名动江湖",1500,500000},
    Title{"江湖名宿",3000,1000000}, Title{"名满天下",5000,2000000},
};
} // namespace

Cycle shanghaiCycle(I unixMs) noexcept {
    if (!validTime(unixMs)) return {-1,-1};
    const auto day = (unixMs+cutoffOffset)/msPerDay;
    // 1970-01-01 was Thursday; Monday is cycle day 0 of a seven-day week.
    return {day, day-(day+3)%7};
}
std::span<const Title> titles() noexcept { return titleTable; }
unsigned friendCapacity(I reputation) noexcept { return reputation>=5000?80:reputation>=1500?50:30; }

struct Life::Impl {
    sqlite3* db{};
    mutable std::mutex mutex;
    explicit Impl(const std::string& path) {
        try {
            check(db, sqlite3_open_v2(path.c_str(), &db, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE |
                                                       SQLITE_OPEN_FULLMUTEX, nullptr));
            check(db, sqlite3_busy_timeout(db, 250));
            execute(db, "PRAGMA foreign_keys=ON");
            Transaction tx(db);
            const auto scalar = [&](const char* sql) {
                Statement q(db, sql);
                if (!q.row()) throw std::runtime_error("Missing Life database metadata");
                return q.integer(0);
            };
            const auto version = scalar("PRAGMA user_version");
            const auto owner = scalar("PRAGMA application_id");
            if (!version && !owner && !scalar("SELECT count(*) FROM sqlite_schema WHERE name NOT LIKE 'sqlite_%'")) {
                execute(db, detail::initialSchema.data());
            } else if ((version != 1 && version != 2) || owner != appId) {
                throw std::runtime_error("Unsupported Life database schema");
            }
            if (version < 2) execute(db,detail::friendsSchema.data());
            tx.commit();
        } catch (...) { if (db) sqlite3_close(db); throw; }
    }
    ~Impl() { sqlite3_close(db); }
};

Life::Life(const std::string& path) : impl_(std::make_unique<Impl>(path)) {}
Life::~Life() = default;

Status Life::recordVerifiedJoin(std::string_view player, bool created, I at) {
    if (!hexKey(player) || !validTime(at)) return Status::Invalid;
    if (!created) return Status::Ok; // No gratuitous write on every reconnect.
    std::lock_guard lock(impl_->mutex);
    try {
        auto db=impl_->db;
        Transaction tx(db);
        ensurePlayer(db,player);
        Statement q(db,"INSERT INTO starterPlans(player,requestedAt,planVersion,coinMinor,bread,torches,woodenSword,leatherBoots,handbook) "
                       "VALUES(?,?,1,30000,8,16,1,1,1) ON CONFLICT(player) DO NOTHING");
        q.bind(1,player); q.bind(2,at); q.done(); tx.commit();
        return Status::Ok;
    } catch (const std::runtime_error&) { return Status::StorageError; }
}
Status Life::acknowledgeWelcome(std::string_view player, I at) {
    if (!hexKey(player) || !validTime(at)) return Status::Invalid;
    std::lock_guard lock(impl_->mutex);
    try {
        Statement q(impl_->db, "INSERT INTO profiles(player,welcomeAt) VALUES(?,?) ON CONFLICT(player) "
                               "DO UPDATE SET welcomeAt=excluded.welcomeAt WHERE profiles.welcomeAt IS NULL");
        q.bind(1,player); q.bind(2,at); q.done();
        return Status::Ok;
    } catch (const std::runtime_error&) { return Status::StorageError; }
}
PlayerSummary Life::summary(std::string_view player, I now) const {
    const auto cycle = shanghaiCycle(now);
    if (!hexKey(player) || cycle.day < 0) return {Status::Invalid};
    std::lock_guard lock(impl_->mutex);
    try {
        PlayerSummary out{Status::Ok};
        Statement profile(impl_->db,"SELECT welcomeAt IS NOT NULL,xpEarned,"
                                    "EXISTS(SELECT 1 FROM starterPlans s WHERE s.player=profiles.player) "
                                    "FROM profiles WHERE player=?");
        profile.bind(1,player);
        if (profile.row()) {
            out.welcomeAcknowledged=profile.integer(0)!=0;
            out.xpEarned=profile.integer(1);
            out.starterPending=profile.integer(2)!=0;
        }
        out.checkin = state(impl_->db,player,cycle.day);
        Statement count(impl_->db,"SELECT count(*) FROM checkins WHERE player=? AND day<=? AND settledAt IS NOT NULL");
        count.bind(1,player); count.bind(2,cycle.day);
        if (count.row()) out.lifetimeCheckins=count.integer(0);
        // A player may still sign in today without breaking yesterday's streak.
        auto expected=cycle.day-(out.checkin==CheckinState::Settled?0:1);
        Statement rows(impl_->db,"SELECT day FROM checkins WHERE player=? AND day<=? AND settledAt IS NOT NULL ORDER BY day DESC");
        rows.bind(1,player); rows.bind(2,expected);
        while (rows.row() && rows.integer(0)==expected) { ++out.streak; --expected; }
        return out;
    } catch (const std::runtime_error&) { return {Status::StorageError}; }
}
Checkin Life::requestCheckin(std::string_view player, I now) {
    const auto cycle=shanghaiCycle(now);
    if (!hexKey(player) || cycle.day<0) return {Status::Invalid};
    std::lock_guard lock(impl_->mutex);
    try {
        auto db=impl_->db;
        Transaction tx(db);
        const auto existing=state(db,player,cycle.day);
        if (existing!=CheckinState::Unrequested) { tx.commit(); return {Status::Ok,existing,true}; }
        ensurePlayer(db,player);
        std::random_device rng;
        const auto roll=[&](int lo,int hi){ return std::uniform_int_distribution<int>(lo,hi)(rng); };
        const auto& drop=drops[roll(0,static_cast<int>(drops.size())-1)];
        const auto count=roll(drop.min,drop.max);
        Statement q(db, "INSERT INTO checkins(player,day,requestedAt,coinMinor,xp,reputation,item,itemCount,extraCoinMinor) "
                        "VALUES(?,?,?,?,?,10,?,?,?)");
        q.bind(1,player); q.bind(2,cycle.day); q.bind(3,now); q.bind(4,100*roll(80,160));
        q.bind(5,roll(60,120)); q.bind(6,drop.id); q.bind(7,drop.id.empty()?1:count);
        q.bind(8,drop.id.empty()?100*count:0); q.done(); tx.commit();
        return {Status::Ok,CheckinState::AwaitingSettlement,false};
    } catch (const std::runtime_error&) { return {Status::StorageError}; }
}
Status Life::canRequestMakeup(std::string_view player, unsigned daysAgo, I now) const {
    const auto cycle=shanghaiCycle(now);
    if (!hexKey(player) || daysAgo<1 || daysAgo>7 || cycle.day<static_cast<I>(daysAgo)) return Status::Invalid;
    std::lock_guard lock(impl_->mutex);
    try {
        return state(impl_->db,player,cycle.day-daysAgo)==CheckinState::Unrequested?Status::Ok:Status::Conflict;
    } catch (const std::runtime_error&) { return Status::StorageError; }
}
ProgressPage Life::currentTasks(std::string_view player, I now) const {
    const auto cycle=shanghaiCycle(now);
    if (!hexKey(player) || cycle.day<0) return {Status::Invalid,{}};
    std::lock_guard lock(impl_->mutex);
    try {
        ProgressPage result{Status::Ok,{}};
        Statement q(impl_->db,"SELECT definitionKey,definitionRevision,target,done,period FROM taskProgress "
                              "WHERE player=? AND ((period=1 AND cycle=?) OR (period=2 AND cycle=?)) "
                              "ORDER BY period,definitionKey,definitionRevision LIMIT 32");
        q.bind(1,player); q.bind(2,cycle.day); q.bind(3,cycle.week);
        while (q.row()) result.tasks.push_back({q.string(0),q.integer(1),q.integer(2),q.integer(3),static_cast<Period>(q.integer(4))});
        return result;
    } catch (const std::runtime_error&) { return {Status::StorageError,{}}; }
}
Status Life::applyVerifiedBatch(std::string_view key, std::span<const VerifiedProgress> progress) {
    if (!hexKey(key) || progress.empty() || progress.size()>256) return Status::Invalid;
    std::string payload;
    for (const auto& d:progress) {
        const auto span=static_cast<int>(d.period);
        if (!hexKey(d.player) || d.xpGained<0 || span<1 || span>3) return Status::Invalid;
        if (d.definitionKey.empty()) {
            if (d.xpGained<=0 || d.units || d.target || d.definitionRevision || d.cycle) return Status::Invalid;
        } else if (!definition(d.definitionKey) || d.definitionRevision<=0 || d.units<=0 ||
                   d.target<=0 || d.units>d.target || d.cycle<0 ||
                   (d.period==Period::Weekly && d.cycle%7!=4)) return Status::Invalid;
        for (const auto& field:{d.player,d.definitionKey,std::to_string(span),std::to_string(d.cycle),
             std::to_string(d.definitionRevision),std::to_string(d.target),std::to_string(d.units),
             std::to_string(d.xpGained)}) { payload+=field; payload+='|'; }
    }
    std::lock_guard lock(impl_->mutex);
    try {
        auto db=impl_->db;
        Transaction tx(db);
        {
            Statement replay(db,"SELECT payload FROM progressBatches WHERE batchKey=?");
            replay.bind(1,key);
            if (replay.row()) return replay.string(0)==payload?Status::Ok:Status::Conflict;
        }
        for (const auto& d:progress) {
            ensurePlayer(db,d.player);
            if (d.xpGained) {
                Statement xp(db,"UPDATE profiles SET xpEarned=xpEarned+? WHERE player=? AND xpEarned<=?");
                xp.bind(1,d.xpGained); xp.bind(2,d.player); xp.bind(3,maxCounter-d.xpGained); xp.done();
                if (sqlite3_changes(db)!=1) return Status::Conflict;
            }
            if (d.definitionKey.empty()) continue;
            Statement q(db,"INSERT INTO taskProgress(player,period,cycle,definitionKey,definitionRevision,target,done) VALUES(?,?,?,?,?,?,?) "
                           "ON CONFLICT(player,period,cycle,definitionKey,definitionRevision) DO UPDATE SET "
                           "done=CASE WHEN excluded.done>=taskProgress.target-taskProgress.done THEN taskProgress.target "
                           "ELSE taskProgress.done+excluded.done END WHERE taskProgress.target=excluded.target");
            q.bind(1,d.player); q.bind(2,static_cast<I>(d.period)); q.bind(3,d.cycle); q.bind(4,d.definitionKey);
            q.bind(5,d.definitionRevision); q.bind(6,d.target); q.bind(7,d.units); q.done();
            if (sqlite3_changes(db)!=1) return Status::Conflict;
        }
        Statement id(db,"INSERT INTO progressBatches(batchKey,payload) VALUES(?,?)");
        id.bind(1,key); id.bind(2,payload); id.done(); tx.commit();
        return Status::Ok;
    } catch (const std::runtime_error&) { return Status::StorageError; }
}
// Private social state shares Life’s database and transaction lock.
namespace {
constexpr I maxPending=80; // Technical queue bounds, independent of partner eligibility.
constexpr I maxBlocks=128;
constexpr I maxInvitesPerHour=24;
constexpr I hourMs=3600000;
struct FriendCase {
    I id{},state{};
    std::string sender,recipient;
};
bool friendCase(sqlite3* db,I id,FriendCase& out) {
    Statement q(db,"SELECT id,state,sender,recipient FROM friendCases WHERE id=?");
    q.bind(1,id);
    if(!q.row())return false;
    out={q.integer(0),q.integer(1),q.string(2),q.string(3)};
    return true;
}
I caseNumber(std::string_view value) {
    if(value.empty()||value[0]<'1'||value[0]>'9')return 0;
    I result{};
    const auto parsed=std::from_chars(value.data(),value.data()+value.size(),result);
    return parsed.ec==std::errc{}&&parsed.ptr==value.data()+value.size()?result:0;
}
bool capacityValid(unsigned c){return c==30||c==50||c==80;}
std::pair<std::string_view,std::string_view> ordered(std::string_view a,std::string_view b) {
    return a<b?std::pair{a,b}:std::pair{b,a};
}
I usedSlots(sqlite3* db,std::string_view player) {
    // Outgoing proposals reserve the sender's slot. Consuming a reservation
    // at acceptance cannot increase the original sender's occupied slots.
    Statement q(db,"SELECT (SELECT count(*) FROM friendCases WHERE sender=? AND state IN (1,2))"
                   "+(SELECT count(*) FROM friendCases WHERE recipient=? AND state=2)");
    q.bind(1,player);q.bind(2,player);
    if(!q.row())throw std::runtime_error("Friend slot read failed");
    return q.integer(0);
}
std::string peerCode(sqlite3* db,std::string_view code) {
    Statement q(db,"SELECT player FROM friendCodes WHERE code=?");
    q.bind(1,code);
    return q.row()?q.string(0):std::string{};
}
std::string ownCode(sqlite3* db,std::string_view player) {
    Statement q(db,"SELECT code FROM friendCodes WHERE player=?");
    q.bind(1,player);
    return q.row()?q.string(0):std::string{};
}
std::string newCode(sqlite3* db) {
    std::random_device random;
    std::uniform_int_distribution<unsigned> nibble(0,15);
    constexpr char hex[]="0123456789abcdef";
    for(unsigned i=0;i<8;++i) {
        std::string code(32,'0');
        for(char& c:code)c=hex[nibble(random)];
        if(hexKey(code)&&peerCode(db,code).empty())return code;
    }
    throw std::runtime_error("Cannot issue a unique friend code");
}
bool blockedPair(sqlite3* db,std::string_view first,std::string_view second) {
    Statement q(db,"SELECT 1 FROM friendBlocks WHERE (blocker=? AND blocked=?) OR (blocker=? AND blocked=?) LIMIT 1");
    q.bind(1,first);q.bind(2,second);q.bind(3,second);q.bind(4,first);
    return q.row();
}
FriendResult applyFriend(sqlite3* db,std::string_view player,FriendAction action,
                         std::string_view operand,unsigned capacity,I now) {
    constexpr auto ok=FriendStatus::Ok, unavailable=FriendStatus::Unavailable,
                   conflict=FriendStatus::Conflict, limit=FriendStatus::Limit;
    if(action==FriendAction::Code||action==FriendAction::Rotate) {
        if(action==FriendAction::Code) {
            auto code=ownCode(db,player);
            if(!code.empty())return {ok,0,std::move(code)};
        }
        auto code=newCode(db);
        Statement q(db,"INSERT INTO friendCodes VALUES(?,?) ON CONFLICT(player) DO UPDATE SET code=excluded.code");
        q.bind(1,player);q.bind(2,code);q.done();return {ok,0,std::move(code)};
    }
    if(action==FriendAction::Hide) {
        Statement q(db,"INSERT INTO friendPrivacy VALUES(?,?) ON CONFLICT(player) DO UPDATE SET hidden=excluded.hidden");
        q.bind(1,player);q.bind(2,operand=="on"?1:0);q.done();return {ok,0,{}};
    }
    if(action==FriendAction::Unblock) {
        Statement q(db,"DELETE FROM friendBlocks WHERE id=? AND blocker=?");
        q.bind(1,caseNumber(operand));q.bind(2,player);q.done();
        return sqlite3_changes(db)==1?FriendResult{ok,0,{}}:FriendResult{unavailable,0,{}};
    }
    if(action==FriendAction::Request) {
        const auto target=peerCode(db,operand);
        if(target.empty()||target==player||blockedPair(db,player,target))return {unavailable,0,{}};
        const auto [low,high]=ordered(player,target);
        Statement active(db,"SELECT id,state,sender FROM friendCases WHERE low=? AND high=? AND state IN (1,2)");
        active.bind(1,low);active.bind(2,high);
        if(active.row()) {
            // Crossing invitations are not implicit acceptance: the recipient
            // still must use the explicit accept action from their private Inbox.
            if(active.integer(1)==1&&active.string(2)==player)return {ok,active.integer(0),{}};
            return {conflict,0,{}};
        }
        Statement volume(db,"SELECT (SELECT count(*) FROM friendCases WHERE sender=? AND createdAt>?),"
                            "(SELECT count(*) FROM friendCases WHERE recipient=? AND state=1)");
        volume.bind(1,player);volume.bind(2,now-hourMs);volume.bind(3,target);
        if(!volume.row())throw std::runtime_error("Friend invitation counting failed");
        if(volume.integer(0)>=maxInvitesPerHour||volume.integer(1)>=maxPending||usedSlots(db,player)>=capacity)
            return {limit,0,{}};
        Statement add(db,"INSERT INTO friendCases(low,high,sender,recipient,createdAt,updatedAt,state) "
                         "VALUES(?,?,?,?,?,?,1)");
        add.bind(1,low);add.bind(2,high);add.bind(3,player);add.bind(4,target);add.bind(5,now);add.bind(6,now);
        add.done();return {ok,sqlite3_last_insert_rowid(db),{}};
    }

    FriendCase row;
    std::string target;
    if(action==FriendAction::Block&&hexKey(operand)) {
        target=peerCode(db,operand);
        if(target.empty()||target==player)return {unavailable,0,{}};
    } else {
        if(!friendCase(db,caseNumber(operand),row)||(row.sender!=player&&row.recipient!=player))
            return {unavailable,0,{}};
        target=row.sender==player?row.recipient:row.sender;
    }
    if(action==FriendAction::Block) {
        Statement existing(db,"SELECT id FROM friendBlocks WHERE blocker=? AND blocked=?");
        existing.bind(1,player);existing.bind(2,target);
        if(existing.row())return {ok,existing.integer(0),{}};
        Statement count(db,"SELECT count(*) FROM friendBlocks WHERE blocker=?");
        count.bind(1,player);
        if(!count.row())throw std::runtime_error("Friend block counting failed");
        if(count.integer(0)>=maxBlocks)return {limit,0,{}};
        Statement add(db,"INSERT INTO friendBlocks(blocker,blocked,createdAt) VALUES(?,?,?)");
        add.bind(1,player);add.bind(2,target);add.bind(3,now);add.done();
        const auto blockId=sqlite3_last_insert_rowid(db);
        const auto [low,high]=ordered(player,target);
        Statement close(db,"UPDATE friendCases SET state=3,updatedAt=? WHERE low=? AND high=? AND state IN (1,2)");
        close.bind(1,now);close.bind(2,low);close.bind(3,high);close.done();
        return {ok,blockId,{}};
    }
    if(action==FriendAction::Accept||action==FriendAction::Reject) {
        if(row.recipient!=player||row.state!=1)return {unavailable,0,{}};
        if(action==FriendAction::Accept) {
            if(blockedPair(db,player,target))return {unavailable,0,{}};
            if(usedSlots(db,player)>=capacity)return {limit,0,{}};
        }
    } else if(action==FriendAction::Withdraw) {
        if(row.sender!=player||row.state!=1)return {unavailable,0,{}};
    } else if(action==FriendAction::Remove) {
        if(row.state!=2)return {unavailable,0,{}};
    } else return {FriendStatus::Invalid,0,{}};
    Statement change(db,"UPDATE friendCases SET state=?,updatedAt=? WHERE id=?");
    change.bind(1,action==FriendAction::Accept?2:3);change.bind(2,now);change.bind(3,row.id);
    change.done();return {ok,row.id,{}};
}
bool operandValid(FriendAction action,std::string_view operand) {
    switch(action) {
    case FriendAction::Code: case FriendAction::Rotate: return operand.empty();
    case FriendAction::Request: return hexKey(operand);
    case FriendAction::Hide: return operand=="on"||operand=="off";
    case FriendAction::Block: return hexKey(operand)||caseNumber(operand)>0;
    case FriendAction::Accept: case FriendAction::Reject: case FriendAction::Withdraw:
    case FriendAction::Remove: case FriendAction::Unblock: return caseNumber(operand)>0;
    }
    return false;
}
} // namespace

FriendResult Life::friendsAct(std::string_view player,std::string_view requestKey,FriendAction action,
                              std::string_view operand,unsigned capacity,I now) {
    if(!hexKey(player)||!hexKey(requestKey)||!operandValid(action,operand)||!capacityValid(capacity)||!validTime(now))
        return {FriendStatus::Invalid,0,{}};
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;Transaction tx(db);ensurePlayer(db,player);
        const auto code=static_cast<I>(action);
        {
            Statement old(db,"SELECT action,operand,result,caseId FROM friendOperations WHERE player=? AND requestKey=?");
            old.bind(1,player);old.bind(2,requestKey);
            if(old.row()) {
                if(old.integer(0)!=code||old.string(1)!=operand)return {FriendStatus::Conflict,0,{}};
                const auto status=static_cast<FriendStatus>(old.integer(2));const auto id=old.integer(3);
                // Do not re-expose a revoked code from an old command result.
                if(status==FriendStatus::Ok&&(action==FriendAction::Code||action==FriendAction::Rotate))
                    return {status,id,ownCode(db,player)};
                return {status,id,{}};
            }
        }
        auto result=applyFriend(db,player,action,operand,capacity,now);
        Statement remember(db,"INSERT INTO friendOperations VALUES(?,?,?,?,?,?)");
        remember.bind(1,player);remember.bind(2,requestKey);remember.bind(3,code);remember.bind(4,operand);
        remember.bind(5,static_cast<I>(result.status));remember.bind(6,result.id);remember.done();
        tx.commit();return result;
    } catch(const std::runtime_error&) {return {};}
}
FriendPage Life::friends(std::string_view player) const {
    if(!hexKey(player))return {FriendStatus::Invalid,false,{},{},{},{}};
    std::lock_guard lock(impl_->mutex);
    try {
        FriendPage out{FriendStatus::Ok,false,{},{},{},{}};
        auto* db=impl_->db;
        Statement active(db,"SELECT id, state,sender FROM friendCases WHERE (sender=? OR recipient=?) "
                            "AND state IN (1,2) ORDER BY id");
        active.bind(1,player);active.bind(2,player);
        while(active.row()) {
            auto& section=active.integer(1)==2?out.connected:active.string(2)==player?out.outgoing:out.incoming;
            section.push_back(active.integer(0));
        }
        Statement blocked(db,"SELECT id FROM friendBlocks WHERE blocker=? ORDER BY id");
        blocked.bind(1,player);
        while(blocked.row())out.blocked.push_back(blocked.integer(0));
        Statement setting(db,"SELECT hidden FROM friendPrivacy WHERE player=?");
        setting.bind(1,player);
        if(setting.row())out.hidden=setting.integer(0)!=0;
        return out;
    } catch(const std::runtime_error&) {return {};}
}

} // namespace eternal::life
