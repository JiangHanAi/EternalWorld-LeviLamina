#include "Content.hpp"
#include "Schema.hpp"
#include <limits>
#include <mutex>
#include <sqlite3.h>
#include <stdexcept>

namespace eternal::content {
namespace {
struct SqlError : std::runtime_error {
    int code;
    SqlError(int value, const char *message) : runtime_error(message), code(value) {}
};
void check(sqlite3 *db, int result) {
    if (result != SQLITE_OK && result != SQLITE_ROW && result != SQLITE_DONE)
        throw SqlError(result, sqlite3_errmsg(db));
}
void execute(sqlite3 *db, const char *sql) {
    check(db, sqlite3_exec(db, sql, nullptr, nullptr, nullptr));
}
class Statement {
    sqlite3 *db_;
    sqlite3_stmt *stmt_{};

  public:
    Statement(sqlite3 *db, const char *sql) : db_(db) {
        check(db_, sqlite3_prepare_v2(db_, sql, -1, &stmt_, nullptr));
    }
    ~Statement() { sqlite3_finalize(stmt_); }
    Statement(const Statement &) = delete;
    void text(int i, std::string_view value) {
        check(db_, sqlite3_bind_text(stmt_, i, value.empty() ? "" : value.data(),
                                     static_cast<int>(value.size()), SQLITE_TRANSIENT));
    }
    void number(int i, std::int64_t value) { check(db_, sqlite3_bind_int64(stmt_, i, value)); }
    bool row() {
        const auto rc = sqlite3_step(stmt_);
        check(db_, rc);
        return rc == SQLITE_ROW;
    }
    void done() {
        if (row())
            throw std::runtime_error("Unexpected Content statement result");
    }
    std::int64_t number(int i) const { return sqlite3_column_int64(stmt_, i); }
    std::string text(int i) const {
        const auto *str = sqlite3_column_text(stmt_, i);
        return str ? std::string(reinterpret_cast<const char *>(str), sqlite3_column_bytes(stmt_, i))
                   : std::string{};
    }
};
class Transaction {
    sqlite3 *db_;
    bool finished_{};

  public:
    explicit Transaction(sqlite3 *db) : db_(db) { execute(db_, "BEGIN IMMEDIATE"); }
    ~Transaction() {
        if (!finished_)
            (void)sqlite3_exec(db_, "ROLLBACK", nullptr, nullptr, nullptr);
    }
    Transaction(const Transaction &) = delete;
    void commit() {
        execute(db_, "COMMIT");
        finished_ = true;
    }
};
constexpr std::int64_t num(Kind kind) { return static_cast<std::int64_t>(kind); }
constexpr std::int64_t num(Action action) { return static_cast<std::int64_t>(action); }
std::int64_t scalar(sqlite3 *db, const char *sql) {
    Statement result(db, sql);
    if (!result.row())
        throw std::runtime_error("Content scalar unavailable");
    return result.number(0);
}
bool validId(std::string_view id) {
    return id.size() == 32 && id.find_first_not_of("0123456789abcdef") == std::string_view::npos &&
           id.find_first_not_of('0') != std::string_view::npos;
}
std::int64_t revision(sqlite3 *db, Kind kind, std::string_view key, bool live) {
    Statement q(db, live ? "SELECT version FROM published WHERE kind=? AND key=?"
                         : "SELECT coalesce(max(version),0) FROM revisions WHERE kind=? AND key=?");
    q.number(1, num(kind));
    q.text(2, key);
    return q.row() ? q.number(0) : 0;
}
std::optional<Record> readRecord(sqlite3 *db, Kind kind, std::string_view key, bool live) {
    Statement q(db, live ? "SELECT r.version,r.title,r.body,p.publishedAt FROM published p "
                           "JOIN revisions r USING(kind,key,version) WHERE p.kind=? AND p.key=?"
                         : "SELECT version,title,body,0 FROM revisions WHERE kind=? AND key=? "
                           "ORDER BY version DESC LIMIT 1");
    q.number(1, num(kind));
    q.text(2, key);
    if (!q.row())
        return {};
    return Record{kind, std::string(key), q.number(0), q.text(1), q.text(2), q.number(3)};
}
} // namespace

bool validKey(Kind kind, std::string_view value) {
    if (!validKind(kind) || value.empty() || value.size() > maxKey || value == "list")
        return false;
    if (kind == Kind::Notice)
        return value == "current";
    for (const char c : value)
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_'))
            return false;
    return (value.front() >= 'a' && value.front() <= 'z') ||
           (value.front() >= '0' && value.front() <= '9');
}
bool validText(std::string_view value, std::size_t maximum, bool allowNewline) {
    if (value.empty() || value.size() > maximum ||
        value.find_first_not_of(" \n") == std::string_view::npos)
        return false;
    // Plain text only; the renderer, not authored content, owns game formatting.
    for (std::size_t i = 0; i < value.size();) {
        const auto first = static_cast<unsigned char>(value[i++]);
        if (allowNewline && first == '\n')
            continue;
        if (first < 0x20 || first == 0x7f)
            return false;
        if (first < 0x80)
            continue;
        unsigned count = 0;
        std::uint32_t code = 0, min = 0;
        if (first >= 0xc2 && first <= 0xdf) {
            count = 1; code = first & 31; min = 0x80;
        } else if (first >= 0xe0 && first <= 0xef) {
            count = 2; code = first & 15; min = 0x800;
        } else if (first >= 0xf0 && first <= 0xf4) {
            count = 3; code = first & 7; min = 0x10000;
        } else {
            return false;
        }
        if (i + count > value.size())
            return false;
        while (count--) {
            const auto next = static_cast<unsigned char>(value[i++]);
            if ((next & 0xc0) != 0x80)
                return false;
            code = (code << 6) | (next & 63);
        }
        if (code < min || code > 0x10ffff || (code >= 0x80 && code <= 0x9f) ||
            (code >= 0xd800 && code <= 0xdfff) || code == 0xa7)
            return false;
    }
    return true;
}

struct Content::Impl {
    sqlite3 *db{};
    mutable std::mutex mutex;
    explicit Impl(const std::string &filename) {
        if (filename.empty())
            throw std::invalid_argument("Missing Content store path");
        try {
            const auto rc = sqlite3_open_v2(filename.c_str(), &db, SQLITE_OPEN_READWRITE |
                SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX, nullptr);
            if (rc != SQLITE_OK)
                throw std::runtime_error("Cannot open Content store");
            check(db, sqlite3_busy_timeout(db, 100));
            execute(db, "PRAGMA foreign_keys=ON");
            execute(db, "PRAGMA synchronous=FULL");
            Transaction tx(db);
            const auto version = scalar(db, "PRAGMA user_version");
            const auto application = scalar(db, "PRAGMA application_id");
            if (!version && !application && !scalar(db, "SELECT count(*) FROM sqlite_master"))
                execute(db, detail::schemaV1.data());
            else if (version != 1 || application != 0x4557434e)
                throw std::runtime_error("Unrecognized Content store schema");
            if (scalar(db, "SELECT count(*) FROM pragma_foreign_key_check"))
                throw std::runtime_error("Foreign key failure in Content store");
            {
                Statement checkup(db, "PRAGMA quick_check");
                if (!checkup.row() || checkup.text(0) != "ok")
                    throw std::runtime_error("Content store integrity check failed");
            }
            tx.commit();
        } catch (...) {
            if (db)
                sqlite3_close(db);
            throw;
        }
    }
    ~Impl() { sqlite3_close(db); }
};
Content::Content(const std::string &filename) : impl_(std::make_unique<Impl>(filename)) {}
Content::~Content() = default;

Result Content::change(const Write &w) {
    const bool draft = w.action == Action::Draft;
    const bool publish = w.action == Action::Publish;
    if (!(draft || publish || w.action == Action::Withdraw) ||
        !validKey(w.kind, w.key) || !validId(w.actor) || !validId(w.request) ||
        !validText(w.reason, maxReason) || w.atMs < 0 || w.expected < 0 ||
        (draft && (w.version || !validText(w.title, maxTitle) || !validText(w.body, maxBody, true))) ||
        (!draft && (w.version <= 0 || !w.title.empty() || !w.body.empty())) ||
        (w.action == Action::Withdraw && w.version != w.expected))
        return {Status::Invalid};
    std::lock_guard lock(impl_->mutex);
    auto *db = impl_->db;
    try {
        Transaction tx(db);
        {
            Statement prior(db, "SELECT a.action,a.kind,a.key,a.expected,a.version,a.reason,r.title,r.body "
                                "FROM publication_audit a JOIN revisions r USING(kind,key,version) "
                                "WHERE actor=? AND request=?");
            prior.text(1, w.actor);
            prior.text(2, w.request);
            if (prior.row()) {
                const auto same = prior.number(0) == num(w.action) && prior.number(1) == num(w.kind) &&
                    prior.text(2) == w.key && prior.number(3) == w.expected && prior.text(5) == w.reason &&
                    (draft ? (prior.text(6) == w.title && prior.text(7) == w.body)
                           : prior.number(4) == w.version);
                return same ? Result{Status::Ok, prior.number(4), true} : Result{Status::Conflict};
            }
        }
        const auto latest = revision(db, w.kind, w.key, false);
        if ((draft ? latest : revision(db, w.kind, w.key, true)) != w.expected)
            return {Status::Conflict};
        auto version = w.version;
        if (draft) {
            if (latest == std::numeric_limits<std::int64_t>::max())
                return {Status::Conflict};
            version = latest + 1;
            Statement add(db, "INSERT INTO revisions(kind,key,version,title,body) VALUES(?,?,?,?,?)");
            add.number(1, num(w.kind)); add.text(2, w.key); add.number(3, version);
            add.text(4, w.title); add.text(5, w.body); add.done();
        } else if (publish) {
            if (!latest)
                return {Status::NotFound};
            if (latest != version || version == w.expected)
                return {Status::Conflict};
            Statement set(db, "INSERT INTO published(kind,key,version,publishedAt) VALUES(?,?,?,?) "
                              "ON CONFLICT(kind,key) DO UPDATE SET version=excluded.version,"
                              "publishedAt=excluded.publishedAt");
            set.number(1, num(w.kind)); set.text(2, w.key); set.number(3, version);
            set.number(4, w.atMs); set.done();
        } else {
            Statement remove(db, "DELETE FROM published WHERE kind=? AND key=?");
            remove.number(1, num(w.kind)); remove.text(2, w.key); remove.done();
        }
        Statement audit(db, "INSERT INTO publication_audit(actor,request,action,kind,key,expected,"
                            "version,atMs,reason) VALUES(?,?,?,?,?,?,?,?,?)");
        audit.text(1, w.actor); audit.text(2, w.request); audit.number(3, num(w.action));
        audit.number(4, num(w.kind)); audit.text(5, w.key); audit.number(6, w.expected);
        audit.number(7, version); audit.number(8, w.atMs); audit.text(9, w.reason); audit.done();
        tx.commit();
        return {Status::Ok, version};
    } catch (const SqlError &e) {
        const auto base = e.code & 255;
        return {base == SQLITE_BUSY || base == SQLITE_LOCKED ? Status::Busy : Status::StorageError};
    }
}
std::optional<Record> Content::latest(Kind kind, std::string_view key) const {
    if (!validKey(kind, key))
        return {};
    std::lock_guard lock(impl_->mutex);
    return readRecord(impl_->db, kind, key, false);
}
std::optional<Record> Content::published(Kind kind, std::string_view key) const {
    if (!validKey(kind, key))
        return {};
    std::lock_guard lock(impl_->mutex);
    return readRecord(impl_->db, kind, key, true);
}
std::vector<Record> Content::listPublished(Kind kind, std::string_view after, std::size_t count) const {
    if (!validKind(kind) || (!after.empty() && !validKey(kind, after)) || !count || count > 20)
        throw std::invalid_argument("Invalid Content page");
    std::lock_guard lock(impl_->mutex);
    Statement q(impl_->db, "SELECT p.key,p.version,r.title,p.publishedAt FROM published p "
                           "JOIN revisions r USING(kind,key,version) "
                           "WHERE p.kind=? AND p.key>? ORDER BY p.key LIMIT ?");
    q.number(1, num(kind)); q.text(2, after); q.number(3, static_cast<std::int64_t>(count));
    std::vector<Record> out;
    while (q.row())
        out.push_back({kind, q.text(0), q.number(1), q.text(2), {}, q.number(3)});
    return out;
}
} // namespace eternal::content
