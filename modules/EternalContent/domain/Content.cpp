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
std::optional<Commission> commissionSpec(sqlite3 *db, std::string_view key, std::int64_t version) {
    Statement q(db,"SELECT period,eventKind,goal,startsAt,endsAt FROM commission_definitions "
                   "WHERE kind=5 AND key=? AND version=?");
    q.text(1,key);
    q.number(2,version);
    if (!q.row())
        return {};
    return Commission{static_cast<CommissionPeriod>(q.number(0)),static_cast<CommissionEvent>(q.number(1)),
                      q.number(2),q.number(3),q.number(4)};
}
std::optional<CommissionReward> commissionRewardSpec(sqlite3* db,std::string_view key,std::int64_t version) {
    Statement q(db,"SELECT coinMinor,xp,reputation FROM commission_reward_terms WHERE kind=5 AND key=? AND version=?");
    q.text(1,key);q.number(2,version);
    if (!q.row()) return {};
    return CommissionReward{q.number(0),q.number(1),q.number(2)};
}
CommissionRecord commissionResult(const Statement &q) {
    return {{Kind::Activity,q.text(0),q.number(1),q.text(2),q.text(3),q.number(4)},
            {static_cast<CommissionPeriod>(q.number(5)),static_cast<CommissionEvent>(q.number(6)),
             q.number(7),q.number(8),q.number(9)}};
}
} // namespace

bool validCommission(const Commission &definition) {
    if (!validPeriod(definition.period) || definition.goal < 1 || definition.goal > 1000000 ||
        definition.startsAt < 0 || definition.endsAt <= definition.startsAt)
        return false;
    switch (definition.event) {
    case CommissionEvent::NaturalLogBroken:
    case CommissionEvent::NaturalIronOreMined:
    case CommissionEvent::HostileMobDefeated:
    case CommissionEvent::OverworldDistanceTravelled:
    case CommissionEvent::MatureCropHarvested:
        break;
    default:
        return false;
    }
    if (definition.period==CommissionPeriod::Event)
        return true;
    constexpr std::int64_t day = 24LL*60*60*1000, boundary = 20LL*60*60*1000;
    const auto length = definition.endsAt - definition.startsAt;
    if (definition.startsAt % day != boundary)
        return false;
    // Epoch starts Thursday; Sunday 20:00 UTC is Monday 04:00 in Shanghai.
    return definition.period==CommissionPeriod::Daily ? length==day
        : length==7*day && (definition.startsAt/day)%7==3;
}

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
            if (!version && !application && !scalar(db, "SELECT count(*) FROM sqlite_master")) {
                execute(db, detail::schemaV1.data());
                execute(db, detail::schemaV2.data());
                execute(db, detail::schemaV3.data());
                execute(db, detail::schemaV4.data());
            } else {
                if (application != 0x4557434e || version < 1 || version > 4)
                    throw std::runtime_error("Unrecognized Content store schema");
                if (version==1) execute(db,detail::schemaV2.data());
                if (version<=2) execute(db,detail::schemaV3.data());
                if (version<=3) execute(db,detail::schemaV4.data());
            }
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
#include "EventTickets.inc"

Result Content::change(const Write &input) {
    auto w=input;
    const bool draft = w.action == Action::Draft;
    const bool publish = w.action == Action::Publish;
    const bool structured = w.kind == Kind::Activity && commissionKey(w.key);
    const auto& rollover=w.rollover;
    if ((rollover && (!draft || !structured || w.expected || w.commission ||
            !w.title.empty() || !w.body.empty() || !validKey(Kind::Activity,rollover->sourceKey) ||
            !commissionKey(rollover->sourceKey) || rollover->sourceKey==w.key ||
            rollover->sourceVersion<=0 || rollover->startsAt<=0)) ||
        (w.reward && (!draft || !structured || !w.commission || rollover || !validCommissionReward(*w.reward))) ||
        (w.commission && (!draft || !structured || !validCommission(*w.commission))) ||
        (draft && structured && !w.commission && !rollover) ||
        !(draft || publish || w.action == Action::Withdraw) ||
        !validKey(w.kind, w.key) || !validId(w.actor) || !validId(w.request) ||
        !validText(w.reason, maxReason) || w.atMs < 0 || w.expected < 0 ||
        (draft && (w.version || (!rollover &&
            (!validText(w.title, maxTitle) || !validText(w.body, maxBody, true))))) ||
        (!draft && (w.version <= 0 || !w.title.empty() || !w.body.empty())) ||
        (w.action == Action::Withdraw && w.version != w.expected) ||
        (w.noticeFence && (w.action!=Action::Withdraw || (w.kind==Kind::Activity && w.key.starts_with("commission-")) ||
            w.noticeFence->kind!=w.kind || w.noticeFence->key!=w.key || w.noticeFence->version!=w.version ||
            w.noticeFence->sequence<=0 || !validId(w.noticeFence->actor) || !validId(w.noticeFence->request))))
        return {Status::Invalid};
    std::lock_guard lock(impl_->mutex);
    auto *db = impl_->db;
    try {
        Transaction tx(db);
        std::string sourceTitle, sourceBody, auditedReason;
        if (rollover) {
            auto definition=commissionSpec(db,rollover->sourceKey,rollover->sourceVersion);
            if (!definition) return {Status::NotFound};
            if (!validCommission(*definition)) return {Status::StorageError};
            if (definition->period==CommissionPeriod::Event) return {Status::Invalid};
            const auto duration=definition->endsAt-definition->startsAt;
            if (rollover->startsAt<definition->endsAt ||
                rollover->startsAt>std::numeric_limits<std::int64_t>::max()-duration)
                return {Status::Invalid};
            definition->startsAt=rollover->startsAt;
            definition->endsAt=rollover->startsAt+duration;
            if (!validCommission(*definition)) return {Status::Invalid};
            {
                Statement copy(db,"SELECT title,body FROM revisions WHERE kind=5 AND key=? AND version=?");
                copy.text(1,rollover->sourceKey);copy.number(2,rollover->sourceVersion);
                if (!copy.row()) return {Status::StorageError};
                sourceTitle=copy.text(0);sourceBody=copy.text(1);
            }
            if (!validText(sourceTitle,maxTitle) || !validText(sourceBody,maxBody,true))
                return {Status::StorageError};
            auditedReason="续期自 "+std::string(rollover->sourceKey)+" v"+
                          std::to_string(rollover->sourceVersion)+" | "+std::string(w.reason);
            if (!validText(auditedReason,maxReason)) return {Status::Invalid};
            w.title=sourceTitle;w.body=sourceBody;w.reason=auditedReason;w.commission=*definition;
        }
        {
            Statement prior(db, "SELECT a.action,a.kind,a.key,a.expected,a.version,a.reason,r.title,r.body "
                                "FROM publication_audit a JOIN revisions r USING(kind,key,version) "
                                "WHERE actor=? AND request=?");
            prior.text(1, w.actor);
            prior.text(2, w.request);
            if (prior.row()) {
                const auto same = prior.number(0) == num(w.action) && prior.number(1) == num(w.kind) &&
                    prior.text(2) == w.key && prior.number(3) == w.expected && prior.text(5) == w.reason &&
                    (draft ? (prior.text(6) == w.title && prior.text(7) == w.body &&
                              (!structured || (commissionSpec(db,w.key,prior.number(4))==w.commission &&
                                commissionRewardSpec(db,w.key,prior.number(4))==w.reward)))
                           : prior.number(4) == w.version);
                return same ? Result{Status::Ok, prior.number(4), true} : Result{Status::Conflict};
            }
        }
        // A true replay can recover the original receipt even after the old
        // publication rotates or the copied window begins. New requests must
        // still match the released source and create only a future draft.
        if (rollover && (w.atMs>=rollover->startsAt ||
            revision(db,Kind::Activity,rollover->sourceKey,true)!=rollover->sourceVersion))
            return {Status::Conflict};
        const auto latest = revision(db, w.kind, w.key, false);
        if ((draft ? latest : revision(db, w.kind, w.key, true)) != w.expected)
            return {Status::Conflict};
        if (w.noticeFence) {
            // Verify the persistent audit primary key at the snapshot boundary
            // as well as its cursor. Never treat a reused/reorganized rowid as
            // the same publication. The new row scan has a strict work limit.
            Statement marker(db,"SELECT actor,request FROM publication_audit WHERE rowid=?");
            marker.number(1,w.noticeFence->sequence);
            if (!marker.row() || marker.text(0)!=w.noticeFence->actor || marker.text(1)!=w.noticeFence->request)
                return {Status::Conflict};
            constexpr int maximumRecent=128;
            Statement changed(db,"SELECT kind,key,action FROM publication_audit "
                                 "WHERE rowid>? ORDER BY rowid LIMIT 129");
            changed.number(1,w.noticeFence->sequence);
            int count=0;
            while (changed.row()) {
                if (++count>maximumRecent ||
                    (changed.number(0)==num(w.kind) && changed.text(1)==w.key &&
                        changed.number(2)!=num(Action::Draft)))
                    return {Status::Conflict};
            }
        }
        auto version = w.version;
        if (draft) {
            if (latest == std::numeric_limits<std::int64_t>::max())
                return {Status::Conflict};
            version = latest + 1;
            Statement add(db, "INSERT INTO revisions(kind,key,version,title,body) VALUES(?,?,?,?,?)");
            add.number(1, num(w.kind)); add.text(2, w.key); add.number(3, version);
            add.text(4, w.title); add.text(5, w.body); add.done();
            if (w.commission) {
                const auto &d=*w.commission;
                Statement typed(db,"INSERT INTO commission_definitions(key,version,period,eventKind,"
                                   "goal,startsAt,endsAt) VALUES(?,?,?,?,?,?,?)");
                typed.text(1,w.key); typed.number(2,version);
                typed.number(3,static_cast<std::int64_t>(d.period));
                typed.number(4,static_cast<std::int64_t>(d.event));
                typed.number(5,d.goal); typed.number(6,d.startsAt); typed.number(7,d.endsAt); typed.done();
            }
            if (w.reward) {
                const auto& terms=*w.reward;
                Statement addTerms(db,"INSERT INTO commission_reward_terms(key,version,coinMinor,xp,reputation) "
                                      "VALUES(?,?,?,?,?)");
                addTerms.text(1,w.key);addTerms.number(2,version);addTerms.number(3,terms.coinMinor);
                addTerms.number(4,terms.xp);addTerms.number(5,terms.reputation);addTerms.done();
            }
        } else if (publish) {
            if (!latest)
                return {Status::NotFound};
            if (latest != version || version == w.expected)
                return {Status::Conflict};
            if (structured) {
                const auto definition=commissionSpec(db,w.key,version);
                if (!definition || !validCommission(*definition) || w.atMs>=definition->endsAt)
                    return {Status::Invalid};
                {
                    const auto terms=commissionRewardSpec(db,w.key,version);
                    if (terms && !validCommissionReward(*terms)) return {Status::StorageError};
                    Statement activeRule(db,"SELECT d.period,d.eventKind,d.goal,d.startsAt,d.endsAt,"
                                           "coalesce(t.coinMinor,0),coalesce(t.xp,0),coalesce(t.reputation,0) "
                                           "FROM commission_definitions d JOIN publication_audit a USING(kind,key,version) "
                                           "LEFT JOIN commission_reward_terms t USING(kind,key,version) "
                                           "WHERE d.kind=5 AND d.key=? AND a.action=2 AND d.endsAt>? "
                                           "AND (d.startsAt<=? OR (d.startsAt<? AND d.endsAt>?))");
                    activeRule.text(1,w.key);activeRule.number(2,w.atMs);activeRule.number(3,w.atMs);
                    activeRule.number(4,definition->endsAt);activeRule.number(5,definition->startsAt);
                    // An active or overlapping scheduled publication with
                    // this ID keeps its contract even after withdrawal.
                    // A copy edit can only carry the exact same terms.
                    while (activeRule.row()) {
                        const Commission previous{static_cast<CommissionPeriod>(activeRule.number(0)),
                            static_cast<CommissionEvent>(activeRule.number(1)),activeRule.number(2),
                            activeRule.number(3),activeRule.number(4)};
                        const CommissionReward previousTerms{activeRule.number(5),activeRule.number(6),activeRule.number(7)};
                        if (previous!=*definition || previousTerms!=terms.value_or(CommissionReward{}))
                            return {Status::Conflict};
                    }
                }
                if (definition->period!=CommissionPeriod::Event) {
                    // A withdrawn contract may already have earned progress or a reward.
                    // Count distinct released keys, not only today's visible pointers.
                    // Copy edits to the same key must not consume another slot.
                    Statement cap(db,"SELECT count(DISTINCT d.key) FROM commission_definitions d "
                                     "JOIN publication_audit a USING(kind,key,version) "
                                     "WHERE a.action=2 AND d.period=? AND d.startsAt=? AND d.endsAt=? AND d.key<>?");
                    cap.number(1,static_cast<std::int64_t>(definition->period));
                    cap.number(2,definition->startsAt); cap.number(3,definition->endsAt); cap.text(4,w.key);
                    if (!cap.row() || cap.number(0)>=3)
                        return {Status::Conflict};
                }
            }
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
NoticeSnapshot Content::editorialSnapshot(Kind kind,std::string_view key) const {
    if (!validKey(kind,key) || (kind==Kind::Activity && key.starts_with("commission-")))
        throw std::invalid_argument("Invalid ordinary editorial item");
    std::lock_guard lock(impl_->mutex);
    // One SQLite snapshot ties the latest immutable revision to the current
    // live pointer even when a separate authorized operation changes it.
    Statement q(impl_->db, "SELECT r.version,r.title,r.body,coalesce(p.version,0) "
                          "FROM revisions r LEFT JOIN published p ON p.kind=r.kind AND p.key=r.key "
                          "WHERE r.kind=? AND r.key=? ORDER BY r.version DESC LIMIT 1");
    q.number(1,num(kind));q.text(2,key);
    if(!q.row()) return {};
    return {Record{kind,std::string(key),q.number(0),q.text(1),q.text(2),0},q.number(3)};
}
std::optional<NoticeWithdrawalReview> Content::editorialWithdrawalReview(Kind kind,std::string_view key) const {
    if (!validKey(kind,key) || (kind==Kind::Activity && key.starts_with("commission-"))) return {};
    std::lock_guard lock(impl_->mutex);
    // Content and audit frontier are read in one SQLite snapshot. MAX(rowid)
    // uses the audit btree tail, not a potentially unbounded per-item scan.
    Statement q(impl_->db,
        "SELECT p.version,r.title,r.body,p.publishedAt,a.rowid,a.actor,a.request "
        "FROM published p JOIN revisions r USING(kind,key,version) "
        "JOIN publication_audit a ON a.rowid=(SELECT MAX(rowid) FROM publication_audit) "
        "WHERE p.kind=? AND p.key=?");
    q.number(1,num(kind));q.text(2,key);
    if (!q.row() || q.number(0)<=0 || q.number(3)<0 || q.number(4)<=0) return {};
    auto actor=q.text(5),request=q.text(6);
    if (!validId(actor) || !validId(request)) return {};
    return NoticeWithdrawalReview{
        {kind,std::string(key),q.number(0),q.text(1),q.text(2),q.number(3)},
        {q.number(4),std::move(actor),std::move(request),kind,std::string(key),q.number(0)}};
}
NoticeAuditPage Content::editorialAuditPage(Kind kind,std::string_view key,std::int64_t before) const {
    if (before<0 || !validKey(kind,key) || (kind==Kind::Activity && key.starts_with("commission-")))
        throw std::invalid_argument("Invalid editorial audit scope or cursor");
    constexpr std::int64_t scanCap=128;
    std::lock_guard lock(impl_->mutex);
    // Use the existing integer row key only for the short-lived exclusive
    // page cursor. Inspect at most one bounded window of the global journal
    // even when other content types dominate. Detail uses the immutable
    // (actor,request) primary key, never a cursor or a future version.
    Statement q(impl_->db,before?
        "SELECT rowid,kind,key,version,expected,atMs,action,actor,request FROM publication_audit "
        "WHERE rowid<?1 ORDER BY rowid DESC LIMIT ?2":
        "SELECT rowid,kind,key,version,expected,atMs,action,actor,request FROM publication_audit "
        "ORDER BY rowid DESC LIMIT ?1");
    if (before) q.number(1,before);
    q.number(before?2:1,scanCap+1);
    NoticeAuditPage page;
    std::int64_t last=0, scanned=0;
    while (q.row()) {
        const auto sequence=q.number(0);
        if (sequence<=0) throw std::runtime_error("Invalid Content audit sequence");
        const bool selected=q.number(1)==num(kind) && q.text(2)==key;
        if (scanned==scanCap || (selected && page.events.size()==noticeAuditPageSize)) {
            page.next=last;
            break;
        }
        last=sequence;
        ++scanned;
        if (!selected) continue;
        page.events.push_back({sequence,q.number(3),q.number(4),q.number(5),
            static_cast<Action>(q.number(6)),q.text(7),q.text(8)});
    }
    return page;
}

std::optional<NoticeAuditDetail> Content::editorialAuditDetail(Kind kind,std::string_view key,
                                                std::string_view actor,std::string_view request) const {
    if (!validKey(kind,key) || (kind==Kind::Activity && key.starts_with("commission-")) ||
        !validId(actor) || !validId(request)) return {};
    std::lock_guard lock(impl_->mutex);
    Statement q(impl_->db,
        "SELECT a.rowid,a.version,a.expected,a.atMs,a.action,r.title,r.body,a.reason "
        "FROM publication_audit a JOIN revisions r USING(kind,key,version) "
        "WHERE a.kind=? AND a.key=? AND a.actor=? AND a.request=?");
    q.number(1,num(kind));q.text(2,key);q.text(3,actor);q.text(4,request);
    if (!q.row()) return {};
    return NoticeAuditDetail{{q.number(0),q.number(1),q.number(2),q.number(3),
        static_cast<Action>(q.number(4)),std::string(actor),std::string(request)},
        q.text(5),q.text(6),q.text(7)};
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
std::optional<CommissionRecord> Content::latestCommission(std::string_view key) const {
    if (!validKey(Kind::Activity,key) || !commissionKey(key))
        return {};
    std::lock_guard lock(impl_->mutex);
    const auto latest=readRecord(impl_->db,Kind::Activity,key,false);
    if (!latest)
        return {};
    const auto definition=commissionSpec(impl_->db,key,latest->version);
    return definition ? std::optional{CommissionRecord{*latest,*definition,
        commissionRewardSpec(impl_->db,key,latest->version)}} : std::nullopt;
}
std::optional<CommissionRecord> Content::activeCommission(std::string_view key, std::int64_t nowMs) const {
    if (!validKey(Kind::Activity,key) || !commissionKey(key) || nowMs<0)
        return {};
    std::lock_guard lock(impl_->mutex);
    Statement q(impl_->db,"SELECT p.key,p.version,r.title,r.body,p.publishedAt,"
                          "d.period,d.eventKind,d.goal,d.startsAt,d.endsAt "
                          "FROM published p JOIN revisions r USING(kind,key,version) "
                          "JOIN commission_definitions d USING(kind,key,version) "
                          "WHERE p.kind=5 AND p.key=? AND p.publishedAt<=? AND d.startsAt<=? AND d.endsAt>?");
    q.text(1,key); q.number(2,nowMs); q.number(3,nowMs); q.number(4,nowMs);
    return q.row() ? std::optional{commissionResult(q)} : std::nullopt;
}
std::vector<CommissionRecord> Content::listActiveCommissions(CommissionPeriod period, std::string_view after,
                                                               std::size_t count, std::int64_t nowMs) const {
    if (!validPeriod(period) || (!after.empty() && (!validKey(Kind::Activity,after) || !commissionKey(after))) ||
        !count || count>20 || nowMs<0)
        throw std::invalid_argument("Invalid active commission page");
    std::lock_guard lock(impl_->mutex);
    Statement q(impl_->db,"SELECT p.key,p.version,r.title,'',p.publishedAt,"
                          "d.period,d.eventKind,d.goal,d.startsAt,d.endsAt "
                          "FROM published p JOIN revisions r USING(kind,key,version) "
                          "JOIN commission_definitions d USING(kind,key,version) "
                          "WHERE p.kind=5 AND p.key>? AND d.period=? AND p.publishedAt<=? "
                          "AND d.startsAt<=? AND d.endsAt>? ORDER BY p.key LIMIT ?");
    q.text(1,after); q.number(2,static_cast<std::int64_t>(period)); q.number(3,nowMs);
    q.number(4,nowMs); q.number(5,nowMs); q.number(6,static_cast<std::int64_t>(count));
    std::vector<CommissionRecord> results;
    while (q.row())
        results.push_back(commissionResult(q));
    return results;
}
std::optional<CommissionRecord> Content::releasedCommission(std::string_view key, std::int64_t version) const {
    if (!validKey(Kind::Activity,key) || !commissionKey(key) || version<=0)
        return {};
    std::lock_guard lock(impl_->mutex);
    Statement q(impl_->db,"SELECT r.key,r.version,r.title,r.body,a.atMs,"
                          "d.period,d.eventKind,d.goal,d.startsAt,d.endsAt "
                          "FROM publication_audit a JOIN revisions r USING(kind,key,version) "
                          "JOIN commission_definitions d USING(kind,key,version) "
                          "WHERE r.kind=5 AND r.key=? AND r.version=? AND a.action=2 "
                          "ORDER BY a.rowid LIMIT 1");
    q.text(1,key); q.number(2,version);
    return q.row() ? std::optional{commissionResult(q)} : std::nullopt;
}
std::optional<CommissionReward> Content::releasedCommissionReward(std::string_view key,std::int64_t version) const {
    if (!validKey(Kind::Activity,key) || !commissionKey(key) || version<=0) return {};
    std::lock_guard lock(impl_->mutex);
    Statement q(impl_->db,"SELECT t.coinMinor,t.xp,t.reputation FROM commission_reward_terms t "
                          "WHERE t.kind=5 AND t.key=? AND t.version=? AND EXISTS "
                          "(SELECT 1 FROM publication_audit a WHERE a.kind=t.kind AND a.key=t.key "
                          "AND a.version=t.version AND a.action=2)");
    q.text(1,key);q.number(2,version);
    if (!q.row()) return {};
    return CommissionReward{q.number(0),q.number(1),q.number(2)};
}
} // namespace eternal::content
