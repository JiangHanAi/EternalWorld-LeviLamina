#pragma once

#include <sqlite3.h>
#include <cstdint>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <string_view>

namespace eternal::presentation {
// Only presentation attempt state. It owns no player identity or inbox and
// cannot prove that a client received a packet. Bound thread is the sole writer.
class LoginPoemLedger final {
    sqlite3* db_{};
    static constexpr int appId=0x4557504c;
    // Byte-for-byte mirror of migrations/JiangHuWorldPresentation/001_login_poem.sql.
    static constexpr char schema[]=R"SQL(CREATE TABLE login_poem_attempts(
    player TEXT PRIMARY KEY CHECK(length(player)=32),
    serviceDay INTEGER NOT NULL CHECK(serviceDay>=0),
    reservationSession TEXT NOT NULL CHECK(length(reservationSession)>0),
    didAttempt INTEGER NOT NULL CHECK(didAttempt IN (0,1))
) STRICT;
PRAGMA application_id=1163350092;
PRAGMA user_version=1;
)SQL";
    // Byte-for-byte mirror of migrations/JiangHuWorldPresentation/002_login_poem_delivery.sql.
    static constexpr char deliverySchema[]=R"SQL(CREATE TABLE login_poem_delivery(
    player TEXT PRIMARY KEY CHECK(length(player)=32),
    surface INTEGER NOT NULL CHECK(surface IN (1,2))
) STRICT;
PRAGMA user_version=2;
)SQL";
    static void check(int rc) {
        if (rc!=SQLITE_OK) throw std::runtime_error("Login poem storage error");
    }
    struct Query {
        sqlite3_stmt* stmt{};
        explicit Query(sqlite3* db,const char* sql) {
            check(sqlite3_prepare_v2(db,sql,-1,&stmt,nullptr));
        }
        ~Query() {sqlite3_finalize(stmt);}
        Query(const Query&)=delete;
        Query& operator=(const Query&)=delete;
        void bind(int i,std::string_view s) {
            check(sqlite3_bind_text(stmt,i,s.data(),static_cast<int>(s.size()),SQLITE_TRANSIENT));
        }
        void bind(int i,std::int64_t n) {check(sqlite3_bind_int64(stmt,i,n));}
        bool step() {
            const int rc=sqlite3_step(stmt);
            if (rc==SQLITE_ROW) return true;
            if (rc==SQLITE_DONE) return false;
            check(rc);
            return false;
        }
        std::int64_t number() const {return sqlite3_column_int64(stmt,0);}
        bool equals(std::string_view expected) const {
            const auto* chars=sqlite3_column_text(stmt,0);
            return chars && expected==reinterpret_cast<const char*>(chars);
        }
    };
    void exec(const char* sql) {check(sqlite3_exec(db_,sql,nullptr,nullptr,nullptr));}
    void upgrade(bool fresh) {
        exec("BEGIN IMMEDIATE;");
        try {
            if (fresh) exec(schema);
            // No changes to the at-most-once high-water/attempt table.
            exec(deliverySchema);
            exec("COMMIT;");
        } catch (...) {sqlite3_exec(db_,"ROLLBACK",nullptr,nullptr,nullptr);throw;}
    }
    std::int64_t readNumber(const char* sql) {
        Query q(db_,sql);
        if (!q.step()) throw std::runtime_error("Missing login poem metadata");
        return q.number();
    }
public:
    explicit LoginPoemLedger(const std::filesystem::path& file) {
        const bool exists=std::filesystem::exists(file);
        const auto bytes=file.u8string();
        try {
            check(sqlite3_open_v2(reinterpret_cast<const char*>(bytes.c_str()),&db_,
                SQLITE_OPEN_READWRITE|SQLITE_OPEN_FULLMUTEX|SQLITE_OPEN_NOFOLLOW|
                (exists?0:SQLITE_OPEN_CREATE),nullptr));
            check(sqlite3_busy_timeout(db_,30));
            exec("PRAGMA trusted_schema=OFF; PRAGMA synchronous=FULL;");
            const auto version=readNumber("PRAGMA user_version");
            const auto application=readNumber("PRAGMA application_id");
            if (!exists) {
                if (version || application || readNumber("SELECT count(*) FROM sqlite_schema"))
                    throw std::runtime_error("Login poem store already owns a schema");
                upgrade(true);
            } else {
                if (application!=appId || (version!=1 && version!=2))
                    throw std::runtime_error("Unexpected login poem store schema");
                if (version==1) upgrade(false);
            }
            Query journal(db_,"PRAGMA journal_mode=WAL;");
            if (!journal.step() || !journal.equals("wal")) throw std::runtime_error("Login poem WAL unavailable");
        } catch (...) {
            if (db_) sqlite3_close_v2(db_);
            db_=nullptr;
            throw;
        }
    }
    ~LoginPoemLedger() {if (db_) sqlite3_close_v2(db_);}
    LoginPoemLedger(const LoginPoemLedger&)=delete;
    LoginPoemLedger& operator=(const LoginPoemLedger&)=delete;

    // Missing row is the original chat behavior. Store only deviations.
    std::uint32_t surface(std::string_view player) {
        Query q(db_,"SELECT surface FROM login_poem_delivery WHERE player=?");
        q.bind(1,player);
        if (!q.step()) return 0;
        const auto value=q.number();
        if (value<1 || value>2) throw std::runtime_error("Invalid login poem surface");
        return static_cast<std::uint32_t>(value);
    }
    void setSurface(std::string_view player,std::uint32_t surface) {
        if (surface>2) throw std::invalid_argument("Invalid login poem surface");
        Query q(db_,surface ? "INSERT INTO login_poem_delivery VALUES(?,?) "
            "ON CONFLICT(player) DO UPDATE SET surface=excluded.surface "
            "WHERE login_poem_delivery.surface<>excluded.surface" :
            "DELETE FROM login_poem_delivery WHERE player=?");
        q.bind(1,player);
        if (surface) q.bind(2,static_cast<std::int64_t>(surface));
        if (q.step()) throw std::runtime_error("Unexpected login poem preference result");
    }
    bool reserve(std::string_view player,std::int64_t day,std::string_view session) {
        // One row per player. The committed high-water also denies a stale
        // service day after a wall-clock rollback; nothing is reissued mid-day.
        Query q(db_,"INSERT INTO login_poem_attempts VALUES(?,?,?,0) "
            "ON CONFLICT(player) DO UPDATE SET serviceDay=excluded.serviceDay,"
            "reservationSession=excluded.reservationSession,didAttempt=0 "
            "WHERE login_poem_attempts.serviceDay<excluded.serviceDay");
        q.bind(1,player);q.bind(2,day);q.bind(3,session);
        if (q.step()) throw std::runtime_error("Unexpected login poem write result");
        return sqlite3_changes(db_)==1;
    }
    bool attempted(std::string_view player,std::int64_t day,std::string_view session) {
        Query q(db_,"UPDATE login_poem_attempts SET didAttempt=1 "
            "WHERE player=? AND serviceDay=? AND reservationSession=? AND didAttempt=0");
        q.bind(1,player);q.bind(2,day);q.bind(3,session);
        if (q.step()) throw std::runtime_error("Unexpected login poem receipt result");
        return sqlite3_changes(db_)==1;
    }
};
} // namespace eternal::presentation
