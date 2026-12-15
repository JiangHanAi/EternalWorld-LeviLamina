#include "Life.hpp"
#include "Schema.hpp"
#include <array>
#include <limits>
#include <mutex>
#include <random>
#include <sqlite3.h>
#include <stdexcept>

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
            } else if (version != 1 || owner != appId) {
                throw std::runtime_error("Unsupported Life database schema");
            }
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
} // namespace eternal::life
