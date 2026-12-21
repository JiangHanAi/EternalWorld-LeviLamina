#include "EternalSDK/Commerce/acquisition_rules.hpp"
#include "EternalSDK/Life/makeup_draw_v1.hpp"
#include "EternalSDK/Life/native_streak15_close_abi.h"
#include "EternalSDK/Life/native_streak_package_xp_abi.h"
#include <array>
#include "Core.hpp"
#include "Schema.hpp"
#include "EternalSDK/Presentation/fenghua.hpp"
#include "EternalSDK/Life/paid_titles.hpp"
#include "Sha256.hpp"
#include <algorithm>
#include <charconv>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <map>
#include <mutex>
#include <sqlite3.h>
#include <stdexcept>
#include <utility>

namespace eternal::core {
namespace {
constexpr std::string_view executorScope = "core.domain.v1";
struct SqlError : std::runtime_error {
    int code;
    SqlError(int c, const std::string &message) : runtime_error(message), code(c) {}
};
void check(sqlite3 *db, int rc) {
    if (rc != SQLITE_OK && rc != SQLITE_ROW && rc != SQLITE_DONE)
        throw SqlError(rc, sqlite3_errmsg(db));
}
void execute(sqlite3 *db, const char *sql) {
    check(db, sqlite3_exec(db, sql, nullptr, nullptr, nullptr));
}
struct Statement {
    sqlite3 *db;
    sqlite3_stmt *s{};
    Statement(sqlite3 *d, const char *sql) : db(d) {
        check(db, sqlite3_prepare_v2(db, sql, -1, &s, nullptr));
    }
    ~Statement() { sqlite3_finalize(s); }
    void text(int index, std::string_view v) {
        check(db, sqlite3_bind_text(s, index, v.empty() ? "" : v.data(), static_cast<int>(v.size()),
                                    SQLITE_TRANSIENT));
    }
    void number(int index, std::int64_t v) { check(db, sqlite3_bind_int64(s, index, v)); }
    void null(int index) { check(db, sqlite3_bind_null(s, index)); }
    bool row() {
        int rc = sqlite3_step(s);
        check(db, rc);
        return rc == SQLITE_ROW;
    }
    void done() {
        if (row())
            throw SqlError(SQLITE_MISUSE, "Unexpected SQL result");
    }
    std::int64_t integer(int column) const { return sqlite3_column_int64(s, column); }
    std::string string(int column) const {
        const auto *p = sqlite3_column_text(s, column);
        return p ? std::string(reinterpret_cast<const char *>(p), sqlite3_column_bytes(s, column))
                 : std::string{};
    }
};
struct Transaction {
    sqlite3 *db;
    bool active{true};
    enum class Mode { Write, Read };
    explicit Transaction(sqlite3 *d,Mode mode=Mode::Write) : db(d) {
        execute(db, mode==Mode::Read?"BEGIN DEFERRED":"BEGIN IMMEDIATE");
    }
    ~Transaction() {
        if (active)
            sqlite3_exec(db, "ROLLBACK", nullptr, nullptr, nullptr);
    }
    void commit() {
        execute(db, "COMMIT");
        active = false;
    }
};
std::int64_t now() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}
Status sqlStatus(const SqlError &e) {
    int base = e.code & 255;
    return base == SQLITE_BUSY || base == SQLITE_LOCKED ? Status::Busy
           : base == SQLITE_TOOBIG                      ? Status::Overflow
           : base == SQLITE_CONSTRAINT                  ? Status::Conflict
                                                        : Status::StorageError;
}
bool validXuid(std::string_view x) {
    if (x.empty() || x.size() > 20 || x.front() == '0' ||
        !std::all_of(x.begin(), x.end(), [](char c) { return c >= '0' && c <= '9'; }))
        return false;
    std::uint64_t parsed{};
    const auto result = std::from_chars(x.data(), x.data() + x.size(), parsed);
    return result.ec == std::errc{} && result.ptr == x.data() + x.size();
}
bool validUtf8(std::string_view text) {
    for (std::size_t i = 0; i < text.size();) {
        const auto first = static_cast<unsigned char>(text[i++]);
        if (first < 0x80)
            continue;
        std::uint32_t codepoint, minimum;
        std::size_t following;
        if (first >= 0xc2 && first <= 0xdf) {
            codepoint = first & 0x1f;
            minimum = 0x80;
            following = 1;
        } else if (first >= 0xe0 && first <= 0xef) {
            codepoint = first & 0x0f;
            minimum = 0x800;
            following = 2;
        } else if (first >= 0xf0 && first <= 0xf4) {
            codepoint = first & 0x07;
            minimum = 0x10000;
            following = 3;
        } else
            return false;
        if (following > text.size() - i)
            return false;
        for (std::size_t n = 0; n < following; ++n) {
            const auto byte = static_cast<unsigned char>(text[i++]);
            if ((byte & 0xc0) != 0x80)
                return false;
            codepoint = (codepoint << 6) | (byte & 0x3f);
        }
        if (codepoint < minimum || codepoint > 0x10ffff ||
            (codepoint >= 0xd800 && codepoint <= 0xdfff))
            return false;
    }
    return true;
}
std::optional<std::string> uuid(std::string_view value) {
    if (value.size() != 36)
        return {};
    std::string out(value);
    for (std::size_t i = 0; i < out.size(); ++i) {
        const char c = out[i];
        if (i == 8 || i == 13 || i == 18 || i == 23) {
            if (c != '-')
                return {};
        } else if (c >= 'A' && c <= 'F')
            out[i] = static_cast<char>(c + 32);
        else if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f')))
            return {};
    }
    return out;
}
bool textValid(std::string_view text, std::size_t max) {
    return !text.empty() && text.size() <= max && validUtf8(text) &&
           std::none_of(text.begin(), text.end(),
                        [](unsigned char c) { return c < 32 || c == 127; });
}
bool reasonValid(std::string_view reason) {
    return textValid(reason, 1024) && reason.find_first_not_of(' ') != std::string_view::npos;
}
std::string quote(std::string_view text) {
    std::string out = "\"";
    for (char c : text) {
        if (c == '\"' || c == '\\')
            out.push_back('\\');
        out.push_back(c);
    }
    return out + '\"';
}
std::string fields(std::initializer_list<std::string_view> values) {
    std::string out = "eternal-core-request-v1|";
    for (auto value : values) {
        out += std::to_string(value.size());
        out += ':';
        out.append(value);
        out += '|';
    }
    return out;
}
bool playerExists(sqlite3 *db, std::string_view id) {
    Statement q(db, "SELECT 1 FROM players WHERE uuid=?");
    q.text(1, id);
    return q.row();
}
std::int64_t amount(sqlite3 *db, std::string_view id, Asset asset) {
    Statement q(db, "SELECT balance FROM accounts WHERE uuid=? AND asset=?");
    q.text(1, id);
    q.text(2, name(asset));
    if (!q.row())
        throw SqlError(SQLITE_CORRUPT, "Account missing");
    return q.integer(0);
}
std::int64_t accountRevision(sqlite3 *db, std::string_view id, Asset asset) {
    Statement q(db, "SELECT revision FROM accounts WHERE uuid=? AND asset=?");
    q.text(1, id);
    q.text(2, name(asset));
    if (!q.row())
        throw SqlError(SQLITE_CORRUPT, "Account missing");
    return q.integer(0);
}
void writeBalance(sqlite3 *db, std::string_view id, Asset asset, std::int64_t value) {
    Statement q(db, "UPDATE accounts SET balance=?,revision=revision+1 WHERE uuid=? AND asset=? "
                    "AND revision<?");
    q.number(1, value);
    q.text(2, id);
    q.text(3, name(asset));
    q.number(4, std::numeric_limits<std::int64_t>::max());
    q.done();
    if (sqlite3_changes(db) != 1)
        throw SqlError(SQLITE_TOOBIG, "Account revision exhausted");
}
bool authenticated(sqlite3 *db, const Actor &actor) {
    Statement q(
        db, "SELECT 1 FROM players WHERE uuid=? AND xuid=? AND playerId=? AND identityVersion=?");
    q.text(1, actor.uuid());
    q.text(2, actor.xuid());
    q.text(3, actor.playerId());
    q.number(4, static_cast<std::int64_t>(actor.identityVersion()));
    return q.row();
}
bool assetValid(Asset a) { return a == Asset::Coin || a == Asset::Reputation; }
bool roleValid(Role r) { return r >= Role::Build && r <= Role::Player; }
bool metadataValid(const DomainRequestMetadata &metadata) {
    return textValid(metadata.moduleId, 80) &&
           (metadata.action.empty() || textValid(metadata.action, 80)) &&
           (metadata.requestId.empty() || textValid(metadata.requestId, 160)) &&
           (metadata.canonicalRequestPayload.empty() ||
            textValid(metadata.canonicalRequestPayload, 16384)) &&
           metadata.permissionRevision <=
               static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max());
}
std::string attributionAction(const DomainRequestMetadata &m, std::string_view op) {
    return m.action.empty() ? std::string(op) : m.action;
}
std::string requestScope(const DomainRequestMetadata &m) {
    return m.moduleId == "core" ? std::string(executorScope)
                                : "core.module." + detail::sha256(m.moduleId);
}
std::string requestPayload(std::string legacy, const DomainRequestMetadata &metadata) {
    if (!metadata.canonicalRequestPayload.empty())
        return metadata.canonicalRequestPayload;
    if (metadata.moduleId != "core" || !metadata.action.empty())
        legacy += fields({"attribution", metadata.moduleId, metadata.action});
    return legacy;
}
std::string randomId(sqlite3 *db) {
    Statement q(db, "SELECT lower(hex(randomblob(16)))");
    q.row();
    return "tx_" + q.string(0);
}
void verifyDatabase(sqlite3 *db) {
    Statement integrity(db, "PRAGMA integrity_check");
    if (!integrity.row() || integrity.string(0) != "ok" || integrity.row())
        throw SqlError(SQLITE_CORRUPT, "Database integrity_check failed");
    Statement foreign(db, "PRAGMA foreign_key_check");
    if (foreign.row())
        throw SqlError(SQLITE_CORRUPT, "Database foreign_key_check failed");
}
} // namespace

const char *name(Status s) noexcept {
    switch (s) {
    case Status::Ok:
        return "ok";
    case Status::Busy:
        return "busy";
    case Status::Invalid:
        return "invalid";
    case Status::Overflow:
        return "overflow";
    case Status::PermissionDenied:
        return "permission_denied";
    case Status::Conflict:
        return "conflict";
    case Status::NotFound:
        return "not_found";
    case Status::InsufficientFunds:
        return "insufficient_funds";
    default:
        return "storage_error";
    }
}
const char *name(Asset a) noexcept {
    return a == Asset::Coin ? "coin" : a == Asset::Reputation ? "reputation" : "invalid";
}
const char *name(Role r) noexcept {
    switch (r) {
    case Role::Build:
        return "build";
    case Role::Economy:
        return "economy";
    case Role::Law:
        return "law";
    case Role::Content:
        return "content";
    case Role::Resources:
        return "resources";
    case Role::Operations:
        return "operations";
    case Role::Owner:
        return "owner";
    case Role::Admin:
        return "admin";
    case Role::ContentManager:
        return "content_manager";
    case Role::EconomyManager:
        return "economy_manager";
    case Role::Builder:
        return "builder";
    case Role::Moderator:
        return "moderator";
    case Role::Player:
        return "player";
    default:
        return "invalid";
    }
}
const char *name(Permission p) noexcept {
    switch (p) {
    case Permission::IdentityRead:
        return "identity.read";
    case Permission::PermissionRead:
        return "permission.read";
    case Permission::RoleManage:
        return "role.manage";
    case Permission::MoneyRead:
        return "money.read";
    case Permission::MoneyAdjust:
        return "money.adjust";
    case Permission::MoneyTransfer:
        return "money.transfer";
    case Permission::ReputationRead:
        return "reputation.read";
    case Permission::ReputationAdjust:
        return "reputation.adjust";
    case Permission::AuditRead:
        return "audit.read";
    case Permission::ContentManage:
        return "content.manage";
    case Permission::WorldBuild:
        return "world.build";
    case Permission::Moderation:
        return "moderation";
    case Permission::OperationsManage:
        return "operations.manage";
    case Permission::ResourcesManage:
        return "resources.manage";
    default:
        return "invalid";
    }
}
Actor::Actor(std::string u, std::string x, std::string p, std::uint64_t v)
    : uuid_(std::move(u)), xuid_(std::move(x)), playerId_(std::move(p)), identityVersion_(v) {}

struct Core::Impl {
    sqlite3 *db{};
    std::string path, owner;
    FaultHook fault;
    mutable std::mutex mutex;
    // In-memory traversal only. Never used as payment authority. Reopen restarts
    // the sweep; durable receipts and closedBy still decide whether to refund.
    std::optional<std::pair<std::int64_t,std::string>> giftSweepAfter;
    const bool isolatedTransferIncidents;
    const std::uint32_t isolatedTransferHoldMs;
    const bool isolatedGiftFundingHold;
    std::string rapidGainEpoch;
    std::chrono::steady_clock::time_point rapidGainAnchor{};
    Impl(std::string p, std::string o, FaultHook f,bool transferIncidents,std::uint32_t holdMs,
         bool giftFundingHold,bool rapidGain)
        : path(std::move(p)), owner(std::move(o)), fault(std::move(f)),
          isolatedTransferIncidents(transferIncidents),isolatedTransferHoldMs(holdMs),
          isolatedGiftFundingHold(giftFundingHold) {
        if (path.empty() || !validXuid(owner) || (holdMs&&!transferIncidents) || (giftFundingHold&&!holdMs))
            throw std::invalid_argument("Invalid DB path or owner XUID");
        const bool existed = std::filesystem::exists(path);
        int rc = sqlite3_open_v2(path.c_str(), &db,
                                 SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX,
                                 nullptr);
        if (rc != SQLITE_OK) {
            std::string message = db ? sqlite3_errmsg(db) : "SQLite open failed";
            if (db)
                sqlite3_close(db);
            db = nullptr;
            throw SqlError(rc, message);
        }
        try {
            check(db, sqlite3_busy_timeout(db, 100));
            execute(db, "PRAGMA foreign_keys=ON");
            int version;
            {
                Statement q(db, "PRAGMA user_version");
                q.row();
                version = static_cast<int>(q.integer(0));
            }
            if (version > detail::schemaVersion)
                throw std::runtime_error("Unsupported newer schema");
            if (version == 0) {
                {
                    Statement q(db, "SELECT count(*) FROM sqlite_master WHERE type='table' AND "
                                    "name NOT LIKE 'sqlite_%'");
                    q.row();
                    if (q.integer(0) != 0)
                        throw std::runtime_error(
                            "Refusing unrecognized database; only Native schema may be migrated");
                }
            } else {
                {
                    Statement q(db, "SELECT value FROM metadata WHERE key='ownerXuid'");
                    if (!q.row() || q.string(0) != owner)
                        throw std::runtime_error(
                            "Persisted owner XUID mismatch; explicit owner migration required");
                }
                {
                    Statement q(db, "SELECT checksum FROM schema_migration WHERE version=1");
                    if (!q.row() || q.string(0) != detail::sha256(detail::schemaV1))
                        throw std::runtime_error("Schema migration checksum mismatch");
                }
                if (version >= 2) {
                    Statement q(db, "SELECT checksum FROM schema_migration WHERE version=2");
                    if (!q.row() || q.string(0) != detail::sha256(detail::schemaV2))
                        throw std::runtime_error("Schema migration checksum mismatch");
                }
                if (version >= 3) {
                    Statement q(db, "SELECT checksum FROM schema_migration WHERE version=3");
                    if (!q.row() || q.string(0) != detail::sha256(detail::schemaV3))
                        throw std::runtime_error("Schema migration checksum mismatch");
                }
                if (version >= 4) {
                    Statement q(db, "SELECT checksum FROM schema_migration WHERE version=4");
                    if (!q.row() || q.string(0) != detail::sha256(detail::schemaV4))
                        throw std::runtime_error("Schema migration checksum mismatch");
                }
                if (version >= 5) {
                    Statement q(db, "SELECT checksum FROM schema_migration WHERE version=5");
                    if (!q.row() || q.string(0) != detail::sha256(detail::schemaV5))
                        throw std::runtime_error("Schema migration checksum mismatch");
                }
                if (version >= 6) {
                    Statement q(db, "SELECT checksum FROM schema_migration WHERE version=6");
                    if (!q.row() || q.string(0) != detail::sha256(detail::schemaV6))
                        throw std::runtime_error("Schema migration checksum mismatch");
                }
                if (version >= 7) {
                    Statement q(db, "SELECT checksum FROM schema_migration WHERE version=7");
                    if (!q.row() || q.string(0) != detail::sha256(detail::schemaV7))
                        throw std::runtime_error("Schema migration checksum mismatch");
                }
                if(version>=8){
                    Statement q(db,"SELECT checksum FROM schema_migration WHERE version=8");
                    if(!q.row()||q.string(0)!=detail::sha256(detail::schemaV8))
                        throw std::runtime_error("Schema migration checksum mismatch");
                }
                if(version>=9){
                    Statement q(db,"SELECT checksum FROM schema_migration WHERE version=9");
                    if(!q.row()||q.string(0)!=detail::sha256(detail::schemaV9))
                        throw std::runtime_error("Schema migration checksum mismatch");
                }
                if(version>=10){
                    Statement q(db,"SELECT checksum FROM schema_migration WHERE version=10");
                    if(!q.row()||q.string(0)!=detail::sha256(detail::schemaV10))
                        throw std::runtime_error("Schema migration checksum mismatch");
                }
                if(version>=11){
                    Statement q(db,"SELECT checksum FROM schema_migration WHERE version=11");
                    if(!q.row()||q.string(0)!=detail::sha256(detail::schemaV11))
                        throw std::runtime_error("Schema migration checksum mismatch");
                }
                if(version>=12){
                    Statement q(db,"SELECT checksum FROM schema_migration WHERE version=12");
                    if(!q.row()||q.string(0)!=detail::sha256(detail::schemaV12))
                        throw std::runtime_error("Schema migration checksum mismatch");
                }
                if(version>=13){
                    Statement q(db,"SELECT checksum FROM schema_migration WHERE version=13");
                    if(!q.row()||q.string(0)!=detail::sha256(detail::schemaV13))
                        throw std::runtime_error("Schema migration checksum mismatch");
                }
                if(version>=14){
                    Statement q(db,"SELECT checksum FROM schema_migration WHERE version=14");
                    if(!q.row()||q.string(0)!=detail::sha256(detail::schemaV14))
                        throw std::runtime_error("Schema migration checksum mismatch");
                }
                if(version>=15){
                    Statement q(db,"SELECT checksum FROM schema_migration WHERE version=15");
                    if(!q.row()||q.string(0)!=detail::sha256(detail::schemaV15))
                        throw std::runtime_error("Schema migration checksum mismatch");
                }
                if(version>=16){
                    Statement q(db,"SELECT checksum FROM schema_migration WHERE version=16");
                    if(!q.row()||q.string(0)!=detail::sha256(detail::schemaV16))
                        throw std::runtime_error("Schema migration checksum mismatch");
                }
                if(version>=17){
                    Statement q(db,"SELECT checksum FROM schema_migration WHERE version=17");
                    if(!q.row()||q.string(0)!=detail::sha256(detail::schemaV17))
                        throw std::runtime_error("Schema migration checksum mismatch");
                }
                if(version>=18){
                    Statement q(db,"SELECT checksum FROM schema_migration WHERE version=18");
                    if(!q.row()||q.string(0)!=detail::sha256(detail::schemaV18))
                        throw std::runtime_error("Schema migration checksum mismatch");
                }
                if(version>=19){
                    Statement q(db,"SELECT checksum FROM schema_migration WHERE version=19");
                    if(!q.row()||q.string(0)!=detail::sha256(detail::schemaV19))
                        throw std::runtime_error("Schema migration checksum mismatch");
                }
                if(version>=20){
                    Statement q(db,"SELECT checksum FROM schema_migration WHERE version=20");
                    if(!q.row()||q.string(0)!=detail::sha256(detail::schemaV20))
                        throw std::runtime_error("Schema migration checksum mismatch");
                }
                if(version>=21){
                    Statement q(db,"SELECT checksum FROM schema_migration WHERE version=21");
                    if(!q.row()||q.string(0)!=detail::sha256(detail::schemaV21))
                        throw std::runtime_error("Schema migration checksum mismatch");
                }
                if(version>=22){
                    Statement q(db,"SELECT checksum FROM schema_migration WHERE version=22");
                    if(!q.row()||q.string(0)!=detail::sha256(detail::schemaV22))
                        throw std::runtime_error("Schema migration checksum mismatch");
                }
                if(version>=23){
                    Statement q(db,"SELECT checksum FROM schema_migration WHERE version=23");
                    if(!q.row()||q.string(0)!=detail::sha256(detail::schemaV23))
                        throw std::runtime_error("Schema migration checksum mismatch");
                }
                if(version>=24){
                    Statement q(db,"SELECT checksum FROM schema_migration WHERE version=24");
                    if(!q.row()||q.string(0)!=detail::sha256(detail::schemaV24))
                        throw std::runtime_error("Schema migration checksum mismatch");
                }
                if(version>=25){
                    Statement q(db,"SELECT checksum FROM schema_migration WHERE version=25");
                    if(!q.row()||q.string(0)!=detail::sha256(detail::schemaV25))
                        throw std::runtime_error("Schema migration checksum mismatch");
                }
                if(version>=26){
                    Statement q(db,"SELECT checksum FROM schema_migration WHERE version=26");
                    if(!q.row()||q.string(0)!=detail::sha256(detail::schemaV26))
                        throw std::runtime_error("Schema migration checksum mismatch");
                }
                if(version>=27){
                    Statement q(db,"SELECT checksum FROM schema_migration WHERE version=27");
                    if(!q.row()||q.string(0)!=detail::sha256(detail::schemaV27))
                        throw std::runtime_error("Schema migration checksum mismatch");
                }
                if(version>=28){
                    Statement q(db,"SELECT checksum FROM schema_migration WHERE version=28");
                    if(!q.row()||q.string(0)!=detail::sha256(detail::schemaV28))
                        throw std::runtime_error("Schema migration checksum mismatch");
                }
                if(version>=29){
                    Statement q(db,"SELECT checksum FROM schema_migration WHERE version=29");
                    if(!q.row()||q.string(0)!=detail::sha256(detail::schemaV29))
                        throw std::runtime_error("Schema migration checksum mismatch");
                }
                if(version>=30){
                    Statement q(db,"SELECT checksum FROM schema_migration WHERE version=30");
                    if(!q.row()||q.string(0)!=detail::sha256(detail::schemaV30))
                        throw std::runtime_error("Schema migration checksum mismatch");
                }
                verifyDatabase(db);
            }
            {
                Statement q(db, "PRAGMA journal_mode=WAL");
                if (!q.row() || q.string(0) != "wal")
                    throw SqlError(SQLITE_ERROR, "WAL unavailable");
            }
            execute(db, "PRAGMA synchronous=FULL");
            if (version < detail::schemaVersion) {
                if (existed)
                    onlineBackup(path + ".pre-migration-" + (version == 0 ? "001-" : version == 1 ? "002-" :
                                                         version == 2 ? "003-" : version == 6 ? "007-" : version == 7 ? "008-" : version == 8 ? "009-" : version == 9 ? "010-" : version == 10 ? "011-" : version == 11 ? "012-" : version == 12 ? "013-" : version == 13 ? "014-" : version == 14 ? "015-" : version == 15 ? "016-" : version == 16 ? "017-" : version == 17 ? "018-" : version == 18 ? "019-" : version == 19 ? "020-" : version == 20 ? "021-" : version == 21 ? "022-" : version == 22 ? "023-" : version == 23 ? "024-" : version == 24 ? "025-" : version == 25 ? "026-" : version == 26 ? "027-" : version == 27 ? "028-" : version == 28 ? "029-" : version == 29 ? "030-" : "004-") +
                                 std::to_string(now()) + ".sqlite");
                // Rebuild CHECK constraints without cascading existing child rows.
                // This connection is not exposed before migration has finished.
                execute(db, "PRAGMA foreign_keys=OFF");
                Transaction tx(db);
                if (version == 0) {
                    execute(db, std::string(detail::schemaV1).c_str());
                    Statement meta(db, "INSERT INTO metadata(key,value) VALUES('ownerXuid',?)");
                    meta.text(1, owner);
                    meta.done();
                    Statement migration(
                        db,
                        "INSERT INTO schema_migration(version,checksum,appliedAt) VALUES(1,?,?)");
                    migration.text(1, detail::sha256(detail::schemaV1));
                    migration.number(2, now());
                    migration.done();
                }
                if (version < 2) {
                    execute(db, detail::schemaV2.data());
                    Statement migration(db, "INSERT INTO schema_migration VALUES(2,?,?)");
                    migration.text(1, detail::sha256(detail::schemaV2));
                    migration.number(2, now());
                    migration.done();
                }
                if (version < 3) {
                    execute(db, detail::schemaV3.data());
                    Statement migration(db, "INSERT INTO schema_migration VALUES(3,?,?)");
                    migration.text(1, detail::sha256(detail::schemaV3));
                    migration.number(2, now());
                    migration.done();
                }
                if (version < 4) {
                    execute(db, detail::schemaV4.data());
                    Statement migration(db, "INSERT INTO schema_migration VALUES(4,?,?)");
                    migration.text(1, detail::sha256(detail::schemaV4));
                    migration.number(2, now());
                    migration.done();
                }
                if (version < 5) {
                    execute(db, detail::schemaV5.data());
                    Statement migration(db, "INSERT INTO schema_migration VALUES(5,?,?)");
                    migration.text(1, detail::sha256(detail::schemaV5));
                    migration.number(2, now());
                    migration.done();
                }
                if (version < 6) {
                    execute(db, detail::schemaV6.data());
                    Statement migration(db, "INSERT INTO schema_migration VALUES(6,?,?)");
                    migration.text(1, detail::sha256(detail::schemaV6));
                    migration.number(2, now());
                    migration.done();
                }
                if(version<7){
                    execute(db,detail::schemaV7.data());
                    Statement migration(db,"INSERT INTO schema_migration VALUES(7,?,?)");
                    migration.text(1,detail::sha256(detail::schemaV7));
                    migration.number(2,now());
                    migration.done();
                }
                if(version<8){
                    execute(db,detail::schemaV8.data());
                    Statement rewardMigration(db,"INSERT INTO schema_migration VALUES(8,?,?)");
                    rewardMigration.text(1,detail::sha256(detail::schemaV8));
                    rewardMigration.number(2,now());
                    rewardMigration.done();
                }
                if(version<9){
                    execute(db,detail::schemaV9.data());
                    Statement xpMigration(db,"INSERT INTO schema_migration VALUES(9,?,?)");
                    xpMigration.text(1,detail::sha256(detail::schemaV9));
                    xpMigration.number(2,now());
                    xpMigration.done();
                }
                if(version<10){
                    execute(db,detail::schemaV10.data());
                    Statement ackMigration(db,"INSERT INTO schema_migration VALUES(10,?,?)");
                    ackMigration.text(1,detail::sha256(detail::schemaV10));
                    ackMigration.number(2,now());
                    ackMigration.done();
                }
                if(version<11){
                    execute(db,detail::schemaV11.data());
                    Statement holdMigration(db,"INSERT INTO schema_migration VALUES(11,?,?)");
                    holdMigration.text(1,detail::sha256(detail::schemaV11));
                    holdMigration.number(2,now());
                    holdMigration.done();
                }
                if(version<12){
                    execute(db,detail::schemaV12.data());
                    Statement worldHomeMigration(db,"INSERT INTO schema_migration VALUES(12,?,?)");
                    worldHomeMigration.text(1,detail::sha256(detail::schemaV12));
                    worldHomeMigration.number(2,now());
                    worldHomeMigration.done();
                }
                if(version<13){
                    execute(db,detail::schemaV13.data());
                    Statement acquisitionMigration(db,"INSERT INTO schema_migration VALUES(13,?,?)");
                    acquisitionMigration.text(1,detail::sha256(detail::schemaV13));
                    acquisitionMigration.number(2,now());
                    acquisitionMigration.done();
                }
                if(version<14){
                    execute(db,detail::schemaV14.data());
                    Statement makeupMigration(db,"INSERT INTO schema_migration VALUES(14,?,?)");
                    makeupMigration.text(1,detail::sha256(detail::schemaV14));
                    makeupMigration.number(2,now());
                    makeupMigration.done();
                }
                if(version<15){
                    execute(db,detail::schemaV15.data());
                    Statement giftScopeMigration(db,"INSERT INTO schema_migration VALUES(15,?,?)");
                    giftScopeMigration.text(1,detail::sha256(detail::schemaV15));
                    giftScopeMigration.number(2,now());
                    giftScopeMigration.done();
                }
                if(version<16){
                    execute(db,detail::schemaV16.data());
                    Statement deathFareMigration(db,"INSERT INTO schema_migration VALUES(16,?,?)");
                    deathFareMigration.text(1,detail::sha256(detail::schemaV16));
                    deathFareMigration.number(2,now());
                    deathFareMigration.done();
                }
                if(version<17){
                    execute(db,detail::schemaV17.data());
                    Statement paidTitleMigration(db,"INSERT INTO schema_migration VALUES(17,?,?)");
                    paidTitleMigration.text(1,detail::sha256(detail::schemaV17));
                    paidTitleMigration.number(2,now());
                    paidTitleMigration.done();
                }
                if(version<18){
                    execute(db,detail::schemaV18.data());
                    Statement makeupWalletMigration(db,"INSERT INTO schema_migration VALUES(18,?,?)");
                    makeupWalletMigration.text(1,detail::sha256(detail::schemaV18));
                    makeupWalletMigration.number(2,now());
                    makeupWalletMigration.done();
                }
                if(version<19){
                    execute(db,detail::schemaV19.data());
                    Statement makeupXpMigration(db,"INSERT INTO schema_migration VALUES(19,?,?)");
                    makeupXpMigration.text(1,detail::sha256(detail::schemaV19));
                    makeupXpMigration.number(2,now());
                    makeupXpMigration.done();
                }
                if(version<20){
                    execute(db,detail::schemaV20.data());
                    Statement roamFareMigration(db,"INSERT INTO schema_migration VALUES(20,?,?)");
                    roamFareMigration.text(1,detail::sha256(detail::schemaV20));
                    roamFareMigration.number(2,now());
                    roamFareMigration.done();
                }
                if(version<21){
                    execute(db,detail::schemaV21.data());
                    Statement fenghuaMigration(db,"INSERT INTO schema_migration VALUES(21,?,?)");
                    fenghuaMigration.text(1,detail::sha256(detail::schemaV21));
                    fenghuaMigration.number(2,now());
                    fenghuaMigration.done();
                }
                if(version<22){
                    execute(db,detail::schemaV22.data());
                    Statement pairFareMigration(db,"INSERT INTO schema_migration VALUES(22,?,?)");
                    pairFareMigration.text(1,detail::sha256(detail::schemaV22));
                    pairFareMigration.number(2,now());
                    pairFareMigration.done();
                }
                if(version<23){
                    execute(db,detail::schemaV23.data());
                    Statement streak15Migration(db,"INSERT INTO schema_migration VALUES(23,?,?)");
                    streak15Migration.text(1,detail::sha256(detail::schemaV23));
                    streak15Migration.number(2,now());
                    streak15Migration.done();
                }
                if(version<24){
                    execute(db,detail::schemaV24.data());
                    Statement gainMigration(db,"INSERT INTO schema_migration VALUES(24,?,?)");
                    gainMigration.text(1,detail::sha256(detail::schemaV24));
                    gainMigration.number(2,now());
                    gainMigration.done();
                }
                if(version<25){
                    execute(db,detail::schemaV25.data());
                    Statement expandableMigration(db,"INSERT INTO schema_migration VALUES(25,?,?)");
                    expandableMigration.text(1,detail::sha256(detail::schemaV25));
                    expandableMigration.number(2,now());
                    expandableMigration.done();
                }
                if(version<26){
                    execute(db,detail::schemaV26.data());
                    Statement streak15XpMigration(db,"INSERT INTO schema_migration VALUES(26,?,?)");
                    streak15XpMigration.text(1,detail::sha256(detail::schemaV26));
                    streak15XpMigration.number(2,now());
                    streak15XpMigration.done();
                }
                if(version<27){
                    execute(db,detail::schemaV27.data());
                    Statement auditMigration(db,"INSERT INTO schema_migration VALUES(27,?,?)");
                    auditMigration.text(1,detail::sha256(detail::schemaV27));
                    auditMigration.number(2,now());
                    auditMigration.done();
                }
                if(version<28){
                    execute(db,detail::schemaV28.data());
                    Statement remoteFareMigration(db,"INSERT INTO schema_migration VALUES(28,?,?)");
                    remoteFareMigration.text(1,detail::sha256(detail::schemaV28));
                    remoteFareMigration.number(2,now());remoteFareMigration.done();
                }
                if(version<29){
                    execute(db,detail::schemaV29.data());
                    Statement walletMigration(db,"INSERT INTO schema_migration VALUES(29,?,?)");
                    walletMigration.text(1,detail::sha256(detail::schemaV29));
                    walletMigration.number(2,now());walletMigration.done();
                }
                if(version<30){
                    execute(db,detail::schemaV30.data());
                    Statement xpMigration(db,"INSERT INTO schema_migration VALUES(30,?,?)");
                    xpMigration.text(1,detail::sha256(detail::schemaV30));
                    xpMigration.number(2,now());xpMigration.done();
                }
                verifyDatabase(db);
                inject(FaultPoint::DuringMigration);
                tx.commit();
                execute(db, "PRAGMA foreign_keys=ON");
            }
            {
                Statement q(db, "SELECT value FROM metadata WHERE key='ownerXuid'");
                if (!q.row() || q.string(0) != owner)
                    throw std::runtime_error(
                        "Persisted owner XUID mismatch; explicit owner migration required");
            }
            {
                Statement q(db, "SELECT checksum FROM schema_migration WHERE version=2");
                if (!q.row() || q.string(0) != detail::sha256(detail::schemaV2))
                    throw std::runtime_error("Schema migration checksum mismatch");
            }
            verifyDatabase(db);
            if(rapidGain){
                Transaction tx(db);
                {
                    Statement open(db,"INSERT INTO rapid_gain_epochs VALUES(lower(hex(randomblob(16))),?) RETURNING epoch");
                    open.number(1,now());
                    if(!open.row())throw SqlError(SQLITE_CORRUPT,"Missing rapid gain observation epoch");
                    rapidGainEpoch=open.string(0);
                    if(rapidGainEpoch.size()!=32||open.row())throw SqlError(SQLITE_CORRUPT,"Invalid rapid gain observation epoch");
                }
                tx.commit();
                rapidGainAnchor=std::chrono::steady_clock::now();
            }
        } catch (...) {
            sqlite3_close(db);
            db = nullptr;
            throw;
        }
    }
    ~Impl() {
        if (db)
            sqlite3_close(db);
    }
    void onlineBackup(const std::string &destination) const {
        if (!textValid(destination, 4096) || std::filesystem::exists(destination) ||
            std::filesystem::exists(destination + ".sha256"))
            throw std::invalid_argument("Backup destination must be new");
        sqlite3 *target{};
        int rc = sqlite3_open_v2(destination.c_str(), &target,
                                 SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, nullptr);
        if (rc != SQLITE_OK) {
            const auto message =
                target ? std::string(sqlite3_errmsg(target)) : std::string("Backup open failed");
            if (target)
                sqlite3_close(target);
            throw SqlError(rc, message);
        }
        sqlite3_backup *backup = sqlite3_backup_init(target, "main", db, "main");
        if (!backup) {
            rc = sqlite3_errcode(target);
            const std::string message = sqlite3_errmsg(target);
            sqlite3_close(target);
            throw SqlError(rc, message);
        }
        int retries = 0;
        do {
            rc = sqlite3_backup_step(backup, 128);
            if (rc == SQLITE_BUSY || rc == SQLITE_LOCKED) {
                if (++retries > 100)
                    break;
                sqlite3_sleep(10);
            }
        } while (rc == SQLITE_OK || rc == SQLITE_BUSY || rc == SQLITE_LOCKED);
        int finish = sqlite3_backup_finish(backup);
        const std::string message = sqlite3_errmsg(target);
        if (rc != SQLITE_DONE || finish != SQLITE_OK) {
            sqlite3_close(target);
            throw SqlError(rc != SQLITE_DONE ? rc : finish, message);
        }
        try {
            verifyDatabase(target);
        } catch (...) {
            sqlite3_close(target);
            throw;
        }
        sqlite3_close(target);
        std::ifstream data(destination, std::ios::binary);
        if (!data)
            throw std::runtime_error("Cannot read backup checksum input");
        const std::string bytes((std::istreambuf_iterator<char>(data)),
                                std::istreambuf_iterator<char>());
        std::ofstream checksum(destination + ".sha256", std::ios::binary);
        if (!checksum)
            throw std::runtime_error("Cannot record backup checksum");
        checksum << detail::sha256(bytes) << "  "
                 << std::filesystem::path(destination).filename().string() << '\n';
        checksum.close();
        if (!checksum)
            throw std::runtime_error("Backup checksum write failed");
    }
    void removeActiveTransferHold(std::int64_t incident) {
        Statement remove(db,"DELETE FROM transfer_frequency_active_holds WHERE incidentId=?");
        remove.number(1,incident);remove.done();
        if(sqlite3_changes(db)!=1)throw SqlError(SQLITE_CORRUPT,"Transfer hold projection missing");
    }

    void expireActiveTransferHold(std::int64_t incident,std::int64_t expires,std::int64_t at) {
        Statement add(db,"INSERT INTO transfer_frequency_hold_ends(incidentId,action,effectiveAt,recordedAt)"
                         " VALUES(?,'expired',?,?)");
        add.number(1,incident);add.number(2,expires);add.number(3,at);add.done();
        removeActiveTransferHold(incident);
    }

    enum class TransferHoldLeg { Outbound, GiftFunding };
    bool transferIncidentHeld(std::string_view sender,std::int64_t at,TransferHoldLeg leg) {
        if(!isolatedTransferHoldMs||(leg==TransferHoldLeg::GiftFunding&&!isolatedGiftFundingHold))return false;
        std::int64_t incident{},expires{};
        {
            Statement lease(db,R"SQL(
SELECT a.incidentId,a.expiresAt,h.senderUuid,h.expiresAt,
       EXISTS(SELECT 1 FROM transfer_frequency_hold_ends e WHERE e.incidentId=a.incidentId),
       EXISTS(SELECT 1 FROM transfer_frequency_gift_funding_scope g WHERE g.incidentId=a.incidentId)
 FROM transfer_frequency_active_holds a
 LEFT JOIN transfer_frequency_holds h ON h.incidentId=a.incidentId
 WHERE a.senderUuid=?
)SQL");
            lease.text(1,sender);
            if(!lease.row())return false;
            incident=lease.integer(0);expires=lease.integer(1);
            if(incident<=0||expires<=0||lease.string(2)!=sender||lease.integer(3)!=expires||lease.integer(4))
                throw SqlError(SQLITE_CORRUPT,"Invalid transfer hold projection");
            if(leg==TransferHoldLeg::GiftFunding&&!lease.integer(5))return false;
        }
        if(at<expires)return true; // Includes an untrustworthy backward clock while this hold is active.
        expireActiveTransferHold(incident,expires,at);
        return false;
    }

    void recordTransferCrossing(std::string_view txId, std::string_view sender, std::int64_t at) {
        if (!isolatedTransferIncidents || at<transferAlertWindowMs) return;
        static_assert(transferAlertWindowMs==300000 && transferAlertThreshold+1==11);
        const auto from=at-transferAlertWindowMs;
        // Call only on the new transfer path after both postings. The source
        // row and incident commit together; replay/refusal paths never reach here.
        Statement window(db,R"SQL(
SELECT createdAt FROM transactions INDEXED BY transfer_incident_sender_time
WHERE actorUuid=? AND operation='transfer' AND status='committed' AND resultCode=0 AND createdAt>?
ORDER BY createdAt DESC LIMIT ?
)SQL");
        window.text(1,sender);
        window.number(2,from);
        window.number(3,transferAlertThreshold+2);
        std::int64_t count=0;
        while (window.row()) {
            // No clock math across a backward wall jump for this sender.
            if (window.integer(0)>at) return;
            ++count;
        }
        if (count!=transferAlertThreshold+1) return;
        Statement incident(db,"INSERT INTO transfer_frequency_incidents(transactionId,fromExclusive,"
                              "crossedAt,committedCount) VALUES(?,?,?,?)");
        incident.text(1,txId);
        incident.number(2,from);
        incident.number(3,at);
        incident.number(4,count);
        incident.done();
        if(isolatedTransferHoldMs){
            const auto id=sqlite3_last_insert_rowid(db);
            if(at>INT64_MAX-isolatedTransferHoldMs)
                throw SqlError(SQLITE_TOOBIG,"Transfer hold expiry overflow");
            const auto expires=at+isolatedTransferHoldMs;
            Statement hold(db,"INSERT INTO transfer_frequency_holds VALUES(?,?,?,?)");
            hold.number(1,id);hold.text(2,sender);hold.number(3,at);hold.number(4,expires);hold.done();
            Statement active(db,"INSERT INTO transfer_frequency_active_holds VALUES(?,?,?)");
            active.text(1,sender);active.number(2,id);active.number(3,expires);active.done();
            if(isolatedGiftFundingHold){
                Statement giftScope(db,"INSERT INTO transfer_frequency_gift_funding_scope(incidentId) VALUES(?)");
                giftScope.number(1,id);giftScope.done();
            }
        }
    }
    enum class RapidSource { Transfer, PeerGift };
    struct RapidPosting { RapidSource source; std::int64_t entryId; };
    struct RapidPrefix { std::uint64_t high{},low{}; };
    static constexpr std::uint64_t rapidLimb=UINT64_C(1)<<63;
    std::int64_t rapidElapsed() const noexcept {
        return std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now()-rapidGainAnchor).count();
    }
    void recordRapidGain(std::string_view txId,RapidPosting posting) {
        if(rapidGainEpoch.empty())return;
        std::string recipient;
        std::int64_t delta{};
        const auto transfer=posting.source==RapidSource::Transfer;
        {
            // Only the explicit new posting call sites below can feed this
            // detector. Reconfirm actual positive ledger entry and receipt;
            // gift escrow funding must be another authenticated player's.
            Statement source(db,R"SQL(
 SELECT e.uuid,e.delta,t.actorUuid,t.moduleId,t.operation,
       EXISTS(SELECT 1 FROM coin_gift_claims c JOIN coin_gift_escrow g ON g.giftId=c.giftId
              WHERE c.transactionId=t.transactionId AND c.recipient=e.uuid AND g.sender<>e.uuid)
 FROM entries e JOIN transactions t ON t.transactionId=e.transactionId
 JOIN receipts r ON r.transactionId=t.transactionId AND r.requestHash=t.requestHash
 WHERE e.id=? AND t.transactionId=? AND e.asset='coin' AND e.delta>0
   AND t.status='committed' AND t.resultCode=0
)SQL");
            source.number(1,posting.entryId);source.text(2,txId);
            if(!source.row())throw SqlError(SQLITE_CORRUPT,"Missing rapid gain ledger source");
            recipient=source.string(0);delta=source.integer(1);
            if(transfer&&(source.string(4)!="transfer"||source.string(2)==recipient))
                throw SqlError(SQLITE_CORRUPT,"Invalid peer transfer gain source");
            if(!transfer&&(source.string(4)!="gift_claim"||source.string(3)!="commerce"||
                          source.string(2)!=recipient||source.integer(5)!=1))
                throw SqlError(SQLITE_CORRUPT,"Invalid peer gift gain source");
            if(transfer&&source.string(3)!="core"&&source.string(3)!="commerce")return;
        }
        const auto at=rapidElapsed();
        if(at<0)throw SqlError(SQLITE_CORRUPT,"Invalid rapid gain monotonic time");
        RapidPrefix tip,base;
        {
            Statement last(db,"SELECT prefixHigh,prefixLow,observedMs FROM rapid_gain_postings "
                              "WHERE epoch=? AND recipient=? ORDER BY observedMs DESC,entryId DESC LIMIT 1");
            last.text(1,rapidGainEpoch);last.text(2,recipient);
            if(last.row()){
                if(last.integer(2)>at)throw SqlError(SQLITE_CORRUPT,"Rapid gain observation clock regressed");
                tip={static_cast<std::uint64_t>(last.integer(0)),static_cast<std::uint64_t>(last.integer(1))};
            }
        }
        const auto warmed=at>=transferAlertWindowMs;
        const auto from=warmed?at-transferAlertWindowMs:0;
        if(warmed){
            Statement boundary(db,"SELECT prefixHigh,prefixLow FROM rapid_gain_postings "
                                  "WHERE epoch=? AND recipient=? AND observedMs<=? "
                                  "ORDER BY observedMs DESC,entryId DESC LIMIT 1");
            boundary.text(1,rapidGainEpoch);boundary.text(2,recipient);boundary.number(3,from);
            if(boundary.row())base={static_cast<std::uint64_t>(boundary.integer(0)),
                                    static_cast<std::uint64_t>(boundary.integer(1))};
        }
        const auto borrow=tip.low<base.low?1u:0u;
        if(tip.high<base.high+borrow)throw SqlError(SQLITE_CORRUPT,"Invalid rapid gain cumulative evidence");
        const auto priorHigh=tip.high-base.high-borrow;
        const auto priorLow=(tip.low+borrow*rapidLimb)-base.low;
        const auto summed=tip.low+static_cast<std::uint64_t>(delta);
        const auto high=tip.high+(summed>=rapidLimb?1u:0u);
        if(high>=rapidLimb)throw SqlError(SQLITE_TOOBIG,"Rapid gain cumulative evidence overflow");
        Statement log(db,"INSERT INTO rapid_gain_postings VALUES(?,?,?,?,?,?,?,?,?)");
        log.number(1,posting.entryId);log.text(2,txId);log.text(3,rapidGainEpoch);log.text(4,recipient);
        log.text(5,transfer?"peer_transfer":"peer_gift");log.number(6,at);log.number(7,delta);
        log.number(8,static_cast<std::int64_t>(high));log.number(9,static_cast<std::int64_t>(summed%rapidLimb));
        log.done();
        if(!warmed||priorHigh||priorLow>static_cast<std::uint64_t>(rapidGainThresholdMinor)||
           delta<=rapidGainThresholdMinor-static_cast<std::int64_t>(priorLow))return;
        Statement add(db,"INSERT INTO rapid_gain_incidents(postingId,fromExclusiveMs,throughInclusiveMs,"
                         "priorMinor,triggerMinor) VALUES(?,?,?,?,?)");
        add.number(1,posting.entryId);add.number(2,from);add.number(3,at);
        add.number(4,static_cast<std::int64_t>(priorLow));add.number(5,delta);add.done();
    }
    bool owns(const Actor &actor) const {
        return actor.xuid() == owner && authenticated(db, actor);
    }
    bool role(const Actor &actor, Role value) const {
        if (!roleValid(value) || !authenticated(db, actor))
            return false;
        if (value == Role::Player)
            return true;
        if (actor.xuid() == owner)
            return true;
        if (value == Role::Owner)
            return false;
        Statement q(db, "SELECT 1 FROM roles WHERE uuid=? AND role=?");
        q.text(1, actor.uuid());
        q.text(2, name(value));
        return q.row();
    }
    bool permits(const Actor &actor, Permission permission) const {
        if (permission < Permission::IdentityRead || permission > Permission::ResourcesManage ||
            !authenticated(db, actor))
            return false;
        if (owns(actor))
            return true;
        if (permission == Permission::RoleManage)
            return false;
        if (role(actor, Role::Admin))
            return true;
        switch (permission) {
        case Permission::IdentityRead:
        case Permission::PermissionRead:
        case Permission::MoneyRead:
        case Permission::MoneyTransfer:
        case Permission::ReputationRead:
            return true;
        case Permission::MoneyAdjust:
            return role(actor, Role::EconomyManager) || role(actor, Role::Economy);
        case Permission::ReputationAdjust:
            return false;
        case Permission::ContentManage:
            return role(actor, Role::ContentManager) || role(actor, Role::Content);
        case Permission::WorldBuild:
            return role(actor, Role::Builder) || role(actor, Role::Build);
        case Permission::Moderation:
            return role(actor, Role::Moderator) || role(actor, Role::Law);
        case Permission::OperationsManage:
            return role(actor, Role::Operations);
        case Permission::ResourcesManage:
            return role(actor, Role::Resources);
        case Permission::AuditRead:
            return role(actor, Role::Moderator) || role(actor, Role::Law) ||
                   role(actor, Role::EconomyManager) || role(actor, Role::Economy);
        default:
            return false;
        }
    }
    void inject(FaultPoint point) {
        if (fault)
            fault(point);
    }
    std::optional<Result> replay(const Actor &actor, std::string_view key, std::string_view hash,
                                 std::string_view scope = executorScope) {
        Statement q(
            db,
            "SELECT t.transactionId,t.requestHash,r.payload,t.resultCode FROM transactions AS t "
            "JOIN receipts AS r ON r.transactionId=t.transactionId "
            "WHERE t.executorScope=? AND t.actorUuid=? AND t.idempotencyKey=?");
        q.text(1, scope);
        q.text(2, actor.uuid());
        q.text(3, key);
        if (!q.row())
            return {};
        if (q.string(1) != hash)
            return Result{Status::Conflict,
                          {},
                          false,
                          "Idempotency key belongs to a different canonical request"};
        const auto id = q.string(0), receipt = q.string(2);
        const auto result = static_cast<Status>(q.integer(3));
        const auto time = now();
        Statement retry(
            db,
            "UPDATE transactions SET retryCount=retryCount+1,updatedAt=? WHERE transactionId=?");
        retry.number(1, time);
        retry.text(2, id);
        retry.done();
        Statement pending(
            db,
            "UPDATE pending_receipt SET retryCount=retryCount+1,updatedAt=? WHERE transactionId=?");
        pending.number(1, time);
        pending.text(2, id);
        pending.done();
        return Result{result, receipt, true, result == Status::Ok ? std::string{} : name(result)};
    }
    void audit(std::string_view id, const std::optional<std::string> &actor,
               std::string_view target, std::string_view op, std::string_view reason,
               std::string_view hash, Status result, const DomainRequestMetadata &metadata,
               std::int64_t time) {
        if (result != Status::Ok) {
            const auto actorKey = actor.value_or("");
            Statement budget(
                db, "INSERT INTO "
                    "denial_audit_budget(actorKey,moduleId,operation,day,totalCount,detailedCount) "
                    "VALUES(?,?,?,?,1,0) ON CONFLICT(actorKey,moduleId,operation,day) DO UPDATE "
                    "SET totalCount=totalCount+1");
            budget.text(1, actorKey);
            budget.text(2, metadata.moduleId);
            budget.text(3, op);
            budget.number(4, time / 86400000);
            budget.done();
            Statement detailed(
                db, "UPDATE denial_audit_budget SET detailedCount=detailedCount+1 WHERE actorKey=? "
                    "AND moduleId=? AND operation=? AND day=? AND detailedCount<64");
            detailed.text(1, actorKey);
            detailed.text(2, metadata.moduleId);
            detailed.text(3, op);
            detailed.number(4, time / 86400000);
            detailed.done();
            if (sqlite3_changes(db) == 0)
                return;
        }
        Statement q(
            db,
            "INSERT INTO "
            "audit(transactionId,actorUuid,operation,reason,requestHash,createdAt,moduleId,"
            "targetUuid,resultCode,requestId,permissionRevision) VALUES(?,?,?,?,?,?,?,?,?,?,?)");
        if (id.empty())
            q.null(1);
        else
            q.text(1, id);
        if (actor)
            q.text(2, *actor);
        else
            q.null(2);
        q.text(3, op);
        q.text(4, reason);
        q.text(5, hash);
        q.number(6, time);
        q.text(7, metadata.moduleId);
        q.text(8, target);
        q.number(9, static_cast<std::int64_t>(result));
        q.text(10, metadata.requestId);
        q.number(11, static_cast<std::int64_t>(metadata.permissionRevision));
        q.done();
    }
    void record(std::string_view id, std::string_view key, std::string_view hash,
                std::string_view payload, std::string_view op, const Actor &actor,
                std::string_view reason, std::int64_t time, const DomainRequestMetadata &metadata,
                std::string_view target, Status result = Status::Ok) {
        Statement q(db, "INSERT INTO "
                        "transactions(transactionId,executorScope,idempotencyKey,status,createdAt,"
                        "updatedAt,payload,requestHash,operation,actorUuid,resultCode,moduleId,"
                        "requestId,permissionRevision,retryCount) "
                        "VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?,?)");
        q.text(1, id);
        q.text(2, requestScope(metadata));
        q.text(3, key);
        q.text(4, result == Status::Ok ? "committed" : "rejected");
        q.number(5, time);
        q.number(6, time);
        q.text(7, payload);
        q.text(8, hash);
        q.text(9, op);
        q.text(10, actor.uuid());
        q.number(11, static_cast<std::int64_t>(result));
        q.text(12, metadata.moduleId);
        q.text(13, metadata.requestId);
        q.number(14, static_cast<std::int64_t>(metadata.permissionRevision));
        // Fifteen columns include the legacy retryCount, initialized explicitly.
        q.number(15, 0);
        q.done();
        audit(id, actor.uuid(), target, attributionAction(metadata, op), reason, hash, result,
              metadata, time);
    }
    std::int64_t entry(std::string_view id, std::string_view target, Asset asset, std::int64_t delta,
               std::int64_t after, std::int64_t time) {
        Statement q(
            db,
            "INSERT INTO entries(transactionId,uuid,asset,delta,balanceAfter) VALUES(?,?,?,?,?)");
        q.text(1, id);
        q.text(2, target);
        q.text(3, name(asset));
        q.number(4, delta);
        q.number(5, after);
        q.done();
        const auto entryId=sqlite3_last_insert_rowid(db);
        event(id, target, "balance_changed",
              "{\"asset\":" + quote(name(asset)) + ",\"balance\":" + std::to_string(after) + "}",
              time);
        return entryId;
    }
    void event(std::string_view id, std::string_view target, std::string_view type,
               std::string_view payload, std::int64_t time) {
        Statement q(db, "INSERT INTO outbox(transactionId,targetUuid,eventType,payload,createdAt) "
                        "VALUES(?,?,?,?,?)");
        q.text(1, id);
        q.text(2, target);
        q.text(3, type);
        q.text(4, payload);
        q.number(5, time);
        q.done();
        const auto eventId = sqlite3_last_insert_rowid(db);
        Statement deliveries(db, "INSERT INTO outbox_delivery(consumerId,eventId) SELECT "
                                 "consumerId,? FROM outbox_consumers");
        deliveries.number(1, eventId);
        deliveries.done();
    }
    Result complete(Transaction &tx, std::string_view id, std::string_view hash,
                    std::string receipt, std::int64_t time, Status result = Status::Ok,
                    const DomainRequestMetadata &metadata = {},std::optional<RapidPosting> rapidPosting = {},
                    bool projectBalance=true) {
        if (metadata.moduleId != "core" || !metadata.requestId.empty()) {
            receipt.pop_back();
            receipt += ",\"moduleId\":" + quote(metadata.moduleId) +
                       ",\"requestId\":" + quote(metadata.requestId) + "}";
        }
        if (!metadata.canonicalRequestPayload.empty()) {
            Statement identities(db, "SELECT actorUuid,coalesce(json_extract(?,'$.targetUuid'),'') "
                                     "FROM transactions WHERE transactionId=?");
            identities.text(1, receipt);
            identities.text(2, id);
            identities.row();
            const auto actor = identities.string(0), target = identities.string(1);
            std::string accounts = "[", players = "[";
            Statement balances(db, "SELECT uuid,asset,balance,revision FROM accounts WHERE "
                                   "uuid IN (?,?) ORDER BY uuid,asset");
            balances.text(1, actor);
            balances.text(2, target);
            while (balances.row()) {
                if (accounts.size() > 1)
                    accounts += ',';
                accounts += "{\"uuid\":" + quote(balances.string(0)) +
                            ",\"asset\":" + quote(balances.string(1)) +
                            ",\"balance\":" + std::to_string(balances.integer(2)) +
                            ",\"revision\":" + std::to_string(balances.integer(3)) + "}";
            }
            Statement roles(db, "SELECT uuid,permissionRevision FROM players WHERE uuid IN (?,?) "
                                "ORDER BY uuid");
            roles.text(1, actor);
            roles.text(2, target);
            while (roles.row()) {
                if (players.size() > 1)
                    players += ',';
                players += "{\"uuid\":" + quote(roles.string(0)) +
                           ",\"permissionRevision\":" + std::to_string(roles.integer(1)) + "}";
            }
            Statement revisions(db, "SELECT coalesce((SELECT max(id) FROM entries),0),"
                                    "coalesce((SELECT max(id) FROM audit),0)");
            revisions.row();
            receipt.pop_back();
            receipt += ",\"request\":" + metadata.canonicalRequestPayload +
                       ",\"createdAt\":" + std::to_string(time) +
                       ",\"completedAt\":" + std::to_string(now()) +
                       ",\"ledgerRevision\":" + std::to_string(revisions.integer(0)) +
                       ",\"auditRevision\":" + std::to_string(revisions.integer(1)) +
                       ",\"accounts\":" + accounts + "],\"players\":" + players + "]}";
        }
        Statement q(db, "INSERT INTO receipts(transactionId,requestHash,payload) VALUES(?,?,?)");
        q.text(1, id);
        q.text(2, hash);
        q.text(3, receipt);
        q.done();
        if(result==Status::Ok&&rapidPosting)recordRapidGain(id,*rapidPosting);
        if (result == Status::Ok&&projectBalance) {
            Statement pending(
                db, "INSERT INTO pending_receipt(transactionId,status,payload,createdAt,updatedAt) "
                    "VALUES(?,'pending_projection',?,?,?)");
            pending.text(1, id);
            pending.text(2, receipt);
            pending.number(3, time);
            pending.number(4, time);
            pending.done();
        }
        inject(FaultPoint::BeforeCommit);
        tx.commit();
        inject(FaultPoint::AfterCommit);
        return {result, std::move(receipt), false,
                result == Status::Ok ? std::string{} : name(result)};
    }
    Result reject(Transaction &tx, const Actor &actor, std::string_view target, std::string_view op,
                  std::string_view key, std::string_view payload, std::string_view hash,
                  std::string_view reason, Status status, const DomainRequestMetadata &metadata) {
        const auto id = randomId(db);
        const auto time = now();
        record(id, key, hash, payload, op, actor, reason, time, metadata, target, status);
        return complete(tx, id, hash,
                        "{\"transactionId\":" + quote(id) + ",\"idempotencyKey\":" + quote(key) +
                            ",\"requestHash\":" + quote(hash) + ",\"operation\":" + quote(op) +
                            ",\"status\":\"rejected\",\"result\":" + quote(name(status)) +
                            ",\"targetUuid\":" + quote(target) + "}",
                        time, status, metadata);
    }
    void recordNativeAssetAudit(const Actor& actor,std::string_view target,Asset asset,std::int64_t before,
            std::int64_t delta,std::int64_t after,std::string_view reason,const DomainRequestMetadata& meta,
            std::string_view id,std::string_view hash,std::int64_t auditId,std::int64_t entryId,
            std::int64_t at,NativeAssetAuditOrigin origin) {
        const auto diagnostic=origin==NativeAssetAuditOrigin::ConfirmedDiagnostic;
        const auto action=delta>0?"asset.add":"asset.deduct";
        // This branch can describe an authorized existing operation, never
        // authorize the operation itself. Its source is private to Core.
        if((origin!=NativeAssetAuditOrigin::ManualCommand&&!diagnostic)||meta.moduleId!="core"||
           meta.action!=action||meta.requestId.size()!=32||
           meta.requestId.find_first_not_of("0123456789abcdef")!=meta.requestId.npos||
           meta.requestId.find_first_not_of('0')==meta.requestId.npos||!meta.permissionRevision||
           meta.canonicalRequestPayload.empty()||reason.size()>256||auditId<=0||entryId<=0||
           (diagnostic&&(actor.uuid()!=target||asset!=Asset::Coin||delta!=100)))
            throw SqlError(SQLITE_CORRUPT,"Invalid native asset authorization evidence");
        const auto roleName=owns(actor)?"owner":role(actor,Role::Admin)?"admin":
            asset==Asset::Coin&&role(actor,Role::EconomyManager)?"economy_manager":
            asset==Asset::Coin&&role(actor,Role::Economy)?"economy":nullptr;
        if(!roleName)throw SqlError(SQLITE_CORRUPT,"Missing original native asset role");
        Statement add(db,R"SQL(
 INSERT INTO native_asset_admin_audit(transactionId,entryId,originalAuditId,source,actorUuid,actorPlayerId,
     targetUuid,targetPlayerId,authorizingRole,identityRevision,permissionRevision,action,asset,beforeMinor,
     deltaMinor,afterMinor,reason,reasonSha256,requestId,originalKey,requestHash,committedAt)
 SELECT t.transactionId,e.id,a.id,?,p.uuid,p.playerId,q.uuid,q.playerId,?,p.identityVersion,
        p.permissionRevision,a.operation,e.asset,?,e.delta,e.balanceAfter,a.reason,?,t.requestId,t.idempotencyKey,t.requestHash,t.createdAt
 FROM transactions t JOIN entries e ON e.transactionId=t.transactionId AND e.id=?
 JOIN audit a ON a.transactionId=t.transactionId AND a.id=?
 JOIN players p ON p.uuid=t.actorUuid JOIN players q ON q.uuid=e.uuid
 WHERE t.transactionId=? AND t.operation='adjust_asset' AND t.status='committed' AND t.resultCode=0
   AND t.moduleId='core' AND t.executorScope='core.domain.v1' AND t.requestId=? AND t.requestHash=?
   AND t.createdAt=? AND t.permissionRevision=? AND p.identityVersion=? AND p.permissionRevision=t.permissionRevision
   AND p.uuid=? AND p.playerId=? AND q.uuid=? AND e.asset=? AND e.delta=? AND e.balanceAfter=?
   AND a.actorUuid=p.uuid AND a.targetUuid=q.uuid AND a.reason=? AND a.operation=? AND a.resultCode=0
   AND a.createdAt=t.createdAt AND a.moduleId=t.moduleId AND a.requestId=t.requestId
   AND a.requestHash=t.requestHash AND a.permissionRevision=t.permissionRevision
)SQL");
        add.text(1,diagnostic?"native_confirmed_diagnostic":"native_asset");add.text(2,roleName);
        add.number(3,before);add.text(4,detail::sha256(reason));add.number(5,entryId);add.number(6,auditId);
        add.text(7,id);add.text(8,meta.requestId);add.text(9,hash);add.number(10,at);
        add.number(11,static_cast<std::int64_t>(meta.permissionRevision));
        add.number(12,static_cast<std::int64_t>(actor.identityVersion()));
        add.text(13,actor.uuid());add.text(14,actor.playerId());add.text(15,target);add.text(16,name(asset));
        add.number(17,delta);add.number(18,after);add.text(19,reason);add.text(20,action);add.done();
        if(sqlite3_changes(db)!=1)throw SqlError(SQLITE_CORRUPT,"Native asset audit does not match its original");
    }

    enum class AssetAuthority { OwnerGrant, Operator, ConfirmedSelfPurchase };
    Result changeAsset(const Actor &actor, std::string_view targetValue, Asset asset,
                       std::int64_t delta, std::string_view reason, std::string_view key,
                       const DomainRequestMetadata &metadata, AssetAuthority authority,
                       NativeAssetAuditOrigin auditOrigin=NativeAssetAuditOrigin::None) {
        const auto target = uuid(targetValue);
        const bool ownerOnly = authority == AssetAuthority::OwnerGrant,
                   market = authority == AssetAuthority::ConfirmedSelfPurchase;
        const std::string op = ownerOnly ? "grant" : market ? "market_debit" : "adjust_asset";
        if (!target || !assetValid(asset) || delta == 0 || (ownerOnly && delta < 0) ||
            (market && (*target != actor.uuid() || asset != Asset::Coin || delta >= 0 ||
                        delta < -1000000 || metadata.moduleId != "commerce" ||
                        metadata.action != "market.debit" || metadata.requestId.empty() ||
                        metadata.canonicalRequestPayload.empty())) ||
            !reasonValid(reason) || !textValid(key, 160) || !metadataValid(metadata))
            return {Status::Invalid, {}, false, "Invalid asset request"};
        const auto payload =
            requestPayload(fields({op, executorScope, actor.uuid(), actor.xuid(), *target,
                                   name(asset), std::to_string(delta), reason}),
                           metadata);
        const auto hash = detail::sha256(payload);
        std::lock_guard lock(mutex);
        try {
            Transaction tx(db);
            if (!authenticated(db, actor))
                return {Status::PermissionDenied,
                        {},
                        false,
                        "Caller is not registered in this database"};
            if(metadata.moduleId=="commerce"&&op=="adjust_asset"&&asset==Asset::Coin&&delta>0&&
               key.size()==32&&key.starts_with("45574143" "51563101")) {
                Statement closed(db,"SELECT 1 FROM isolated_acquisition_earnings WHERE legacyKey=?");
                closed.text(1,key);
                if(closed.row())return {Status::Conflict,{},false,"Original acquisition uses isolated earning"};
            }
            if (auto old = replay(actor, key, hash, requestScope(metadata))) {
                if (old->replayed)
                    tx.commit();
                return *old;
            }
            const auto deny = [&](Status status) {
                return reject(tx, actor, *target, op, key, payload, hash, reason, status, metadata);
            };
            const bool allowed =
                ownerOnly ? owns(actor) : market ? permits(actor, Permission::MoneyTransfer)
                          : permits(actor, asset == Asset::Coin ? Permission::MoneyAdjust
                                                                : Permission::ReputationAdjust);
            if (!allowed)
                return deny(Status::PermissionDenied);
            if (!playerExists(db, *target))
                return deny(Status::NotFound);
            const auto before = amount(db, *target, asset);
            if (accountRevision(db, *target, asset) == std::numeric_limits<std::int64_t>::max())
                return deny(Status::Overflow);
            if (delta > 0 && delta > std::numeric_limits<std::int64_t>::max() - before)
                return deny(Status::Overflow);
            if (delta < 0 && delta < -before)
                return deny(Status::InsufficientFunds);
            const auto after = before + delta, time = now();
            const auto id = randomId(db);
            record(id, key, hash, payload, op, actor, reason, time, metadata, *target);
            // In the successful record path, the last inserted row is the
            // just-written original audit row. The scoped append verifies it.
            const auto originalAudit=sqlite3_last_insert_rowid(db);
            writeBalance(db, *target, asset, after);
            const auto originalEntry=entry(id, *target, asset, delta, after, time);
            if(auditOrigin!=NativeAssetAuditOrigin::None)
                recordNativeAssetAudit(actor,*target,asset,before,delta,after,reason,metadata,id,hash,
                                       originalAudit,originalEntry,time,auditOrigin);
            inject(FaultPoint::AfterDebit);
            return complete(
                tx, id, hash,
                "{\"transactionId\":" + quote(id) + ",\"idempotencyKey\":" + quote(key) +
                    ",\"requestHash\":" + quote(hash) + ",\"operation\":" + quote(op) +
                    ",\"status\":\"committed\",\"targetUuid\":" + quote(*target) +
                    ",\"asset\":" + quote(name(asset)) + ",\"amount\":" + std::to_string(delta) +
                    ",\"balance\":" + std::to_string(after) + "}",
                time, Status::Ok, metadata);
        } catch (const SqlError &e) {
            return {sqlStatus(e), {}, false, e.what()};
        }
    }
};

Core::Core(std::string p, std::string o, FaultHook f,bool isolatedTransferIncidents,std::uint32_t holdMs,
           bool giftFundingHold,bool rapidGain)
    : impl_(std::make_unique<Impl>(std::move(p), std::move(o), std::move(f),isolatedTransferIncidents,
                                    holdMs,giftFundingHold,rapidGain)) {}
Core::~Core() = default;
IdentityResult Core::ensurePlayer(const VerifiedIdentity &identity) {
    const auto id = uuid(identity.uuid);
    if (!id || !validXuid(identity.xuid) ||
        (!identity.displayName.empty() && !textValid(identity.displayName, 128)))
        return {Status::Invalid, {}, false, "Invalid verified UUID/XUID"};
    std::lock_guard lock(impl_->mutex);
    try {
        Transaction tx(impl_->db);
        Statement q(
            impl_->db,
            "SELECT uuid,xuid,playerId,identityVersion FROM players WHERE uuid=? OR xuid=?");
        q.text(1, *id);
        q.text(2, identity.xuid);
        if (q.row()) {
            if (q.string(0) != *id || q.string(1) != identity.xuid)
                return {Status::Conflict,
                        {},
                        false,
                        "UUID/XUID is already bound to a different identity"};
            const auto playerId = q.string(2);
            const auto version = static_cast<std::uint64_t>(q.integer(3));
            Statement seen(impl_->db,
                           "UPDATE players SET displayName=CASE WHEN ?='' THEN displayName ELSE ? "
                           "END,lastSeen=max(lastSeen,?) WHERE uuid=?");
            seen.text(1, identity.displayName);
            seen.text(2, identity.displayName);
            seen.number(3, now());
            seen.text(4, *id);
            seen.done();
            tx.commit();
            return {Status::Ok, Actor(*id, identity.xuid, playerId, version), false, {}};
        }
        auto playerId = "player_" + *id;
        playerId.erase(std::remove(playerId.begin(), playerId.end(), '-'), playerId.end());
        Statement create(impl_->db,
                         "INSERT INTO players(uuid,xuid,playerId,displayName,firstSeen,lastSeen) "
                         "VALUES(?,?,?,?,?,?)");
        create.text(1, *id);
        create.text(2, identity.xuid);
        create.text(3, playerId);
        create.text(4, identity.displayName);
        const auto time = now();
        create.number(5, time);
        create.number(6, time);
        create.done();
        Statement accounts(
            impl_->db,
            "INSERT INTO accounts(uuid,asset,balance) VALUES(?,'coin',0),(?,'reputation',0)");
        accounts.text(1, *id);
        accounts.text(2, *id);
        accounts.done();
        Statement onboarding(impl_->db,"INSERT INTO life_first_join_origin(playerUuid,firstSeen) VALUES(?,?)");
        onboarding.text(1,*id);onboarding.number(2,time);onboarding.done();
        tx.commit();
        return {Status::Ok, Actor(*id, identity.xuid, playerId, 1), true, {}};
    } catch (const SqlError &e) {
        return {sqlStatus(e), {}, false, e.what()};
    }
}
FirstJoinOrigin Core::firstJoinOrigin(const Actor& actor) const {
    std::lock_guard lock(impl_->mutex);
    try {
        if(!authenticated(impl_->db,actor))return {Status::PermissionDenied};
        Statement q(impl_->db,"SELECT f.firstSeen,p.firstSeen FROM life_first_join_origin f "
                              "JOIN players p ON p.uuid=f.playerUuid WHERE p.uuid=? AND p.playerId=?");
        q.text(1,actor.uuid());q.text(2,actor.playerId());
        if(!q.row())return {Status::NotFound};
        const auto original=q.integer(0);
        if(original<259200000||original>253402271999999LL||original!=q.integer(1))
            return {Status::StorageError};
        return {Status::Ok,original};
    }catch(const SqlError& e){return {sqlStatus(e)};}
}
PlayerResult Core::player(std::string_view value) const {
    const auto canonical = uuid(value);
    if (!canonical && !textValid(value, 80))
        return {Status::Invalid, {}, "Invalid player identifier"};
    std::lock_guard lock(impl_->mutex);
    try {
        Statement q(impl_->db, "SELECT "
                               "playerId,uuid,xuid,displayName,firstSeen,lastSeen,identityVersion,"
                               "permissionRevision FROM players WHERE uuid=? OR playerId=?");
        q.text(1, canonical.value_or(""));
        q.text(2, value);
        if (!q.row())
            return {Status::NotFound, {}, "Player is not registered"};
        return {Status::Ok,
                PlayerSnapshot{q.string(0), q.string(1), q.string(2), q.string(3), q.integer(4),
                               q.integer(5), static_cast<std::uint64_t>(q.integer(6)),
                               static_cast<std::uint64_t>(q.integer(7))},
                {}};
    } catch (const SqlError &e) {
        return {sqlStatus(e), {}, e.what()};
    }
}
IdentityResult Core::restoreActor(std::string_view value) const {
    const auto found = player(value);
    if (found.status != Status::Ok)
        return {found.status, {}, false, found.error};
    const auto &p = *found.player;
    return {Status::Ok, Actor(p.uuid, p.xuid, p.playerId, p.identityVersion), false, {}};
}
std::optional<std::uint64_t> Core::permissionRevision(std::string_view value) const {
    const auto p = player(value);
    return p.player ? std::optional<std::uint64_t>{p.player->permissionRevision} : std::nullopt;
}
PlayerResult Core::findPlayerByDisplayName(std::string_view displayName) const {
    if (!textValid(displayName, 128))
        return {Status::Invalid, {}, "Invalid display name"};
    std::string playerId;
    {
        std::lock_guard lock(impl_->mutex);
        try {
            Statement q(impl_->db, "SELECT playerId FROM players WHERE displayName=? LIMIT 2");
            q.text(1, displayName);
            if (!q.row())
                return {Status::NotFound, {}, "Player not found"};
            playerId = q.string(0);
            if (q.row())
                return {Status::Conflict, {}, "Display name is ambiguous"};
        } catch (const SqlError &e) {
            return {sqlStatus(e), {}, e.what()};
        }
    }
    return player(playerId);
}
DiagnosticResult Core::selfcheck() const {
    std::lock_guard lock(impl_->mutex);
    try {
        // A read transaction gives one coherent snapshot while other connections write.
        execute(impl_->db, "BEGIN");
        struct ReadEnd {
            sqlite3 *db;
            ~ReadEnd() { sqlite3_exec(db, "ROLLBACK", nullptr, nullptr, nullptr); }
        } end{impl_->db};
        verifyDatabase(impl_->db);
        Statement counts(
            impl_->db,
            "SELECT (SELECT count(*) FROM players),(SELECT count(*) FROM roles),(SELECT count(*) "
            "FROM transactions),(SELECT count(*) FROM entries),(SELECT count(*) FROM "
            "audit),(SELECT count(*) FROM receipts),(SELECT count(*) FROM outbox),(SELECT count(*) "
            "FROM outbox_delivery WHERE status!='acknowledged')");
        counts.row();
        Diagnostics value{counts.integer(0),
                          counts.integer(1),
                          counts.integer(2),
                          counts.integer(3),
                          counts.integer(4),
                          counts.integer(5),
                          counts.integer(6),
                          counts.integer(7),
                          true,
                          true};
        std::map<std::pair<std::string, std::string>, std::int64_t> balances;
        Statement entries(impl_->db,
                          "SELECT uuid,asset,delta,balanceAfter FROM entries ORDER BY id");
        while (entries.row()) {
            auto &before = balances[{entries.string(0), entries.string(1)}];
            const auto delta = entries.integer(2);
            if ((delta > 0 && delta > std::numeric_limits<std::int64_t>::max() - before) ||
                (delta < 0 && delta < -before)) {
                value.ledgerConsistent = false;
                break;
            }
            before += delta;
            if (before != entries.integer(3))
                value.ledgerConsistent = false;
        }
        Statement accounts(impl_->db, "SELECT uuid,asset,balance FROM accounts");
        while (accounts.row())
            if (balances[{accounts.string(0), accounts.string(1)}] != accounts.integer(2))
                value.ledgerConsistent = false;
        Statement escrow(
            impl_->db,
            "SELECT 1 FROM coin_gift_escrow g "
            "WHERE NOT EXISTS(SELECT 1 FROM entries e WHERE e.transactionId=g.giftId "
            "AND e.uuid=g.sender AND e.asset='coin' AND e.delta=-(g.shareMinor*g.slots+g.shareMinor*g.slots*20/1000)) "
            "OR g.remaining+(SELECT count(*) FROM coin_gift_claims WHERE giftId=g.giftId)"
            "+coalesce((SELECT delta/g.shareMinor FROM entries e WHERE e.transactionId=g.closedBy "
            "AND e.uuid=g.sender AND e.asset='coin' AND e.delta>0 AND e.delta%g.shareMinor=0),0)<>g.slots "
            "UNION ALL SELECT 1 FROM coin_gift_claims c JOIN coin_gift_escrow g ON g.giftId=c.giftId "
            "WHERE NOT EXISTS(SELECT 1 FROM entries e WHERE e.transactionId=c.transactionId "
            "AND e.uuid=c.recipient AND e.asset='coin' AND e.delta=g.shareMinor) LIMIT 1");
        if (escrow.row()) value.ledgerConsistent=false;
        static_assert(worldHomeFeeMinor==500);
        Statement worldHomeEscrow(impl_->db,R"SQL(
SELECT 1 FROM world_home_holds h WHERE
 (SELECT count(*) FROM entries e WHERE e.transactionId=h.holdTx)!=1 OR
 NOT EXISTS(SELECT 1 FROM entries e JOIN transactions t ON t.transactionId=e.transactionId
            WHERE t.transactionId=h.holdTx AND t.actorUuid=h.playerUuid AND t.operation='world_home_hold'
            AND t.status='committed' AND e.uuid=h.playerUuid AND e.asset='coin' AND e.delta=-500) OR
 (h.state=4 AND (
  (SELECT count(*) FROM entries e WHERE e.transactionId=h.releaseTx)!=1 OR
  NOT EXISTS(SELECT 1 FROM entries e JOIN transactions t ON t.transactionId=e.transactionId
             WHERE t.transactionId=h.releaseTx AND t.actorUuid=h.playerUuid AND t.operation='world_home_release'
             AND t.status='committed' AND e.uuid=h.playerUuid AND e.asset='coin' AND e.delta=500)))
LIMIT 1
)SQL");
        if (worldHomeEscrow.row()) value.ledgerConsistent=false;
        static_assert(worldDeathFareMinor==15000);
        Statement deathFareEscrow(impl_->db,R"SQL(
SELECT 1 FROM world_death_return_holds h WHERE
 (SELECT count(*) FROM entries e WHERE e.transactionId=h.holdTx)!=1 OR
 NOT EXISTS(SELECT 1 FROM entries e JOIN transactions t ON t.transactionId=e.transactionId
            WHERE t.transactionId=h.holdTx AND t.actorUuid=h.playerUuid AND t.operation='world_death_hold'
            AND t.status='committed' AND e.uuid=h.playerUuid AND e.asset='coin' AND e.delta=-15000) OR
 (h.state=4 AND (
  (SELECT count(*) FROM entries e WHERE e.transactionId=h.releaseTx)!=1 OR
  NOT EXISTS(SELECT 1 FROM entries e JOIN transactions t ON t.transactionId=e.transactionId
             WHERE t.transactionId=h.releaseTx AND t.actorUuid=h.playerUuid AND t.operation='world_death_release'
             AND t.status='committed' AND e.uuid=h.playerUuid AND e.asset='coin' AND e.delta=15000)))
LIMIT 1
)SQL");
        if (deathFareEscrow.row()) value.ledgerConsistent=false;
        static_assert(worldRoamFareMinor==6000);
        Statement roamFareEscrow(impl_->db,R"SQL(
SELECT 1 FROM world_roam_holds h WHERE
 (SELECT count(*) FROM entries e WHERE e.transactionId=h.holdTx)!=1 OR
 NOT EXISTS(SELECT 1 FROM entries e JOIN transactions t ON t.transactionId=e.transactionId
            WHERE t.transactionId=h.holdTx AND t.actorUuid=h.playerUuid AND t.operation='world_roam_hold'
            AND t.status='committed' AND e.uuid=h.playerUuid AND e.asset='coin' AND e.delta=-6000) OR
 (h.state=4 AND (
  (SELECT count(*) FROM entries e WHERE e.transactionId=h.releaseTx)!=1 OR
  NOT EXISTS(SELECT 1 FROM entries e JOIN transactions t ON t.transactionId=e.transactionId
             WHERE t.transactionId=h.releaseTx AND t.actorUuid=h.playerUuid AND t.operation='world_roam_release'
             AND t.status='committed' AND e.uuid=h.playerUuid AND e.asset='coin' AND e.delta=6000)))
LIMIT 1
)SQL");
        if (roamFareEscrow.row()) value.ledgerConsistent=false;
        static_assert(worldPairFareMinor==500);
        Statement pairFareEscrow(impl_->db,R"SQL(
SELECT 1 FROM world_pair_holds h WHERE
 (SELECT count(*) FROM entries e WHERE e.transactionId=h.holdTx)!=1 OR
 NOT EXISTS(SELECT 1 FROM entries e JOIN transactions t ON t.transactionId=e.transactionId
            WHERE t.transactionId=h.holdTx AND t.actorUuid=h.playerUuid AND t.operation='world_pair_hold'
            AND t.status='committed' AND e.uuid=h.playerUuid AND e.asset='coin' AND e.delta=-500) OR
 (h.state=4 AND (
  (SELECT count(*) FROM entries e WHERE e.transactionId=h.releaseTx)!=1 OR
  NOT EXISTS(SELECT 1 FROM entries e JOIN transactions t ON t.transactionId=e.transactionId
             WHERE t.transactionId=h.releaseTx AND t.actorUuid=h.playerUuid AND t.operation='world_pair_release'
             AND t.status='committed' AND e.uuid=h.playerUuid AND e.asset='coin' AND e.delta=500)))
LIMIT 1
)SQL");
        if (pairFareEscrow.row()) value.ledgerConsistent=false;
        Statement landEscrow(impl_->db,R"SQL(
SELECT 1 FROM world_land_expansion_holds h WHERE
 (h.state!=5 AND ((SELECT count(*) FROM entries e WHERE e.transactionId=h.holdTx)!=1 OR
  NOT EXISTS(SELECT 1 FROM entries e JOIN transactions t ON t.transactionId=e.transactionId
    WHERE t.transactionId=h.holdTx AND t.actorUuid=h.playerUuid AND t.operation='world_land_hold'
      AND t.status='committed' AND e.uuid=h.playerUuid AND e.asset='coin' AND e.delta=-h.price))) OR
 (h.state=4 AND ((SELECT count(*) FROM entries e WHERE e.transactionId=h.releaseTx)!=1 OR
  NOT EXISTS(SELECT 1 FROM entries e JOIN transactions t ON t.transactionId=e.transactionId
    WHERE t.transactionId=h.releaseTx AND t.actorUuid=h.playerUuid AND t.operation='world_land_release'
      AND t.status='committed' AND e.uuid=h.playerUuid AND e.asset='coin' AND e.delta=h.price)))
LIMIT 1
)SQL");
        if (landEscrow.row()) value.ledgerConsistent=false;
        Statement receipts(
            impl_->db,
            "SELECT 1 FROM transactions t LEFT JOIN receipts r ON r.transactionId=t.transactionId "
            "WHERE r.transactionId IS NULL OR r.requestHash!=t.requestHash UNION ALL SELECT 1 FROM "
            "entries e JOIN transactions t ON t.transactionId=e.transactionId WHERE "
            "t.status!='committed' LIMIT 1");
        value.receiptsConsistent = !receipts.row();
        return {Status::Ok, value, {}};
    } catch (const SqlError &e) {
        return {sqlStatus(e), {}, e.what()};
    }
}
CoinLeaders Core::coinLeaders() const {
    std::lock_guard lock(impl_->mutex);
    try {
        // Display names are not unique. Use UUID only as a stable tie-breaker
        // inside Core; migrated players without an authenticated name stay hidden.
        Statement q(impl_->db, "SELECT p.displayName FROM accounts a JOIN players p ON p.uuid=a.uuid "
                               "WHERE a.asset='coin' AND trim(p.displayName)<>'' "
                               "ORDER BY a.balance DESC,a.uuid ASC LIMIT ?");
        q.number(1, bankPageSize);
        CoinLeaders page{Status::Ok, {}};
        while (q.row()) {
            auto name = q.string(0);
            if (!textValid(name, 128))
                return {Status::StorageError, {}};
            page.names.push_back(std::move(name));
        }
        return page;
    } catch (const SqlError &e) {
        return {sqlStatus(e), {}};
    }
}
ReputationLeaders Core::reputationLeaders(const Actor &actor) const {
    std::lock_guard lock(impl_->mutex);
    try {
        if (!impl_->permits(actor, Permission::IdentityRead))
            return {Status::PermissionDenied, {}, {}};
        // Both projections share SQLite's statement snapshot. Only authenticated
        // named player accounts belong to the display list. UUID stays in SQL
        // solely for stable ties; no other account IDs or values leave Core.
        Statement q(impl_->db,
            "WITH mine AS (SELECT a.uuid,a.balance FROM accounts a JOIN players p ON p.uuid=a.uuid "
            " WHERE a.asset='reputation' AND a.uuid=? AND trim(p.displayName)<>''), "
            " top AS (SELECT p.displayName AS display,a.balance AS points,a.uuid AS uuid "
            " FROM accounts a JOIN players p ON p.uuid=a.uuid "
            " WHERE a.asset='reputation' AND trim(p.displayName)<>'' "
            " ORDER BY a.balance DESC,a.uuid LIMIT 3), "
            " own AS (SELECT 1+(SELECT count(*) FROM accounts a JOIN players p ON p.uuid=a.uuid "
            " WHERE a.asset='reputation' AND trim(p.displayName)<>'' AND "
            " (a.balance>mine.balance OR (a.balance=mine.balance AND a.uuid<mine.uuid))) AS pos FROM mine) "
            "SELECT 0,'',pos,0,'' FROM own UNION ALL SELECT 1,display,0,points,uuid FROM top "
            "ORDER BY 1,4 DESC,5");
        q.text(1, actor.uuid());
        ReputationLeaders result{Status::Ok, {}, {}};
        while (q.row()) {
            if (q.integer(0)==0) {
                if (result.ownRank || q.integer(2)<1) return {Status::StorageError, {}, {}};
                result.ownRank=q.integer(2);
                continue;
            }
            auto display=q.string(1);
            if (!textValid(display,128) || result.names.size()==3) return {Status::StorageError, {}, {}};
            for (std::size_t pos=0;(pos=display.find("§",pos))!=std::string::npos;pos+=2)
                display.replace(pos,2,"·");
            result.names.push_back(std::move(display));
        }
        return result;
    } catch (const SqlError &e) {
        return {sqlStatus(e), {}, {}};
    }
}
CoinLedger Core::coinLedger(const Actor &actor) const {
    std::lock_guard lock(impl_->mutex);
    try {
        if (!impl_->permits(actor, Permission::MoneyRead))
            return {Status::PermissionDenied, {}};
        Statement q(impl_->db, "SELECT t.createdAt,e.delta,e.balanceAfter FROM entries e "
                               "JOIN transactions t ON e.transactionId=t.transactionId "
                               "WHERE e.uuid=? AND e.asset='coin' AND t.status='committed' "
                               "ORDER BY e.id DESC LIMIT ?");
        q.text(1, actor.uuid());
        q.number(2, bankPageSize);
        CoinLedger page{Status::Ok, {}};
        while (q.row()) {
            if (q.integer(0) < 0 || q.integer(2) < 0)
                return {Status::StorageError, {}};
            page.rows.push_back({q.integer(0), q.integer(1), q.integer(2)});
        }
        return page;
    } catch (const SqlError &e) {
        return {sqlStatus(e), {}};
    }
}
TransferFrequencyPage Core::transferFrequencyAlerts(const Actor *operatorActor) const {
    std::lock_guard lock(impl_->mutex);
    auto *db=impl_->db;
    try {
        // Core's Admin role already includes the configured Owner. This is
        // not the engine's operator flag or a delegated specialist role.
        if (operatorActor && !impl_->role(*operatorActor,Role::Admin))
            return {Status::PermissionDenied};
        const auto nowMs=now();
        if (nowMs<transferAlertWindowMs) return {Status::StorageError};

        // There is no global time-leading transfer index for this projection.
        // Bound this read on the game thread and do not interpret an interrupted
        // scan as an empty result. This mutex owns the connection and its
        // otherwise unused progress handler until the statement is destroyed.
        struct Budget {
            sqlite3 *connection;
            unsigned checks{};
            std::chrono::steady_clock::time_point deadline;
            explicit Budget(sqlite3 *value)
                : connection(value),deadline(std::chrono::steady_clock::now()+std::chrono::milliseconds(8)) {
                sqlite3_progress_handler(connection,1000,[](void *context) noexcept -> int {
                    auto& state=*static_cast<Budget*>(context);
                    return ++state.checks>=256 || std::chrono::steady_clock::now()>=state.deadline;
                },this);
            }
            ~Budget() { sqlite3_progress_handler(connection,0,nullptr,nullptr); }
        } budget(db);
        TransferFrequencyPage page{Status::Ok,nowMs-transferAlertWindowMs,nowMs};
        // Every transfer has one unique transaction row; retry / recipient
        // credit entries cannot multiply the count. Read from the same durable
        // Core ledger that executes the transfer, never a Commerce projection.
        Statement q(db,R"SQL(
WITH senders AS (
  SELECT actorUuid,count(*) AS committedCount FROM transactions
  WHERE operation='transfer' AND status='committed' AND resultCode=0
    AND createdAt>? AND createdAt<=? AND actorUuid IS NOT NULL
  GROUP BY actorUuid HAVING count(*)>?
)
SELECT p.playerId,s.committedCount FROM senders s JOIN players p ON p.uuid=s.actorUuid
ORDER BY s.committedCount DESC,p.playerId LIMIT ?
)SQL");
        q.number(1,page.fromExclusive);
        q.number(2,page.throughInclusive);
        q.number(3,transferAlertThreshold);
        q.number(4,transferAlertPageSize+1);
        while (q.row()) {
            if (page.alerts.size()==transferAlertPageSize) {
                page.more=true;
                break;
            }
            auto id=q.string(0);
            const auto count=q.integer(1);
            if (!id.starts_with("player_") || id.size()!=39 ||
                id.find_first_not_of("0123456789abcdef",7)!=std::string::npos ||
                id.find_first_not_of('0',7)==std::string::npos || count<=transferAlertThreshold)
                return {Status::StorageError};
            page.alerts.push_back({std::move(id),count});
        }
        if (std::chrono::steady_clock::now()>=budget.deadline) return {Status::Busy};
        return page;
    } catch (const SqlError& e) {
        return {(e.code&255)==SQLITE_INTERRUPT?Status::Busy:sqlStatus(e)};
    }
}
TransferIncidentPage Core::transferFrequencyHistory(const Actor *operatorActor,std::int64_t before) const {
    if (!impl_->isolatedTransferIncidents || before<=0) return {Status::Invalid};
    std::lock_guard lock(impl_->mutex);
    try {
        if (operatorActor && !impl_->role(*operatorActor,Role::Admin))
            return {Status::PermissionDenied};
        Statement q(impl_->db,R"SQL(
SELECT i.id,i.fromExclusive,i.crossedAt,p.playerId,t.operation,t.status,t.resultCode,t.createdAt,
       coalesce(a.acknowledgedAt,0),coalesce(h.startsAt,0),coalesce(h.expiresAt,0),
       coalesce(e.effectiveAt,0),coalesce(v.incidentId,0),coalesce(g.incidentId,0)
FROM transfer_frequency_incidents i
LEFT JOIN transactions t ON t.transactionId=i.transactionId
LEFT JOIN players p ON p.uuid=t.actorUuid
LEFT JOIN transfer_frequency_acknowledgements a ON a.incidentId=i.id
LEFT JOIN transfer_frequency_holds h ON h.incidentId=i.id
LEFT JOIN transfer_frequency_hold_ends e ON e.incidentId=i.id
LEFT JOIN transfer_frequency_active_holds v ON v.incidentId=i.id
LEFT JOIN transfer_frequency_gift_funding_scope g ON g.incidentId=i.id
WHERE i.id<? ORDER BY i.id DESC LIMIT ?
)SQL");
        q.number(1,before);
        q.number(2,transferAlertPageSize+1);
        TransferIncidentPage page{Status::Ok};
        while (q.row()) {
            if (page.incidents.size()==transferAlertPageSize) {
                page.nextBefore=page.incidents.back().id;
                break;
            }
            auto id=q.string(3);
            if (!id.starts_with("player_") || id.size()!=39 ||
                id.find_first_not_of("0123456789abcdef",7)!=std::string::npos ||
                id.find_first_not_of('0',7)==std::string::npos ||
                q.string(4)!="transfer" || q.string(5)!="committed" || q.integer(6)!=0 ||
                q.integer(7)!=q.integer(2)||(q.integer(8)&&q.integer(8)<q.integer(2)))
                return {Status::StorageError};
            const auto start=q.integer(9),expires=q.integer(10),ended=q.integer(11);
            const bool tracked=q.integer(12)>0,giftScoped=q.integer(13)>0;
            if((start&&(start!=q.integer(2)||expires<=start||(ended&&(ended<start||ended>expires))||
                        tracked==bool(ended)))||(!start&&(expires||ended||tracked||giftScoped)))
                return {Status::StorageError};
            const bool active=tracked&&impl_->isolatedTransferHoldMs&&now()<expires;
            page.incidents.push_back({q.integer(0),q.integer(1),q.integer(2),std::move(id),q.integer(8),
                start,expires,ended,active,giftScoped,active&&giftScoped&&impl_->isolatedGiftFundingHold});
        }
        return page;
    } catch (const SqlError& e) {
        return {sqlStatus(e)};
    }
}

TransferIncidentAcknowledgement Core::acknowledgeTransferIncident(const Actor& operatorActor,
    std::int64_t incidentId,std::string_view requestId,std::string_view reason) {
    if(!impl_->isolatedTransferIncidents)return {Status::PermissionDenied};
    if(incidentId<=0||requestId.size()!=32||requestId.find_first_not_of("0123456789abcdef")!=requestId.npos||
       requestId.find_first_not_of('0')==requestId.npos||reason.size()>256||!reasonValid(reason))
        return {Status::Invalid};
    std::lock_guard lock(impl_->mutex);
    auto *db=impl_->db;
    try {
        Transaction tx(db);
        if(!impl_->role(operatorActor,Role::Admin))return {Status::PermissionDenied};
        std::int64_t crossedAt{},revision{};
        {
            Statement source(db,R"SQL(
SELECT i.crossedAt,t.operation,t.status,t.resultCode,t.createdAt,t.actorUuid,
       r.transactionId,coalesce(r.requestHash,'')=t.requestHash
 FROM transfer_frequency_incidents i
 LEFT JOIN transactions t ON t.transactionId=i.transactionId
 LEFT JOIN receipts r ON r.transactionId=t.transactionId
 WHERE i.id=?
)SQL");
            source.number(1,incidentId);
            if(!source.row())return {Status::NotFound};
            crossedAt=source.integer(0);
            if(crossedAt<=0||source.string(1)!="transfer"||source.string(2)!="committed"||
               source.integer(3)!=0||source.integer(4)!=crossedAt||source.string(5).empty()||
               source.string(6).empty()||source.integer(7)!=1)return {Status::StorageError};
            Statement permission(db,"SELECT permissionRevision FROM players WHERE uuid=?");
            permission.text(1,operatorActor.uuid());
            if(!permission.row()||(revision=permission.integer(0))<=0)return {Status::StorageError};
        }
        {
            Statement request(db,"SELECT incidentId FROM transfer_frequency_acknowledgements "
                                 "WHERE operatorUuid=? AND requestId=?");
            request.text(1,operatorActor.uuid());request.text(2,requestId);
            if(request.row()&&request.integer(0)!=incidentId)return {Status::Conflict};
        }
        {
            Statement prior(db,"SELECT operatorUuid,reason,acknowledgedAt FROM transfer_frequency_acknowledgements "
                               "WHERE incidentId=?");
            prior.number(1,incidentId);
            if(prior.row()){
                if(prior.integer(2)<crossedAt)return {Status::StorageError};
                if(prior.string(0)!=operatorActor.uuid()||prior.string(1)!=reason)return {Status::Conflict};
                return {Status::Ok,incidentId,prior.integer(2),true}; // No second audit row, even with a new Host request.
            }
        }
        const auto at=now();
        if(at<crossedAt)return {Status::Conflict};
        Statement add(db,"INSERT INTO transfer_frequency_acknowledgements VALUES(?,?,?,?,?,?,?)");
        add.number(1,incidentId);add.text(2,operatorActor.uuid());add.text(3,requestId);
        add.number(4,static_cast<std::int64_t>(operatorActor.identityVersion()));add.number(5,revision);add.text(6,reason);add.number(7,at);
        add.done();
        tx.commit();
        return {Status::Ok,incidentId,at,false};
    }catch(const SqlError& e){return {sqlStatus(e)};}
}

TransferHoldRelease Core::releaseTransferHold(const Actor& operatorActor,std::int64_t incidentId,
    std::string_view requestId,std::string_view reason) {
    if(!impl_->isolatedTransferIncidents)return {Status::PermissionDenied};
    if(incidentId<=0||requestId.size()!=32||requestId.find_first_not_of("0123456789abcdef")!=requestId.npos||
       requestId.find_first_not_of('0')==requestId.npos||reason.size()>256||!reasonValid(reason))
        return {Status::Invalid};
    std::lock_guard lock(impl_->mutex);
    auto* db=impl_->db;
    try {
        Transaction tx(db);
        if(!impl_->role(operatorActor,Role::Admin))return {Status::PermissionDenied};
        std::int64_t started{},expires{};
        bool giftScoped{};
        std::string sender;
        {
            Statement q(db,R"SQL(
SELECT h.startsAt,h.expiresAt,h.senderUuid,i.crossedAt,t.operation,t.status,t.resultCode,t.actorUuid,t.createdAt,
       CASE WHEN r.transactionId=t.transactionId AND r.requestHash=t.requestHash THEN 1 ELSE 0 END,
       EXISTS(SELECT 1 FROM transfer_frequency_gift_funding_scope g WHERE g.incidentId=h.incidentId)
 FROM transfer_frequency_holds h JOIN transfer_frequency_incidents i ON i.id=h.incidentId
 LEFT JOIN transactions t ON t.transactionId=i.transactionId LEFT JOIN receipts r ON r.transactionId=t.transactionId
 WHERE h.incidentId=?
)SQL");
            q.number(1,incidentId);
            if(!q.row())return {Status::NotFound};
            started=q.integer(0);expires=q.integer(1);sender=q.string(2);giftScoped=q.integer(10)!=0;
            if(started<=0||expires<=started||sender.empty()||q.integer(3)!=started||q.string(4)!="transfer"||
               q.string(5)!="committed"||q.integer(6)!=0||q.string(7)!=sender||q.integer(8)!=started||q.integer(9)!=1)
                return {Status::StorageError};
        }
        {
            Statement priorRequest(db,"SELECT incidentId FROM transfer_frequency_hold_ends WHERE operatorUuid=? AND requestId=?");
            priorRequest.text(1,operatorActor.uuid());priorRequest.text(2,requestId);
            if(priorRequest.row()&&priorRequest.integer(0)!=incidentId)return {Status::Conflict};
        }
        {
            Statement prior(db,"SELECT action,effectiveAt,operatorUuid,reason FROM transfer_frequency_hold_ends WHERE incidentId=?");
            prior.number(1,incidentId);
            if(prior.row()){
                const auto at=prior.integer(1);
                if(at<started||at>expires)return {Status::StorageError};
                if(prior.string(0)=="expired")
                    return at==expires?TransferHoldRelease{Status::Ok,incidentId,at,true,true,giftScoped}:
                        TransferHoldRelease{Status::StorageError};
                if(prior.string(0)!="released"||prior.string(2)!=operatorActor.uuid()||prior.string(3)!=reason)
                    return {Status::Conflict};
                return {Status::Ok,incidentId,at,true,false,giftScoped};
            }
        }
        {
            Statement projection(db,"SELECT senderUuid,expiresAt FROM transfer_frequency_active_holds WHERE incidentId=?");
            projection.number(1,incidentId);
            if(!projection.row()||projection.string(0)!=sender||projection.integer(1)!=expires)return {Status::StorageError};
        }
        const auto at=now();
        if(at<started)return {Status::Conflict};
        if(at>=expires){
            impl_->expireActiveTransferHold(incidentId,expires,at);
            tx.commit();
            return {Status::Ok,incidentId,expires,false,true,giftScoped};
        }
        std::int64_t revision{};
        {
            Statement role(db,"SELECT permissionRevision FROM players WHERE uuid=?");
            role.text(1,operatorActor.uuid());
            if(!role.row()||(revision=role.integer(0))<=0)return {Status::StorageError};
        }
        Statement add(db,"INSERT INTO transfer_frequency_hold_ends VALUES(?,'released',?,?,?,?,?,?,?)");
        add.number(1,incidentId);add.number(2,at);add.number(3,at);add.text(4,operatorActor.uuid());
        add.text(5,requestId);add.number(6,static_cast<std::int64_t>(operatorActor.identityVersion()));
        add.number(7,revision);add.text(8,reason);add.done();
        impl_->removeActiveTransferHold(incidentId);
        tx.commit();
        return {Status::Ok,incidentId,at,false,false,giftScoped};
    }catch(const SqlError& e){return {sqlStatus(e)};}
}

Status Core::expireTransferHolds(unsigned limit) {
    if(!impl_->isolatedTransferIncidents||!limit||limit>32)return Status::Invalid;
    std::lock_guard lock(impl_->mutex);
    auto* db=impl_->db;
    try {
        const auto at=now();
        if(at<=0)return Status::StorageError;
        std::vector<std::pair<std::int64_t,std::int64_t>> due;
        {
            Statement scan(db,R"SQL(
SELECT a.incidentId,a.expiresAt,h.senderUuid,h.expiresAt,a.senderUuid
 FROM transfer_frequency_active_holds a LEFT JOIN transfer_frequency_holds h ON h.incidentId=a.incidentId
 WHERE a.expiresAt<=? ORDER BY a.expiresAt,a.incidentId LIMIT ?
)SQL");
            scan.number(1,at);scan.number(2,limit);
            while(scan.row()){
                if(scan.string(2)!=scan.string(4)||scan.integer(1)!=scan.integer(3))return Status::StorageError;
                due.emplace_back(scan.integer(0),scan.integer(1));
            }
        }
        if(due.empty())return Status::Ok;
        Transaction tx(db);
        for(const auto& [id,expires]:due)impl_->expireActiveTransferHold(id,expires,at);
        tx.commit();
        return Status::Ok;
    }catch(const SqlError& e){return sqlStatus(e);}
}

std::optional<unsigned> Core::reserveTransferIncidentNotices() {
    if (!impl_->isolatedTransferIncidents) return {};
    std::lock_guard lock(impl_->mutex);
    auto *db=impl_->db;
    try {
        std::int64_t before{};
        {
            Statement cursor(db,"SELECT reservedThrough FROM transfer_frequency_console_cursor WHERE id=1");
            if (!cursor.row()) return {};
            before=cursor.integer(0);
        }
        unsigned count=0;
        auto last=before;
        {
            Statement pending(db,"SELECT id FROM transfer_frequency_incidents WHERE id>? ORDER BY id LIMIT ?");
            pending.number(1,before);
            pending.number(2,transferAlertPageSize);
            while (pending.row()) { ++count; last=pending.integer(0); }
        }
        if (!count) return 0u;
        Transaction tx(db);
        Statement claim(db,"UPDATE transfer_frequency_console_cursor SET reservedThrough=? "
                           "WHERE id=1 AND reservedThrough=?");
        claim.number(1,last);
        claim.number(2,before);
        claim.done();
        if (sqlite3_changes(db)!=1) return {};
        tx.commit();
        return count;
    } catch (const SqlError&) { return {}; }
}

RapidGainPage Core::rapidGainHistory(const Actor& operatorActor,std::int64_t before) const {
    if(impl_->rapidGainEpoch.empty()||before<=0)return {Status::Invalid};
    std::lock_guard lock(impl_->mutex);
    try {
        if(!impl_->role(operatorActor,Role::Admin))return {Status::PermissionDenied};
        Statement q(impl_->db,R"SQL(
SELECT i.id,t.createdAt,i.fromExclusiveMs,i.throughInclusiveMs,i.priorMinor,i.triggerMinor,p.playerId,
       a.source,a.observedMs,a.deltaMinor,a.recipient,e.uuid,e.asset,e.delta,e.transactionId,
       t.status,t.resultCode,t.operation,t.actorUuid,t.moduleId,r.transactionId,a.transactionId,
       g.sender,c.recipient,z.epoch
 FROM rapid_gain_incidents i
 LEFT JOIN rapid_gain_postings a ON a.entryId=i.postingId
 LEFT JOIN rapid_gain_epochs z ON z.epoch=a.epoch
 LEFT JOIN players p ON p.uuid=a.recipient
 LEFT JOIN entries e ON e.id=a.entryId
 LEFT JOIN transactions t ON t.transactionId=a.transactionId
 LEFT JOIN receipts r ON r.transactionId=t.transactionId AND r.requestHash=t.requestHash
 LEFT JOIN coin_gift_claims c ON c.transactionId=a.transactionId
 LEFT JOIN coin_gift_escrow g ON g.giftId=c.giftId
 WHERE i.id<? ORDER BY i.id DESC LIMIT ?
)SQL");
        q.number(1,before);q.number(2,transferAlertPageSize+1);
        RapidGainPage page{Status::Ok};
        page.warming=impl_->rapidElapsed()<transferAlertWindowMs;
        while(q.row()){
            if(page.incidents.size()==transferAlertPageSize){
                page.nextBefore=page.incidents.back().id;break;
            }
            const auto player=q.string(6),source=q.string(7),recipient=q.string(10),tx=q.string(21);
            const auto id=q.integer(0),wallAt=q.integer(1),from=q.integer(2),through=q.integer(3),
                prior=q.integer(4),trigger=q.integer(5);
            const bool transfer=source=="peer_transfer"&&q.string(17)=="transfer"&&q.string(18)!=recipient&&
                !q.string(18).empty()&&(q.string(19)=="core"||q.string(19)=="commerce");
            const bool gift=source=="peer_gift"&&q.string(17)=="gift_claim"&&q.string(18)==recipient&&
                q.string(19)=="commerce"&&q.string(23)==recipient&&!q.string(22).empty()&&q.string(22)!=recipient;
            if(id<=0||wallAt<=0||from<0||through<from||through-from!=transferAlertWindowMs||
               prior<0||prior>rapidGainThresholdMinor||trigger<=rapidGainThresholdMinor-prior||
               !player.starts_with("player_")||player.size()!=39||
               player.find_first_not_of("0123456789abcdef",7)!=player.npos||player.find_first_not_of('0',7)==player.npos||
               q.integer(8)!=through||q.integer(9)!=trigger||recipient.empty()||q.string(11)!=recipient||
               q.string(12)!="coin"||q.integer(13)!=trigger||tx.empty()||q.string(14)!=tx||
               q.string(15)!="committed"||q.integer(16)!=0||q.string(20)!=tx||q.string(24).empty()||(!transfer&&!gift))
                return {Status::StorageError};
            page.incidents.push_back({id,wallAt,from,through,prior,trigger,player,source});
        }
        return page;
    }catch(const SqlError& e){return {sqlStatus(e)};}
}

std::optional<unsigned> Core::reserveRapidGainNotices() {
    if(impl_->rapidGainEpoch.empty())return {};
    std::lock_guard lock(impl_->mutex);
    auto* db=impl_->db;
    try {
        std::int64_t before{};
        {
            Statement cursor(db,"SELECT reservedThrough FROM rapid_gain_console_cursor WHERE id=1");
            if(!cursor.row())return {};
            before=cursor.integer(0);
        }
        unsigned count=0;
        auto last=before;
        {
            Statement pending(db,"SELECT id FROM rapid_gain_incidents WHERE id>? ORDER BY id LIMIT ?");
            pending.number(1,before);pending.number(2,transferAlertPageSize);
            while(pending.row()){++count;last=pending.integer(0);}
        }
        if(!count)return 0u;
        Transaction tx(db);
        Statement claim(db,"UPDATE rapid_gain_console_cursor SET reservedThrough=? WHERE id=1 AND reservedThrough=?");
        claim.number(1,last);claim.number(2,before);claim.done();
        if(sqlite3_changes(db)!=1)return {};
        tx.commit();
        return count;
    }catch(const SqlError&){return {};}
}

BalanceResult Core::balance(std::string_view value, Asset asset) const {
    const auto id = uuid(value);
    if (!id || !assetValid(asset))
        return {Status::Invalid, 0, "Invalid account"};
    std::lock_guard lock(impl_->mutex);
    try {
        if (!playerExists(impl_->db, *id))
            return {Status::NotFound, 0, "Player is not registered"};
        Statement q(impl_->db, "SELECT balance,revision,(SELECT coalesce(max(id),0) FROM entries) "
                               "FROM accounts WHERE uuid=? AND asset=?");
        q.text(1, *id);
        q.text(2, name(asset));
        if (!q.row())
            return {Status::StorageError, 0, "Account missing"};
        return {Status::Ok,
                q.integer(0),
                {},
                static_cast<std::uint64_t>(q.integer(1)),
                static_cast<std::uint64_t>(q.integer(2))};
    } catch (const SqlError &e) {
        return {sqlStatus(e), 0, e.what()};
    }
}
bool Core::maintenanceStaff(std::string_view trustedXuid) const {
    if (!validXuid(trustedXuid)) return false;
    std::lock_guard lock(impl_->mutex);
    // The private owner binding is authoritative even before first join.
    if (trustedXuid == impl_->owner) return true;
    try {
        Statement q(impl_->db, "SELECT 1 FROM players p JOIN roles r ON r.uuid=p.uuid "
                               "WHERE p.xuid=? AND r.role=? LIMIT 1");
        q.text(1, trustedXuid);
        q.text(2, name(Role::Admin));
        return q.row();
    } catch (const SqlError &) { return false; }
}
bool Core::hasRole(const Actor &actor, Role role) const {
    if (!roleValid(role))
        return false;
    std::lock_guard lock(impl_->mutex);
    try {
        return impl_->role(actor, role);
    } catch (const SqlError &) {
        return false;
    }
}
bool Core::hasPermission(const Actor &actor, Permission permission) const {
    std::lock_guard lock(impl_->mutex);
    try {
        return impl_->permits(actor, permission);
    } catch (const SqlError &) {
        return false;
    }
}
Result Core::ownerGrant(const Actor &actor, std::string_view target, Asset asset,
                        std::int64_t value, std::string_view reason, std::string_view key,
                        const DomainRequestMetadata &metadata) {
    return impl_->changeAsset(actor, target, asset, value, reason, key, metadata, Impl::AssetAuthority::OwnerGrant);
}
Result Core::adjustAsset(const Actor &actor, std::string_view target, Asset asset,
                         std::int64_t delta, std::string_view reason, std::string_view key,
                         const DomainRequestMetadata &metadata,NativeAssetAuditOrigin origin) {
    return impl_->changeAsset(actor, target, asset, delta, reason, key, metadata, Impl::AssetAuthority::Operator,origin);
}
NativeAssetAuditPage Core::nativeAssetAudit(const Actor& owner,std::int64_t before) const {
    if(before<=0)return {Status::Invalid};
    std::lock_guard lock(impl_->mutex);
    try {
        if(!impl_->owns(owner))return {Status::PermissionDenied};
        Statement q(impl_->db,R"SQL(
SELECT s.id,s.committedAt,s.beforeMinor,s.deltaMinor,s.afterMinor,s.identityRevision,s.permissionRevision,
       s.actorPlayerId,s.targetPlayerId,s.authorizingRole,s.action,s.asset,s.source,s.reason,s.reasonSha256,
       s.requestId,s.requestHash,s.transactionId,t.payload,
       CASE WHEN t.actorUuid=s.actorUuid AND t.operation='adjust_asset' AND t.status='committed' AND t.resultCode=0
          AND t.moduleId='core' AND t.executorScope='core.domain.v1' AND t.requestId=s.requestId
          AND t.idempotencyKey=s.originalKey AND t.requestHash=s.requestHash
          AND t.permissionRevision=s.permissionRevision AND t.createdAt=s.committedAt
          AND e.transactionId=s.transactionId AND e.uuid=s.targetUuid AND e.asset=s.asset
          AND e.delta=s.deltaMinor AND e.balanceAfter=s.afterMinor
          AND a.transactionId=s.transactionId AND a.actorUuid=s.actorUuid AND a.targetUuid=s.targetUuid
          AND a.moduleId='core' AND a.operation=s.action AND a.reason=s.reason AND a.resultCode=0
          AND a.requestId=s.requestId AND a.requestHash=s.requestHash AND a.permissionRevision=s.permissionRevision
          AND a.createdAt=s.committedAt AND pa.playerId=s.actorPlayerId AND pt.playerId=s.targetPlayerId
          AND r.requestHash=s.requestHash AND json_extract(r.payload,'$.transactionId')=s.transactionId
          AND json_extract(r.payload,'$.requestId')=s.requestId AND json_extract(r.payload,'$.requestHash')=s.requestHash
          AND json_extract(r.payload,'$.idempotencyKey')=s.originalKey
          AND json_extract(r.payload,'$.status')='committed' AND json_extract(r.payload,'$.operation')='adjust_asset'
          AND json_extract(r.payload,'$.targetUuid')=s.targetUuid AND json_extract(r.payload,'$.asset')=s.asset
          AND json_extract(r.payload,'$.amount')=s.deltaMinor AND json_extract(r.payload,'$.balance')=s.afterMinor
          AND json_extract(r.payload,'$.request.reason')=s.reason
          AND json(json_extract(r.payload,'$.request'))=json(t.payload)
          AND ('player_'||json_extract(r.payload,'$.request.target'))=s.targetPlayerId
          THEN 1 ELSE 0 END
 FROM native_asset_admin_audit s LEFT JOIN transactions t ON t.transactionId=s.transactionId
 LEFT JOIN entries e ON e.id=s.entryId LEFT JOIN audit a ON a.id=s.originalAuditId
 LEFT JOIN receipts r ON r.transactionId=s.transactionId
 LEFT JOIN players pa ON pa.uuid=s.actorUuid LEFT JOIN players pt ON pt.uuid=s.targetUuid
 WHERE s.id<? ORDER BY s.id DESC LIMIT ?
)SQL");
        q.number(1,before);q.number(2,transferAlertPageSize+1);
        NativeAssetAuditPage page{Status::Ok};
        while(q.row()){
            if(page.rows.size()==transferAlertPageSize){page.nextBefore=page.rows.back().id;break;}
            if(q.integer(19)!=1||!reasonValid(q.string(13))||
               detail::sha256(q.string(13))!=q.string(14)||detail::sha256(q.string(18))!=q.string(16))
                return {Status::StorageError};
            page.rows.push_back({q.integer(0),q.integer(1),q.integer(2),q.integer(3),q.integer(4),
                q.integer(5),q.integer(6),q.string(7),q.string(8),q.string(9),q.string(10),q.string(11),
                q.string(12),q.string(13),q.string(14),q.string(15),q.string(16),q.string(17)});
        }
        return page;
    }catch(const SqlError& e){return {sqlStatus(e)};}
}
Result Core::marketDebit(const Actor &buyer, std::int64_t orderId, std::int64_t totalMinor,
                         const DomainRequestMetadata &metadata) {
    if (orderId <= 0 || totalMinor <= 0 || totalMinor > 1000000)
        return {Status::Invalid, {}, false, "Invalid confirmed purchase total"};
    return impl_->changeAsset(buyer, buyer.uuid(), Asset::Coin, -totalMinor,
                              "Confirmed system market purchase", marketOrderKey(orderId), metadata,
                              Impl::AssetAuthority::ConfirmedSelfPurchase);
}
Result Core::marketDebitReceipt(const Actor &buyer,std::int64_t orderId,
                                std::string_view canonicalRequest) const {
    if(orderId<=0||!textValid(canonicalRequest,16384))
        return {Status::Invalid,{},false,"Invalid market receipt query"};
    std::lock_guard lock(impl_->mutex);
    try {
        if(!impl_->permits(buyer,Permission::MoneyRead))
            return {Status::PermissionDenied,{},false,"Caller cannot read the account"};
        const auto key=marketOrderKey(orderId);
        // LEFT JOIN distinguishes a genuinely absent transaction from a broken
        // or missing receipt on a transaction that does exist.
        Statement q(impl_->db,
            "SELECT t.operation,t.moduleId,t.status,t.resultCode,t.payload,t.requestHash,"
            "r.requestHash,r.payload,json_extract(r.payload,'$.transactionId'),t.transactionId "
            "FROM transactions t LEFT JOIN receipts r ON r.transactionId=t.transactionId "
            "WHERE t.executorScope=? AND t.actorUuid=? AND t.idempotencyKey=?");
        q.text(1,requestScope({"commerce"}));q.text(2,buyer.uuid());q.text(3,key);
        if(!q.row())return {Status::NotFound,{},false,"No original market transaction"};
        if(q.string(0)!="market_debit"||q.string(1)!="commerce"||q.string(4)!=canonicalRequest)
            return {Status::Conflict,{},false,"Stored market transaction differs from the original order"};
        const auto transactionState=q.string(2);
        const auto resultCode=q.integer(3);
        auto payload=q.string(7);
        if(payload.empty()||q.string(5)!=detail::sha256(canonicalRequest)||q.string(6)!=q.string(5)||
           q.string(8)!=q.string(9)||resultCode<static_cast<int64_t>(Status::Ok)||
           resultCode>static_cast<int64_t>(Status::StorageError)||
           transactionState!=(resultCode==0?"committed":"rejected"))
            return {Status::StorageError,{},false,"Original market receipt failed consistency checks"};
        const auto result=static_cast<Status>(resultCode);
        return {result,std::move(payload),true,{}};
    } catch(const SqlError& error) {
        return {sqlStatus(error),{},false,error.what()};
    }
}
Result Core::consignmentBuyReceipt(const Actor& buyer,std::string_view originalRequest) const {
    if(originalRequest.size()!=32||originalRequest.find_first_not_of("0123456789abcdef")!=originalRequest.npos)
        return {Status::Invalid};
    std::lock_guard lock(impl_->mutex);
    try {
        if(!impl_->permits(buyer,Permission::PermissionRead))return {Status::PermissionDenied};
        Statement q(impl_->db,R"SQL(
SELECT t.transactionId,t.payload,t.requestHash,r.payload,r.requestHash,t.createdAt,
       json_extract(r.payload,'$.createdAt'),json_extract(r.payload,'$.transactionId'),
       json_extract(r.payload,'$.sourceUuid'),json_extract(r.payload,'$.targetUuid'),
       json_extract(r.payload,'$.amount'),json_extract(r.payload,'$.sourceBalance'),
       json_extract(r.payload,'$.targetBalance')
  FROM transactions t LEFT JOIN receipts r ON t.transactionId=r.transactionId
 WHERE t.executorScope=? AND t.actorUuid=? AND t.idempotencyKey=? AND t.requestId=?
       AND t.operation='transfer' AND t.moduleId='commerce' AND t.status='committed' AND t.resultCode=0
)SQL");
        q.text(1,requestScope({"commerce"})); q.text(2,buyer.uuid());
        q.text(3,originalRequest); q.text(4,originalRequest);
        if(!q.row())return {Status::NotFound};
        const auto tx=q.string(0),hash=q.string(2),payload=q.string(3),seller=q.string(9);
        const auto gross=q.integer(10),buyerBalance=q.integer(11),sellerBalance=q.integer(12);
        if(payload.empty()||hash!=q.string(4)||hash!=detail::sha256(q.string(1))||q.integer(5)<=0||
           q.integer(5)!=q.integer(6)||tx!=q.string(7)||q.string(8)!=buyer.uuid()||
           !uuid(seller)||seller==buyer.uuid()||gross<=0)return {Status::StorageError};
        Statement entries(impl_->db,"SELECT uuid,asset,delta,balanceAfter FROM entries "
                                      "WHERE transactionId=? LIMIT 3");
        entries.text(1,tx);
        bool debited=false,credited=false;
        while(entries.row()){
            const auto who=entries.string(0);
            if(entries.string(1)!="coin")return {Status::StorageError};
            if(who==buyer.uuid()&&!debited&&entries.integer(2)==-gross&&entries.integer(3)==buyerBalance)
                debited=true;
            else if(who==seller&&!credited&&entries.integer(2)==gross-gross/20&&entries.integer(3)==sellerBalance)
                credited=true;
            else return {Status::StorageError};
        }
        return debited&&credited?Result{Status::Ok,payload,true,{}}:Result{Status::StorageError};
    }catch(const SqlError& e){return {sqlStatus(e)};}
}

namespace {
constexpr std::string_view authorizedRewardOperation="isolated_reward_pay";
constexpr std::string_view authorizedRewardModule="core.isolated-reward-ledger";
constexpr std::int64_t rewardDateLimit=253402271999999LL;
bool rewardId(std::string_view id){
    return id.size()==32&&id.find_first_not_of("0123456789abcdef")==id.npos&&id.find_first_not_of('0')!=id.npos;
}
bool rewardSpecValid(const AuthorizedRewardSpec& s){
    return rewardId(s.world)&&!s.definition.empty()&&s.definition.size()<=64&&
        s.definition.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.:-")==s.definition.npos&&
        s.revision>0&&s.coinMinor>=0&&s.coinMinor<=1000000&&s.reputation>=0&&s.reputation<=10000&&
        (s.coinMinor>0||s.reputation>0)&&
        ((s.purpose==1&&s.scopeStart>0&&s.scopeEnd>s.scopeStart&&s.scopeEnd<=rewardDateLimit)||
         (s.purpose==2&&!s.scopeStart&&!s.scopeEnd));
}
std::string rewardNaturalScope(const AuthorizedRewardIntent& f) {
    return f.spec.purpose==1?detail::sha256(fields({"commission-cycle-v1",f.spec.definition,
        std::to_string(f.spec.scopeStart)})).substr(0,32):f.scope;
}
std::string rewardTerms(const Actor& actor,const AuthorizedRewardIntent& f,std::string_view scope){
    const auto& s=f.spec;
    return fields({authorizedRewardOperation,actor.uuid(),actor.playerId(),std::to_string(s.purpose),scope,
        f.origin,f.authorization,s.world,s.definition,std::to_string(s.revision),std::to_string(s.coinMinor),
        std::to_string(s.reputation),std::to_string(s.scopeStart),std::to_string(s.scopeEnd)});
}
std::string rewardRecording(std::string_view txId,std::string_view order,std::string_view hash,
                            const Actor& actor,std::int64_t time) {
    return "{\"transactionId\":"+quote(txId)+",\"idempotencyKey\":"+quote(order)+
        ",\"requestHash\":"+quote(hash)+",\"operation\":"+quote(authorizedRewardOperation)+
        ",\"status\":\"committed\",\"targetUuid\":"+quote(actor.uuid())+
        ",\"completedAt\":"+std::to_string(time)+"}";
}
AuthorizedRewardProof priorAuthorizedReward(sqlite3* db,const Actor& actor,const AuthorizedRewardIntent& f,
        const std::string& scope,const std::string& order,const std::string& payload,const std::string& hash) {
    const DomainRequestMetadata meta{std::string(authorizedRewardModule)};
    Statement proof(db,R"SQL(
SELECT a.scopeId,a.originId,a.authorizationId,a.worldId,a.definitionKey,a.definitionRevision,
       a.scopeStart,a.scopeEnd,a.coinMinor,a.reputation,a.orderId,a.transactionId,a.completedAt,
       t.actorUuid,t.executorScope,t.moduleId,t.operation,t.status,t.resultCode,
       t.requestId,t.idempotencyKey,t.createdAt,t.payload,t.requestHash,r.requestHash,r.payload,
       coalesce(a.coinEntryId,0),coalesce(a.reputationEntryId,0)
  FROM isolated_authorized_rewards a
  LEFT JOIN transactions t ON t.transactionId=a.transactionId
  LEFT JOIN receipts r ON r.transactionId=a.transactionId
 WHERE a.playerUuid=? AND a.purpose=? AND (a.scopeId=? OR a.originId=? OR a.authorizationId=?)
 LIMIT 2
)SQL");
    proof.text(1,actor.uuid());proof.number(2,f.spec.purpose);proof.text(3,scope);
    proof.text(4,f.origin);proof.text(5,f.authorization);
    if(!proof.row()){
        // A ledger transaction without its original link is inconsistent
        // storage, not zero. Do not authorize another attempt after a restore.
        Statement orphan(db,"SELECT 1 FROM transactions WHERE executorScope=? AND actorUuid=? AND idempotencyKey=?");
        orphan.text(1,requestScope(meta));orphan.text(2,actor.uuid());orphan.text(3,order);
        return {orphan.row()?Status::StorageError:Status::NotFound};
    }
    const auto& s=f.spec;
    if(proof.string(0)!=scope||proof.string(1)!=f.origin||proof.string(2)!=f.authorization||
       proof.string(3)!=s.world||proof.string(4)!=s.definition||proof.integer(5)!=s.revision||
       proof.integer(6)!=s.scopeStart||proof.integer(7)!=s.scopeEnd||
       proof.integer(8)!=s.coinMinor||proof.integer(9)!=s.reputation)return {Status::Conflict};
    const auto tx=proof.string(11);
    const auto completed=proof.integer(12);
    const auto coinEntry=proof.integer(26),repEntry=proof.integer(27);
    auto expected=rewardRecording(tx,order,hash,actor,completed);
    expected.pop_back();
    expected+=",\"moduleId\":"+quote(authorizedRewardModule)+",\"requestId\":"+quote(order)+"}";
    if(proof.string(10)!=order||!std::string_view(tx).starts_with("tx_")||!rewardId(std::string_view(tx).substr(3))||
       completed<=0||completed>rewardDateLimit||proof.string(13)!=actor.uuid()||
       proof.string(14)!=requestScope(meta)||proof.string(15)!=authorizedRewardModule||
       proof.string(16)!=authorizedRewardOperation||proof.string(17)!="committed"||proof.integer(18)!=0||
       proof.string(19)!=order||proof.string(20)!=order||proof.integer(21)!=completed||
       proof.string(22)!=payload||proof.string(23)!=hash||proof.string(24)!=hash||proof.string(25)!=expected||
       (coinEntry==0)!=(s.coinMinor==0)||(repEntry==0)!=(s.reputation==0)||proof.row())
        return {Status::StorageError};
    Statement entries(db,"SELECT id,uuid,asset,delta FROM entries WHERE transactionId=? LIMIT 3");
    entries.text(1,tx);
    bool coin=s.coinMinor==0,rep=s.reputation==0;
    while(entries.row()){
        if(entries.string(1)!=actor.uuid())return {Status::StorageError};
        if(!coin&&entries.integer(0)==coinEntry&&entries.string(2)=="coin"&&entries.integer(3)==s.coinMinor)
            coin=true;
        else if(!rep&&entries.integer(0)==repEntry&&entries.string(2)=="reputation"&&entries.integer(3)==s.reputation)
            rep=true;
        else return {Status::StorageError};
    }
    return coin&&rep?AuthorizedRewardProof{Status::Ok,scope,order,tx,completed,true}:
                     AuthorizedRewardProof{Status::StorageError};
}
}

bool Core::validAuthorizedRewardPolicy(const AuthorizedRewardPolicy& rule) {
    return rewardSpecValid(rule.spec)&&rule.validFrom>0&&rule.validUntil>rule.validFrom&&
        rule.validUntil<=rewardDateLimit&&rule.validUntil-rule.validFrom<=366LL*86400000&&
        rule.maxAwards>0&&rule.maxAwards<=128;
}
AuthorizedRewardProof Core::authorizedReward(const Actor& actor,const AuthorizedRewardIntent& f,
                                              const AuthorizedRewardPolicy* policy,bool settle) {
    const auto& s=f.spec;
    if(!rewardSpecValid(s)||!rewardId(f.origin)||!rewardId(f.authorization)||
       (s.purpose==1?!f.scope.empty():!rewardId(f.scope)))return {Status::Invalid};
    const auto scope=rewardNaturalScope(f);
    const auto order=detail::sha256(fields({"core-reward-order-v1",std::to_string(s.purpose),
                                            actor.playerId(),scope})).substr(0,32);
    if(!rewardId(scope)||!rewardId(order))return {Status::StorageError};
    const auto payload=rewardTerms(actor,f,scope),hash=detail::sha256(payload);
    const DomainRequestMetadata meta{std::string(authorizedRewardModule),"reward.isolated.apply",order,0};
    std::lock_guard lock(impl_->mutex);
    try{
        auto* db=impl_->db;
        if(!impl_->permits(actor,Permission::MoneyRead))return {Status::PermissionDenied};
        if(!sqlite3_get_autocommit(db))return {Status::Busy};
        const auto old=priorAuthorizedReward(db,actor,f,scope,order,payload,hash);
        if(old.status!=Status::NotFound)return old;
        if(!policy||policy->spec!=s||!validAuthorizedRewardPolicy(*policy))return {Status::PermissionDenied};
        const auto eligibleAt=[&](std::int64_t at){
            return at>=policy->validFrom&&at<policy->validUntil&&
                (s.purpose!=1||(at>=s.scopeStart&&at<s.scopeEnd));
        };
        const auto checkedAt=now();
        if(!eligibleAt(checkedAt))return {Status::PermissionDenied};
        const auto slotStatus=[&]() {
            Statement count(db,"SELECT count(*) FROM isolated_authorized_rewards WHERE purpose=?1 AND worldId=?2 "
                "AND definitionKey=?3 AND scopeStart=?4 AND (?1=1 OR definitionRevision=?5)");
            count.number(1,s.purpose);count.text(2,s.world);count.text(3,s.definition);
            count.number(4,s.scopeStart);count.number(5,s.revision);
            if(!count.row())return Status::StorageError;
            return count.integer(0)<policy->maxAwards?Status::Ok:Status::Overflow;
        };
        if(!settle){
            const auto available=slotStatus();
            return {available==Status::Ok?Status::NotFound:available};
        }
        Transaction tx(db);
        const auto locked=priorAuthorizedReward(db,actor,f,scope,order,payload,hash);
        if(locked.status!=Status::NotFound)return locked;
        // Waiting for the write lock can cross the exact commission window.
        // Use one fresh, in-window timestamp for the ledger and proof; never
        // credit a newly inaccessible original or accept a rolled-back clock.
        const auto time=now();
        if(time<checkedAt||!eligibleAt(time))return {Status::PermissionDenied};
        if(const auto available=slotStatus();available!=Status::Ok)return {available};
        const auto coin=amount(db,actor.uuid(),Asset::Coin),rep=amount(db,actor.uuid(),Asset::Reputation);
        if((s.coinMinor&&(coin>INT64_MAX-s.coinMinor||accountRevision(db,actor.uuid(),Asset::Coin)==INT64_MAX))||
           (s.reputation&&(rep>INT64_MAX-s.reputation||accountRevision(db,actor.uuid(),Asset::Reputation)==INT64_MAX)))
            return {Status::Overflow};
        const auto txId=randomId(db);
        impl_->record(txId,order,hash,payload,authorizedRewardOperation,actor,
                      "Exact isolated operator-authorized reward",time,meta,actor.uuid());
        std::int64_t coinEntry=0,repEntry=0;
        if(s.coinMinor){
            writeBalance(db,actor.uuid(),Asset::Coin,coin+s.coinMinor);
            coinEntry=impl_->entry(txId,actor.uuid(),Asset::Coin,s.coinMinor,coin+s.coinMinor,time);
            if(coinEntry<=0)return {Status::StorageError};
        }
        impl_->inject(FaultPoint::AfterDebit);
        if(s.reputation){
            writeBalance(db,actor.uuid(),Asset::Reputation,rep+s.reputation);
            repEntry=impl_->entry(txId,actor.uuid(),Asset::Reputation,s.reputation,rep+s.reputation,time);
            if(repEntry<=0)return {Status::StorageError};
        }
        Statement pin(db,"INSERT INTO isolated_authorized_rewards VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?,NULLIF(?,0),NULLIF(?,0),?)");
        pin.number(1,s.purpose);pin.text(2,actor.uuid());pin.text(3,scope);pin.text(4,f.origin);pin.text(5,f.authorization);
        pin.text(6,s.world);pin.text(7,s.definition);pin.number(8,s.revision);pin.number(9,s.scopeStart);pin.number(10,s.scopeEnd);
        pin.number(11,s.coinMinor);pin.number(12,s.reputation);pin.text(13,order);pin.text(14,txId);
        pin.number(15,coinEntry);pin.number(16,repEntry);pin.number(17,time);pin.done();
        const auto committed=impl_->complete(tx,txId,hash,rewardRecording(txId,order,hash,actor,time),time,Status::Ok,meta);
        if(committed.status!=Status::Ok)return {committed.status};
        auto proof=priorAuthorizedReward(db,actor,f,scope,order,payload,hash);
        proof.replayed=false;
        return proof.status==Status::NotFound?AuthorizedRewardProof{Status::StorageError}:proof;
    }catch(const SqlError& e){return {sqlStatus(e)};}
}

namespace {
constexpr std::int64_t commissionXpPermitLifetime=15000;
bool commissionXpSpecValid(const CommissionXpPermitSpec& s) {
    return rewardId(s.world)&&!s.definition.empty()&&s.definition.size()<=64&&
        s.definition.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.:-")==s.definition.npos&&
        s.revision>0&&s.scopeStart>0&&s.scopeEnd>s.scopeStart&&s.scopeEnd<=rewardDateLimit&&
        s.xpAmount>=1&&s.xpAmount<=1000000&&s.coinMinor>=0&&s.coinMinor<=1000000&&s.reputation>=0&&s.reputation<=10000;
}
std::string commissionXpPermitSeal(const Actor& actor,const CommissionXpPermitIntent& f,std::string_view scope,
                                   std::string_view permit,std::int64_t issued,std::int64_t expires) {
    const auto& s=f.spec;
    return detail::sha256(fields({"commission-xp-admission-v1",actor.uuid(),actor.playerId(),scope,permit,
        f.origin,f.authorization,s.world,s.definition,std::to_string(s.revision),std::to_string(s.scopeStart),
        std::to_string(s.scopeEnd),std::to_string(s.xpAmount),std::to_string(f.beforeXp),
        std::to_string(s.coinMinor),std::to_string(s.reputation),f.currencyReceipt,
        std::to_string(issued),std::to_string(expires)}));
}
CommissionXpPermitProof priorCommissionXpPermit(sqlite3* db,const Actor& actor,const CommissionXpPermitIntent& f,
                                                const std::string& scope,const std::string& permit) {
    Statement q(db,R"SQL(
SELECT scopeId,originId,authorizationId,worldId,definitionKey,definitionRevision,scopeStart,scopeEnd,
       xpAmount,beforeXp,coinMinor,reputation,coalesce(currencyTx,''),permitId,issuedAt,expiresAt,seal
 FROM isolated_commission_xp_permits
 WHERE playerUuid=? AND (scopeId=? OR originId=? OR authorizationId=?) LIMIT 2
)SQL");
    q.text(1,actor.uuid());q.text(2,scope);q.text(3,f.origin);q.text(4,f.authorization);
    if(!q.row())return {Status::NotFound};
    const auto& s=f.spec;
    if(q.string(0)!=scope||q.string(1)!=f.origin||q.string(2)!=f.authorization||q.string(3)!=s.world||
       q.string(4)!=s.definition||q.integer(5)!=s.revision||q.integer(6)!=s.scopeStart||q.integer(7)!=s.scopeEnd||
       q.integer(8)!=s.xpAmount||q.integer(9)!=f.beforeXp||q.integer(10)!=s.coinMinor||q.integer(11)!=s.reputation||
       q.string(12)!=(f.currencyReceipt.empty()?std::string{}:"tx_"+f.currencyReceipt))return {Status::Conflict};
    const auto issued=q.integer(14),expires=q.integer(15);
    if(q.string(13)!=permit||issued<s.scopeStart||expires<=issued||expires>s.scopeEnd||
       expires-issued>commissionXpPermitLifetime||q.string(16)!=commissionXpPermitSeal(actor,f,scope,permit,issued,expires)||
       q.row())return {Status::StorageError};
    return {Status::Ok,permit,issued,expires,false};
}
Status commissionXpCurrencyProof(sqlite3* db,const Actor& actor,const CommissionXpPermitIntent& f,
                                 const std::string& scope,std::int64_t knownAt) {
    const auto& s=f.spec;
    if(!s.coinMinor&&!s.reputation)return Status::Ok; // No zero coin/reputation receipt.
    const AuthorizedRewardIntent wallet{{1,s.world,s.definition,s.revision,s.coinMinor,s.reputation,
                                         s.scopeStart,s.scopeEnd},f.origin,f.authorization,{}};
    const auto order=detail::sha256(fields({"core-reward-order-v1","1",actor.playerId(),scope})).substr(0,32);
    const auto payload=rewardTerms(actor,wallet,scope);
    const auto original=priorAuthorizedReward(db,actor,wallet,scope,order,payload,detail::sha256(payload));
    if(original.status!=Status::Ok)return original.status==Status::NotFound?Status::Conflict:original.status;
    if(original.transactionId!="tx_"+f.currencyReceipt||original.completedAt<s.scopeStart||
       original.completedAt>=s.scopeEnd||original.completedAt>knownAt)return Status::Conflict;
    return Status::Ok;
}
}

bool Core::validCommissionXpPermitPolicy(const CommissionXpPermitPolicy& rule) {
    return commissionXpSpecValid(rule.spec)&&rule.validFrom>0&&rule.validUntil>rule.validFrom&&
        rule.validUntil<=rewardDateLimit&&rule.validUntil-rule.validFrom<=366LL*86400000&&
        rule.maxPermits>0&&rule.maxPermits<=128;
}
CommissionXpPermitProof Core::commissionXpPermit(const Actor& actor,const CommissionXpPermitIntent& f,
                                                 const CommissionXpPermitPolicy* policy,bool admit) {
    const auto& s=f.spec;
    const bool mixed=s.coinMinor||s.reputation;
    if(!commissionXpSpecValid(s)||!rewardId(f.origin)||!rewardId(f.authorization)||
       (mixed?!rewardId(f.currencyReceipt):!f.currencyReceipt.empty())||f.beforeXp<0||f.beforeXp>1000000000)
        return {Status::Invalid};
    const auto scope=detail::sha256(fields({"commission-cycle-v1",s.definition,std::to_string(s.scopeStart)})).substr(0,32);
    const auto permit=detail::sha256(fields({"commission-xp-permit-v1",actor.playerId(),scope})).substr(0,32);
    if(!rewardId(scope)||!rewardId(permit))return {Status::StorageError};
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;
        if(!impl_->permits(actor,Permission::IdentityRead))return {Status::PermissionDenied};
        if(!sqlite3_get_autocommit(db))return {Status::Busy};
        const auto prior=priorCommissionXpPermit(db,actor,f,scope,permit);
        if(prior.status==Status::Ok){
            if(admit)return {Status::Conflict}; // Even an exact retry is not another engine permission.
            const auto wallet=commissionXpCurrencyProof(db,actor,f,scope,prior.issuedAt);
            return wallet==Status::Ok?prior:CommissionXpPermitProof{wallet};
        }
        if(prior.status!=Status::NotFound)return prior;
        if(!policy||policy->spec!=s||!validCommissionXpPermitPolicy(*policy))return {Status::PermissionDenied};
        const auto eligible=[&](std::int64_t at){
            return at>=s.scopeStart&&at<s.scopeEnd&&at>=policy->validFrom&&at<policy->validUntil;
        };
        const auto checkedAt=now();
        if(!eligible(checkedAt))return {Status::PermissionDenied};
        const auto room=[&](){
            Statement budget(db,"SELECT count(*) FROM isolated_commission_xp_permits "
                                "WHERE worldId=? AND definitionKey=? AND scopeStart=?");
            budget.text(1,s.world);budget.text(2,s.definition);budget.number(3,s.scopeStart);
            if(!budget.row())return Status::StorageError;
            return budget.integer(0)<policy->maxPermits?Status::Ok:Status::Overflow;
        };
        if(!admit){
            if(const auto wallet=commissionXpCurrencyProof(db,actor,f,scope,checkedAt);wallet!=Status::Ok)return {wallet};
            const auto remaining=room();
            return {remaining==Status::Ok?Status::NotFound:remaining};
        }
        Transaction tx(db);
        const auto locked=priorCommissionXpPermit(db,actor,f,scope,permit);
        if(locked.status!=Status::NotFound)return {locked.status==Status::Ok?Status::Conflict:locked.status};
        const auto verifiedAt=now();
        if(verifiedAt<checkedAt||!eligible(verifiedAt))return {Status::PermissionDenied};
        if(const auto wallet=commissionXpCurrencyProof(db,actor,f,scope,verifiedAt);wallet!=Status::Ok)return {wallet};
        if(const auto remaining=room();remaining!=Status::Ok)return {remaining};
        const auto issued=now();
        if(issued<verifiedAt||!eligible(issued))return {Status::PermissionDenied};
        const auto expires=std::min({s.scopeEnd,policy->validUntil,issued+commissionXpPermitLifetime});
        if(expires<=issued)return {Status::PermissionDenied};
        Statement pin(db,"INSERT INTO isolated_commission_xp_permits VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,NULLIF(?,''),?,?,?,?)");
        pin.text(1,actor.uuid());pin.text(2,scope);pin.text(3,f.origin);pin.text(4,f.authorization);
        pin.text(5,s.world);pin.text(6,s.definition);pin.number(7,s.revision);
        pin.number(8,s.scopeStart);pin.number(9,s.scopeEnd);pin.number(10,s.xpAmount);pin.number(11,f.beforeXp);
        pin.number(12,s.coinMinor);pin.number(13,s.reputation);
        pin.text(14,mixed?"tx_"+f.currencyReceipt:std::string{});
        pin.text(15,permit);pin.number(16,issued);pin.number(17,expires);
        pin.text(18,commissionXpPermitSeal(actor,f,scope,permit,issued,expires));pin.done();
        impl_->inject(FaultPoint::BeforeCommit);
        tx.commit();
        impl_->inject(FaultPoint::AfterCommit);
        // Only this successful creation can authorize the write. The stored
        // record is always read-only, even if this response is lost or late.
        const auto replied=now();
        if(replied<issued||replied>=expires)return {Status::Conflict};
        return {Status::Ok,permit,issued,expires,true};
    }catch(const SqlError& e){return {sqlStatus(e)};}
}

namespace {
constexpr std::string_view earningModule="core.isolated-acquisition";
constexpr std::string_view earningOperation="isolated_acquisition_credit";
bool earningValid(const AcquisitionEarningTerms& t) {
    return rewardId(t.world)&&rewardId(t.seller)&&rewardId(t.quote)&&rewardId(t.custody)&&
        rewardId(t.approval)&&t.seal.size()==64&&t.seal.find_first_not_of("0123456789abcdef")==t.seal.npos&&
        t.seal.find_first_not_of('0')!=t.seal.npos&&t.order>0&&
        eternal::sdk::validSingleStackAcquisition(t.item,t.quantity,t.amount)&&
        eternal::sdk::acquisitionQuoteDay(t.quotedAt)>=0&&t.approvedAt>=t.quotedAt&&
        eternal::sdk::acquisitionQuoteDay(t.approvedAt)==eternal::sdk::acquisitionQuoteDay(t.quotedAt);
}
std::string earningPayload(const Actor& actor,const AcquisitionEarningTerms& t,std::string_view attempt,int64_t staged) {
    return fields({earningOperation,actor.uuid(),actor.playerId(),t.world,t.seller,t.quote,t.custody,
        t.approval,t.item,t.seal,std::to_string(t.order),std::to_string(t.quantity),std::to_string(t.amount),
        std::to_string(t.quotedAt),std::to_string(t.approvedAt),attempt,std::to_string(staged)});
}
std::string legacyAcquisitionKey(std::int64_t order) {
    std::array<char,16> bytes{};
    const auto result=std::to_chars(bytes.data(),bytes.data()+bytes.size(),order,16);
    const auto length=static_cast<std::size_t>(result.ptr-bytes.data());
    return "45574143" "51563101"+std::string(16-length,'0')+std::string(bytes.data(),length);
}
std::string earningReceipt(std::string_view tx,std::string_view key,std::string_view hash,
    const Actor& actor,int64_t amount,int64_t at) {
    return "{\"transactionId\":"+quote(tx)+",\"idempotencyKey\":"+quote(key)+",\"requestHash\":"+quote(hash)+
        ",\"operation\":"+quote(earningOperation)+",\"status\":\"committed\",\"targetUuid\":"+quote(actor.uuid())+
        ",\"coinMinor\":"+std::to_string(amount)+",\"completedAt\":"+std::to_string(at)+"}";
}
AcquisitionEarningProof priorEarning(sqlite3* db,const Actor& actor,const AcquisitionEarningTerms& t,
    std::string_view key,std::string_view attempt,int64_t staged) {
    Statement q(db,R"SQL(
SELECT a.playerUuid,a.transactionId,a.attempt,a.stagedAt,a.completedAt,
       t.executorScope,t.idempotencyKey,t.operation,t.moduleId,t.actorUuid,t.requestId,t.status,t.resultCode,
       t.createdAt,t.payload,t.requestHash,r.requestHash,r.payload,e.transactionId,e.uuid,e.asset,e.delta,
       (SELECT count(*) FROM entries x WHERE x.transactionId=a.transactionId)
 FROM isolated_acquisition_earnings a
 LEFT JOIN transactions t ON t.transactionId=a.transactionId
 LEFT JOIN receipts r ON r.transactionId=a.transactionId
 LEFT JOIN entries e ON e.id=a.entryId
 WHERE a.legacyKey=?1
)SQL");
    q.text(1,legacyAcquisitionKey(t.order));
    const DomainRequestMetadata meta{std::string(earningModule)};
    if(!q.row()) {
        Statement collision(db,R"SQL(
SELECT 1 FROM isolated_acquisition_earnings WHERE quote=?1 OR custody=?2 OR approval=?3
 UNION ALL SELECT 1 FROM transactions WHERE moduleId='commerce' AND operation='adjust_asset' AND idempotencyKey=?4
 UNION ALL SELECT 1 FROM transactions WHERE executorScope=?5 AND actorUuid=?6 AND idempotencyKey=?7
 LIMIT 1
)SQL");
        collision.text(1,t.quote);collision.text(2,t.custody);collision.text(3,t.approval);
        collision.text(4,legacyAcquisitionKey(t.order));collision.text(5,requestScope(meta));
        collision.text(6,actor.uuid());collision.text(7,key);
        return {collision.row()?Status::Conflict:Status::NotFound};
    }
    const auto tx=q.string(1),originalAttempt=q.string(2);
    const auto stagedAt=q.integer(3),completed=q.integer(4);
    const auto payload=earningPayload(actor,t,originalAttempt,stagedAt),hash=detail::sha256(payload);
    if(q.string(0)!=actor.uuid()||q.string(14)!=payload||
       (!attempt.empty()&&(attempt!=originalAttempt||staged!=stagedAt)))return {Status::Conflict};
    auto expected=earningReceipt(tx,key,hash,actor,t.amount,completed);
    expected.pop_back();
    expected+=",\"moduleId\":"+quote(earningModule)+",\"requestId\":"+quote(originalAttempt)+"}";
    if(tx.size()!=35||!tx.starts_with("tx_")||!rewardId(std::string_view(tx).substr(3))||
       !rewardId(originalAttempt)||stagedAt<t.approvedAt||completed<stagedAt||
       eternal::sdk::acquisitionQuoteDay(completed)!=eternal::sdk::acquisitionQuoteDay(t.quotedAt)||
       q.string(5)!=requestScope(meta)||q.string(6)!=key||q.string(7)!=earningOperation||q.string(8)!=earningModule||
       q.string(9)!=actor.uuid()||q.string(10)!=originalAttempt||q.string(11)!="committed"||q.integer(12)!=0||
       q.integer(13)!=completed||q.string(15)!=hash||q.string(16)!=hash||q.string(17)!=expected||
       q.string(18)!=tx||q.string(19)!=actor.uuid()||q.string(20)!="coin"||q.integer(21)!=t.amount||q.integer(22)!=1)
        return {Status::StorageError};
    return {Status::Ok,tx,originalAttempt,stagedAt,completed};
}
}
bool Core::validAcquisitionEarningPolicy(const AcquisitionEarningPolicy& policy) {
    return earningValid(policy.terms)&&policy.cutoff>policy.terms.approvedAt&&
        policy.cutoff-policy.terms.approvedAt<=3600000&&
        eternal::sdk::acquisitionQuoteDay(policy.cutoff-1)==eternal::sdk::acquisitionQuoteDay(policy.terms.quotedAt);
}
AcquisitionEarningProof Core::acquisitionEarning(const Actor& actor,const AcquisitionEarningTerms& t,
    std::string_view attempt,int64_t staged,const AcquisitionEarningPolicy* policy,bool begin) {
    if(!earningValid(t)||actor.playerId()!="player_"+t.seller||
       (attempt.empty()?(staged!=0||begin):(!rewardId(attempt)||staged<t.approvedAt||
           eternal::sdk::acquisitionQuoteDay(staged)!=eternal::sdk::acquisitionQuoteDay(t.quotedAt))))
        return {Status::Invalid};
    const auto key=detail::sha256(fields({earningOperation,t.custody})).substr(0,32);
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;
        if(!impl_->permits(actor,Permission::MoneyRead))return {Status::PermissionDenied};
        if(!sqlite3_get_autocommit(db))return {Status::Busy};
        const auto old=priorEarning(db,actor,t,key,attempt,staged);
        if(old.status!=Status::NotFound)return old;
        if(!policy||policy->terms!=t||!validAcquisitionEarningPolicy(*policy))return {Status::PermissionDenied};
        const auto eligible=[&](std::int64_t at) {
            return at>=t.approvedAt&&at>=staged&&at<policy->cutoff&&
                eternal::sdk::acquisitionQuoteDay(at)==eternal::sdk::acquisitionQuoteDay(t.quotedAt);
        };
        const auto checked=now();if(!eligible(checked))return {Status::PermissionDenied};
        if(!begin)return {Status::NotFound};
        Transaction tx(db);
        const auto prior=priorEarning(db,actor,t,key,attempt,staged);
        if(prior.status!=Status::NotFound)return prior;
        const auto at=now();if(at<checked||!eligible(at))return {Status::PermissionDenied};
        const auto before=amount(db,actor.uuid(),Asset::Coin);
        if(before>INT64_MAX-t.amount||accountRevision(db,actor.uuid(),Asset::Coin)==INT64_MAX)
            return {Status::Overflow};
        const auto payload=earningPayload(actor,t,attempt,staged),hash=detail::sha256(payload);
        const auto txId=randomId(db);
        const DomainRequestMetadata meta{std::string(earningModule),"acquisition.isolated.credit",std::string(attempt),0};
        impl_->record(txId,key,hash,payload,earningOperation,actor,"Exact approved native custody acquisition",
                      at,meta,actor.uuid());
        writeBalance(db,actor.uuid(),Asset::Coin,before+t.amount);
        const auto entry=impl_->entry(txId,actor.uuid(),Asset::Coin,t.amount,before+t.amount,at);
        if(entry<=0)return {Status::StorageError};
        impl_->inject(FaultPoint::AfterDebit);
        Statement add(db,"INSERT INTO isolated_acquisition_earnings VALUES(?,?,?,?,?,?,?,?,?,?)");
        add.text(1,legacyAcquisitionKey(t.order));add.text(2,t.quote);add.text(3,t.custody);
        add.text(4,t.approval);add.text(5,actor.uuid());add.text(6,attempt);
        add.text(7,txId);add.number(8,entry);add.number(9,staged);add.number(10,at);add.done();
        const auto completed=impl_->complete(tx,txId,hash,earningReceipt(txId,key,hash,actor,t.amount,at),at,Status::Ok,meta);
        if(completed.status!=Status::Ok)return {completed.status};
        const auto verified=priorEarning(db,actor,t,key,attempt,staged);
        return verified.status==Status::NotFound?AcquisitionEarningProof{Status::StorageError}:verified;
    }catch(const SqlError& e){return {sqlStatus(e)};}
}

Result Core::acquisitionCreditReceipt(const Actor& approver,std::string_view orderKey,
                                      std::string_view sellerUuid,std::int64_t amount,
                                      std::string_view canonicalRequest,bool rejected) const {
    const auto seller=uuid(sellerUuid);
    if(!seller||amount<=0||orderKey.size()!=32||!textValid(orderKey,32)||
       !textValid(canonicalRequest,16384))
        return {Status::Invalid,{},false,"Invalid acquisition credit lookup"};
    std::lock_guard lock(impl_->mutex);
    try {
        if(!impl_->owns(approver)||!impl_->permits(approver,Permission::PermissionRead))
            return {Status::PermissionDenied,{},false,"Only the original acquisition Owner may read"};
        // This adjustment writes exactly one ledger entry. In the same Core
        // transaction its id was snapshotted as ledgerRevision, so verify the
        // actual coin entry by primary key without scanning ledger history.
        Statement q(impl_->db,R"SQL(
SELECT t.operation,t.moduleId,t.status,t.resultCode,t.payload,t.requestHash,t.transactionId,
       t.requestId,t.createdAt,r.requestHash,r.payload,
       json_extract(r.payload,'$.transactionId'),json_extract(r.payload,'$.requestId'),
       json_extract(r.payload,'$.createdAt'),e.transactionId,e.uuid,e.asset,e.delta,e.balanceAfter,
       json_extract(r.payload,'$.balance')
  FROM transactions t
  LEFT JOIN receipts r ON r.transactionId=t.transactionId
  LEFT JOIN entries e ON e.id=json_extract(r.payload,'$.ledgerRevision')
 WHERE t.executorScope=? AND t.actorUuid=? AND t.idempotencyKey=?
)SQL");
        q.text(1,requestScope({"commerce"}));q.text(2,approver.uuid());q.text(3,orderKey);
        if(!q.row())return {Status::NotFound,{},false,"No transaction for original acquisition key"};
        const auto outcome=rejected?Status::Overflow:Status::Ok;
        if(q.string(0)!="adjust_asset"||q.string(1)!="commerce"||q.string(4)!=canonicalRequest||
           q.string(2)!=(rejected?"rejected":"committed")||q.integer(3)!=static_cast<std::int64_t>(outcome))
            return {Status::Conflict,{},false,"Original acquisition key lacks the exact expected outcome"};
        auto payload=q.string(10);
        if(payload.empty()||q.string(5)!=detail::sha256(canonicalRequest)||q.string(5)!=q.string(9)||
           q.string(6)!=q.string(11)||q.string(7)!=q.string(12)||q.integer(8)<=0||q.integer(8)!=q.integer(13))
            return {Status::StorageError,{},false,"Original acquisition receipt continuity failed"};
        if(rejected) {
            // The receipt's ledgerRevision is a global watermark, not this
            // request's entry. A refusal must own no entries at all.
            Statement entries(impl_->db,"SELECT 1 FROM entries WHERE transactionId=? LIMIT 1");
            entries.text(1,q.string(6));
            if(entries.row())
                return {Status::StorageError,{},false,"Rejected acquisition owns a ledger entry"};
        } else if(q.string(14)!=q.string(6)||q.string(15)!=*seller||q.string(16)!="coin"||
                  q.integer(17)!=amount||q.integer(18)!=q.integer(19)){
            return {Status::StorageError,{},false,"Original acquisition ledger continuity failed"};
        }
        // EC_OK here signifies a proven lookup outcome, never a payment.
        return {Status::Ok,std::move(payload),true,{}};
    } catch(const SqlError& e) {
        return {sqlStatus(e),{},false,e.what()};
    }
}

namespace {
constexpr std::string_view lifeLedgerOp="life.checkin.ledger.v1";
constexpr std::string_view lifeLedgerModule="core.life-checkin-ledger";
constexpr std::string_view lifeLedgerReason="Ordinary Life check-in combined ledger";
bool lifeLedgerId(std::string_view value) {
    return value.size()==32&&value.find_first_not_of("0123456789abcdef")==value.npos&&
           value!="00000000000000000000000000000000";
}
bool lifeLedgerValid(const LifeCheckinLedgerIntent& f) {
    return lifeLedgerId(f.worldInstance)&&lifeLedgerId(f.claimId)&&f.planVersion==1&&
        f.serviceDay>=0&&f.baseCoinMinor>=8000&&f.baseCoinMinor<=16000&&f.baseCoinMinor%100==0&&
        (f.extraCoinMinor==0||(f.extraCoinMinor>=5000&&f.extraCoinMinor<=10000&&f.extraCoinMinor%100==0))&&
        f.reputation==10;
}
std::int64_t lifeLedgerDay(std::int64_t time) {
    constexpr std::int64_t shift=14400000,day=86400000;
    return time>0&&time<=INT64_MAX-shift?(time+shift)/day:-1;
}
std::string lifeLedgerKey(const LifeCheckinLedgerIntent& f) {
    return "life.checkin.v1/"+f.claimId+"/ledger";
}
std::string lifeLedgerPayload(const Actor& actor,const LifeCheckinLedgerIntent& f) {
    return fields({lifeLedgerOp,actor.uuid(),actor.playerId(),f.worldInstance,f.claimId,
        std::to_string(f.serviceDay),std::to_string(f.planVersion),std::to_string(f.baseCoinMinor),
        std::to_string(f.extraCoinMinor),std::to_string(f.reputation)});
}
std::string lifeLedgerReceipt(std::string_view txId,std::string_view key,std::string_view hash,
                              const Actor& actor,const LifeCheckinLedgerIntent& f,std::int64_t time) {
    return "{\"transactionId\":"+quote(txId)+",\"idempotencyKey\":"+quote(key)+
        ",\"operation\":"+quote(lifeLedgerOp)+",\"status\":\"committed\",\"requestHash\":"+quote(hash)+
        ",\"targetUuid\":"+quote(actor.uuid())+",\"worldInstance\":"+quote(f.worldInstance)+
        ",\"claimId\":"+quote(f.claimId)+",\"serviceDay\":"+std::to_string(f.serviceDay)+
        ",\"planVersion\":"+std::to_string(f.planVersion)+",\"baseCoinMinor\":"+std::to_string(f.baseCoinMinor)+
        ",\"extraCoinMinor\":"+std::to_string(f.extraCoinMinor)+",\"reputation\":"+std::to_string(f.reputation)+
        ",\"completedAt\":"+std::to_string(time)+"}";
}
LifeCheckinLedgerProof priorLifeLedger(sqlite3* db,const Actor& actor,const LifeCheckinLedgerIntent& f) {
    const DomainRequestMetadata meta{std::string(lifeLedgerModule)};
    const auto key=lifeLedgerKey(f);
    // Player/day is intentionally independent of World, so neither changing
    // saves nor a regenerated Life claim after a restore may credit twice.
    Statement q(db,R"SQL(
SELECT l.worldInstance,l.claimId,l.planVersion,l.baseCoinMinor,l.extraCoinMinor,l.reputation,
       l.transactionId,l.committedAt,t.executorScope,t.actorUuid,t.moduleId,t.operation,
       t.requestId,t.idempotencyKey,t.status,t.resultCode,t.createdAt,t.payload,t.requestHash,r.requestHash,
       r.payload,c.transactionId,c.uuid,c.asset,c.delta,p.transactionId,p.uuid,p.asset,p.delta
  FROM life_checkin_ledger l
  LEFT JOIN transactions t ON t.transactionId=l.transactionId
  LEFT JOIN receipts r ON r.transactionId=l.transactionId
  LEFT JOIN entries c ON c.id=l.coinEntryId
  LEFT JOIN entries p ON p.id=l.reputationEntryId
 WHERE l.playerUuid=? AND l.serviceDay=?
)SQL");
    q.text(1,actor.uuid());q.number(2,f.serviceDay);
    if(!q.row()) {
        Statement existing(db,"SELECT 1 FROM life_checkin_ledger WHERE claimId=? "
                              "UNION ALL SELECT 1 FROM transactions WHERE executorScope=? "
                              "AND actorUuid=? AND idempotencyKey=? LIMIT 1");
        existing.text(1,f.claimId);existing.text(2,requestScope(meta));existing.text(3,actor.uuid());
        existing.text(4,key);
        return {existing.row()?Status::Conflict:Status::NotFound};
    }
    if(q.string(0)!=f.worldInstance||q.string(1)!=f.claimId||q.integer(2)!=f.planVersion||
       q.integer(3)!=f.baseCoinMinor||q.integer(4)!=f.extraCoinMinor||q.integer(5)!=f.reputation)
        return {Status::Conflict};
    const auto txId=q.string(6);
    const auto at=q.integer(7);
    const auto payload=lifeLedgerPayload(actor,f),hash=detail::sha256(payload);
    if(txId.size()!=35||!txId.starts_with("tx_")||!lifeLedgerId(std::string_view(txId).substr(3))||
       lifeLedgerDay(at)!=f.serviceDay||q.string(8)!=requestScope(meta)||q.string(9)!=actor.uuid()||
       q.string(10)!=lifeLedgerModule||q.string(11)!=lifeLedgerOp||q.string(12)!=f.claimId||
       q.string(13)!=key||q.string(14)!="committed"||q.integer(15)!=static_cast<std::int64_t>(Status::Ok)||
       q.integer(16)!=at||q.string(17)!=payload||q.string(18)!=hash||q.string(19)!=hash||
       q.string(21)!=txId||q.string(22)!=actor.uuid()||q.string(23)!="coin"||
       q.integer(24)!=f.baseCoinMinor+f.extraCoinMinor||q.string(25)!=txId||q.string(26)!=actor.uuid()||
       q.string(27)!="reputation"||q.integer(28)!=f.reputation)return {Status::StorageError};
    auto expected=lifeLedgerReceipt(txId,key,hash,actor,f,at);
    // Core::complete appends these two fields to the exact stored receipt.
    expected.pop_back();
    expected+=",\"moduleId\":"+quote(lifeLedgerModule)+",\"requestId\":"+quote(f.claimId)+"}";
    if(q.string(20)!=expected)return {Status::StorageError};
    return {Status::Ok,txId,at,true};
}
} // namespace

LifeCheckinLedgerProof Core::readLifeCheckinLedger(const Actor& actor,const LifeCheckinLedgerIntent& f) const {
    if(!lifeLedgerValid(f))return {Status::Invalid};
    std::lock_guard lock(impl_->mutex);
    try {
        if(!authenticated(impl_->db,actor))return {Status::PermissionDenied};
        return priorLifeLedger(impl_->db,actor,f);
    } catch(const SqlError& e) {return {sqlStatus(e)};}
}

LifeCheckinLedgerProof Core::settleLifeCheckinLedger(const Actor& actor,const LifeCheckinLedgerIntent& f) {
    if(!lifeLedgerValid(f))return {Status::Invalid};
    std::lock_guard lock(impl_->mutex);
    auto* db=impl_->db;
    try {
        Transaction tx(db);
        if(!authenticated(db,actor))return {Status::PermissionDenied};
        const auto time=now();
        if(lifeLedgerDay(time)!=f.serviceDay)return {Status::Conflict};
        auto proof=priorLifeLedger(db,actor,f);
        if(proof.status!=Status::NotFound) {
            if(proof.status==Status::Ok)tx.commit();
            return proof;
        }
        const auto coin=f.baseCoinMinor+f.extraCoinMinor;
        const auto oldCoin=amount(db,actor.uuid(),Asset::Coin);
        const auto oldRep=amount(db,actor.uuid(),Asset::Reputation);
        if(oldCoin>INT64_MAX-coin||oldRep>INT64_MAX-f.reputation||
           accountRevision(db,actor.uuid(),Asset::Coin)==INT64_MAX||
           accountRevision(db,actor.uuid(),Asset::Reputation)==INT64_MAX)return {Status::Overflow};
        const auto key=lifeLedgerKey(f),payload=lifeLedgerPayload(actor,f),hash=detail::sha256(payload);
        std::uint64_t revision{};
        {
            Statement q(db,"SELECT permissionRevision FROM players WHERE uuid=?");
            q.text(1,actor.uuid());
            if(!q.row()||q.integer(0)<=0)return {Status::StorageError};
            revision=static_cast<std::uint64_t>(q.integer(0));
        }
        const DomainRequestMetadata meta{std::string(lifeLedgerModule),std::string(lifeLedgerOp),f.claimId,revision};
        const auto txId=randomId(db);
        impl_->record(txId,key,hash,payload,lifeLedgerOp,actor,lifeLedgerReason,time,meta,actor.uuid());
        writeBalance(db,actor.uuid(),Asset::Coin,oldCoin+coin);
        const auto coinEntry=impl_->entry(txId,actor.uuid(),Asset::Coin,coin,oldCoin+coin,time);
        impl_->inject(FaultPoint::AfterDebit); // Both credits roll back if interrupted here.
        writeBalance(db,actor.uuid(),Asset::Reputation,oldRep+f.reputation);
        const auto repEntry=impl_->entry(txId,actor.uuid(),Asset::Reputation,f.reputation,oldRep+f.reputation,time);
        Statement save(db,R"SQL(
INSERT INTO life_checkin_ledger(playerUuid,serviceDay,worldInstance,claimId,planVersion,baseCoinMinor,
       extraCoinMinor,reputation,transactionId,coinEntryId,reputationEntryId,committedAt)
VALUES(?,?,?,?,?,?,?,?,?,?,?,?)
)SQL");
        save.text(1,actor.uuid());save.number(2,f.serviceDay);save.text(3,f.worldInstance);
        save.text(4,f.claimId);save.number(5,f.planVersion);save.number(6,f.baseCoinMinor);
        save.number(7,f.extraCoinMinor);save.number(8,f.reputation);save.text(9,txId);
        save.number(10,coinEntry);save.number(11,repEntry);save.number(12,time);save.done();
        const auto final=impl_->complete(tx,txId,hash,lifeLedgerReceipt(txId,key,hash,actor,f,time),
                                          time,Status::Ok,meta);
        if(final.status!=Status::Ok)return {final.status};
        return {Status::Ok,txId,time,false};
    } catch(const SqlError& e) {return {sqlStatus(e)};}
}

namespace {
constexpr std::int64_t starterSilver=30000; // 300 liang, plan v1 only.
constexpr std::string_view starterSilverOp="life.starter.silver.v1";
constexpr std::string_view starterSilverModule="core.life-starter-silver";
constexpr std::string_view starterSilverReason="Verified first-join starter silver";
std::string starterSilverKey(const StarterSilverIntent& f) {
    return "life.starter.v1/"+f.claimId+"/silver";
}
std::string starterSilverPayload(const Actor& actor,const StarterSilverIntent& f) {
    return fields({starterSilverOp,actor.uuid(),actor.playerId(),f.worldInstance,f.claimId,"1","30000"});
}
std::string starterSilverReceipt(std::string_view txId,std::string_view key,std::string_view hash,
                                 const Actor& actor,const StarterSilverIntent& f,std::int64_t at) {
    return "{\"transactionId\":"+quote(txId)+",\"idempotencyKey\":"+quote(key)+
           ",\"operation\":"+quote(starterSilverOp)+",\"status\":\"committed\",\"requestHash\":"+quote(hash)+
           ",\"targetUuid\":"+quote(actor.uuid())+",\"worldInstance\":"+quote(f.worldInstance)+
           ",\"claimId\":"+quote(f.claimId)+",\"planVersion\":1,\"coinMinor\":30000,\"completedAt\":"+std::to_string(at)+"}";
}
StarterSilverProof priorStarterSilver(sqlite3* db,const Actor& actor,const StarterSilverIntent& f) {
    const DomainRequestMetadata meta{std::string(starterSilverModule)};
    const auto key=starterSilverKey(f);
    Statement q(db,R"SQL(
SELECT s.worldInstance,s.claimId,s.transactionId,s.committedAt,t.executorScope,t.actorUuid,t.moduleId,
       t.operation,t.requestId,t.idempotencyKey,t.status,t.resultCode,t.createdAt,t.payload,t.requestHash,
       r.requestHash,r.payload,e.transactionId,e.uuid,e.asset,e.delta,
       (SELECT count(*) FROM entries x WHERE x.transactionId=s.transactionId)
 FROM life_starter_silver s
 LEFT JOIN transactions t ON t.transactionId=s.transactionId
 LEFT JOIN receipts r ON r.transactionId=s.transactionId
 LEFT JOIN entries e ON e.id=s.entryId WHERE s.playerUuid=?
)SQL");
    q.text(1,actor.uuid());
    if(!q.row()) {
        Statement existing(db,"SELECT 1 FROM life_starter_silver WHERE claimId=? "
                              "UNION ALL SELECT 1 FROM transactions WHERE executorScope=? "
                              "AND (actorUuid=? OR idempotencyKey=?) LIMIT 1");
        existing.text(1,f.claimId);existing.text(2,requestScope(meta));existing.text(3,actor.uuid());
        existing.text(4,key);
        return {existing.row()?Status::Conflict:Status::NotFound};
    }
    if(q.string(0)!=f.worldInstance||q.string(1)!=f.claimId)return {Status::Conflict};
    const auto txId=q.string(2);
    const auto at=q.integer(3);
    const auto payload=starterSilverPayload(actor,f),hash=detail::sha256(payload);
    if(txId.size()!=35||!txId.starts_with("tx_")||!lifeLedgerId(std::string_view(txId).substr(3))||
       at<=0||q.string(4)!=requestScope(meta)||q.string(5)!=actor.uuid()||
       q.string(6)!=starterSilverModule||q.string(7)!=starterSilverOp||q.string(8)!=f.claimId||
       q.string(9)!=key||q.string(10)!="committed"||q.integer(11)!=static_cast<std::int64_t>(Status::Ok)||
       q.integer(12)!=at||q.string(13)!=payload||q.string(14)!=hash||q.string(15)!=hash||
       q.string(17)!=txId||q.string(18)!=actor.uuid()||q.string(19)!="coin"||
       q.integer(20)!=starterSilver||q.integer(21)!=1)return {Status::StorageError};
    auto receipt=starterSilverReceipt(txId,key,hash,actor,f,at);
    receipt.pop_back();
    receipt+=",\"moduleId\":"+quote(starterSilverModule)+",\"requestId\":"+quote(f.claimId)+"}";
    if(q.string(16)!=receipt)return {Status::StorageError};
    return {Status::Ok,txId,at,true};
}
} // namespace

StarterSilverProof Core::readStarterSilver(const Actor& actor,const StarterSilverIntent& f) const {
    if(!lifeLedgerId(f.worldInstance)||!lifeLedgerId(f.claimId))return {Status::Invalid};
    std::lock_guard lock(impl_->mutex);
    try {
        if(!authenticated(impl_->db,actor))return {Status::PermissionDenied};
        return priorStarterSilver(impl_->db,actor,f);
    }catch(const SqlError& e){return {sqlStatus(e)};}
}

StarterSilverProof Core::settleStarterSilver(const Actor& actor,const StarterSilverIntent& f) {
    if(!lifeLedgerId(f.worldInstance)||!lifeLedgerId(f.claimId))return {Status::Invalid};
    std::lock_guard lock(impl_->mutex);
    auto* db=impl_->db;
    try {
        Transaction tx(db);
        if(!authenticated(db,actor))return {Status::PermissionDenied};
        const auto prior=priorStarterSilver(db,actor,f);
        if(prior.status!=Status::NotFound)return prior;
        const auto at=now();
        const auto old=amount(db,actor.uuid(),Asset::Coin);
        if(at<=0)return {Status::StorageError};
        if(old>INT64_MAX-starterSilver||accountRevision(db,actor.uuid(),Asset::Coin)==INT64_MAX)
            return {Status::Overflow};
        std::uint64_t revision{};
        {
            Statement q(db,"SELECT permissionRevision FROM players WHERE uuid=?");
            q.text(1,actor.uuid());
            if(!q.row()||q.integer(0)<=0)return {Status::StorageError};
            revision=static_cast<std::uint64_t>(q.integer(0));
        }
        const auto key=starterSilverKey(f),payload=starterSilverPayload(actor,f),hash=detail::sha256(payload);
        const auto txId=randomId(db);
        const DomainRequestMetadata meta{std::string(starterSilverModule),std::string(starterSilverOp),f.claimId,revision};
        impl_->record(txId,key,hash,payload,starterSilverOp,actor,starterSilverReason,at,meta,actor.uuid());
        writeBalance(db,actor.uuid(),Asset::Coin,old+starterSilver);
        const auto entry=impl_->entry(txId,actor.uuid(),Asset::Coin,starterSilver,old+starterSilver,at);
        impl_->inject(FaultPoint::AfterDebit);
        Statement save(db,"INSERT INTO life_starter_silver(playerUuid,worldInstance,claimId,transactionId,entryId,committedAt) "
                          "VALUES(?,?,?,?,?,?)");
        save.text(1,actor.uuid());save.text(2,f.worldInstance);save.text(3,f.claimId);
        save.text(4,txId);save.number(5,entry);save.number(6,at);save.done();
        const auto final=impl_->complete(tx,txId,hash,starterSilverReceipt(txId,key,hash,actor,f,at),at,Status::Ok,meta);
        return final.status==Status::Ok?StarterSilverProof{Status::Ok,txId,at,false}:StarterSilverProof{final.status};
    }catch(const SqlError& e){return {sqlStatus(e)};}
}

namespace {
constexpr std::int64_t makeupFeeMinor=15000;
constexpr std::string_view makeupFeeOperation="life.makeup.fee.v1";
constexpr std::string_view makeupFeeModule="core.life-makeup-fee";
constexpr std::int64_t makeupServiceDay(std::int64_t at) {
    return at>=259200000&&at<=rewardDateLimit?(at+14400000)/86400000:-1;
}
bool makeupFeeHash(std::string_view value) {
    return value.size()==64&&value.find_first_not_of("0123456789abcdef")==value.npos&&
        value.find_first_not_of('0')!=value.npos;
}
bool makeupFeeEligible(const MakeupFeeIntent& f,std::int64_t day) {
    return day>f.missedDay&&day-f.missedDay<=7&&day>=f.reservedDay&&day>=f.firstDay&&day<f.endDay;
}
bool validMakeupFeeIntent(const MakeupFeeIntent& f) {
    return f.planVersion==1&&rewardId(f.world)&&rewardId(f.reservation)&&f.missedDay>=0&&
        f.missedDay<=2932896&&f.reservedDay>=0&&f.reservedDay==makeupServiceDay(f.reservedAt)&&
        f.approvalId>0&&f.approvedAt>0&&f.approvedAt<=f.reservedAt&&f.firstDay>=0&&
        f.firstDay<=f.reservedDay&&f.endDay>f.firstDay&&f.endDay-f.firstDay<=31&&
        makeupFeeEligible(f,f.reservedDay)&&f.expectedUpper>=127500&&f.expectedUpper<150000&&
        makeupFeeHash(f.scopeDigest)&&makeupFeeHash(f.systemSnapshot)&&makeupFeeHash(f.assessmentHash);
}
std::string makeupFeeTerms(const Actor& actor,const MakeupFeeIntent& f) {
    return fields({makeupFeeOperation,actor.uuid(),actor.playerId(),f.world,f.reservation,
        std::to_string(f.missedDay),std::to_string(f.reservedAt),std::to_string(f.reservedDay),
        std::to_string(f.approvalId),std::to_string(f.approvedAt),std::to_string(f.firstDay),std::to_string(f.endDay),
        std::to_string(f.expectedUpper),f.scopeDigest,f.systemSnapshot,f.assessmentHash,"1","15000"});
}
std::string makeupFeeReceipt(std::string_view tx,std::string_view order,std::string_view hash,
                             const Actor& actor,const MakeupFeeIntent& f,std::int64_t when,std::int64_t after) {
    return "{\"transactionId\":"+quote(tx)+",\"idempotencyKey\":"+quote(order)+",\"operation\":"+quote(makeupFeeOperation)+
        ",\"status\":\"committed\",\"requestHash\":"+quote(hash)+",\"targetUuid\":"+quote(actor.uuid())+
        ",\"reservationId\":"+quote(f.reservation)+",\"missedDay\":"+std::to_string(f.missedDay)+
        ",\"chargedDay\":"+std::to_string(makeupServiceDay(when))+",\"feeMinor\":15000,\"coinAfter\":"+
        std::to_string(after)+",\"completedAt\":"+std::to_string(when)+"}";
}
MakeupFeeProof priorMakeupFee(sqlite3* db,const Actor& actor,const MakeupFeeIntent& f,
                             std::string_view order,std::string_view terms,std::string_view hash) {
    const DomainRequestMetadata meta{std::string(makeupFeeModule)};
    Statement q(db,R"SQL(
SELECT h.playerUuid,h.missedDay,h.worldId,h.reservationId,h.orderId,h.transactionId,
       h.entryId,h.termsHash,h.chargedDay,h.committedAt,h.coinAfter,
       t.executorScope,t.actorUuid,t.moduleId,t.operation,t.requestId,t.idempotencyKey,
       t.status,t.resultCode,t.createdAt,t.updatedAt,t.payload,t.requestHash,r.requestHash,r.payload
  FROM life_makeup_fees h LEFT JOIN transactions t ON t.transactionId=h.transactionId
  LEFT JOIN receipts r ON r.transactionId=h.transactionId
 WHERE (h.playerUuid=? AND h.missedDay=?) OR h.reservationId=? LIMIT 2
)SQL");
    q.text(1,actor.uuid());q.number(2,f.missedDay);q.text(3,f.reservation);
    if(!q.row()){
        Statement orphan(db,"SELECT 1 FROM transactions WHERE executorScope=? AND actorUuid=? AND idempotencyKey=?");
        orphan.text(1,requestScope(meta));orphan.text(2,actor.uuid());orphan.text(3,order);
        return {orphan.row()?Status::StorageError:Status::NotFound};
    }
    if(q.string(0)!=actor.uuid()||q.integer(1)!=f.missedDay||q.string(2)!=f.world||
       q.string(3)!=f.reservation||q.string(7)!=hash)return {Status::Conflict};
    const auto tx=q.string(5);
    const auto entry=q.integer(6),day=q.integer(8),at=q.integer(9),after=q.integer(10);
    auto receipt=makeupFeeReceipt(tx,order,hash,actor,f,at,after);
    receipt.pop_back();
    receipt+=",\"moduleId\":"+quote(makeupFeeModule)+",\"requestId\":"+quote(order)+"}";
    if(q.string(4)!=order||!std::string_view(tx).starts_with("tx_")||!rewardId(std::string_view(tx).substr(3))||
       entry<=0||after<0||after>INT64_MAX-makeupFeeMinor||at<f.reservedAt||makeupServiceDay(at)!=day||
       !makeupFeeEligible(f,day)||q.string(11)!=requestScope(meta)||q.string(12)!=actor.uuid()||
       q.string(13)!=makeupFeeModule||q.string(14)!=makeupFeeOperation||q.string(15)!=order||q.string(16)!=order||
       q.string(17)!="committed"||q.integer(18)!=static_cast<std::int64_t>(Status::Ok)||
       q.integer(19)!=at||q.integer(20)!=at||q.string(21)!=terms||q.string(22)!=hash||
       q.string(23)!=hash||q.string(24)!=receipt||q.row())return {Status::StorageError};
    Statement leg(db,"SELECT id,uuid,asset,delta,balanceAfter FROM entries WHERE transactionId=? LIMIT 2");
    leg.text(1,tx);
    if(!leg.row()||leg.integer(0)!=entry||leg.string(1)!=actor.uuid()||leg.string(2)!="coin"||
       leg.integer(3)!=-makeupFeeMinor||leg.integer(4)!=after||leg.row())return {Status::StorageError};
    return {Status::Ok,std::string(order),tx,day,after,at,true};
}
} // namespace
MakeupXpPermitProof Core::makeupXpPermit(const Actor& actor,const MakeupXpPermitIntent& x,bool admit) {
    constexpr std::int64_t lease=15000,maxTime=253402271999999LL;
    if(!validMakeupFeeIntent(x.fee)||!rewardId(x.feeOrder)||!rewardId(x.feeReceipt)||!rewardId(x.attempt)||
       x.feeOrder==x.feeReceipt||x.feeCommittedAt<x.fee.reservedAt||x.frozenAt<x.feeCommittedAt||
       x.stagedAt<x.frozenAt||x.stagedAt>maxTime||x.chargedDay!=makeupServiceDay(x.feeCommittedAt)||
       x.xp<60||x.xp>120||x.before<0||x.before>1000000000-x.xp)return {Status::Invalid};
    const auto order=detail::sha256(fields({makeupFeeOperation,actor.playerId(),std::to_string(x.fee.missedDay)})).substr(0,32);
    if(order!=x.feeOrder)return {Status::Conflict};
    const auto feeTerms=makeupFeeTerms(actor,x.fee),feeHash=detail::sha256(feeTerms);
    const auto canonical=fields({"life.makeup.xp.v1",actor.uuid(),actor.playerId(),x.fee.world,x.fee.reservation,
        std::to_string(x.fee.missedDay),x.feeOrder,x.feeReceipt,feeHash,std::to_string(x.frozenAt),x.attempt,
        std::to_string(x.stagedAt),std::to_string(x.before),std::to_string(x.xp)});
    const auto permit=detail::sha256(canonical).substr(0,32);
    if(!rewardId(permit))return {Status::StorageError};
    const auto seal=[&](std::int64_t issued,std::int64_t expiry){
        return detail::sha256(fields({canonical,permit,std::to_string(issued),std::to_string(expiry)}));
    };
    const auto verifiedFee=[&](sqlite3* db)->Status {
        const auto fee=priorMakeupFee(db,actor,x.fee,order,feeTerms,feeHash);
        if(fee.status!=Status::Ok)return fee.status;
        if(!fee.replayed||fee.order!=x.feeOrder||fee.transaction!="tx_"+x.feeReceipt||
           fee.chargedDay!=x.chargedDay||fee.committedAt!=x.feeCommittedAt)return Status::Conflict;
        const auto source=eternal::sdk::decodeOriginalMakeupV1(std::string_view(fee.transaction).substr(3));
        return source&&source->xp==x.xp?Status::Ok:Status::Conflict;
    };
    const auto prior=[&](sqlite3* db)->MakeupXpPermitProof {
        Statement q(db,R"SQL(
SELECT playerUuid,missedDay,worldId,reservationId,feeOrder,feeTransaction,frozenAt,attemptId,permitId,amount,
       beforeXp,stagedAt,issuedAt,expiresAt,termsHash
 FROM life_makeup_xp_permits WHERE (playerUuid=? AND missedDay=?) OR reservationId=?
 OR feeTransaction=? OR attemptId=? LIMIT 2
)SQL");
        q.text(1,actor.uuid());q.number(2,x.fee.missedDay);q.text(3,x.fee.reservation);
        q.text(4,"tx_"+x.feeReceipt);q.text(5,x.attempt);
        if(!q.row())return {Status::NotFound};
        const auto issued=q.integer(12),expires=q.integer(13);
        if(q.string(0)!=actor.uuid()||q.integer(1)!=x.fee.missedDay||q.string(2)!=x.fee.world||
           q.string(3)!=x.fee.reservation||q.string(4)!=x.feeOrder||q.string(5)!="tx_"+x.feeReceipt||
           q.integer(6)!=x.frozenAt||q.string(7)!=x.attempt||q.integer(9)!=x.xp||
           q.integer(10)!=x.before||q.integer(11)!=x.stagedAt)return {Status::Conflict};
        if(q.string(8)!=permit||issued<x.stagedAt||issued-x.stagedAt>lease||issued>maxTime-lease||
           expires!=issued+lease||q.string(14)!=seal(issued,expires)||q.row())return {Status::StorageError};
        return {Status::Ok,permit,issued,expires,false};
    };
    std::lock_guard lock(impl_->mutex);
    auto* db=impl_->db;
    try {
        if(!authenticated(db,actor)||!impl_->permits(actor,Permission::MoneyRead))return {Status::PermissionDenied};
        if(!sqlite3_get_autocommit(db))return {Status::Busy};
        if(const auto fee=verifiedFee(db);fee!=Status::Ok)return {fee};
        const auto existing=prior(db);
        if(existing.status!=Status::NotFound||!admit)
            return admit&&existing.status==Status::Ok?MakeupXpPermitProof{Status::Conflict}:existing;
        Transaction tx(db);
        if(const auto fee=verifiedFee(db);fee!=Status::Ok)return {fee};
        const auto locked=prior(db);
        if(locked.status!=Status::NotFound)
            return locked.status==Status::Ok?MakeupXpPermitProof{Status::Conflict}:locked;
        const auto issued=now();
        if(issued<x.stagedAt||issued-x.stagedAt>lease||issued>maxTime-lease)return {Status::PermissionDenied};
        const auto expires=issued+lease;
        Statement pin(db,R"SQL(
INSERT INTO life_makeup_xp_permits(playerUuid,missedDay,worldId,reservationId,feeOrder,feeTransaction,frozenAt,
 attemptId,permitId,amount,beforeXp,stagedAt,issuedAt,expiresAt,termsHash) VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?,?)
)SQL");
        pin.text(1,actor.uuid());pin.number(2,x.fee.missedDay);pin.text(3,x.fee.world);pin.text(4,x.fee.reservation);
        pin.text(5,x.feeOrder);pin.text(6,"tx_"+x.feeReceipt);pin.number(7,x.frozenAt);pin.text(8,x.attempt);
        pin.text(9,permit);pin.number(10,x.xp);pin.number(11,x.before);pin.number(12,x.stagedAt);
        pin.number(13,issued);pin.number(14,expires);pin.text(15,seal(issued,expires));pin.done();
        tx.commit();
        return {Status::Ok,permit,issued,expires,true};
    }catch(const SqlError& e){return {sqlStatus(e)};}
}
MakeupFeeProof Core::makeupFee(const Actor& actor,const MakeupFeeIntent& f,std::optional<MakeupFeeAdmission> admission,
                              bool preflight) {
    if(!validMakeupFeeIntent(f)||(preflight&&!admission))return {Status::Invalid};
    const auto order=detail::sha256(fields({makeupFeeOperation,actor.playerId(),std::to_string(f.missedDay)})).substr(0,32);
    if(!rewardId(order))return {Status::StorageError};
    const auto terms=makeupFeeTerms(actor,f),hash=detail::sha256(terms);
    std::lock_guard lock(impl_->mutex);
    auto* db=impl_->db;
    try{
        if(!authenticated(db,actor)||!impl_->permits(actor,Permission::MoneyRead))return {Status::PermissionDenied};
        if(!sqlite3_get_autocommit(db))return {Status::Busy};
        const auto prior=priorMakeupFee(db,actor,f,order,terms,hash);
        if(prior.status!=Status::NotFound||!admission)return prior;
        if(!impl_->permits(actor,Permission::ReputationRead))return {Status::PermissionDenied};
        constexpr auto maxOriginalCoin=[]() -> std::int64_t {
            std::int64_t maxExtra=0;
            for(const auto& branch:eternal::sdk::checkinV1Drops)
                if(branch.id.empty())maxExtra=std::max<std::int64_t>(maxExtra,100LL*branch.max);
            return 100LL*eternal::sdk::checkinV1BaseMax+maxExtra;
        }();
        const auto checkWallet=[&](std::int64_t current) {
            if(current<makeupFeeMinor)return Status::InsufficientFunds;
            // Even an undisclosed maximum draw must fit after the fixed fee.
            // Coin needs room for two write revisions, reputation for one.
            if(current-makeupFeeMinor>INT64_MAX-maxOriginalCoin||
               amount(db,actor.uuid(),Asset::Reputation)>INT64_MAX-eternal::sdk::checkinV1Reputation||
               accountRevision(db,actor.uuid(),Asset::Coin)>=INT64_MAX-1||
               accountRevision(db,actor.uuid(),Asset::Reputation)==INT64_MAX)return Status::Overflow;
            return Status::Ok;
        };
        const auto first=now();
        const auto fresh=[&](std::int64_t now){
            return makeupServiceDay(now)==admission->day&&makeupFeeEligible(f,admission->day)&&
                makeupServiceDay(admission->verifiedAt)==admission->day&&admission->verifiedAt>=f.reservedAt&&
                now>=admission->verifiedAt&&now-admission->verifiedAt<=5000;
        };
        if(!fresh(first))return {Status::PermissionDenied};
        if(preflight) {
            const auto funds=amount(db,actor.uuid(),Asset::Coin);
            if(const auto fit=checkWallet(funds);fit!=Status::Ok)return {fit};
            return {Status::Ok,{},{},admission->day,funds,0,false,true};
        }
        Transaction tx(db);
        const auto locked=priorMakeupFee(db,actor,f,order,terms,hash);
        if(locked.status!=Status::NotFound)return locked;
        // A fresh service-day check under the write lock: lock contention must
        // not authorize yesterday's review at today's new day boundary.
        const auto at=now();
        if(at<first||!fresh(at))return {Status::PermissionDenied};
        const auto old=amount(db,actor.uuid(),Asset::Coin);
        if(const auto fit=checkWallet(old);fit!=Status::Ok)return {fit};
        const auto after=old-makeupFeeMinor;
        std::uint64_t permissionRevision{};
        {
            Statement revision(db,"SELECT permissionRevision FROM players WHERE uuid=?");
            revision.text(1,actor.uuid());
            if(!revision.row()||revision.integer(0)<=0)return {Status::StorageError};
            permissionRevision=static_cast<std::uint64_t>(revision.integer(0));
        }
        const DomainRequestMetadata meta{std::string(makeupFeeModule),std::string(makeupFeeOperation),order,permissionRevision};
        const auto txId=randomId(db);
        impl_->record(txId,order,hash,terms,makeupFeeOperation,actor,"Fixed fee for exact historical makeup",at,meta,actor.uuid());
        writeBalance(db,actor.uuid(),Asset::Coin,after);
        const auto entry=impl_->entry(txId,actor.uuid(),Asset::Coin,-makeupFeeMinor,after,at);
        if(entry<=0)return {Status::StorageError};
        impl_->inject(FaultPoint::AfterDebit);
        Statement save(db,"INSERT INTO life_makeup_fees(playerUuid,missedDay,worldId,reservationId,orderId,transactionId,"
                          "entryId,termsHash,chargedDay,committedAt,coinAfter) VALUES(?,?,?,?,?,?,?,?,?,?,?)");
        save.text(1,actor.uuid());save.number(2,f.missedDay);save.text(3,f.world);save.text(4,f.reservation);
        save.text(5,order);save.text(6,txId);save.number(7,entry);save.text(8,hash);
        save.number(9,admission->day);save.number(10,at);save.number(11,after);save.done();
        const auto committed=impl_->complete(tx,txId,hash,makeupFeeReceipt(txId,order,hash,actor,f,at,after),at,Status::Ok,meta);
        return committed.status==Status::Ok?MakeupFeeProof{Status::Ok,order,txId,admission->day,after,at,false}:
            MakeupFeeProof{committed.status};
    }catch(const SqlError& e){return {sqlStatus(e)};}
}

namespace {
constexpr std::string_view paidTitleOperation="life.title.purchase.v1";
constexpr std::string_view paidTitleModule="core.life-paid-title";
using eternal::life::paid_titles::Rank;

std::string paidTitleTerms(const Actor& actor,std::string_view world,const Rank& rank) {
    return fields({paidTitleOperation,actor.uuid(),actor.playerId(),world,std::to_string(rank.id),
        std::to_string(rank.reputation),std::to_string(rank.coinMinor)});
}
std::string paidTitleReceipt(std::string_view tx,std::string_view order,std::string_view hash,
    const Actor& actor,std::string_view world,const Rank& rank,std::int64_t rep,std::int64_t coinAfter,
    std::int64_t at) {
    return "{\"transactionId\":"+quote(tx)+",\"idempotencyKey\":"+quote(order)+
        ",\"operation\":"+quote(paidTitleOperation)+",\"status\":\"committed\",\"requestHash\":"+quote(hash)+
        ",\"targetUuid\":"+quote(actor.uuid())+",\"worldInstance\":"+quote(world)+
        ",\"rank\":"+std::to_string(rank.id)+",\"reputationRequired\":"+std::to_string(rank.reputation)+
        ",\"reputationAtPurchase\":"+std::to_string(rep)+",\"priceMinor\":"+std::to_string(rank.coinMinor)+
        ",\"coinAfter\":"+std::to_string(coinAfter)+",\"completedAt\":"+std::to_string(at)+"}";
}
PaidTitleProof priorPaidTitle(sqlite3* db,const Actor& actor,std::string_view world,const Rank& rank,
    std::string_view order,std::string_view terms,std::string_view hash,std::int64_t now) {
    const DomainRequestMetadata meta{std::string(paidTitleModule)};
    Statement q(db,R"SQL(
SELECT h.worldId,h.orderId,h.transactionId,h.entryId,h.termsHash,h.reputationAtPurchase,h.coinAfter,h.committedAt,
       t.executorScope,t.actorUuid,t.moduleId,t.operation,t.requestId,t.idempotencyKey,t.status,t.resultCode,
       t.createdAt,t.updatedAt,t.payload,t.requestHash,r.requestHash,r.payload,t.permissionRevision
  FROM life_paid_titles h LEFT JOIN transactions t ON t.transactionId=h.transactionId
  LEFT JOIN receipts r ON r.transactionId=h.transactionId WHERE h.playerUuid=? AND h.rank=?
)SQL");
    q.text(1,actor.uuid());q.number(2,rank.id);
    if(!q.row()) {
        Statement orphan(db,"SELECT 1 FROM transactions WHERE executorScope=? AND actorUuid=? AND idempotencyKey=?");
        orphan.text(1,requestScope(meta));orphan.text(2,actor.uuid());orphan.text(3,order);
        return {orphan.row()?Status::StorageError:Status::NotFound};
    }
    // Another world bound to this same Core DB does not charge a second time.
    if(q.string(0)!=world)return {Status::Conflict};
    const auto tx=q.string(2);
    const auto entry=q.integer(3),rep=q.integer(5),coin=q.integer(6),at=q.integer(7);
    auto receipt=paidTitleReceipt(tx,order,hash,actor,world,rank,rep,coin,at);
    receipt.pop_back();
    receipt+=",\"moduleId\":"+quote(paidTitleModule)+",\"requestId\":"+quote(order)+"}";
    if(q.string(1)!=order || !std::string_view(tx).starts_with("tx_") ||
       !rewardId(std::string_view(tx).substr(3)) || entry<=0 || q.string(4)!=hash ||
       rep<rank.reputation || coin<0 || coin>INT64_MAX-rank.coinMinor || at<259200000 || at>now ||
       q.string(8)!=requestScope(meta)||q.string(9)!=actor.uuid()||q.string(10)!=paidTitleModule||
       q.string(11)!=paidTitleOperation||q.string(12)!=order||q.string(13)!=order||q.string(14)!="committed"||
       q.integer(15)!=static_cast<std::int64_t>(Status::Ok)||q.integer(16)!=at||q.integer(17)!=at||
       q.string(18)!=terms||q.string(19)!=hash||q.string(20)!=hash||q.string(21)!=receipt||q.integer(22)<=0||q.row())
        return {Status::StorageError};
    Statement leg(db,"SELECT id,uuid,asset,delta,balanceAfter FROM entries WHERE transactionId=? LIMIT 2");
    leg.text(1,tx);
    if(!leg.row()||leg.integer(0)!=entry||leg.string(1)!=actor.uuid()||leg.string(2)!="coin"||
       leg.integer(3)!=-rank.coinMinor||leg.integer(4)!=coin||leg.row())return {Status::StorageError};
    return {Status::Ok,std::string(order),tx,at,true};
}
} // namespace

PaidTitleProof Core::paidTitle(const Actor& actor,std::string_view world,std::uint32_t id,bool buy) {
    const auto* rank=eternal::life::paid_titles::find(id);
    if(!rank||!rewardId(world))return {Status::Invalid};
    const auto order=detail::sha256(fields({paidTitleOperation,actor.playerId(),std::to_string(id)})).substr(0,32);
    if(!rewardId(order))return {Status::StorageError};
    const auto terms=paidTitleTerms(actor,world,*rank),hash=detail::sha256(terms);
    std::lock_guard lock(impl_->mutex);
    auto* db=impl_->db;
    try {
        const auto ownsSession=[&]{
            return authenticated(db,actor)&&impl_->permits(actor,Permission::MoneyRead);
        };
        if(!ownsSession())return {Status::PermissionDenied};
        if(!sqlite3_get_autocommit(db))return {Status::Busy};
        const auto prior=priorPaidTitle(db,actor,world,*rank,order,terms,hash,now());
        if(prior.status!=Status::NotFound||!buy)return prior;
        Transaction tx(db);
        const auto at=now();
        if(at<259200000||at>rewardDateLimit)return {Status::Invalid};
        if(!ownsSession()||!impl_->permits(actor,Permission::ReputationRead))return {Status::PermissionDenied};
        const auto locked=priorPaidTitle(db,actor,world,*rank,order,terms,hash,at);
        if(locked.status!=Status::NotFound)return locked;
        const auto rep=amount(db,actor.uuid(),Asset::Reputation);
        if(rep<rank->reputation)return {Status::PermissionDenied};
        const auto before=amount(db,actor.uuid(),Asset::Coin);
        if(before<rank->coinMinor)return {Status::InsufficientFunds};
        if(accountRevision(db,actor.uuid(),Asset::Coin)==INT64_MAX)return {Status::Overflow};
        const auto after=before-rank->coinMinor;
        std::uint64_t permissionRevision{};
        {
            Statement revision(db,"SELECT permissionRevision FROM players WHERE uuid=?");
            revision.text(1,actor.uuid());
            if(!revision.row()||revision.integer(0)<=0)return {Status::StorageError};
            permissionRevision=static_cast<std::uint64_t>(revision.integer(0));
        }
        const DomainRequestMetadata meta{std::string(paidTitleModule),std::string(paidTitleOperation),order,permissionRevision};
        const auto txId=randomId(db);
        impl_->record(txId,order,hash,terms,paidTitleOperation,actor,"Fixed permanent title purchase",at,meta,actor.uuid());
        writeBalance(db,actor.uuid(),Asset::Coin,after);
        const auto entry=impl_->entry(txId,actor.uuid(),Asset::Coin,-rank->coinMinor,after,at);
        if(entry<=0)return {Status::StorageError};
        impl_->inject(FaultPoint::AfterDebit);
        Statement save(db,"INSERT INTO life_paid_titles(playerUuid,rank,worldId,orderId,transactionId,entryId,termsHash,"
                          "reputationAtPurchase,coinAfter,committedAt) VALUES(?,?,?,?,?,?,?,?,?,?)");
        save.text(1,actor.uuid());save.number(2,id);save.text(3,world);save.text(4,order);save.text(5,txId);
        save.number(6,entry);save.text(7,hash);save.number(8,rep);save.number(9,after);save.number(10,at);save.done();
        const auto done=impl_->complete(tx,txId,hash,paidTitleReceipt(txId,order,hash,actor,world,*rank,rep,after,at),
                                        at,Status::Ok,meta);
        return done.status==Status::Ok?PaidTitleProof{Status::Ok,order,txId,at,false}:PaidTitleProof{done.status};
    } catch(const SqlError& e){return {sqlStatus(e)};}
}

namespace {
constexpr std::string_view makeupWalletOperation="life.makeup.wallet.v1";
constexpr std::string_view makeupWalletModule="core.life-makeup-wallet";
std::string makeupWalletTerms(const Actor& actor,const MakeupWalletIntent& f,const eternal::sdk::MakeupDrawV1& d) {
    return fields({makeupWalletOperation,actor.uuid(),actor.playerId(),f.fee.world,f.fee.reservation,
        std::to_string(f.fee.missedDay),f.feeOrder,f.feeTransaction,std::to_string(f.chargedDay),
        std::to_string(f.feeCommittedAt),detail::sha256(makeupFeeTerms(actor,f.fee)),"1",
        std::to_string(d.baseCoinMinor),std::to_string(d.extraCoinMinor),std::to_string(d.xp),
        std::to_string(d.reputation),d.item,std::to_string(d.itemCount)});
}
std::string makeupWalletReceipt(std::string_view tx,std::string_view order,std::string_view hash,
            const Actor& actor,const MakeupWalletIntent& f,const eternal::sdk::MakeupDrawV1& d,
            std::int64_t sourceFrozenAt,std::int64_t at,std::int64_t coinAfter,std::int64_t reputationAfter) {
    return "{\"transactionId\":"+quote(tx)+",\"idempotencyKey\":"+quote(order)+
        ",\"operation\":"+quote(makeupWalletOperation)+",\"status\":\"committed\",\"requestHash\":"+quote(hash)+
        ",\"targetUuid\":"+quote(actor.uuid())+",\"reservationId\":"+quote(f.fee.reservation)+
        ",\"feeTransactionId\":"+quote(f.feeTransaction)+",\"missedDay\":"+std::to_string(f.fee.missedDay)+
        ",\"baseCoinMinor\":"+std::to_string(d.baseCoinMinor)+",\"extraCoinMinor\":"+std::to_string(d.extraCoinMinor)+
        ",\"reputation\":"+std::to_string(d.reputation)+",\"coinAfter\":"+std::to_string(coinAfter)+
        ",\"reputationAfter\":"+std::to_string(reputationAfter)+",\"sourceFrozenAt\":"+std::to_string(sourceFrozenAt)+
        ",\"completedAt\":"+std::to_string(at)+"}";
}
MakeupWalletProof priorMakeupWallet(sqlite3* db,const Actor& actor,const MakeupWalletIntent& f,
        const eternal::sdk::MakeupDrawV1& d,std::string_view order,std::string_view payload,std::string_view hash) {
    const DomainRequestMetadata meta{std::string(makeupWalletModule)};
    Statement q(db,R"SQL(
SELECT h.playerUuid,h.missedDay,h.reservationId,h.feeTransactionId,h.orderId,h.transactionId,
       h.coinEntryId,h.reputationEntryId,h.termsHash,h.coinMinor,h.reputation,h.coinAfter,h.reputationAfter,
       h.sourceFrozenAt,h.committedAt,t.executorScope,t.actorUuid,t.moduleId,t.operation,t.requestId,
       t.idempotencyKey,t.status,t.resultCode,t.createdAt,t.updatedAt,t.payload,t.requestHash,r.requestHash,r.payload
  FROM life_makeup_wallet h LEFT JOIN transactions t ON t.transactionId=h.transactionId
  LEFT JOIN receipts r ON r.transactionId=h.transactionId
 WHERE (h.playerUuid=? AND h.missedDay=?) OR h.feeTransactionId=? OR h.reservationId=? LIMIT 2
)SQL");
    q.text(1,actor.uuid());q.number(2,f.fee.missedDay);q.text(3,f.feeTransaction);q.text(4,f.fee.reservation);
    if(!q.row()){
        Statement orphan(db,"SELECT 1 FROM transactions WHERE executorScope=? AND actorUuid=? AND idempotencyKey=?");
        orphan.text(1,requestScope(meta));orphan.text(2,actor.uuid());orphan.text(3,order);
        return {orphan.row()?Status::StorageError:Status::NotFound};
    }
    if(q.string(0)!=actor.uuid()||q.integer(1)!=f.fee.missedDay||q.string(2)!=f.fee.reservation||
       q.string(3)!=f.feeTransaction||q.string(8)!=hash)return {Status::Conflict};
    const auto tx=q.string(5);
    const auto entryCoin=q.integer(6),entryRep=q.integer(7),coin=d.baseCoinMinor+d.extraCoinMinor;
    const auto coinAfter=q.integer(11),reputationAfter=q.integer(12),sourceFrozenAt=q.integer(13),at=q.integer(14);
    auto receipt=makeupWalletReceipt(tx,order,hash,actor,f,d,sourceFrozenAt,at,coinAfter,reputationAfter);
    receipt.pop_back();
    receipt+=",\"moduleId\":"+quote(makeupWalletModule)+",\"requestId\":"+quote(order)+"}";
    if(q.string(4)!=order||!std::string_view(tx).starts_with("tx_")||!rewardId(std::string_view(tx).substr(3))||
       tx==f.feeTransaction||entryCoin<=0||entryRep<=0||entryCoin==entryRep||q.integer(9)!=coin||
       q.integer(10)!=d.reputation||coinAfter<coin||reputationAfter<d.reputation||
       sourceFrozenAt<f.feeCommittedAt||sourceFrozenAt>at||at>rewardDateLimit||
       q.string(15)!=requestScope(meta)||q.string(16)!=actor.uuid()||q.string(17)!=makeupWalletModule||
       q.string(18)!=makeupWalletOperation||q.string(19)!=order||q.string(20)!=order||
       q.string(21)!="committed"||q.integer(22)!=static_cast<std::int64_t>(Status::Ok)||
       q.integer(23)!=at||q.integer(24)!=at||q.string(25)!=payload||q.string(26)!=hash||
       q.string(27)!=hash||q.string(28)!=receipt||q.row())return {Status::StorageError};
    Statement legs(db,"SELECT id,uuid,asset,delta,balanceAfter FROM entries WHERE transactionId=? LIMIT 3");
    legs.text(1,tx);
    bool savedCoin=false,savedRep=false;
    while(legs.row()){
        if(legs.string(1)!=actor.uuid())return {Status::StorageError};
        if(!savedCoin&&legs.integer(0)==entryCoin&&legs.string(2)=="coin"&&legs.integer(3)==coin&&legs.integer(4)==coinAfter)
            savedCoin=true;
        else if(!savedRep&&legs.integer(0)==entryRep&&legs.string(2)=="reputation"&&legs.integer(3)==d.reputation&&
                legs.integer(4)==reputationAfter)savedRep=true;
        else return {Status::StorageError};
    }
    return savedCoin&&savedRep?MakeupWalletProof{Status::Ok,std::string(order),tx,sourceFrozenAt,at,coin,d.reputation,
        coinAfter,reputationAfter,true}:MakeupWalletProof{Status::StorageError};
}
}
MakeupWalletProof Core::makeupWallet(const Actor& actor,const MakeupWalletIntent& f,bool settle) {
    if(!validMakeupFeeIntent(f.fee)||!rewardId(f.feeOrder)||
       !std::string_view(f.feeTransaction).starts_with("tx_")||!rewardId(std::string_view(f.feeTransaction).substr(3))||
       !makeupFeeEligible(f.fee,f.chargedDay)||f.drawFrozenAt<f.feeCommittedAt||
       f.drawFrozenAt>rewardDateLimit||f.feeCommittedAt<f.fee.reservedAt||
       makeupServiceDay(f.feeCommittedAt)!=f.chargedDay||f.feeBalanceAfter<0||f.item.size()>31)
        return {Status::Invalid};
    const auto feeOrder=detail::sha256(fields({makeupFeeOperation,actor.playerId(),std::to_string(f.fee.missedDay)})).substr(0,32);
    if(feeOrder!=f.feeOrder)return {Status::Conflict};
    const auto order=detail::sha256(fields({makeupWalletOperation,actor.playerId(),std::to_string(f.fee.missedDay)})).substr(0,32);
    if(!rewardId(order)||order==feeOrder)return {Status::StorageError};
    const auto feeTerms=makeupFeeTerms(actor,f.fee),feeHash=detail::sha256(feeTerms);
    std::lock_guard lock(impl_->mutex);
    auto* db=impl_->db;
    try{
        if(!authenticated(db,actor)||!impl_->permits(actor,Permission::MoneyRead)||
           !impl_->permits(actor,Permission::ReputationRead))return {Status::PermissionDenied};
        if(!sqlite3_get_autocommit(db))return {Status::Busy};
        const auto paid=[&] {
            const auto original=priorMakeupFee(db,actor,f.fee,feeOrder,feeTerms,feeHash);
            if(original.status!=Status::Ok)return original.status;
            return original.transaction==f.feeTransaction&&original.committedAt==f.feeCommittedAt&&
                original.chargedDay==f.chargedDay&&original.balanceAfter==f.feeBalanceAfter?Status::Ok:Status::Conflict;
        };
        if(const auto fee=paid();fee!=Status::Ok)return {fee};
        // Derive only AFTER re-verifying the actual original debit, not an externally
        // supplied fee DTO or fabricated amounts. No path to pay a different draw.
        const auto d=eternal::sdk::decodeOriginalMakeupV1(std::string_view(f.feeTransaction).substr(3));
        if(!d||d->baseCoinMinor!=f.baseCoinMinor||d->extraCoinMinor!=f.extraCoinMinor||
           d->reputation!=f.reputation||d->xp!=f.xp||d->item!=f.item||d->itemCount!=f.itemCount)
            return {Status::Conflict};
        const auto payload=makeupWalletTerms(actor,f,*d),hash=detail::sha256(payload);
        const auto prior=priorMakeupWallet(db,actor,f,*d,order,payload,hash);
        if(prior.status!=Status::NotFound||!settle)return prior;
        Transaction tx(db);
        if(const auto fee=paid();fee!=Status::Ok)return {fee};
        const auto locked=priorMakeupWallet(db,actor,f,*d,order,payload,hash);
        if(locked.status!=Status::NotFound)return locked;
        const auto at=now();
        if(at<f.drawFrozenAt||at>rewardDateLimit)return {Status::Conflict};
        const auto coin=d->baseCoinMinor+d->extraCoinMinor,rep=d->reputation;
        const auto oldCoin=amount(db,actor.uuid(),Asset::Coin),oldRep=amount(db,actor.uuid(),Asset::Reputation);
        if(oldCoin>INT64_MAX-coin||oldRep>INT64_MAX-rep||accountRevision(db,actor.uuid(),Asset::Coin)==INT64_MAX||
           accountRevision(db,actor.uuid(),Asset::Reputation)==INT64_MAX)return {Status::Overflow};
        const auto afterCoin=oldCoin+coin,afterRep=oldRep+rep;
        std::uint64_t revision{};
        {
            Statement q(db,"SELECT permissionRevision FROM players WHERE uuid=?");
            q.text(1,actor.uuid());
            if(!q.row()||q.integer(0)<=0)return {Status::StorageError};
            revision=static_cast<std::uint64_t>(q.integer(0));
        }
        const auto payout=randomId(db);
        const DomainRequestMetadata meta{std::string(makeupWalletModule),std::string(makeupWalletOperation),order,revision};
        impl_->record(payout,order,hash,payload,makeupWalletOperation,actor,"Exact original historical makeup wallet reward",at,meta,actor.uuid());
        writeBalance(db,actor.uuid(),Asset::Coin,afterCoin);
        const auto coinEntry=impl_->entry(payout,actor.uuid(),Asset::Coin,coin,afterCoin,at);
        impl_->inject(FaultPoint::AfterDebit); // Fault injection between the two legs must roll the credit back.
        writeBalance(db,actor.uuid(),Asset::Reputation,afterRep);
        const auto repEntry=impl_->entry(payout,actor.uuid(),Asset::Reputation,rep,afterRep,at);
        if(coinEntry<=0||repEntry<=0||coinEntry==repEntry)return {Status::StorageError};
        Statement add(db,"INSERT INTO life_makeup_wallet(playerUuid,missedDay,reservationId,feeTransactionId,orderId,"
                         "transactionId,coinEntryId,reputationEntryId,termsHash,coinMinor,reputation,coinAfter,"
                         "reputationAfter,sourceFrozenAt,committedAt) VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?,?)");
        add.text(1,actor.uuid());add.number(2,f.fee.missedDay);add.text(3,f.fee.reservation);add.text(4,f.feeTransaction);
        add.text(5,order);add.text(6,payout);add.number(7,coinEntry);add.number(8,repEntry);add.text(9,hash);
        add.number(10,coin);add.number(11,rep);add.number(12,afterCoin);add.number(13,afterRep);
        add.number(14,f.drawFrozenAt);add.number(15,at);add.done();
        const auto final=impl_->complete(tx,payout,hash,makeupWalletReceipt(payout,order,hash,actor,f,*d,f.drawFrozenAt,at,
            afterCoin,afterRep),at,Status::Ok,meta);
        return final.status==Status::Ok?MakeupWalletProof{Status::Ok,order,payout,f.drawFrozenAt,at,coin,rep,
            afterCoin,afterRep,false}:MakeupWalletProof{final.status};
    }catch(const SqlError& e){return {sqlStatus(e)};}
}

namespace {
namespace fenghuaRules=eternal::presentation::fenghua;
constexpr std::string_view fenghuaOperation="presentation.fenghua.purchase.v1";
constexpr std::string_view fenghuaModule="core.presentation-fenghua";

struct FenghuaTerms {
    std::string order,terms,hash;
    std::int64_t fee{};
};
FenghuaTerms fenghuaTerms(const Actor& actor,std::string_view world,std::uint32_t style,std::uint32_t tier) {
    const auto product=std::to_string(style),step=std::to_string(tier);
    auto order=detail::sha256(fields({fenghuaOperation,actor.playerId(),product,step})).substr(0,32);
    const auto fee=fenghuaRules::fee(tier);
    auto terms=fields({fenghuaOperation,actor.uuid(),actor.playerId(),world,product,step,std::to_string(fee)});
    return {std::move(order),terms,detail::sha256(terms),fee};
}
std::string fenghuaReceipt(const Actor& actor,std::string_view world,const FenghuaTerms& t,
        std::uint32_t style,std::uint32_t tier,std::string_view txn,std::int64_t after,std::int64_t at) {
    return "{\"transactionId\":"+quote(txn)+",\"idempotencyKey\":"+quote(t.order)+
        ",\"operation\":"+quote(fenghuaOperation)+",\"status\":\"committed\",\"requestHash\":"+quote(t.hash)+
        ",\"targetUuid\":"+quote(actor.uuid())+",\"worldInstance\":"+quote(world)+
        ",\"style\":"+std::to_string(style)+",\"tier\":"+std::to_string(tier)+
        ",\"priceMinor\":"+std::to_string(t.fee)+",\"coinAfter\":"+std::to_string(after)+
        ",\"completedAt\":"+std::to_string(at)+"}";
}
FenghuaProof fenghuaOriginal(sqlite3* db,const Actor& actor,std::string_view world,
        std::uint32_t style,std::uint32_t tier,const FenghuaTerms& terms,std::int64_t at) {
    const DomainRequestMetadata meta{std::string(fenghuaModule)};
    Statement q(db,R"SQL(
SELECT p.world,p.orderId,p.transactionId,p.entryId,p.coinAfter,p.committedAt,
       t.executorScope,t.actorUuid,t.moduleId,t.operation,t.requestId,t.idempotencyKey,t.status,t.resultCode,
       t.createdAt,t.updatedAt,t.payload,t.requestHash,r.requestHash,r.payload,t.permissionRevision
  FROM fenghuaPurchases p LEFT JOIN transactions t ON t.transactionId=p.transactionId
  LEFT JOIN receipts r ON r.transactionId=p.transactionId WHERE p.playerUuid=? AND p.style=? AND p.tier=?
)SQL");
    q.text(1,actor.uuid());q.number(2,style);q.number(3,tier);
    if(!q.row()){
        Statement orphan(db,"SELECT 1 FROM transactions WHERE executorScope=? AND actorUuid=? AND idempotencyKey=?");
        orphan.text(1,requestScope(meta));orphan.text(2,actor.uuid());orphan.text(3,terms.order);
        return {orphan.row()?Status::StorageError:Status::NotFound};
    }
    if(q.string(0)!=world)return {Status::Conflict};
    const auto tx=q.string(2);
    const auto legId=q.integer(3),coin=q.integer(4),when=q.integer(5);
    auto receipt=fenghuaReceipt(actor,world,terms,style,tier,tx,coin,when);
    receipt.pop_back();
    receipt+=",\"moduleId\":"+quote(fenghuaModule)+",\"requestId\":"+quote(terms.order)+"}";
    if(q.string(1)!=terms.order||!std::string_view(tx).starts_with("tx_")||
       !rewardId(std::string_view(tx).substr(3))||legId<=0||coin<0||coin>INT64_MAX-terms.fee||
       when<259200000||when>at||q.string(6)!=requestScope(meta)||q.string(7)!=actor.uuid()||
       q.string(8)!=fenghuaModule||q.string(9)!=fenghuaOperation||q.string(10)!=terms.order||
       q.string(11)!=terms.order||q.string(12)!="committed"||q.integer(13)!=static_cast<std::int64_t>(Status::Ok)||
       q.integer(14)!=when||q.integer(15)!=when||q.string(16)!=terms.terms||q.string(17)!=terms.hash||
       q.string(18)!=terms.hash||q.string(19)!=receipt||q.integer(20)<=0||q.row())return {Status::StorageError};
    Statement leg(db,"SELECT id,uuid,asset,delta,balanceAfter FROM entries WHERE transactionId=? LIMIT 2");
    leg.text(1,tx);
    if(!leg.row()||leg.integer(0)!=legId||leg.string(1)!=actor.uuid()||leg.string(2)!="coin"||
       leg.integer(3)!=-terms.fee||leg.integer(4)!=coin||leg.row())return {Status::StorageError};
    return {Status::Ok,style,tier,terms.order,tx,when,true};
}
} // namespace

FenghuaProof Core::fenghua(const Actor& actor,std::string_view world,std::uint32_t style,std::uint32_t tier,
                         FenghuaAction action) {
    const bool noChoice=action==FenghuaAction::Off||action==FenghuaAction::Active;
    if(!rewardId(world)||(noChoice?(style||tier):(!fenghuaRules::style(style)||!fenghuaRules::fee(tier))))
        return {Status::Invalid};
    std::lock_guard lock(impl_->mutex);
    auto* db=impl_->db;
    try {
        const auto owner=[&]{return authenticated(db,actor)&&impl_->permits(actor,Permission::MoneyRead);};
        if(!owner())return {Status::PermissionDenied};
        if(!sqlite3_get_autocommit(db))return {Status::Busy};
        // Rendering never peeks at raw purchase/equipment flags alone.
        if(action==FenghuaAction::Active){
            Statement q(db,"SELECT style,tier FROM fenghuaActive WHERE playerUuid=?");
            q.text(1,actor.uuid());
            if(!q.row())return {Status::Ok};
            style=static_cast<std::uint32_t>(q.integer(0));tier=static_cast<std::uint32_t>(q.integer(1));
            if(!fenghuaRules::style(style)||!fenghuaRules::fee(tier))return {Status::StorageError};
            return fenghuaOriginal(db,actor,world,style,tier,fenghuaTerms(actor,world,style,tier),now());
        }
        if(action==FenghuaAction::Read)
            return fenghuaOriginal(db,actor,world,style,tier,fenghuaTerms(actor,world,style,tier),now());
        if(action!=FenghuaAction::Buy&&action!=FenghuaAction::Equip&&action!=FenghuaAction::Off)
            return {Status::Invalid};
        Transaction tx(db);
        if(!owner())return {Status::PermissionDenied};
        if(action==FenghuaAction::Off){
            // One private account appearance only; never remove purchases.
            Statement clear(db,"DELETE FROM fenghuaActive WHERE playerUuid=?");
            clear.text(1,actor.uuid());clear.done();tx.commit();
            return {Status::Ok};
        }
        const auto at=now();
        if(at<259200000||at>rewardDateLimit)return {Status::Invalid};
        const auto terms=fenghuaTerms(actor,world,style,tier);
        if(!rewardId(terms.order))return {Status::StorageError};
        const auto original=fenghuaOriginal(db,actor,world,style,tier,terms,at);
        if(action==FenghuaAction::Buy&&original.status!=Status::NotFound)return original;
        if(action==FenghuaAction::Equip&&original.status!=Status::Ok)return original;
        // Each tier requires all earlier same-style debit proofs retained.
        // A missing historical predecessor is never implicitly bought.
        for(std::uint32_t prior=1;prior<tier;++prior){
            const auto verified=fenghuaOriginal(db,actor,world,style,prior,fenghuaTerms(actor,world,style,prior),at);
            if(verified.status!=Status::Ok)
                return {verified.status==Status::NotFound?Status::Conflict:verified.status};
        }
        if(action==FenghuaAction::Equip){
            Statement set(db,"INSERT INTO fenghuaActive(playerUuid,style,tier) VALUES(?,?,?) "
                             "ON CONFLICT(playerUuid) DO UPDATE SET style=excluded.style,tier=excluded.tier "
                             "WHERE fenghuaActive.style<>excluded.style OR fenghuaActive.tier<>excluded.tier");
            set.text(1,actor.uuid());set.number(2,style);set.number(3,tier);set.done();tx.commit();
            return original;
        }
        const auto amountBefore=amount(db,actor.uuid(),Asset::Coin);
        if(amountBefore<terms.fee)return {Status::InsufficientFunds};
        if(accountRevision(db,actor.uuid(),Asset::Coin)==INT64_MAX)return {Status::Overflow};
        const auto after=amountBefore-terms.fee;
        std::uint64_t permissionRevision{};
        {
            Statement r(db,"SELECT permissionRevision FROM players WHERE uuid=?");r.text(1,actor.uuid());
            if(!r.row()||r.integer(0)<=0)return {Status::StorageError};
            permissionRevision=static_cast<std::uint64_t>(r.integer(0));
        }
        const DomainRequestMetadata meta{std::string(fenghuaModule),std::string(fenghuaOperation),terms.order,permissionRevision};
        const auto id=randomId(db);
        impl_->record(id,terms.order,terms.hash,terms.terms,fenghuaOperation,actor,"Fixed same-style cosmetic tier",at,meta,actor.uuid());
        writeBalance(db,actor.uuid(),Asset::Coin,after);
        const auto leg=impl_->entry(id,actor.uuid(),Asset::Coin,-terms.fee,after,at);
        if(leg<=0)return {Status::StorageError};
        impl_->inject(FaultPoint::AfterDebit);
        Statement save(db,"INSERT INTO fenghuaPurchases(playerUuid,style,tier,world,orderId,transactionId,entryId,"
                          "coinAfter,committedAt) VALUES(?,?,?,?,?,?,?,?,?)");
        save.text(1,actor.uuid());save.number(2,style);save.number(3,tier);save.text(4,world);save.text(5,terms.order);
        save.text(6,id);save.number(7,leg);save.number(8,after);save.number(9,at);save.done();
        const auto done=impl_->complete(tx,id,terms.hash,
            fenghuaReceipt(actor,world,terms,style,tier,id,after,at),at,Status::Ok,meta);
        return done.status==Status::Ok?FenghuaProof{Status::Ok,style,tier,terms.order,id,at,false}:FenghuaProof{done.status};
    }catch(const SqlError& e){return {sqlStatus(e)};}
}

namespace {
constexpr std::string_view streak15Operation="life.streak15.wallet.v1";
constexpr std::string_view streak15Module="core.life-streak15-wallet";
constexpr std::int64_t streak15DayMs=86400000;
bool streak15MonthValid(std::int64_t month) {
    return month>=197001&&month<=999912&&month%100>=1&&month%100<=12;
}
std::int64_t streak15Month(std::int64_t at) {
    using namespace std::chrono;
    if(at<259200000||at>rewardDateLimit)return 0;
    const year_month_day date{sys_days{days{(at+8*3600000)/streak15DayMs}}};
    return date.ok()?static_cast<int>(date.year())*100+static_cast<unsigned>(date.month()):0;
}
std::int64_t streak15Coin(bool makeup) {return makeup?0:EC_STREAK15_STANDARD_COIN;}
std::int64_t streak15Kind(bool makeup) {return makeup?EL_STREAK15_MAKEUP:EL_STREAK15_ORDINARY;}
std::string streak15Terms(const Actor& actor,const Streak15WalletIntent& f) {
    return fields({streak15Operation,actor.uuid(),actor.playerId(),f.world,f.origin,std::to_string(streak15Kind(f.makeup)),
        std::to_string(f.calendarMonth),"15",std::to_string(f.triggerDay),std::to_string(f.earnedAt),
        std::to_string(streak15Coin(f.makeup)),std::to_string(EC_STREAK15_REPUTATION),std::to_string(EC_STREAK15_XP)});
}
std::string streak15Receipt(std::string_view tx,std::string_view order,std::string_view hash,
        const Actor& actor,const Streak15WalletIntent& f,std::int64_t at,std::int64_t silver,std::int64_t rep) {
    return "{\"transactionId\":"+quote(tx)+",\"idempotencyKey\":"+quote(order)+",\"requestHash\":"+quote(hash)+
        ",\"operation\":"+quote(streak15Operation)+",\"status\":\"committed\",\"targetUuid\":"+quote(actor.uuid())+
        ",\"world\":"+quote(f.world)+",\"origin\":"+quote(f.origin)+",\"originKind\":"+std::to_string(streak15Kind(f.makeup))+
        ",\"calendarMonth\":"+std::to_string(f.calendarMonth)+",\"tier\":15,\"triggerDay\":"+std::to_string(f.triggerDay)+
        ",\"earnedAt\":"+std::to_string(f.earnedAt)+",\"completedAt\":"+std::to_string(at)+
        ",\"coinMinor\":"+std::to_string(streak15Coin(f.makeup))+",\"reputation\":50,\"unpaidXp\":500,\"coinAfter\":"+
        std::to_string(silver)+",\"reputationAfter\":"+std::to_string(rep)+"}";
}
Streak15WalletProof originalStreak15(sqlite3* db,const Actor& actor,const Streak15WalletIntent& f,
        std::string_view order,std::string_view payload,std::string_view hash,std::int64_t observedAt) {
    const DomainRequestMetadata trace{std::string(streak15Module)};
    Statement row(db,R"SQL(
SELECT p.calendarMonth,p.tier,p.world,p.originId,p.originKind,p.triggerDay,p.earnedAt,p.committedAt,
       p.coinMinor,p.reputation,p.promisedXp,p.coinAfter,p.reputationAfter,p.orderId,p.transactionId,
       coalesce(p.coinEntryId,0),p.reputationEntryId,
       t.actorUuid,t.executorScope,t.moduleId,t.operation,t.status,t.resultCode,t.requestId,t.idempotencyKey,
       t.createdAt,t.payload,t.requestHash,r.requestHash,r.payload,p.playerUuid
 FROM isolated_streak15_wallet p LEFT JOIN transactions t USING(transactionId) LEFT JOIN receipts r USING(transactionId)
 WHERE (p.playerUuid=?1 AND p.calendarMonth=?2 AND p.tier=15) OR (p.originKind=?3 AND p.originId=?4) LIMIT 2
)SQL");
    row.text(1,actor.uuid());row.number(2,f.calendarMonth);row.number(3,streak15Kind(f.makeup));row.text(4,f.origin);
    if(!row.row()){
        Statement orphan(db,"SELECT 1 FROM transactions WHERE actorUuid=? AND executorScope=? AND idempotencyKey=?");
        orphan.text(1,actor.uuid());orphan.text(2,requestScope(trace));orphan.text(3,order);
        return {orphan.row()?Status::StorageError:Status::NotFound};
    }
    if(row.string(30)!=actor.uuid()||row.integer(0)!=f.calendarMonth||row.integer(1)!=EC_STREAK15_TIER||
       row.string(2)!=f.world||
       row.string(3)!=f.origin||row.integer(4)!=streak15Kind(f.makeup)||row.integer(5)!=f.triggerDay||
       row.integer(6)!=f.earnedAt)return {Status::Conflict};
    const auto coin=streak15Coin(f.makeup);
    const auto at=row.integer(7),coinAfter=row.integer(11),repAfter=row.integer(12);
    const auto tx=row.string(14);
    const auto coinEntry=row.integer(15),repEntry=row.integer(16);
    auto expected=streak15Receipt(tx,order,hash,actor,f,at,coinAfter,repAfter);
    expected.pop_back();
    expected+=",\"moduleId\":"+quote(streak15Module)+",\"requestId\":"+quote(order)+"}";
    if(at<f.earnedAt||at>observedAt||streak15Month(at)!=f.calendarMonth||
       row.integer(8)!=coin||row.integer(9)!=EC_STREAK15_REPUTATION||row.integer(10)!=EC_STREAK15_XP||
       coinAfter<coin||repAfter<EC_STREAK15_REPUTATION||row.string(13)!=order||
       !std::string_view(tx).starts_with("tx_")||!rewardId(std::string_view(tx).substr(3))||
       (coin?coinEntry<=0:coinEntry!=0)||repEntry<=0||coinEntry==repEntry||
       row.string(17)!=actor.uuid()||row.string(18)!=requestScope(trace)||row.string(19)!=streak15Module||
       row.string(20)!=streak15Operation||row.string(21)!="committed"||row.integer(22)!=0||
       row.string(23)!=order||row.string(24)!=order||row.integer(25)!=at||row.string(26)!=payload||
       row.string(27)!=hash||row.string(28)!=hash||row.string(29)!=expected||row.row())return {Status::StorageError};
    Statement entries(db,"SELECT id,uuid,asset,delta,balanceAfter FROM entries WHERE transactionId=? LIMIT 3");
    entries.text(1,tx);
    bool foundCoin=!coin,foundRep=false;
    while(entries.row()){
        if(entries.string(1)!=actor.uuid())return {Status::StorageError};
        if(!foundCoin&&entries.integer(0)==coinEntry&&entries.string(2)=="coin"&&entries.integer(3)==coin&&
           entries.integer(4)==coinAfter)foundCoin=true;
        else if(!foundRep&&entries.integer(0)==repEntry&&entries.string(2)=="reputation"&&
                entries.integer(3)==EC_STREAK15_REPUTATION&&entries.integer(4)==repAfter)foundRep=true;
        else return {Status::StorageError};
    }
    return foundCoin&&foundRep?Streak15WalletProof{Status::Ok,std::string(order),tx,at,coinAfter,repAfter,true}:
                               Streak15WalletProof{Status::StorageError};
}
} // namespace

namespace {
constexpr std::string_view streakPackageOperation="life.streak-package.wallet.v1";
constexpr std::string_view streakPackageModule="core.life-streak-package-wallet";
struct StreakPackageTerms {std::int64_t coin{},reputation{};};
std::optional<StreakPackageTerms> packageWalletTerms(std::uint32_t tier,bool makeup) {
    const auto coin=makeup?0:tier==3?10000:tier==7?30000:tier==30?120000:0;
    switch(tier){
    case 3:return StreakPackageTerms{coin,0};
    case 7:return StreakPackageTerms{coin,20};
    case 30:return StreakPackageTerms{coin,100};
    default:return {};
    }
}
std::string packageWalletPayload(const Actor& actor,const StreakPackageWalletIntent& f,
                                  const StreakPackageTerms& terms) {
    return fields({streakPackageOperation,actor.uuid(),actor.playerId(),f.world,f.origin,
        std::to_string(f.makeup?2:1),std::to_string(f.calendarMonth),std::to_string(f.tier),
        std::to_string(f.triggerDay),std::to_string(f.earnedAt),std::to_string(terms.coin),
        std::to_string(terms.reputation)});
}
std::string packageWalletReceipt(const Actor& actor,const StreakPackageWalletIntent& f,
                                 const StreakPackageTerms& terms,std::string_view tx,std::string_view order,
                                 std::string_view hash,std::int64_t at,std::int64_t coinAfter,
                                 std::int64_t repAfter) {
    return "{\"transactionId\":"+quote(tx)+",\"idempotencyKey\":"+quote(order)+",\"requestHash\":"+quote(hash)+
        ",\"operation\":"+quote(streakPackageOperation)+",\"status\":\"committed\",\"targetUuid\":"+quote(actor.uuid())+
        ",\"world\":"+quote(f.world)+",\"origin\":"+quote(f.origin)+",\"originKind\":"+std::to_string(f.makeup?2:1)+
        ",\"calendarMonth\":"+std::to_string(f.calendarMonth)+",\"tier\":"+std::to_string(f.tier)+
        ",\"triggerDay\":"+std::to_string(f.triggerDay)+",\"earnedAt\":"+std::to_string(f.earnedAt)+
        ",\"completedAt\":"+std::to_string(at)+",\"coinMinor\":"+std::to_string(terms.coin)+
        ",\"reputation\":"+std::to_string(terms.reputation)+",\"coinAfter\":"+std::to_string(coinAfter)+
        ",\"reputationAfter\":"+std::to_string(repAfter)+",\"walletOnly\":true}";
}

StreakPackageWalletProof originalPackageWallet(sqlite3* db,const Actor& actor,const StreakPackageWalletIntent& f,
        const StreakPackageTerms& terms,std::string_view order,std::string_view payload,
        std::string_view hash,std::int64_t observed) {
    const DomainRequestMetadata trace{std::string(streakPackageModule)};
    {
        Statement other(db,R"SQL(
SELECT 1 FROM isolated_streak_package_wallet WHERE originKind=? AND originId=?
 AND (playerUuid<>? OR world<>? OR calendarMonth<>? OR triggerDay<>? OR earnedAt<>?) LIMIT 1
)SQL");
        other.number(1,f.makeup?2:1);other.text(2,f.origin);other.text(3,actor.uuid());other.text(4,f.world);
        other.number(5,f.calendarMonth);other.number(6,f.triggerDay);other.number(7,f.earnedAt);
        if(other.row())return {Status::Conflict};
    }
    Statement row(db,R"SQL(
 SELECT w.world,w.originId,w.originKind,w.triggerDay,w.earnedAt,w.committedAt,w.coinMinor,w.reputation,
        w.coinAfter,w.reputationAfter,w.orderId,w.transactionId,coalesce(w.coinEntryId,0),coalesce(w.reputationEntryId,0),
        t.actorUuid,t.executorScope,t.operation,t.moduleId,t.status,t.resultCode,t.requestId,t.idempotencyKey,
        t.createdAt,t.payload,t.requestHash,r.requestHash,r.payload
 FROM isolated_streak_package_wallet w LEFT JOIN transactions t USING(transactionId)
 LEFT JOIN receipts r USING(transactionId)
 WHERE w.playerUuid=? AND w.calendarMonth=? AND w.tier=?
)SQL");
    row.text(1,actor.uuid());row.number(2,f.calendarMonth);row.number(3,f.tier);
    if(!row.row()){
        Statement orphan(db,"SELECT 1 FROM transactions WHERE actorUuid=? AND executorScope=? AND idempotencyKey=?");
        orphan.text(1,actor.uuid());orphan.text(2,requestScope(trace));orphan.text(3,order);
        return {orphan.row()?Status::StorageError:Status::NotFound};
    }
    if(row.string(0)!=f.world||row.string(1)!=f.origin||row.integer(2)!=(f.makeup?2:1)||
       row.integer(3)!=f.triggerDay||row.integer(4)!=f.earnedAt)return {Status::Conflict};
    const auto at=row.integer(5),coinAfter=row.integer(8),repAfter=row.integer(9),
        coinEntry=row.integer(12),repEntry=row.integer(13);
    const auto tx=row.string(11);
    auto receipt=packageWalletReceipt(actor,f,terms,tx,order,hash,at,coinAfter,repAfter);
    receipt.pop_back();
    receipt+=",\"moduleId\":"+quote(streakPackageModule)+",\"requestId\":"+quote(order)+"}";
    if(at<f.earnedAt||at>observed||streak15Month(at)!=f.calendarMonth||row.integer(6)!=terms.coin||
       row.integer(7)!=terms.reputation||coinAfter<terms.coin||repAfter<terms.reputation||row.string(10)!=order||
       !std::string_view(tx).starts_with("tx_")||!rewardId(std::string_view(tx).substr(3))||
       (terms.coin?coinEntry<=0:coinEntry!=0)||(terms.reputation?repEntry<=0:repEntry!=0)||
       (coinEntry&&coinEntry==repEntry)||row.string(14)!=actor.uuid()||row.string(15)!=requestScope(trace)||
       row.string(16)!=streakPackageOperation||row.string(17)!=streakPackageModule||row.string(18)!="committed"||
       row.integer(19)!=0||row.string(20)!=order||row.string(21)!=order||row.integer(22)!=at||
       row.string(23)!=payload||row.string(24)!=hash||row.string(25)!=hash||row.string(26)!=receipt)
        return {Status::StorageError};
    Statement legs(db,"SELECT id,uuid,asset,delta,balanceAfter FROM entries WHERE transactionId=? LIMIT 3");
    legs.text(1,tx);
    bool coinMatched=!terms.coin,repMatched=!terms.reputation;
    while(legs.row()){
        if(legs.string(1)!=actor.uuid())return {Status::StorageError};
        if(!coinMatched&&legs.integer(0)==coinEntry&&legs.string(2)=="coin"&&
           legs.integer(3)==terms.coin&&legs.integer(4)==coinAfter)coinMatched=true;
        else if(!repMatched&&legs.integer(0)==repEntry&&legs.string(2)=="reputation"&&
           legs.integer(3)==terms.reputation&&legs.integer(4)==repAfter)repMatched=true;
        else return {Status::StorageError};
    }
    return coinMatched&&repMatched?StreakPackageWalletProof{Status::Ok,std::string(order),tx,at,
        terms.coin,terms.reputation,coinAfter,repAfter,true}:StreakPackageWalletProof{Status::StorageError};
}

StreakPackageWalletProof packageWalletCapacity(sqlite3* db,const Actor& actor,const StreakPackageWalletIntent& f,
        const StreakPackageWalletPolicy& policy,const StreakPackageTerms& terms) {
    Statement count(db,"SELECT count(*) FROM (SELECT 1 FROM isolated_streak_package_wallet "
                       "WHERE world=? AND calendarMonth=? LIMIT ?)");
    count.text(1,f.world);count.number(2,f.calendarMonth);count.number(3,policy.maxAwards);
    if(!count.row())return {Status::StorageError};
    if(count.integer(0)>=policy.maxAwards)return {Status::Overflow};
    Statement balances(db,"SELECT asset,balance,revision FROM accounts WHERE uuid=?");
    balances.text(1,actor.uuid());
    std::int64_t coin{},rep{};
    bool coinFound=false,repFound=false;
    while(balances.row()){
        const auto asset=balances.string(0);
        const auto balance=balances.integer(1),revision=balances.integer(2);
        if(balance<0||revision<0)return {Status::StorageError};
        if(asset=="coin"&&!coinFound){
            if(balance>INT64_MAX-terms.coin||(terms.coin&&revision==INT64_MAX))return {Status::Overflow};
            coinFound=true;coin=balance+terms.coin;
        }else if(asset=="reputation"&&!repFound){
            if(balance>INT64_MAX-terms.reputation||(terms.reputation&&revision==INT64_MAX))return {Status::Overflow};
            repFound=true;rep=balance+terms.reputation;
        }else return {Status::StorageError};
    }
    return coinFound&&repFound?StreakPackageWalletProof{Status::Ok,{},{},0,terms.coin,terms.reputation,coin,rep,false,true}:
                             StreakPackageWalletProof{Status::StorageError};
}
} // namespace

bool Core::validStreakPackageWalletPolicy(const StreakPackageWalletPolicy& policy) {
    return rewardId(policy.world)&&rewardId(policy.player)&&streak15MonthValid(policy.calendarMonth)&&
        policy.maxAwards>=1&&policy.maxAwards<=64;
}
StreakPackageWalletProof Core::streakPackageWallet(const Actor& actor,const StreakPackageWalletIntent& f,
                                                  const StreakPackageWalletPolicy& policy,bool settle,bool check) {
    const auto terms=packageWalletTerms(f.tier,f.makeup);
    if((settle&&check)||!terms||!rewardId(f.world)||!rewardId(f.origin)||!streak15MonthValid(f.calendarMonth)||
       streak15Month(f.earnedAt)!=f.calendarMonth||f.triggerDay<0||
       f.triggerDay>(f.earnedAt+14400000)/streak15DayMs)return {Status::Invalid};
    if(!validStreakPackageWalletPolicy(policy)||policy.world!=f.world||policy.calendarMonth!=f.calendarMonth||
       "player_"+policy.player!=actor.playerId())return {Status::PermissionDenied};
    const auto order=detail::sha256(fields({streakPackageOperation,actor.playerId(),
                              std::to_string(f.calendarMonth),std::to_string(f.tier)})).substr(0,32);
    if(!rewardId(order))return {Status::StorageError};
    const auto payload=packageWalletPayload(actor,f,*terms),hash=detail::sha256(payload);
    std::lock_guard lock(impl_->mutex);
    try{
        auto* db=impl_->db;
        if(!sqlite3_get_autocommit(db))return {Status::Busy};
        // Readiness observes both legs and the capped count in one SQLite
        // snapshot, and never enters the write transaction below.
        std::optional<Transaction> snapshot;
        if(check)snapshot.emplace(db,Transaction::Mode::Read);
        if(!impl_->permits(actor,Permission::MoneyRead)||!impl_->permits(actor,Permission::ReputationRead))
            return {Status::PermissionDenied};
        const auto observed=now();
        if(check&&(f.earnedAt>observed||streak15Month(observed)!=f.calendarMonth))return {Status::PermissionDenied};
        const auto prior=originalPackageWallet(db,actor,f,*terms,order,payload,hash,observed);
        if(prior.status!=Status::NotFound)return prior;
        if(check)return packageWalletCapacity(db,actor,f,policy,*terms);
        if(!settle)return prior;
        if(f.earnedAt>observed||streak15Month(observed)!=f.calendarMonth)return {Status::PermissionDenied};
        Transaction tx(db);
        const auto at=now();
        if(at<observed||streak15Month(at)!=f.calendarMonth)return {Status::PermissionDenied};
        const auto locked=originalPackageWallet(db,actor,f,*terms,order,payload,hash,at);
        if(locked.status!=Status::NotFound)return locked;
        const auto capacity=packageWalletCapacity(db,actor,f,policy,*terms);
        if(capacity.status!=Status::Ok)return capacity;
        const auto coinAfter=capacity.coinAfter,repAfter=capacity.reputationAfter;
        const auto txId=randomId(db);
        const DomainRequestMetadata meta{std::string(streakPackageModule),std::string(streakPackageOperation),order,0};
        impl_->record(txId,order,hash,payload,streakPackageOperation,actor,
                      "Exact isolated material streak wallet only; no XP or parcel",at,meta,actor.uuid());
        std::int64_t coinEntry{},repEntry{};
        if(terms->coin){
            writeBalance(db,actor.uuid(),Asset::Coin,coinAfter);
            coinEntry=impl_->entry(txId,actor.uuid(),Asset::Coin,terms->coin,coinAfter,at);
            if(coinEntry<=0)return {Status::StorageError};
        }
        impl_->inject(FaultPoint::AfterDebit);
        if(terms->reputation){
            writeBalance(db,actor.uuid(),Asset::Reputation,repAfter);
            repEntry=impl_->entry(txId,actor.uuid(),Asset::Reputation,terms->reputation,repAfter,at);
            if(repEntry<=0||repEntry==coinEntry)return {Status::StorageError};
        }
        Statement pin(db,R"SQL(
INSERT INTO isolated_streak_package_wallet(playerUuid,calendarMonth,tier,world,originId,originKind,triggerDay,earnedAt,
 committedAt,coinMinor,reputation,coinAfter,reputationAfter,orderId,transactionId,coinEntryId,reputationEntryId)
 VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,NULLIF(?,0),NULLIF(?,0))
)SQL");
        pin.text(1,actor.uuid());pin.number(2,f.calendarMonth);pin.number(3,f.tier);pin.text(4,f.world);pin.text(5,f.origin);
        pin.number(6,f.makeup?2:1);pin.number(7,f.triggerDay);pin.number(8,f.earnedAt);pin.number(9,at);
        pin.number(10,terms->coin);pin.number(11,terms->reputation);pin.number(12,coinAfter);pin.number(13,repAfter);
        pin.text(14,order);pin.text(15,txId);pin.number(16,coinEntry);pin.number(17,repEntry);pin.done();
        auto receipt=packageWalletReceipt(actor,f,*terms,txId,order,hash,at,coinAfter,repAfter);
        const auto committed=impl_->complete(tx,txId,hash,std::move(receipt),at,Status::Ok,meta,{},terms->coin||terms->reputation);
        if(committed.status!=Status::Ok)return {committed.status};
        auto proof=originalPackageWallet(db,actor,f,*terms,order,payload,hash,at);
        proof.replayed=false;
        return proof.status==Status::NotFound?StreakPackageWalletProof{Status::StorageError}:proof;
    }catch(const SqlError& e){return {sqlStatus(e)};}
}

bool Core::validStreak15WalletPolicy(const Streak15WalletPolicy& policy) {
    return rewardId(policy.world)&&streak15MonthValid(policy.calendarMonth)&&policy.maxAwards>=1&&policy.maxAwards<=64;
}
Streak15ReadyProof Core::streak15Ready(const Actor& actor,const Streak15WalletIntent& f,
                                     const Streak15WalletPolicy& policy,std::int64_t before) {
    if(!rewardId(f.world)||!rewardId(f.origin)||!streak15MonthValid(f.calendarMonth)||streak15Month(f.earnedAt)!=f.calendarMonth||
       f.triggerDay<0||f.triggerDay>(f.earnedAt+14400000)/streak15DayMs||before<0||before>999999500)
        return {Status::Invalid};
    if(!validStreak15WalletPolicy(policy)||policy.world!=f.world||policy.calendarMonth!=f.calendarMonth)
        return {Status::PermissionDenied};
    const auto order=detail::sha256(fields({streak15Operation,actor.playerId(),std::to_string(f.calendarMonth),"15"})).substr(0,32);
    if(!rewardId(order))return {Status::StorageError};
    const auto payload=streak15Terms(actor,f),hash=detail::sha256(payload);
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;
        if(!impl_->permits(actor,Permission::MoneyRead)||!impl_->permits(actor,Permission::ReputationRead))
            return {Status::PermissionDenied};
        if(!sqlite3_get_autocommit(db))return {Status::Busy};
        const auto at=now();
        constexpr auto margin=EC_STREAK15_XP_LEASE_MS+5000; // Whole confirmed Host call plus native lease.
        if(at<f.earnedAt||at>rewardDateLimit-margin||streak15Month(at)!=f.calendarMonth||
           streak15Month(at+margin-1)!=f.calendarMonth)return {Status::PermissionDenied};
        const auto prior=originalStreak15(db,actor,f,order,payload,hash,at);
        if(prior.status!=Status::NotFound)return {prior.status==Status::Ok?Status::Conflict:prior.status};
        Statement permits(db,"SELECT 1 FROM isolated_streak15_xp_permits WHERE playerUuid=? AND calendarMonth=? AND tier=15");
        permits.text(1,actor.uuid());permits.number(2,f.calendarMonth);
        if(permits.row())return {Status::Conflict};
        Statement window(db,"SELECT count(*) FROM isolated_streak15_wallet WHERE world=? AND calendarMonth=? AND tier=15");
        window.text(1,f.world);window.number(2,f.calendarMonth);if(!window.row())return {Status::StorageError};
        const auto oldCoin=amount(db,actor.uuid(),Asset::Coin),oldRep=amount(db,actor.uuid(),Asset::Reputation);
        const auto coin=streak15Coin(f.makeup);
        if(window.integer(0)>=policy.maxAwards||oldCoin<0||oldRep<0||
           (coin&&(oldCoin>INT64_MAX-coin||accountRevision(db,actor.uuid(),Asset::Coin)==INT64_MAX))||
           oldRep>INT64_MAX-EC_STREAK15_REPUTATION||accountRevision(db,actor.uuid(),Asset::Reputation)==INT64_MAX)
            return {Status::Overflow};
        return {Status::Ok,at};
    }catch(const SqlError& e){return {sqlStatus(e)};}
}
Streak15WalletProof Core::streak15Wallet(const Actor& actor,const Streak15WalletIntent& f,
                                        const Streak15WalletPolicy& policy,bool settle) {
    if(!rewardId(f.world)||!rewardId(f.origin)||!streak15MonthValid(f.calendarMonth)||
       streak15Month(f.earnedAt)!=f.calendarMonth||f.triggerDay<0||
       f.triggerDay>(f.earnedAt+14400000)/streak15DayMs)return {Status::Invalid};
    if(!validStreak15WalletPolicy(policy)||f.world!=policy.world)return {Status::PermissionDenied};
    const auto order=detail::sha256(fields({streak15Operation,actor.playerId(),std::to_string(f.calendarMonth),"15"})).substr(0,32);
    if(!rewardId(order))return {Status::StorageError};
    const auto payload=streak15Terms(actor,f),hash=detail::sha256(payload);
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;
        if(!impl_->permits(actor,Permission::MoneyRead)||!impl_->permits(actor,Permission::ReputationRead))
            return {Status::PermissionDenied};
        if(!sqlite3_get_autocommit(db))return {Status::Busy};
        const auto observedAt=now();
        const auto prior=originalStreak15(db,actor,f,order,payload,hash,observedAt);
        if(prior.status!=Status::NotFound||!settle)return prior;
        if(f.earnedAt>observedAt||policy.calendarMonth!=f.calendarMonth||streak15Month(observedAt)!=f.calendarMonth)
            return {Status::PermissionDenied};
        Transaction tx(db);
        const auto at=now();
        if(at<observedAt||streak15Month(at)!=f.calendarMonth)return {Status::PermissionDenied};
        const auto locked=originalStreak15(db,actor,f,order,payload,hash,at);
        if(locked.status!=Status::NotFound)return locked;
        {
            Statement cap(db,"SELECT count(*) FROM isolated_streak15_wallet WHERE world=? AND calendarMonth=? AND tier=15");
            cap.text(1,f.world);cap.number(2,f.calendarMonth);
            if(!cap.row())return {Status::StorageError};
            if(cap.integer(0)>=policy.maxAwards)return {Status::Overflow};
        }
        const auto coin=streak15Coin(f.makeup);
        const auto oldCoin=amount(db,actor.uuid(),Asset::Coin),oldRep=amount(db,actor.uuid(),Asset::Reputation);
        if(oldCoin<0||oldRep<0||(coin&&(oldCoin>INT64_MAX-coin||accountRevision(db,actor.uuid(),Asset::Coin)==INT64_MAX))||
           oldRep>INT64_MAX-EC_STREAK15_REPUTATION||accountRevision(db,actor.uuid(),Asset::Reputation)==INT64_MAX)
            return {Status::Overflow};
        const auto coinAfter=oldCoin+coin,repAfter=oldRep+EC_STREAK15_REPUTATION,paymentTime=at;
        const auto txId=randomId(db);
        const DomainRequestMetadata meta{std::string(streak15Module),std::string(streak15Operation),order,0};
        impl_->record(txId,order,hash,payload,streak15Operation,actor,
                      "Exact isolated 15-day streak wallet original; XP not paid",paymentTime,meta,actor.uuid());
        std::int64_t coinEntry=0;
        if(coin){
            writeBalance(db,actor.uuid(),Asset::Coin,coinAfter);
            coinEntry=impl_->entry(txId,actor.uuid(),Asset::Coin,coin,coinAfter,paymentTime);
            if(coinEntry<=0)return {Status::StorageError};
        }
        impl_->inject(FaultPoint::AfterDebit);
        writeBalance(db,actor.uuid(),Asset::Reputation,repAfter);
        const auto repEntry=impl_->entry(txId,actor.uuid(),Asset::Reputation,EC_STREAK15_REPUTATION,repAfter,paymentTime);
        if(repEntry<=0||coinEntry==repEntry)return {Status::StorageError};
        Statement pin(db,R"SQL(
INSERT INTO isolated_streak15_wallet(playerUuid,calendarMonth,tier,world,originId,originKind,triggerDay,earnedAt,
 committedAt,coinMinor,reputation,promisedXp,coinAfter,reputationAfter,orderId,transactionId,coinEntryId,reputationEntryId)
 VALUES(?,?,15,?,?,?,?,?,?,?,50,500,?,?,?,?,NULLIF(?,0),?)
)SQL");
        pin.text(1,actor.uuid());pin.number(2,f.calendarMonth);pin.text(3,f.world);pin.text(4,f.origin);
        pin.number(5,streak15Kind(f.makeup));pin.number(6,f.triggerDay);pin.number(7,f.earnedAt);pin.number(8,paymentTime);
        pin.number(9,coin);pin.number(10,coinAfter);pin.number(11,repAfter);pin.text(12,order);pin.text(13,txId);
        pin.number(14,coinEntry);pin.number(15,repEntry);pin.done();
        const auto committed=impl_->complete(tx,txId,hash,streak15Receipt(txId,order,hash,actor,f,paymentTime,coinAfter,repAfter),
                                              paymentTime,Status::Ok,meta);
        if(committed.status!=Status::Ok)return {committed.status};
        auto proof=originalStreak15(db,actor,f,order,payload,hash,paymentTime);
        proof.replayed=false;
        return proof.status==Status::NotFound?Streak15WalletProof{Status::StorageError}:proof;
    } catch(const SqlError& e) {return {sqlStatus(e)};}
}

namespace {
bool streak15XpEpoch(std::string_view epoch) {
    return epoch.size()==16&&epoch!="0000000000000000"&&epoch.find_first_not_of("0123456789abcdef")==epoch.npos;
}
std::string streak15XpSeal(const Actor& actor,const Streak15XpPermitIntent& f,std::string_view permit,
                          std::int64_t issued,std::int64_t expires) {
    return detail::sha256(fields({"streak15-xp-one-shot-v1",streak15Terms(actor,f.original),f.walletOrder,f.walletTransaction,
        f.attempt,f.epoch,std::to_string(f.generation),std::to_string(f.stagedAt),std::to_string(f.before),
        std::to_string(f.walletAt),std::to_string(f.coinAfter),std::to_string(f.reputationAfter),permit,
        std::to_string(issued),std::to_string(expires),std::to_string(EC_STREAK15_XP)}));
}
Streak15XpPermitProof existingStreak15XpPermit(sqlite3* db,const Actor& actor,const Streak15XpPermitIntent& f,
                                               std::string_view permit,std::int64_t checkedAt) {
    Statement q(db,R"SQL(
SELECT permitId,playerUuid,calendarMonth,tier,walletTransactionId,attemptId,coreEpoch,sessionGeneration,
       beforeXp,stagedAt,issuedAt,expiresAt,amount,seal
 FROM isolated_streak15_xp_permits
 WHERE (playerUuid=?1 AND calendarMonth=?2 AND tier=15) OR walletTransactionId=?3 OR attemptId=?4 LIMIT 2
)SQL");
    q.text(1,actor.uuid());q.number(2,f.original.calendarMonth);q.text(3,f.walletTransaction);q.text(4,f.attempt);
    if(!q.row())return {Status::NotFound};
    if(q.string(1)!=actor.uuid()||q.integer(2)!=f.original.calendarMonth||q.integer(3)!=EC_STREAK15_TIER||
       q.string(4)!=f.walletTransaction||q.string(5)!=f.attempt||q.string(6)!=f.epoch||
       q.integer(7)!=f.generation||q.integer(8)!=f.before||q.integer(9)!=f.stagedAt)return {Status::Conflict};
    const auto issued=q.integer(10),expires=q.integer(11);
    if(q.string(0)!=permit||issued<f.stagedAt||issued-f.stagedAt>EC_STREAK15_XP_LEASE_MS||issued>checkedAt||
       expires<=issued||expires-issued!=EC_STREAK15_XP_LEASE_MS||expires>rewardDateLimit||
       streak15Month(expires-1)!=f.original.calendarMonth||q.integer(12)!=EC_STREAK15_XP||
       q.string(13)!=streak15XpSeal(actor,f,permit,issued,expires)||q.row())return {Status::StorageError};
    return {Status::Ok,std::string(permit),issued,expires,false};
}
} // namespace
Streak15XpPermitProof Core::streak15XpPermit(const Actor& actor,const Streak15XpPermitIntent& f,
                                            const Streak15WalletPolicy& policy,bool admit) {
    const auto& s=f.original;
    if(!rewardId(s.world)||!rewardId(s.origin)||!streak15MonthValid(s.calendarMonth)||
       streak15Month(s.earnedAt)!=s.calendarMonth||s.triggerDay<0||s.triggerDay>(s.earnedAt+14400000)/streak15DayMs||
       !rewardId(f.walletOrder)||!f.walletTransaction.starts_with("tx_")||
       !rewardId(std::string_view(f.walletTransaction).substr(3))||!rewardId(f.attempt)||!streak15XpEpoch(f.epoch)||
       f.generation<=0||f.before<0||f.before>999999500||f.walletAt<s.earnedAt||
       f.stagedAt<f.walletAt||streak15Month(f.stagedAt)!=s.calendarMonth||
       f.coinAfter<streak15Coin(s.makeup)||f.reputationAfter<EC_STREAK15_REPUTATION)return {Status::Invalid};
    if(!validStreak15WalletPolicy(policy)||s.world!=policy.world)return {Status::PermissionDenied};
    const auto order=detail::sha256(fields({streak15Operation,actor.playerId(),std::to_string(s.calendarMonth),"15"})).substr(0,32);
    if(order!=f.walletOrder)return {Status::Conflict};
    const auto payload=streak15Terms(actor,s),hash=detail::sha256(payload);
    const auto permit=detail::sha256(fields({"streak15-xp-permit-v1",actor.playerId(),std::to_string(s.calendarMonth),
                                             f.walletTransaction,f.attempt})).substr(0,32);
    if(!rewardId(permit))return {Status::StorageError};
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;
        if(!impl_->permits(actor,Permission::MoneyRead)||!impl_->permits(actor,Permission::ReputationRead))
            return {Status::PermissionDenied};
        if(!sqlite3_get_autocommit(db))return {Status::Busy};
        const auto matchWallet=[&](std::int64_t time) {
            const auto ledger=originalStreak15(db,actor,s,order,payload,hash,time);
            if(ledger.status!=Status::Ok)return ledger.status;
            return ledger.replayed&&ledger.order==f.walletOrder&&ledger.transaction==f.walletTransaction&&
                ledger.committedAt==f.walletAt&&ledger.coinAfter==f.coinAfter&&ledger.reputationAfter==f.reputationAfter?
                Status::Ok:Status::Conflict;
        };
        const auto checked=now();
        if(f.stagedAt>checked)return {Status::Conflict};
        if(const auto verified=matchWallet(checked);verified!=Status::Ok)return {verified};
        const auto old=existingStreak15XpPermit(db,actor,f,permit,checked);
        if(old.status!=Status::NotFound||!admit)
            return admit&&old.status==Status::Ok?Streak15XpPermitProof{Status::Conflict}:old;
        if(policy.calendarMonth!=s.calendarMonth||streak15Month(checked)!=s.calendarMonth)
            return {Status::PermissionDenied};
        Transaction tx(db);
        const auto issued=now();
        if(issued<checked||issued-f.stagedAt>EC_STREAK15_XP_LEASE_MS||issued>rewardDateLimit-EC_STREAK15_XP_LEASE_MS||
           streak15Month(issued)!=s.calendarMonth)return {Status::PermissionDenied};
        const auto expires=issued+EC_STREAK15_XP_LEASE_MS;
        if(streak15Month(expires-1)!=s.calendarMonth)return {Status::PermissionDenied};
        if(const auto verified=matchWallet(issued);verified!=Status::Ok)return {verified};
        const auto locked=existingStreak15XpPermit(db,actor,f,permit,issued);
        if(locked.status!=Status::NotFound)
            return locked.status==Status::Ok?Streak15XpPermitProof{Status::Conflict}:locked;
        Statement add(db,R"SQL(
INSERT INTO isolated_streak15_xp_permits(permitId,playerUuid,calendarMonth,tier,walletTransactionId,
 attemptId,coreEpoch,sessionGeneration,beforeXp,stagedAt,issuedAt,expiresAt,amount,seal)
 VALUES(?,?,?,15,?,?,?,?,?,?,?,?,500,?)
)SQL");
        add.text(1,permit);add.text(2,actor.uuid());add.number(3,s.calendarMonth);add.text(4,f.walletTransaction);
        add.text(5,f.attempt);add.text(6,f.epoch);add.number(7,f.generation);add.number(8,f.before);
        add.number(9,f.stagedAt);add.number(10,issued);add.number(11,expires);
        add.text(12,streak15XpSeal(actor,f,permit,issued,expires));add.done();
        tx.commit();
        return {Status::Ok,permit,issued,expires,true};
    }catch(const SqlError& e){return {sqlStatus(e)};}
}

namespace {
std::string streakPackageXpSeal(const Actor& actor,const StreakPackageXpPermitIntent& f,
                                const StreakPackageTerms& terms,std::string_view permit,
                                std::int64_t issued,std::int64_t expires) {
    return detail::sha256(fields({"streak-package-xp-one-shot-v1",packageWalletPayload(actor,f.original,terms),
        f.walletOrder,f.walletTransaction,f.attempt,f.epoch,std::to_string(f.generation),std::to_string(f.stagedAt),
        std::to_string(f.before),std::to_string(f.walletAt),std::to_string(f.coinAfter),std::to_string(f.reputationAfter),
        permit,std::to_string(issued),std::to_string(expires),std::to_string(ec_streak_package_xp(f.original.tier))}));
}
Streak15XpPermitProof existingStreakPackageXp(sqlite3* db,const Actor& actor,const StreakPackageXpPermitIntent& f,
        const StreakPackageTerms& terms,std::string_view permit,std::int64_t checkedAt) {
    Statement q(db,R"SQL(
SELECT permitId,playerUuid,calendarMonth,tier,walletTransactionId,attemptId,coreEpoch,sessionGeneration,
 beforeXp,stagedAt,issuedAt,expiresAt,amount,seal FROM isolated_streak_package_xp_permits
 WHERE (playerUuid=?1 AND calendarMonth=?2 AND tier=?5) OR walletTransactionId=?3 OR attemptId=?4 LIMIT 2
)SQL");
    q.text(1,actor.uuid());q.number(2,f.original.calendarMonth);q.text(3,f.walletTransaction);q.text(4,f.attempt);
    q.number(5,f.original.tier);
    if(!q.row())return {Status::NotFound};
    if(q.string(1)!=actor.uuid()||q.integer(2)!=f.original.calendarMonth||q.integer(3)!=f.original.tier||
       q.string(4)!=f.walletTransaction||q.string(5)!=f.attempt||q.string(6)!=f.epoch||
       q.integer(7)!=f.generation||q.integer(8)!=f.before||q.integer(9)!=f.stagedAt)return {Status::Conflict};
    const auto issued=q.integer(10),expires=q.integer(11);
    if(q.string(0)!=permit||issued<f.stagedAt||issued-f.stagedAt>EC_STREAK_PACKAGE_XP_LEASE_MS||issued>checkedAt||
       expires<=issued||expires-issued!=EC_STREAK_PACKAGE_XP_LEASE_MS||expires>rewardDateLimit||
       streak15Month(expires-1)!=f.original.calendarMonth||q.integer(12)!=ec_streak_package_xp(f.original.tier)||
       q.string(13)!=streakPackageXpSeal(actor,f,terms,permit,issued,expires)||q.row())return {Status::StorageError};
    return {Status::Ok,std::string(permit),issued,expires,false};
}
}
Streak15ReadyProof Core::streakPackageXpReady(const Actor& actor,const StreakPackageWalletIntent& f,
                                                      const StreakPackageXpPolicy& policy,std::int64_t before) {
    const auto terms=packageWalletTerms(f.tier,f.makeup);
    const auto xp=ec_streak_package_xp(f.tier);
    if(!terms||!xp||!rewardId(f.world)||!rewardId(f.origin)||!streak15MonthValid(f.calendarMonth)||
       streak15Month(f.earnedAt)!=f.calendarMonth||f.triggerDay<0||
       f.triggerDay>(f.earnedAt+14400000)/streak15DayMs||before<0||before>1000000000-xp)
        return {Status::Invalid};
    if(!validStreakPackageWalletPolicy(policy.wallet)||policy.wallet.world!=f.world||
       policy.wallet.calendarMonth!=f.calendarMonth||"player_"+policy.wallet.player!=actor.playerId()||
       f.tier!=policy.tier)return {Status::PermissionDenied};
    const auto order=detail::sha256(fields({streakPackageOperation,actor.playerId(),
        std::to_string(f.calendarMonth),std::to_string(f.tier)})).substr(0,32);
    if(!rewardId(order))return {Status::StorageError};
    const auto payload=packageWalletPayload(actor,f,*terms),hash=detail::sha256(payload);
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;
        if(!impl_->permits(actor,Permission::MoneyRead)||!impl_->permits(actor,Permission::ReputationRead))
            return {Status::PermissionDenied};
        if(!sqlite3_get_autocommit(db))return {Status::Busy};
        const auto at=now();
        constexpr auto margin=EC_STREAK_PACKAGE_XP_LEASE_MS+5000;
        if(at<f.earnedAt||at>rewardDateLimit-margin||streak15Month(at)!=f.calendarMonth||
           streak15Month(at+margin-1)!=f.calendarMonth)return {Status::PermissionDenied};
        const auto prior=originalPackageWallet(db,actor,f,*terms,order,payload,hash,at);
        if(prior.status!=Status::NotFound)return {prior.status==Status::Ok?Status::Conflict:prior.status};
        Statement permits(db,"SELECT 1 FROM isolated_streak_package_xp_permits "
                             "WHERE playerUuid=? AND calendarMonth=? AND tier=?");
        permits.text(1,actor.uuid());permits.number(2,f.calendarMonth);permits.number(3,f.tier);
        if(permits.row())return {Status::Conflict};
        Statement window(db,"SELECT count(*) FROM (SELECT 1 FROM isolated_streak_package_wallet "
                             "WHERE world=? AND calendarMonth=? LIMIT ?)");
        window.text(1,f.world);window.number(2,f.calendarMonth);window.number(3,policy.wallet.maxAwards);
        if(!window.row())return {Status::StorageError};
        const auto coin=amount(db,actor.uuid(),Asset::Coin),rep=amount(db,actor.uuid(),Asset::Reputation);
        if(window.integer(0)>=policy.wallet.maxAwards||coin<0||rep<0||coin>INT64_MAX-terms->coin||
           rep>INT64_MAX-terms->reputation||
           (terms->coin&&accountRevision(db,actor.uuid(),Asset::Coin)==INT64_MAX)||
           (terms->reputation&&accountRevision(db,actor.uuid(),Asset::Reputation)==INT64_MAX))
            return {Status::Overflow};
        return {Status::Ok,at};
    }catch(const SqlError& e){return {sqlStatus(e)};}
}
Streak15XpPermitProof Core::streakPackageXpPermit(const Actor& actor,const StreakPackageXpPermitIntent& f,
                                                 const StreakPackageXpPolicy& policy,bool admit) {
    const auto& s=f.original;
    const auto xp=ec_streak_package_xp(s.tier);
    const auto terms=packageWalletTerms(s.tier,s.makeup);
    if(!terms||!xp||!rewardId(s.world)||!rewardId(s.origin)||!streak15MonthValid(s.calendarMonth)||
       streak15Month(s.earnedAt)!=s.calendarMonth||s.triggerDay<0||s.triggerDay>(s.earnedAt+14400000)/streak15DayMs||
       !rewardId(f.walletOrder)||!f.walletTransaction.starts_with("tx_")||
       !rewardId(std::string_view(f.walletTransaction).substr(3))||!rewardId(f.attempt)||!streak15XpEpoch(f.epoch)||
       f.generation<=0||f.before<0||f.before>1000000000-xp||f.walletAt<s.earnedAt||
       f.stagedAt<f.walletAt||streak15Month(f.stagedAt)!=s.calendarMonth||
       f.coinAfter<terms->coin||f.reputationAfter<terms->reputation)return {Status::Invalid};
    if(!validStreakPackageWalletPolicy(policy.wallet)||s.world!=policy.wallet.world||
       policy.wallet.calendarMonth!=s.calendarMonth||"player_"+policy.wallet.player!=actor.playerId()||
       s.tier!=policy.tier)return {Status::PermissionDenied};
    const auto tier=std::to_string(s.tier),month=std::to_string(s.calendarMonth);
    const auto order=detail::sha256(fields({streakPackageOperation,actor.playerId(),month,tier})).substr(0,32);
    if(order!=f.walletOrder)return {Status::Conflict};
    const auto payload=packageWalletPayload(actor,s,*terms),hash=detail::sha256(payload);
    const auto permit=detail::sha256(fields({"streak-package-xp-permit-v1",actor.playerId(),month,tier,
                                             f.walletTransaction,f.attempt})).substr(0,32);
    if(!rewardId(permit))return {Status::StorageError};
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;
        if(!impl_->permits(actor,Permission::MoneyRead)||!impl_->permits(actor,Permission::ReputationRead))
            return {Status::PermissionDenied};
        if(!sqlite3_get_autocommit(db))return {Status::Busy};
        const auto matchWallet=[&](std::int64_t time) {
            const auto wallet=originalPackageWallet(db,actor,s,*terms,order,payload,hash,time);
            if(wallet.status!=Status::Ok)return wallet.status;
            return wallet.replayed&&wallet.order==f.walletOrder&&wallet.transactionId==f.walletTransaction&&
                wallet.committedAt==f.walletAt&&wallet.coinAfter==f.coinAfter&&wallet.reputationAfter==f.reputationAfter?
                Status::Ok:Status::Conflict;
        };
        const auto checked=now();
        if(f.stagedAt>checked)return {Status::Conflict};
        if(const auto matched=matchWallet(checked);matched!=Status::Ok)return {matched};
        const auto old=existingStreakPackageXp(db,actor,f,*terms,permit,checked);
        if(old.status!=Status::NotFound||!admit)
            return admit&&old.status==Status::Ok?Streak15XpPermitProof{Status::Conflict}:old;
        if(streak15Month(checked)!=s.calendarMonth)return {Status::PermissionDenied};
        Transaction tx(db);
        const auto issued=now();
        if(issued<checked||issued-f.stagedAt>EC_STREAK_PACKAGE_XP_LEASE_MS||
           issued>rewardDateLimit-EC_STREAK_PACKAGE_XP_LEASE_MS||streak15Month(issued)!=s.calendarMonth)
            return {Status::PermissionDenied};
        const auto expires=issued+EC_STREAK_PACKAGE_XP_LEASE_MS;
        if(streak15Month(expires-1)!=s.calendarMonth)return {Status::PermissionDenied};
        if(const auto matched=matchWallet(issued);matched!=Status::Ok)return {matched};
        const auto locked=existingStreakPackageXp(db,actor,f,*terms,permit,issued);
        if(locked.status!=Status::NotFound)
            return locked.status==Status::Ok?Streak15XpPermitProof{Status::Conflict}:locked;
        Statement add(db,R"SQL(
INSERT INTO isolated_streak_package_xp_permits(permitId,playerUuid,calendarMonth,tier,walletTransactionId,
 attemptId,coreEpoch,sessionGeneration,beforeXp,stagedAt,issuedAt,expiresAt,amount,seal)
 VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?)
)SQL");
        add.text(1,permit);add.text(2,actor.uuid());add.number(3,s.calendarMonth);add.number(4,s.tier);
        add.text(5,f.walletTransaction);add.text(6,f.attempt);add.text(7,f.epoch);add.number(8,f.generation);
        add.number(9,f.before);add.number(10,f.stagedAt);add.number(11,issued);add.number(12,expires);
        add.number(13,xp);add.text(14,streakPackageXpSeal(actor,f,*terms,permit,issued,expires));add.done();
        tx.commit();
        return {Status::Ok,permit,issued,expires,true};
    }catch(const SqlError& e){return {sqlStatus(e)};}
}

Result Core::transfer(const Actor &actor, std::string_view targetValue, std::int64_t value,
                      std::string_view reason, std::string_view key,
                      const DomainRequestMetadata &metadata, std::int64_t taxMinor) {
    const auto target = uuid(targetValue);
    if (!target || value <= 0 || taxMinor < 0 || taxMinor >= value ||
        *target == actor.uuid() || !reasonValid(reason) ||
        !textValid(key, 160) || !metadataValid(metadata))
        return {Status::Invalid, {}, false, "Invalid transfer request"};
    const auto net = value - taxMinor;
    auto legacy = fields({"transfer", executorScope, actor.uuid(), actor.xuid(), *target,
                          "coin", std::to_string(value), reason});
    if (taxMinor)
        legacy += fields({"taxMinor", std::to_string(taxMinor)});
    const auto payload = requestPayload(std::move(legacy), metadata);
    const auto hash = detail::sha256(payload);
    std::lock_guard lock(impl_->mutex);
    try {
        Transaction tx(impl_->db);
        if (!authenticated(impl_->db, actor))
            return {Status::PermissionDenied,
                    {},
                    false,
                    "Caller identity is not bound to this database"};
        if (auto old = impl_->replay(actor, key, hash, requestScope(metadata))) {
            if (old->replayed)
                tx.commit();
            return *old;
        }
        const auto deny = [&](Status status) {
            return impl_->reject(tx, actor, *target, "transfer", key, payload, hash, reason, status,
                                 metadata);
        };
        if (!impl_->permits(actor, Permission::MoneyTransfer))
            return deny(Status::PermissionDenied);
        // Only new sends. The original receipt check above never replays a
        // debit and remains available even while the temporary guard is active.
        // A blocked attempt does not create a rejected payment receipt or
        // consume this Core idempotency key.
        if(impl_->transferIncidentHeld(actor.uuid(),now(),Impl::TransferHoldLeg::Outbound))
            return {Status::PermissionDenied,{},false,"Outgoing transfers temporarily held"};
        if (!playerExists(impl_->db, *target))
            return deny(Status::NotFound);
        const auto before = amount(impl_->db, actor.uuid(), Asset::Coin),
                   targetBefore = amount(impl_->db, *target, Asset::Coin);
        if (accountRevision(impl_->db, actor.uuid(), Asset::Coin) ==
                std::numeric_limits<std::int64_t>::max() ||
            accountRevision(impl_->db, *target, Asset::Coin) ==
                std::numeric_limits<std::int64_t>::max())
            return deny(Status::Overflow);
        if (before < value)
            return deny(Status::InsufficientFunds);
        if (net > std::numeric_limits<std::int64_t>::max() - targetBefore)
            return deny(Status::Overflow);
        const auto after = before - value, targetAfter = targetBefore + net, time = now();
        const auto id = randomId(impl_->db);
        impl_->record(id, key, hash, payload, "transfer", actor, reason, time, metadata, *target);
        writeBalance(impl_->db, actor.uuid(), Asset::Coin, after);
        impl_->entry(id, actor.uuid(), Asset::Coin, -value, after, time);
        impl_->inject(FaultPoint::AfterDebit);
        writeBalance(impl_->db, *target, Asset::Coin, targetAfter);
        const auto credit=impl_->entry(id, *target, Asset::Coin, net, targetAfter, time);
        impl_->recordTransferCrossing(id,actor.uuid(),time);
        return impl_->complete(
            tx, id, hash,
            "{\"transactionId\":" + quote(id) + ",\"idempotencyKey\":" + quote(key) +
                ",\"requestHash\":" + quote(hash) +
                ",\"operation\":\"transfer\",\"status\":\"committed\",\"sourceUuid\":" +
                quote(actor.uuid()) + ",\"targetUuid\":" + quote(*target) + ",\"amount\":" +
                std::to_string(value) + (taxMinor ? ",\"taxMinor\":" + std::to_string(taxMinor) +
                                                       ",\"netMinor\":" + std::to_string(net) : "") +
                ",\"sourceBalance\":" + std::to_string(after) +
                ",\"targetBalance\":" + std::to_string(targetAfter) + "}",
            time, Status::Ok, metadata,Impl::RapidPosting{Impl::RapidSource::Transfer,credit});
    } catch (const SqlError &e) {
        return {sqlStatus(e), {}, false, e.what()};
    }
}
Result Core::setRole(const Actor &actor, std::string_view targetValue, Role role, bool enabled,
                     std::string_view reason, std::string_view key,
                     const DomainRequestMetadata &metadata) {
    const auto target = uuid(targetValue);
    if (!target || !roleValid(role) || !reasonValid(reason) || !textValid(key, 160) ||
        !metadataValid(metadata))
        return {Status::Invalid, {}, false, "Invalid role request"};
    const auto payload =
        requestPayload(fields({"set_role", executorScope, actor.uuid(), actor.xuid(), *target,
                               name(role), enabled ? "true" : "false", reason}),
                       metadata);
    const auto hash = detail::sha256(payload);
    std::lock_guard lock(impl_->mutex);
    try {
        Transaction tx(impl_->db);
        if (!authenticated(impl_->db, actor))
            return {
                Status::PermissionDenied, {}, false, "Caller is not registered in this database"};
        if (auto old = impl_->replay(actor, key, hash, requestScope(metadata))) {
            if (old->replayed)
                tx.commit();
            return *old;
        }
        const auto deny = [&](Status status) {
            return impl_->reject(tx, actor, *target, "set_role", key, payload, hash, reason, status,
                                 metadata);
        };
        if (!impl_->owns(actor) || role == Role::Owner || role == Role::Player)
            return deny(Status::PermissionDenied);
        if (!playerExists(impl_->db, *target))
            return deny(Status::NotFound);
        Statement revision(impl_->db, "SELECT permissionRevision FROM players WHERE uuid=?");
        revision.text(1, *target);
        revision.row();
        if (revision.integer(0) == std::numeric_limits<std::int64_t>::max())
            return deny(Status::Overflow);
        const auto id = randomId(impl_->db);
        const auto time = now();
        impl_->record(id, key, hash, payload, "set_role", actor, reason, time, metadata, *target);
        Statement q(impl_->db,
                    enabled ? "INSERT INTO roles(uuid,role) VALUES(?,?) ON CONFLICT DO NOTHING"
                            : "DELETE FROM roles WHERE uuid=? AND role=?");
        q.text(1, *target);
        q.text(2, name(role));
        q.done();
        Statement version(
            impl_->db, "UPDATE players SET permissionRevision=permissionRevision+1 WHERE uuid=?");
        version.text(1, *target);
        version.done();
        impl_->event(id, *target, "role_changed",
                     "{\"role\":" + quote(name(role)) +
                         ",\"enabled\":" + (enabled ? "true" : "false") +
                         ",\"permissionRevision\":" + std::to_string(revision.integer(0) + 1) + "}",
                     time);
        return impl_->complete(
            tx, id, hash,
            "{\"transactionId\":" + quote(id) + ",\"idempotencyKey\":" + quote(key) +
                ",\"requestHash\":" + quote(hash) +
                ",\"operation\":\"set_role\",\"status\":\"committed\",\"targetUuid\":" +
                quote(*target) + ",\"role\":" + quote(name(role)) +
                ",\"enabled\":" + (enabled ? "true" : "false") +
                ",\"permissionRevision\":" + std::to_string(revision.integer(0) + 1) + "}",
            time, Status::Ok, metadata);
    } catch (const SqlError &e) {
        return {sqlStatus(e), {}, false, e.what()};
    }
}
namespace {
std::string giftReceiptPayload(std::string_view txId, std::string_view key, std::string_view hash,
                               std::string_view action, std::string_view giftId, std::int64_t value,
                               std::int64_t fee, std::int64_t expires) {
    return "{\"transactionId\":" + quote(txId) + ",\"idempotencyKey\":" + quote(key) +
           ",\"requestHash\":" + quote(hash) + ",\"operation\":" + quote(action) +
           ",\"status\":\"committed\",\"giftId\":" + quote(giftId) +
           ",\"minorUnits\":" + std::to_string(value) + ",\"feeMinor\":" + std::to_string(fee) +
           ",\"expiresAt\":" + std::to_string(expires) + "}";
}
bool giftIdValid(std::string_view value) {
    return value.size()==35 && value.starts_with("tx_") &&
           std::all_of(value.begin()+3,value.end(),[](char c){
               return (c>='0' && c<='9') || (c>='a' && c<='f');
           });
}

struct RecordedGiftLeg {
    std::string receipt;
    std::int64_t at{};
};

// Gifts have one exact coin ledger leg. Verify the Core-owned transaction,
// receipt and actual entry without relying on the current wallet balance.
std::optional<RecordedGiftLeg> recordedGiftLeg(sqlite3* db,std::string_view txId,
        std::string_view who,std::string_view op,std::string_view giftId,std::string_view payload,
        std::int64_t value,std::int64_t fee,std::int64_t expires,std::int64_t delta) {
    if(!giftIdValid(txId)||!giftIdValid(giftId)||!uuid(who))return {};
    const auto hash=detail::sha256(payload);
    Statement transaction(db,R"SQL(
SELECT t.idempotencyKey,t.createdAt,t.requestId,r.payload
  FROM transactions t JOIN receipts r ON r.transactionId=t.transactionId
 WHERE t.transactionId=? AND t.executorScope=? AND t.actorUuid=? AND t.operation=?
       AND t.moduleId='commerce' AND t.status='committed' AND t.resultCode=0 AND t.payload=?
       AND t.requestHash=? AND r.requestHash=t.requestHash
)SQL");
    transaction.text(1,txId); transaction.text(2,requestScope({"commerce"})); transaction.text(3,who);
    transaction.text(4,op); transaction.text(5,payload); transaction.text(6,hash);
    if(!transaction.row())return {};
    const auto key=transaction.string(0);
    const auto at=transaction.integer(1);
    const auto receipt=transaction.string(3);
    if(!textValid(key,160)||key!=transaction.string(2)||at<=0)return {};
    auto expected=giftReceiptPayload(txId,key,hash,op,giftId,value,fee,expires);
    expected.pop_back();
    expected+=",\"moduleId\":\"commerce\",\"requestId\":"+quote(key)+"}";
    if(receipt!=expected)return {};
    Statement entries(db,"SELECT uuid,asset,delta FROM entries WHERE transactionId=? LIMIT 2");
    entries.text(1,txId);
    if(!entries.row()||entries.string(0)!=who||entries.string(1)!="coin"||
       entries.integer(2)!=delta||entries.row())return {};
    return RecordedGiftLeg{receipt,at};
}

struct VerifiedGiftFunding {
    std::string sender;
    std::int64_t share{},slots{},remaining{},expires{},at{};
    bool closed{};
};
std::optional<VerifiedGiftFunding> verifyGiftFunding(sqlite3* db,std::string_view giftId) {
    Statement escrow(db,"SELECT sender,shareMinor,slots,remaining,expiresAt,closedBy IS NOT NULL "
                         "FROM coin_gift_escrow WHERE giftId=?");
    escrow.text(1,giftId);
    if(!escrow.row())return {};
    VerifiedGiftFunding f{escrow.string(0),escrow.integer(1),escrow.integer(2),escrow.integer(3),
                          escrow.integer(4),0,escrow.integer(5)!=0};
    if(f.slots<giftMinSlots||f.slots>giftMaxSlots||f.share<giftMinShareMinor||
       f.share>giftMaxTotalMinor/f.slots||f.remaining<0||f.remaining>f.slots||(f.closed&&f.remaining))return {};
    const auto principal=f.share*f.slots,fee=principal*giftFeePermille/1000;
    const auto payload=fields({"gift_fund",f.sender,std::to_string(f.share),std::to_string(f.slots)});
    const auto proof=recordedGiftLeg(db,giftId,f.sender,"gift_fund",giftId,payload,
                                    principal,fee,f.expires,-principal-fee);
    if(!proof||proof->at>INT64_MAX-giftLifetimeMs||f.expires!=proof->at+giftLifetimeMs)return {};
    f.at=proof->at;
    return f;
}
std::optional<RecordedGiftLeg> verifyGiftClaim(sqlite3* db,std::string_view giftId,
        std::string_view recipient,std::string_view txId,const VerifiedGiftFunding& funding) {
    const auto payload=fields({"gift_claim",recipient,giftId});
    auto proof=recordedGiftLeg(db,txId,recipient,"gift_claim",giftId,payload,
                               funding.share,0,funding.expires,funding.share);
    if(!proof||proof->at<funding.at||proof->at>=funding.expires)return {};
    return proof;
}
bool verifyOpenGiftRemainder(sqlite3* db,std::string_view giftId,const VerifiedGiftFunding& funding) {
    if(funding.closed)return false;
    const auto expected=funding.slots-funding.remaining;
    Statement claims(db,"SELECT recipient,transactionId FROM coin_gift_claims WHERE giftId=? LIMIT ?");
    claims.text(1,giftId);claims.number(2,funding.slots+1);
    std::int64_t found=0;
    while(claims.row()){
        if(++found>expected||!verifyGiftClaim(db,giftId,claims.string(0),claims.string(1),funding))return false;
    }
    return found==expected;
}
}

Result Core::fundGift(const Actor &sender, std::int64_t share, unsigned slots,
                      std::string_view key, std::uint64_t roleRevision) {
    constexpr std::string_view op="gift_fund", reason="Jianghu gift escrow funding";
    if (slots<giftMinSlots || slots>giftMaxSlots || share<giftMinShareMinor ||
        share>giftMaxTotalMinor/slots || !textValid(key,160) || roleRevision>INT64_MAX)
        return {Status::Invalid, {}, false, "Invalid gift shares or key"};
    const auto principal=share*slots, fee=principal*giftFeePermille/1000;
    const DomainRequestMetadata meta{"commerce","gift.fund",std::string(key),roleRevision};
    const auto payload=fields({op,sender.uuid(),std::to_string(share),std::to_string(slots)});
    const auto hash=detail::sha256(payload);
    std::lock_guard lock(impl_->mutex);
    auto *db=impl_->db;
    try {
        Transaction tx(db);
        if (!impl_->permits(sender,Permission::MoneyTransfer))
            return {Status::PermissionDenied, {}, false, "Gift funding requires a bound sender"};
        if (auto prior=impl_->replay(sender,key,hash,requestScope(meta))) {
            if (prior->replayed) tx.commit();
            return *prior;
        }
        const auto time=now();
        // A scoped circuit breaker blocks a new debit, not the original
        // receipt, claims on an existing gift, or expiry repayments.
        if(impl_->transferIncidentHeld(sender.uuid(),time,Impl::TransferHoldLeg::GiftFunding))
            return {Status::PermissionDenied,{},false,"New gift funding temporarily held"};
        const auto deny=[&](Status s){return impl_->reject(tx,sender,sender.uuid(),op,key,payload,hash,reason,s,meta);};
        const auto before=amount(db,sender.uuid(),Asset::Coin);
        if (before<principal+fee) return deny(Status::InsufficientFunds);
        if (accountRevision(db,sender.uuid(),Asset::Coin)==INT64_MAX || time>INT64_MAX-giftLifetimeMs)
            return deny(Status::Overflow);
        const auto expires=time+giftLifetimeMs;
        const auto txId=randomId(db);
        impl_->record(txId,key,hash,payload,op,sender,reason,time,meta,sender.uuid());
        Statement insert(db,"INSERT INTO coin_gift_escrow(giftId,sender,shareMinor,slots,remaining,expiresAt)"
                            " VALUES(?,?,?,?,?,?)");
        insert.text(1,txId); insert.text(2,sender.uuid()); insert.number(3,share);
        insert.number(4,slots); insert.number(5,slots); insert.number(6,expires); insert.done();
        const auto after=before-principal-fee;
        writeBalance(db,sender.uuid(),Asset::Coin,after);
        impl_->inject(FaultPoint::AfterDebit);
        impl_->entry(txId,sender.uuid(),Asset::Coin,-principal-fee,after,time);
        return impl_->complete(tx,txId,hash,giftReceiptPayload(txId,key,hash,op,txId,principal,fee,expires),
                               time,Status::Ok,meta);
    } catch (const SqlError &e) {
        return {sqlStatus(e),{},false,e.what()};
    }
}

Result Core::claimGift(const Actor &recipient, std::string_view giftId,
                       std::string_view key, std::uint64_t roleRevision) {
    constexpr std::string_view op="gift_claim", reason="Jianghu gift escrow claim";
    if (!giftIdValid(giftId) || !textValid(key,160) || roleRevision>INT64_MAX)
        return {Status::Invalid, {}, false, "Invalid gift identifier or key"};
    const DomainRequestMetadata meta{"commerce","gift.claim",std::string(key),roleRevision};
    const auto payload=fields({op,recipient.uuid(),giftId});
    const auto hash=detail::sha256(payload);
    std::lock_guard lock(impl_->mutex);
    auto *db=impl_->db;
    try {
        Transaction tx(db);
        if (!impl_->permits(recipient,Permission::MoneyRead))
            return {Status::PermissionDenied, {}, false, "Gift claim requires a bound recipient"};
        if (auto prior=impl_->replay(recipient,key,hash,requestScope(meta))) {
            if (prior->replayed) tx.commit();
            return *prior;
        }
        const auto deny=[&](Status s){return impl_->reject(tx,recipient,recipient.uuid(),op,key,payload,hash,reason,s,meta);};
        Statement lookup(db,"SELECT shareMinor,remaining,expiresAt,closedBy IS NOT NULL,"
                            "EXISTS(SELECT 1 FROM coin_gift_claims WHERE giftId=? AND recipient=?) "
                            "FROM coin_gift_escrow WHERE giftId=?");
        lookup.text(1,giftId); lookup.text(2,recipient.uuid()); lookup.text(3,giftId);
        if (!lookup.row()) return deny(Status::NotFound);
        const auto share=lookup.integer(0), expires=lookup.integer(2), time=now();
        if (!lookup.integer(1) || time>=expires || lookup.integer(3) || lookup.integer(4))
            return deny(Status::Conflict);
        const auto funding=verifyGiftFunding(db,giftId);
        if(!funding||time<funding->at||!verifyOpenGiftRemainder(db,giftId,*funding))
            return {Status::StorageError,{},false,"Gift escrow provenance differs from its ledger"};
        const auto before=amount(db,recipient.uuid(),Asset::Coin);
        if (before>INT64_MAX-share || accountRevision(db,recipient.uuid(),Asset::Coin)==INT64_MAX)
            return deny(Status::Overflow);
        const auto txId=randomId(db);
        impl_->record(txId,key,hash,payload,op,recipient,reason,time,meta,recipient.uuid());
        Statement claim(db,"INSERT INTO coin_gift_claims(giftId,recipient,transactionId) VALUES(?,?,?)");
        claim.text(1,giftId); claim.text(2,recipient.uuid()); claim.text(3,txId); claim.done();
        Statement consume(db,"UPDATE coin_gift_escrow SET remaining=remaining-1 "
                             "WHERE giftId=? AND remaining=? AND closedBy IS NULL");
        consume.text(1,giftId); consume.number(2,funding->remaining); consume.done();
        if(sqlite3_changes(db)!=1)return {Status::Conflict};
        writeBalance(db,recipient.uuid(),Asset::Coin,before+share);
        const auto credit=impl_->entry(txId,recipient.uuid(),Asset::Coin,share,before+share,time);
        std::optional<Impl::RapidPosting> observed;
        if(funding->sender!=recipient.uuid())observed=Impl::RapidPosting{Impl::RapidSource::PeerGift,credit};
        return impl_->complete(tx,txId,hash,giftReceiptPayload(txId,key,hash,op,giftId,share,0,expires),
                               time,Status::Ok,meta,observed);
    } catch (const SqlError &e) {
        return {sqlStatus(e),{},false,e.what()};
    }
}

Result Core::readGiftClaim(const Actor& recipient,std::string_view giftId) const {
    if(!giftIdValid(giftId))return {Status::Invalid};
    std::lock_guard lock(impl_->mutex);
    auto* db=impl_->db;
    try {
        if(!impl_->permits(recipient,Permission::MoneyRead))return {Status::PermissionDenied};
        Statement original(db,"SELECT transactionId FROM coin_gift_claims WHERE giftId=? AND recipient=?");
        original.text(1,giftId); original.text(2,recipient.uuid());
        if(!original.row())return {Status::NotFound};
        const auto funding=verifyGiftFunding(db,giftId);
        if(!funding)return {Status::StorageError};
        auto proof=verifyGiftClaim(db,giftId,recipient.uuid(),original.string(0),*funding);
        if(!proof)return {Status::StorageError};
        return {Status::Ok,std::move(proof->receipt),true,{}};
    }catch(const SqlError& e){return {sqlStatus(e),{},false,e.what()};}
}

Status Core::expireGifts(unsigned limit) {
    if (!limit || limit>32) return Status::Invalid;
    constexpr std::string_view op="gift_refund", reason="Automatic gift escrow expiry";
    std::lock_guard lock(impl_->mutex);
    auto *db=impl_->db;
    try {
        Status observed=Status::Ok;
        for (unsigned i=0;i<limit;++i) {
            Transaction tx(db);
            const auto time=now();
            std::string giftId,sender;
            std::int64_t refund{},expires{},balance{};
            {
                // A wallet at its integer limit keeps its refund in escrow. Don't block
                // unrelated due gifts; retry this one when its balance drops.
                static constexpr const char* prefix=
                    "SELECT g.giftId,g.sender,g.remaining*g.shareMinor,g.expiresAt,a.balance "
                    "FROM coin_gift_escrow g JOIN accounts a ON a.uuid=g.sender AND a.asset='coin' "
                    "WHERE g.closedBy IS NULL AND g.remaining>0 AND g.expiresAt<=? "
                    "AND a.balance<=?-g.remaining*g.shareMinor AND a.revision<? ";
                static constexpr const char* order="ORDER BY g.expiresAt,g.giftId LIMIT 1";
                static const auto first=std::string(prefix)+order;
                static const auto next=std::string(prefix)+"AND (g.expiresAt,g.giftId)>(?,?) "+order;
                const auto& after=impl_->giftSweepAfter;
                Statement due(db,(after?next:first).c_str());
                due.number(1,time); due.number(2,INT64_MAX); due.number(3,INT64_MAX);
                if(after){due.number(4,after->first);due.text(5,after->second);}
                if(!due.row()){
                    // Wrap on a later tick, never retest a known-invalid row
                    // repeatedly inside this bounded invocation.
                    impl_->giftSweepAfter.reset();
                    break;
                }
                giftId=due.string(0); sender=due.string(1); refund=due.integer(2);
                expires=due.integer(3); balance=due.integer(4);
            }
            // Move past every inspected row, including failed provenance.
            // A poisoned first row cannot monopolize the refund tick.
            impl_->giftSweepAfter.emplace(expires,giftId);
            const auto funding=verifyGiftFunding(db,giftId);
            if(!funding||funding->sender!=sender||funding->expires!=expires||
               funding->remaining*funding->share!=refund||!verifyOpenGiftRemainder(db,giftId,*funding)){
                observed=Status::StorageError;
                continue; // No receipt, ledger change or closed marker on this row.
            }
            const auto txId=randomId(db), payload=fields({op,giftId,sender,std::to_string(refund)});
            const auto hash=detail::sha256(payload);
            const DomainRequestMetadata meta{"core","gift.refund",giftId.substr(3),0};
            // Explicit system attribution; no temporary actor, owner or general mint permission.
            Statement record(db,"INSERT INTO transactions(transactionId,executorScope,idempotencyKey,status,"
                                "createdAt,updatedAt,payload,requestHash,operation,actorUuid,moduleId,requestId) "
                                "VALUES(?,?,?,'committed',?,?,?,?,'gift_refund',NULL,'core',?)");
            record.text(1,txId); record.text(2,requestScope(meta)); record.text(3,giftId);
            record.number(4,time); record.number(5,time); record.text(6,payload);
            record.text(7,hash); record.text(8,meta.requestId); record.done();
            impl_->audit(txId,std::nullopt,sender,meta.action,reason,hash,Status::Ok,meta,time);
            Statement close(db,"UPDATE coin_gift_escrow SET remaining=0,closedBy=? "
                               "WHERE giftId=? AND remaining=? AND closedBy IS NULL");
            close.text(1,txId); close.text(2,giftId); close.number(3,funding->remaining); close.done();
            if(sqlite3_changes(db)!=1)return Status::Conflict;
            writeBalance(db,sender,Asset::Coin,balance+refund);
            impl_->entry(txId,sender,Asset::Coin,refund,balance+refund,time);
            (void)impl_->complete(tx,txId,hash,giftReceiptPayload(txId,giftId,hash,op,giftId,refund,0,expires),
                                  time,Status::Ok,meta);
        }
        return observed;
    } catch (const SqlError &e) {
        return sqlStatus(e);
    }
}

namespace {
constexpr std::string_view worldHomeModule="core.world-home-hold";
constexpr std::string_view worldHomeDebit="world_home_hold",worldHomeCredit="world_home_release";
struct StoredWorldHome {
    std::string owner,world,revision,epoch;
    std::int64_t session{},slot{},x{},y{},z{};
    WorldHomeProof proof;
};
std::optional<StoredWorldHome> worldHomeRow(sqlite3* db,std::string_view order) {
    Statement q(db,"SELECT playerUuid,worldId,homeRevision,epoch,session,slot,x,y,z,state,holdTx,"
                   "coalesce(releaseTx,''),coalesce(attemptId,''),coalesce(arrivalId,''),openedAt,changedAt "
                   "FROM world_home_holds WHERE orderId=?");
    q.text(1,order);
    if (!q.row()) return {};
    return StoredWorldHome{q.string(0),q.string(1),q.string(2),q.string(3),q.integer(4),q.integer(5),
        q.integer(6),q.integer(7),q.integer(8),{
        Status::Ok,static_cast<WorldHomeState>(q.integer(9)),q.string(10),q.string(11),
        q.string(12),q.string(13),q.integer(14),q.integer(15),false}};
}
std::string worldHomeSignature(std::string_view order,const StoredWorldHome& h) {
    // Ordinary receipts retain an action fingerprint, not private coordinates.
    return detail::sha256(fields({"own-private-ordinary-home-v1",order,h.owner,h.world,h.revision,h.epoch,
        std::to_string(h.session),std::to_string(h.slot),std::to_string(h.x),std::to_string(h.y),std::to_string(h.z)}));
}
std::string worldHomeLegPayload(std::string_view op,std::string_view terms,std::string_view originalHold) {
    return fields({op,terms,originalHold,std::to_string(worldHomeFeeMinor)});
}
std::string worldHomeLegReceipt(std::string_view tx,std::string_view idempotency,std::string_view hash,
        std::string_view op,std::string_view terms,std::string_view hold,std::int64_t delta) {
    return "{\"transactionId\":"+quote(tx)+",\"idempotencyKey\":"+quote(idempotency)+
        ",\"requestHash\":"+quote(hash)+",\"operation\":"+quote(op)+",\"status\":\"committed\","+
        "\"homeScopeFingerprint\":"+quote(terms)+",\"originalHold\":"+quote(hold)+
        ",\"deltaMinor\":"+std::to_string(delta)+"}";
}
bool worldHomeLegExists(sqlite3* db,std::string_view tx,std::string_view who,std::string_view op,
                        std::string_view request,std::string_view terms,std::string_view hold,std::int64_t delta) {
    if(!giftIdValid(tx))return false;
    const auto payload=worldHomeLegPayload(op,terms,op==worldHomeCredit?hold:std::string_view{});
    const auto hash=detail::sha256(payload);
    Statement rec(db,"SELECT r.payload FROM transactions t JOIN receipts r ON r.transactionId=t.transactionId "
                     "WHERE t.transactionId=? AND t.actorUuid=? AND t.operation=? AND t.executorScope=? "
                     "AND t.moduleId=? AND t.idempotencyKey=? AND t.requestId=? AND t.payload=? "
                     "AND t.requestHash=? AND r.requestHash=t.requestHash AND t.status='committed' AND t.resultCode=0");
    rec.text(1,tx);rec.text(2,who);rec.text(3,op);rec.text(4,requestScope({std::string(worldHomeModule)}));
    rec.text(5,worldHomeModule);rec.text(6,request);rec.text(7,request);rec.text(8,payload);rec.text(9,hash);
    auto expected=worldHomeLegReceipt(tx,request,hash,op,terms,hold,delta);
    expected.pop_back();
    expected+=",\"moduleId\":"+quote(worldHomeModule)+",\"requestId\":"+quote(request)+"}";
    if(!rec.row()||rec.string(0)!=expected)return false;
    Statement entry(db,"SELECT uuid,asset,delta FROM entries WHERE transactionId=? LIMIT 2");
    entry.text(1,tx);
    return entry.row()&&entry.string(0)==who&&entry.string(1)=="coin"&&entry.integer(2)==delta&&!entry.row();
}
} // namespace

std::pair<Status,WorldHomeIntent> Core::worldHomeJournal(const Actor& actor,std::string_view world,
                                                        std::string_view order) const {
    if (!rewardId(world) || (!order.empty() && !rewardId(order))) return {Status::Invalid,{}};
    auto* db=impl_->db;
    std::lock_guard lock(impl_->mutex);
    try {
        if (!authenticated(db,actor)) return {Status::PermissionDenied,{}};
        std::string exact(order);
        if (exact.empty()) {
            Statement active(db,"SELECT orderId FROM world_home_holds WHERE playerUuid=? AND state IN (1,2) AND worldId=?");
            active.text(1,actor.uuid());active.text(2,world);
            if(!active.row())return {Status::NotFound,{}};
            exact=active.string(0);
            if(!rewardId(exact)||active.row())return {Status::StorageError,{}};
        }
        const auto row=worldHomeRow(db,exact);
        if(!row||row->owner!=actor.uuid()||row->world!=world)return {Status::NotFound,{}};
        return {Status::Ok,{exact,row->world,row->revision,row->epoch,{}, {},
            static_cast<uint64_t>(row->session),static_cast<uint32_t>(row->slot),static_cast<int32_t>(row->x),
            static_cast<int32_t>(row->y),static_cast<int32_t>(row->z)}};
    } catch(const SqlError& e) {return {sqlStatus(e),{}};}
    catch(...) {return {Status::StorageError,{}};}
}

WorldHomeProof Core::worldHomeHold(const Actor& actor,WorldHomeAction action,const WorldHomeIntent& f) {
    if (action<WorldHomeAction::Read || action>WorldHomeAction::Release ||
        !rewardId(f.order) || !rewardId(f.world) || !rewardId(f.revision) || !rewardId(f.epoch) ||
        !f.session || f.session>INT64_MAX || f.slot<1 || f.slot>4 ||
        f.x < -1048573 || f.x>1048573 || f.z < -1048573 || f.z>1048573 ||
        f.y < -2048 || f.y>2047) return {Status::Invalid};
    if (action==WorldHomeAction::Capture) {
        if (!rewardId(f.attempt) || !rewardId(f.arrival) || f.attempt==f.arrival || f.arrival==f.order)
            return {Status::Invalid};
    } else if (!f.attempt.empty() || !f.arrival.empty()) return {Status::Invalid};
    auto* db=impl_->db;
    std::lock_guard lock(impl_->mutex);
    try {
        Transaction tx(db);
        if (!authenticated(db,actor)) return {Status::PermissionDenied};
        const auto created=now();
        if (created<=0) return {Status::StorageError};
        const auto holdKey="hold:"+f.order;
        const auto releaseKey="release:"+f.order;
        const auto found=worldHomeRow(db,f.order);
        if (!found) {
            if (action!=WorldHomeAction::Hold) return {Status::NotFound};
            Statement active(db,"SELECT 1 FROM world_home_holds WHERE playerUuid=? AND state IN (1,2) LIMIT 1");
            active.text(1,actor.uuid());
            if (active.row()) return {Status::Conflict};
            const auto before=amount(db,actor.uuid(),Asset::Coin);
            if (before<worldHomeFeeMinor) return {Status::InsufficientFunds};
            if (accountRevision(db,actor.uuid(),Asset::Coin)==INT64_MAX) return {Status::Overflow};
            const auto transaction=randomId(db);
            const StoredWorldHome row{actor.uuid(),f.world,f.revision,f.epoch,static_cast<std::int64_t>(f.session),
                f.slot,f.x,f.y,f.z,{Status::Ok,WorldHomeState::Held,transaction,{},{},{},created,created,false}};
            const auto terms=worldHomeSignature(f.order,row);
            const auto payload=worldHomeLegPayload(worldHomeDebit,terms,{});
            const auto hash=detail::sha256(payload);
            const DomainRequestMetadata metadata{std::string(worldHomeModule),"world.home.held",holdKey};
            impl_->record(transaction,holdKey,hash,payload,worldHomeDebit,actor,
                          "Reserved fixed ordinary home fare",created,metadata,actor.uuid());
            Statement add(db,"INSERT INTO world_home_holds(orderId,playerUuid,worldId,slot,homeRevision,x,y,z,"
                             "epoch,session,state,holdTx,openedAt,changedAt) VALUES(?,?,?,?,?,?,?,?,?,?,1,?,?,?)");
            add.text(1,f.order);add.text(2,actor.uuid());add.text(3,f.world);add.number(4,f.slot);
            add.text(5,f.revision);add.number(6,f.x);add.number(7,f.y);add.number(8,f.z);
            add.text(9,f.epoch);add.number(10,row.session);add.text(11,transaction);
            add.number(12,created);add.number(13,created);add.done();
            const auto after=before-worldHomeFeeMinor;
            writeBalance(db,actor.uuid(),Asset::Coin,after);
            impl_->inject(FaultPoint::AfterDebit);
            impl_->entry(transaction,actor.uuid(),Asset::Coin,-worldHomeFeeMinor,after,created);
            (void)impl_->complete(tx,transaction,hash,worldHomeLegReceipt(transaction,holdKey,hash,
                worldHomeDebit,terms,transaction,-worldHomeFeeMinor),created,Status::Ok,metadata);
            return row.proof;
        }
        const auto& old=*found;
        if (old.owner!=actor.uuid()) return {Status::NotFound};
        if (old.world!=f.world || old.revision!=f.revision || old.slot!=f.slot ||
            old.x!=f.x || old.y!=f.y || old.z!=f.z) return {Status::Conflict};
        const auto terms=worldHomeSignature(f.order,old);
        const auto& proof=old.proof;
        if (!worldHomeLegExists(db,proof.holdTx,actor.uuid(),worldHomeDebit,holdKey,terms,
                                proof.holdTx,-worldHomeFeeMinor) ||
            (proof.state==WorldHomeState::Released && !worldHomeLegExists(db,proof.releaseTx,
                actor.uuid(),worldHomeCredit,releaseKey,terms,proof.holdTx,worldHomeFeeMinor)))
            return {Status::StorageError};
        if (action==WorldHomeAction::Read) {tx.commit();return proof;}
        if (created<proof.changedAt) return {Status::Conflict};
        const bool originalSession=old.epoch==f.epoch && old.session==static_cast<std::int64_t>(f.session);
        if (action==WorldHomeAction::Hold) {
            if (!originalSession) return {Status::Conflict};
            tx.commit();
            return proof; // Never creates a second debit or movement authority.
        }
        if (action==WorldHomeAction::Release) {
            if (proof.state==WorldHomeState::Released) {tx.commit();return proof;}
            if (proof.state!=WorldHomeState::Held) return {Status::Conflict};
            const auto before=amount(db,actor.uuid(),Asset::Coin);
            if (before>INT64_MAX-worldHomeFeeMinor || accountRevision(db,actor.uuid(),Asset::Coin)==INT64_MAX)
                return {Status::Overflow}; // Escrow remains held; do not silently erase it.
            const auto refund=randomId(db);
            const auto payload=worldHomeLegPayload(worldHomeCredit,terms,proof.holdTx);
            const auto hash=detail::sha256(payload);
            const DomainRequestMetadata metadata{std::string(worldHomeModule),"world.home.released",releaseKey};
            impl_->record(refund,releaseKey,hash,payload,worldHomeCredit,actor,
                          "Released exact unattempted ordinary home hold",created,metadata,actor.uuid());
            Statement update(db,"UPDATE world_home_holds SET state=4,releaseTx=?,changedAt=? WHERE orderId=? AND state=1");
            update.text(1,refund);update.number(2,created);update.text(3,f.order);update.done();
            if (sqlite3_changes(db)!=1) return {Status::Conflict};
            const auto after=before+worldHomeFeeMinor;
            writeBalance(db,actor.uuid(),Asset::Coin,after);
            impl_->entry(refund,actor.uuid(),Asset::Coin,worldHomeFeeMinor,after,created);
            (void)impl_->complete(tx,refund,hash,worldHomeLegReceipt(refund,releaseKey,hash,
                worldHomeCredit,terms,proof.holdTx,worldHomeFeeMinor),created,Status::Ok,metadata);
            auto out=proof;out.state=WorldHomeState::Released;out.releaseTx=refund;out.changedAt=created;
            return out;
        }
        if (!originalSession) return {Status::Conflict};
        if (action==WorldHomeAction::Begin) {
            if (proof.state==WorldHomeState::Begun) {tx.commit();return proof;}
            if (proof.state!=WorldHomeState::Held || created-proof.openedAt>=worldHomeHeldWindowMs)
                return {Status::Conflict};
            const auto attempt=randomId(db).substr(3);
            if (!rewardId(attempt)) return {Status::StorageError};
            Statement update(db,"UPDATE world_home_holds SET state=2,attemptId=?,changedAt=? WHERE state=1 AND orderId=?");
            update.text(1,attempt);update.number(2,created);update.text(3,f.order);update.done();
            if (sqlite3_changes(db)!=1) return {Status::Conflict};
            impl_->inject(FaultPoint::BeforeCommit);
            tx.commit();
            impl_->inject(FaultPoint::AfterCommit);
            auto out=proof;out.state=WorldHomeState::Begun;out.attempt=attempt;out.changedAt=created;out.fresh=true;
            return out;
        }
        if (proof.attempt!=f.attempt) return {Status::Conflict};
        if (proof.state==WorldHomeState::Captured) {
            if (proof.arrival!=f.arrival) return {Status::Conflict};
            tx.commit();
            return proof;
        }
        if (proof.state!=WorldHomeState::Begun || created-proof.changedAt>=worldHomeHeldWindowMs)
            return {Status::Conflict};
        Statement update(db,"UPDATE world_home_holds SET state=3,arrivalId=?,changedAt=? WHERE orderId=? AND state=2");
        update.text(1,f.arrival);update.number(2,created);update.text(3,f.order);update.done();
        if (sqlite3_changes(db)!=1) return {Status::Conflict};
        impl_->inject(FaultPoint::BeforeCommit);
        tx.commit();
        impl_->inject(FaultPoint::AfterCommit);
        // Capture spends already-removed escrow. There is no second debit.
        auto out=proof;out.state=WorldHomeState::Captured;out.arrival=f.arrival;out.changedAt=created;
        return out;
    } catch (const SqlError& e) {return {sqlStatus(e)};}
    catch (...) {return {Status::StorageError};}
}

namespace {
constexpr std::string_view deathFareModule="core.world-death-return";
constexpr std::string_view deathFareDebit="world_death_hold",deathFareRefund="world_death_release";
struct StoredDeathFare {
    std::string owner,world,death,epoch;
    std::int64_t session{},diedAt{},x{},y{},z{};
    std::uint64_t openedTick{},changedTick{};
    WorldDeathFareProof proof;
};
std::optional<StoredDeathFare> deathFareRow(sqlite3* db,std::string_view order) {
    Statement q(db,"SELECT playerUuid,worldId,deathId,epoch,session,diedAt,x,y,z,openedTick,changedTick,"
                   "state,holdTx,coalesce(releaseTx,''),coalesce(attemptId,''),coalesce(arrivalId,''),openedAt,changedAt "
                   "FROM world_death_return_holds WHERE orderId=?");
    q.text(1,order);
    if(!q.row())return {};
    return StoredDeathFare{q.string(0),q.string(1),q.string(2),q.string(3),
        q.integer(4),q.integer(5),q.integer(6),q.integer(7),q.integer(8),
        static_cast<std::uint64_t>(q.integer(9)),static_cast<std::uint64_t>(q.integer(10)),
        {Status::Ok,static_cast<WorldDeathFareState>(q.integer(11)),q.string(12),q.string(13),q.string(14),
         q.string(15),q.integer(16),q.integer(17),false,false}};
}
std::string deathFareFingerprint(std::string_view order,const StoredDeathFare& row) {
    // Preserve private death geometry only in the original scope row.
    return detail::sha256(fields({"original-death-return-v1",order,row.owner,row.world,row.death,row.epoch,
        std::to_string(row.session),std::to_string(row.diedAt),std::to_string(row.x),std::to_string(row.y),
        std::to_string(row.z),std::to_string(row.openedTick)}));
}
std::string deathFareTerms(std::string_view action,std::string_view fingerprint,std::string_view original) {
    return fields({action,fingerprint,original,std::to_string(worldDeathFareMinor)});
}
std::string deathFareReceipt(std::string_view tx,std::string_view req,std::string_view hash,
        std::string_view op,std::string_view fingerprint,std::string_view original,std::int64_t delta) {
    return "{\"transactionId\":"+quote(tx)+",\"idempotencyKey\":"+quote(req)+
        ",\"requestHash\":"+quote(hash)+",\"operation\":"+quote(op)+",\"status\":\"committed\","+
        "\"deathReturnFingerprint\":"+quote(fingerprint)+",\"originalHold\":"+quote(original)+
        ",\"deltaMinor\":"+std::to_string(delta)+"}";
}
bool deathFareLegProof(sqlite3* db,std::string_view tx,std::string_view actor,std::string_view op,
                      std::string_view req,std::string_view fingerprint,std::string_view hold,std::int64_t delta) {
    if(!giftIdValid(tx))return false;
    const auto payload=deathFareTerms(op,fingerprint,op==deathFareRefund?hold:std::string_view{});
    const auto hash=detail::sha256(payload);
    Statement q(db,"SELECT r.payload FROM transactions t JOIN receipts r ON r.transactionId=t.transactionId "
                   "WHERE t.transactionId=? AND t.actorUuid=? AND t.operation=? AND t.executorScope=? AND "
                   "t.moduleId=? AND t.idempotencyKey=? AND t.requestId=? AND t.payload=? AND t.requestHash=? "
                   "AND r.requestHash=t.requestHash AND t.status='committed' AND t.resultCode=0");
    q.text(1,tx);q.text(2,actor);q.text(3,op);q.text(4,requestScope({std::string(deathFareModule)}));
    q.text(5,deathFareModule);q.text(6,req);q.text(7,req);q.text(8,payload);q.text(9,hash);
    auto expected=deathFareReceipt(tx,req,hash,op,fingerprint,hold,delta);
    expected.pop_back();
    expected+=",\"moduleId\":"+quote(deathFareModule)+",\"requestId\":"+quote(req)+"}";
    if(!q.row()||q.string(0)!=expected)return false;
    Statement posting(db,"SELECT uuid,asset,delta FROM entries WHERE transactionId=? LIMIT 2");
    posting.text(1,tx);
    return posting.row()&&posting.string(0)==actor&&posting.string(1)=="coin"&&
        posting.integer(2)==delta&&!posting.row();
}
} // namespace

std::pair<Status,WorldDeathFareIntent> Core::worldDeathFareJournal(const Actor& actor,std::string_view world,
                                                                  std::string_view order) const {
    if(!rewardId(world)||(!order.empty()&&!rewardId(order)))return {Status::Invalid,{}};
    auto* db=impl_->db;
    std::lock_guard lock(impl_->mutex);
    try {
        if(!authenticated(db,actor))return {Status::PermissionDenied,{}};
        std::string exact(order);
        if(exact.empty()) {
            Statement q(db,"SELECT orderId FROM world_death_return_holds WHERE playerUuid=? "
                           "AND state IN (1,2) AND worldId=?");
            q.text(1,actor.uuid());q.text(2,world);
            if(!q.row())return {Status::NotFound,{}};
            exact=q.string(0);
            if(!rewardId(exact)||q.row())return {Status::StorageError,{}};
        }
        const auto r=deathFareRow(db,exact);
        if(!r||r->owner!=actor.uuid()||r->world!=world)return {Status::NotFound,{}};
        return {Status::Ok,{exact,r->world,r->death,r->epoch,{}, {},
            static_cast<std::uint64_t>(r->session),0,0,r->diedAt,
            static_cast<int32_t>(r->x),static_cast<int32_t>(r->y),static_cast<int32_t>(r->z)}};
    }catch(const SqlError& e){return {sqlStatus(e),{}};}
    catch(...){return {Status::StorageError,{}};}
}

WorldDeathFareProof Core::worldDeathFare(const Actor& actor,WorldDeathFareAction action,const WorldDeathFareIntent& f) {
    if(action<WorldDeathFareAction::Read||action>WorldDeathFareAction::Release||
       !rewardId(f.order)||!rewardId(f.world)||!rewardId(f.death)||!rewardId(f.epoch)||f.order==f.death||
       !f.session||f.session>INT64_MAX||f.tick>INT64_MAX||f.tick<f.epochStart||f.diedAt<=0||
       f.x < -1048573 || f.x>1048573 || f.z < -1048573 || f.z>1048573 || f.y < -2048 || f.y>=2048)
        return {Status::Invalid};
    if(action==WorldDeathFareAction::Capture) {
        if(!rewardId(f.attempt)||!rewardId(f.arrival)||f.attempt==f.arrival||f.arrival==f.order||f.arrival==f.death)
            return {Status::Invalid};
    }else if(!f.attempt.empty()||!f.arrival.empty())return {Status::Invalid};
    auto* db=impl_->db;
    std::lock_guard lock(impl_->mutex);
    try {
        Transaction tx(db);
        if(!authenticated(db,actor))return {Status::PermissionDenied};
        const auto wall=now();
        if(wall<=0)return {Status::StorageError};
        const auto holdKey="death-hold:"+f.order,refundKey="death-release:"+f.order;
        const auto original=deathFareRow(db,f.order);
        if(!original) {
            if(action!=WorldDeathFareAction::Hold)return {Status::NotFound};
            if(wall<f.diedAt)return {Status::Conflict};
            {
                Statement active(db,"SELECT 1 FROM world_death_return_holds WHERE playerUuid=? AND state IN (1,2)");
                active.text(1,actor.uuid());
                if(active.row())return {Status::Conflict};
                Statement used(db,"SELECT 1 FROM world_death_return_holds WHERE playerUuid=? AND worldId=? "
                                  "AND deathId=? AND state IN (1,2,3)");
                used.text(1,actor.uuid());used.text(2,f.world);used.text(3,f.death);
                if(used.row())return {Status::Conflict};
                Statement last(db,"SELECT epoch,changedTick FROM world_death_return_holds "
                                  "WHERE playerUuid=? AND state=3 ORDER BY id DESC LIMIT 1");
                last.text(1,actor.uuid());
                if(last.row()) {
                    // Same process: trusted steady-clock interval from capture.
                    // Other process: wait a whole interval since this Core opened,
                    // ignoring downtime rather than trusting a wall-clock jump.
                    const auto since=last.string(0)==f.epoch ? static_cast<uint64_t>(last.integer(1)):f.epochStart;
                    if(f.tick<since || f.tick-since<worldDeathCooldownMs) {
                        WorldDeathFareProof unavailable{Status::Conflict};unavailable.coolingDown=true;return unavailable;
                    }
                }
            }
            const auto before=amount(db,actor.uuid(),Asset::Coin);
            if(before<worldDeathFareMinor)return {Status::InsufficientFunds};
            if(accountRevision(db,actor.uuid(),Asset::Coin)==INT64_MAX)return {Status::Overflow};
            const auto transaction=randomId(db);
            const StoredDeathFare row{actor.uuid(),f.world,f.death,f.epoch,static_cast<std::int64_t>(f.session),
                f.diedAt,f.x,f.y,f.z,f.tick,f.tick,{Status::Ok,WorldDeathFareState::Held,transaction,{},{},{},wall,wall}};
            const auto fingerprint=deathFareFingerprint(f.order,row);
            const auto payload=deathFareTerms(deathFareDebit,fingerprint,{});
            const auto hash=detail::sha256(payload);
            const DomainRequestMetadata meta{std::string(deathFareModule),"world.death-return.held",holdKey};
            impl_->record(transaction,holdKey,hash,payload,deathFareDebit,actor,
                          "Reserved fixed fare for exact original death return",wall,meta,actor.uuid());
            Statement add(db,"INSERT INTO world_death_return_holds(orderId,playerUuid,worldId,deathId,diedAt,x,y,z,"
                             "epoch,session,state,holdTx,openedAt,changedAt,openedTick,changedTick) "
                             "VALUES(?,?,?,?,?,?,?,?,?,?,1,?,?,?,?,?)");
            add.text(1,f.order);add.text(2,actor.uuid());add.text(3,f.world);add.text(4,f.death);add.number(5,f.diedAt);
            add.number(6,f.x);add.number(7,f.y);add.number(8,f.z);add.text(9,f.epoch);add.number(10,row.session);
            add.text(11,transaction);add.number(12,wall);add.number(13,wall);
            add.number(14,static_cast<int64_t>(f.tick));add.number(15,static_cast<int64_t>(f.tick));add.done();
            const auto after=before-worldDeathFareMinor;
            writeBalance(db,actor.uuid(),Asset::Coin,after);
            impl_->inject(FaultPoint::AfterDebit);
            impl_->entry(transaction,actor.uuid(),Asset::Coin,-worldDeathFareMinor,after,wall);
            (void)impl_->complete(tx,transaction,hash,deathFareReceipt(transaction,holdKey,hash,
                deathFareDebit,fingerprint,transaction,-worldDeathFareMinor),wall,Status::Ok,meta);
            return row.proof;
        }
        const auto& row=*original;
        if(row.owner!=actor.uuid())return {Status::NotFound};
        if(row.world!=f.world||row.death!=f.death||row.diedAt!=f.diedAt||
           row.x!=f.x||row.y!=f.y||row.z!=f.z)return {Status::Conflict};
        const auto fingerprint=deathFareFingerprint(f.order,row);
        const auto& proof=row.proof;
        if(!deathFareLegProof(db,proof.holdTx,actor.uuid(),deathFareDebit,holdKey,fingerprint,
                             proof.holdTx,-worldDeathFareMinor)||
           (proof.state==WorldDeathFareState::Released&&!deathFareLegProof(db,proof.releaseTx,actor.uuid(),
                deathFareRefund,refundKey,fingerprint,proof.holdTx,worldDeathFareMinor)))return {Status::StorageError};
        if(action==WorldDeathFareAction::Read){tx.commit();return proof;}
        const bool sameEpoch=row.epoch==f.epoch;
        const bool sameSession=sameEpoch&&row.session==static_cast<int64_t>(f.session);
        const auto stamp=std::max(wall,proof.changedAt);
        if(action==WorldDeathFareAction::Hold) {
            if(!sameSession)return {Status::Conflict};
            tx.commit();return proof;
        }
        if(action==WorldDeathFareAction::Release) {
            if(proof.state==WorldDeathFareState::Released){tx.commit();return proof;}
            if(proof.state!=WorldDeathFareState::Held)return {Status::Conflict};
            const auto before=amount(db,actor.uuid(),Asset::Coin);
            if(before>INT64_MAX-worldDeathFareMinor||accountRevision(db,actor.uuid(),Asset::Coin)==INT64_MAX)
                return {Status::Overflow};
            const auto refund=randomId(db);
            const auto payload=deathFareTerms(deathFareRefund,fingerprint,proof.holdTx);
            const auto hash=detail::sha256(payload);
            const DomainRequestMetadata meta{std::string(deathFareModule),"world.death-return.released",refundKey};
            impl_->record(refund,refundKey,hash,payload,deathFareRefund,actor,
                          "Released exact unattempted death return fare",stamp,meta,actor.uuid());
            // Cross-epoch release retains the old process's monotonic stamp.
            Statement update(db,"UPDATE world_death_return_holds SET state=4,releaseTx=?,changedAt=?,changedTick=? "
                                "WHERE orderId=? AND state=1");
            update.text(1,refund);update.number(2,stamp);
            update.number(3,static_cast<int64_t>(sameEpoch?std::max(f.tick,row.changedTick):row.changedTick));
            update.text(4,f.order);update.done();
            if(sqlite3_changes(db)!=1)return {Status::Conflict};
            const auto after=before+worldDeathFareMinor;
            writeBalance(db,actor.uuid(),Asset::Coin,after);
            impl_->entry(refund,actor.uuid(),Asset::Coin,worldDeathFareMinor,after,stamp);
            (void)impl_->complete(tx,refund,hash,deathFareReceipt(refund,refundKey,hash,
                deathFareRefund,fingerprint,proof.holdTx,worldDeathFareMinor),stamp,Status::Ok,meta);
            auto out=proof;out.state=WorldDeathFareState::Released;out.releaseTx=refund;out.changedAt=stamp;return out;
        }
        if(!sameSession||f.tick<row.changedTick)return {Status::Conflict};
        if(action==WorldDeathFareAction::Begin) {
            if(proof.state==WorldDeathFareState::Begun){tx.commit();return proof;}
            if(proof.state!=WorldDeathFareState::Held||f.tick-row.openedTick>=worldDeathActionWindowMs)
                return {Status::Conflict};
            const auto attempt=randomId(db).substr(3);
            if(!rewardId(attempt))return {Status::StorageError};
            Statement update(db,"UPDATE world_death_return_holds SET state=2,attemptId=?,changedAt=?,changedTick=? "
                                "WHERE orderId=? AND state=1");
            update.text(1,attempt);update.number(2,stamp);update.number(3,static_cast<int64_t>(f.tick));
            update.text(4,f.order);update.done();
            if(sqlite3_changes(db)!=1)return {Status::Conflict};
            impl_->inject(FaultPoint::BeforeCommit);tx.commit();impl_->inject(FaultPoint::AfterCommit);
            auto out=proof;out.state=WorldDeathFareState::Begun;out.attempt=attempt;out.changedAt=stamp;out.fresh=true;
            return out;
        }
        if(proof.attempt!=f.attempt)return {Status::Conflict};
        if(proof.state==WorldDeathFareState::Captured) {
            if(proof.arrival!=f.arrival)return {Status::Conflict};
            tx.commit();return proof;
        }
        if(proof.state!=WorldDeathFareState::Begun||f.tick-row.changedTick>=worldDeathActionWindowMs)
            return {Status::Conflict};
        Statement update(db,"UPDATE world_death_return_holds SET state=3,arrivalId=?,changedAt=?,changedTick=? "
                            "WHERE orderId=? AND state=2");
        update.text(1,f.arrival);update.number(2,stamp);update.number(3,static_cast<int64_t>(f.tick));
        update.text(4,f.order);update.done();
        if(sqlite3_changes(db)!=1)return {Status::Conflict};
        impl_->inject(FaultPoint::BeforeCommit);tx.commit();impl_->inject(FaultPoint::AfterCommit);
        // State 3 consumes the already removed hold and starts the cooldown.
        auto out=proof;out.state=WorldDeathFareState::Captured;out.arrival=f.arrival;out.changedAt=stamp;return out;
    }catch(const SqlError& e){return {sqlStatus(e)};}
    catch(...){return {Status::StorageError};}
}

namespace {
constexpr std::string_view roamFareModule="core.world-roam";
constexpr std::string_view roamFareDebit="world_roam_hold",roamFareRefund="world_roam_release";
struct StoredRoamFare {
    std::string owner,world,draw,epoch;
    std::int64_t session{},anchorX{},anchorZ{},x{},y{},z{};
    std::uint64_t openedTick{},changedTick{};
    WorldRoamFareProof proof;
};
std::optional<StoredRoamFare> roamFareRow(sqlite3* db,std::string_view order) {
    Statement q(db,"SELECT playerUuid,worldId,drawId,epoch,session,anchorX,anchorZ,x,y,z,openedTick,changedTick,"
                   "state,holdTx,coalesce(releaseTx,''),coalesce(attemptId,''),coalesce(arrivalId,''),openedAt,changedAt "
                   "FROM world_roam_holds WHERE orderId=?");
    q.text(1,order);
    if(!q.row())return {};
    return StoredRoamFare{q.string(0),q.string(1),q.string(2),q.string(3),
        q.integer(4),q.integer(5),q.integer(6),q.integer(7),q.integer(8),q.integer(9),
        static_cast<std::uint64_t>(q.integer(10)),static_cast<std::uint64_t>(q.integer(11)),
        {Status::Ok,static_cast<WorldRoamFareState>(q.integer(12)),q.string(13),q.string(14),q.string(15),
         q.string(16),q.integer(17),q.integer(18),false,false}};
}
std::string roamFareFingerprint(std::string_view order,const StoredRoamFare& row) {
    // Keep the exact draw, shared spawn anchor and destination private in the native journal.
    return detail::sha256(fields({"world-roam-draw-v1",order,row.owner,row.world,row.draw,row.epoch,
        std::to_string(row.session),std::to_string(row.anchorX),std::to_string(row.anchorZ),std::to_string(row.x),std::to_string(row.y),
        std::to_string(row.z),std::to_string(row.openedTick)}));
}
std::string roamFareTerms(std::string_view action,std::string_view fingerprint,std::string_view original) {
    return fields({action,fingerprint,original,std::to_string(worldRoamFareMinor)});
}
std::string roamFareReceipt(std::string_view tx,std::string_view req,std::string_view hash,
        std::string_view op,std::string_view fingerprint,std::string_view original,std::int64_t delta) {
    return "{\"transactionId\":"+quote(tx)+",\"idempotencyKey\":"+quote(req)+
        ",\"requestHash\":"+quote(hash)+",\"operation\":"+quote(op)+",\"status\":\"committed\","+
        "\"roamDrawFingerprint\":"+quote(fingerprint)+",\"originalHold\":"+quote(original)+
        ",\"deltaMinor\":"+std::to_string(delta)+"}";
}
bool roamFareLegProof(sqlite3* db,std::string_view tx,std::string_view actor,std::string_view op,
                      std::string_view req,std::string_view fingerprint,std::string_view hold,std::int64_t delta) {
    if(!giftIdValid(tx))return false;
    const auto payload=roamFareTerms(op,fingerprint,op==roamFareRefund?hold:std::string_view{});
    const auto hash=detail::sha256(payload);
    Statement q(db,"SELECT r.payload FROM transactions t JOIN receipts r ON r.transactionId=t.transactionId "
                   "WHERE t.transactionId=? AND t.actorUuid=? AND t.operation=? AND t.executorScope=? AND "
                   "t.moduleId=? AND t.idempotencyKey=? AND t.requestId=? AND t.payload=? AND t.requestHash=? "
                   "AND r.requestHash=t.requestHash AND t.status='committed' AND t.resultCode=0");
    q.text(1,tx);q.text(2,actor);q.text(3,op);q.text(4,requestScope({std::string(roamFareModule)}));
    q.text(5,roamFareModule);q.text(6,req);q.text(7,req);q.text(8,payload);q.text(9,hash);
    auto expected=roamFareReceipt(tx,req,hash,op,fingerprint,hold,delta);
    expected.pop_back();
    expected+=",\"moduleId\":"+quote(roamFareModule)+",\"requestId\":"+quote(req)+"}";
    if(!q.row()||q.string(0)!=expected)return false;
    Statement posting(db,"SELECT uuid,asset,delta FROM entries WHERE transactionId=? LIMIT 2");
    posting.text(1,tx);
    return posting.row()&&posting.string(0)==actor&&posting.string(1)=="coin"&&
        posting.integer(2)==delta&&!posting.row();
}
} // namespace

#include "WorldRemoteFare.inc"
std::pair<Status,WorldRoamFareIntent> Core::worldRoamFareJournal(const Actor& actor,std::string_view world,
                                                                  std::string_view order) const {
    if(!rewardId(world)||(!order.empty()&&!rewardId(order)))return {Status::Invalid,{}};
    auto* db=impl_->db;
    std::lock_guard lock(impl_->mutex);
    try {
        if(!authenticated(db,actor))return {Status::PermissionDenied,{}};
        std::string exact(order);
        if(exact.empty()) {
            Statement q(db,"SELECT orderId FROM world_roam_holds WHERE playerUuid=? "
                           "AND state IN (1,2) AND worldId=?");
            q.text(1,actor.uuid());q.text(2,world);
            if(!q.row())return {Status::NotFound,{}};
            exact=q.string(0);
            if(!rewardId(exact)||q.row())return {Status::StorageError,{}};
        }
        const auto r=roamFareRow(db,exact);
        if(!r||r->owner!=actor.uuid()||r->world!=world)return {Status::NotFound,{}};
        return {Status::Ok,{exact,r->world,r->draw,r->epoch,{}, {},
            static_cast<std::uint64_t>(r->session),0,0,static_cast<int32_t>(r->anchorX),static_cast<int32_t>(r->anchorZ),
            static_cast<int32_t>(r->x),static_cast<int32_t>(r->y),static_cast<int32_t>(r->z)}};
    }catch(const SqlError& e){return {sqlStatus(e),{}};}
    catch(...){return {Status::StorageError,{}};}
}

WorldRoamFareProof Core::worldRoamFare(const Actor& actor,WorldRoamFareAction action,const WorldRoamFareIntent& f) {
    if(action<WorldRoamFareAction::Read||action>WorldRoamFareAction::Release||
       !rewardId(f.order)||!rewardId(f.world)||!rewardId(f.draw)||!rewardId(f.epoch)||f.order==f.draw||
       !f.session||f.session>INT64_MAX||f.tick>INT64_MAX||f.tick<f.epochStart||
       f.anchorX < -1048573 || f.anchorX>1048573 || f.anchorZ < -1048573 || f.anchorZ>1048573 ||
       f.x < -1048573 || f.x>1048573 || f.z < -1048573 || f.z>1048573 || f.y < -2048 || f.y>=2048)
        return {Status::Invalid};
    const auto dx=static_cast<int64_t>(f.x)-f.anchorX,dz=static_cast<int64_t>(f.z)-f.anchorZ;
    const auto distance=dx*dx+dz*dz;
    if(distance<250000||distance>36000000)return {Status::Invalid};
    if(action==WorldRoamFareAction::Capture) {
        if(!rewardId(f.attempt)||!rewardId(f.arrival)||f.attempt==f.arrival||f.arrival==f.order||f.arrival==f.draw)
            return {Status::Invalid};
    }else if(!f.attempt.empty()||!f.arrival.empty())return {Status::Invalid};
    auto* db=impl_->db;
    std::lock_guard lock(impl_->mutex);
    try {
        Transaction tx(db);
        if(!authenticated(db,actor))return {Status::PermissionDenied};
        const auto wall=now();
        if(wall<=0)return {Status::StorageError};
        const auto holdKey="roam-hold:"+f.order,refundKey="roam-release:"+f.order;
        const auto original=roamFareRow(db,f.order);
        if(!original) {
            if(action!=WorldRoamFareAction::Hold)return {Status::NotFound};
            {
                Statement active(db,"SELECT 1 FROM world_roam_holds WHERE playerUuid=? AND state IN (1,2)");
                active.text(1,actor.uuid());
                if(active.row())return {Status::Conflict};
                Statement used(db,"SELECT 1 FROM world_roam_holds WHERE drawId=?");
                used.text(1,f.draw);
                if(used.row())return {Status::Conflict};
                Statement last(db,"SELECT epoch,changedTick FROM world_roam_holds "
                                  "WHERE playerUuid=? AND state=3 ORDER BY id DESC LIMIT 1");
                last.text(1,actor.uuid());
                if(last.row()) {
                    // Same process: trusted steady-clock interval from capture.
                    // Other process: wait a whole interval since this Core opened,
                    // ignoring downtime rather than trusting a wall-clock jump.
                    const auto since=last.string(0)==f.epoch ? static_cast<uint64_t>(last.integer(1)):f.epochStart;
                    if(f.tick<since || f.tick-since<worldRoamCooldownMs) {
                        WorldRoamFareProof unavailable{Status::Conflict};unavailable.coolingDown=true;return unavailable;
                    }
                }
            }
            const auto before=amount(db,actor.uuid(),Asset::Coin);
            if(before<worldRoamFareMinor)return {Status::InsufficientFunds};
            if(accountRevision(db,actor.uuid(),Asset::Coin)==INT64_MAX)return {Status::Overflow};
            const auto transaction=randomId(db);
            const StoredRoamFare row{actor.uuid(),f.world,f.draw,f.epoch,static_cast<std::int64_t>(f.session),
                f.anchorX,f.anchorZ,f.x,f.y,f.z,f.tick,f.tick,{Status::Ok,WorldRoamFareState::Held,transaction,{},{},{},wall,wall}};
            const auto fingerprint=roamFareFingerprint(f.order,row);
            const auto payload=roamFareTerms(roamFareDebit,fingerprint,{});
            const auto hash=detail::sha256(payload);
            const DomainRequestMetadata meta{std::string(roamFareModule),"world.roam.held",holdKey};
            impl_->record(transaction,holdKey,hash,payload,roamFareDebit,actor,
                          "Reserved fixed fare for exact server-drawn roaming",wall,meta,actor.uuid());
            Statement add(db,"INSERT INTO world_roam_holds(orderId,playerUuid,worldId,drawId,anchorX,anchorZ,x,y,z,"
                             "epoch,session,state,holdTx,openedAt,changedAt,openedTick,changedTick) "
                             "VALUES(?,?,?,?,?,?,?,?,?,?,?,1,?,?,?,?,?)");
            add.text(1,f.order);add.text(2,actor.uuid());add.text(3,f.world);add.text(4,f.draw);add.number(5,f.anchorX);
            add.number(6,f.anchorZ);add.number(7,f.x);add.number(8,f.y);add.number(9,f.z);
            add.text(10,f.epoch);add.number(11,row.session);add.text(12,transaction);
            add.number(13,wall);add.number(14,wall);
            add.number(15,static_cast<int64_t>(f.tick));add.number(16,static_cast<int64_t>(f.tick));add.done();
            const auto after=before-worldRoamFareMinor;
            writeBalance(db,actor.uuid(),Asset::Coin,after);
            impl_->inject(FaultPoint::AfterDebit);
            impl_->entry(transaction,actor.uuid(),Asset::Coin,-worldRoamFareMinor,after,wall);
            (void)impl_->complete(tx,transaction,hash,roamFareReceipt(transaction,holdKey,hash,
                roamFareDebit,fingerprint,transaction,-worldRoamFareMinor),wall,Status::Ok,meta);
            return row.proof;
        }
        const auto& row=*original;
        if(row.owner!=actor.uuid())return {Status::NotFound};
        if(row.world!=f.world||row.draw!=f.draw||row.anchorX!=f.anchorX||row.anchorZ!=f.anchorZ||
           row.x!=f.x||row.y!=f.y||row.z!=f.z)return {Status::Conflict};
        const auto fingerprint=roamFareFingerprint(f.order,row);
        const auto& proof=row.proof;
        if(!roamFareLegProof(db,proof.holdTx,actor.uuid(),roamFareDebit,holdKey,fingerprint,
                             proof.holdTx,-worldRoamFareMinor)||
           (proof.state==WorldRoamFareState::Released&&!roamFareLegProof(db,proof.releaseTx,actor.uuid(),
                roamFareRefund,refundKey,fingerprint,proof.holdTx,worldRoamFareMinor)))return {Status::StorageError};
        if(action==WorldRoamFareAction::Read){tx.commit();return proof;}
        const bool sameEpoch=row.epoch==f.epoch;
        const bool sameSession=sameEpoch&&row.session==static_cast<int64_t>(f.session);
        const auto stamp=std::max(wall,proof.changedAt);
        if(action==WorldRoamFareAction::Hold) {
            if(!sameSession)return {Status::Conflict};
            tx.commit();return proof;
        }
        if(action==WorldRoamFareAction::Release) {
            if(proof.state==WorldRoamFareState::Released){tx.commit();return proof;}
            if(proof.state!=WorldRoamFareState::Held)return {Status::Conflict};
            const auto before=amount(db,actor.uuid(),Asset::Coin);
            if(before>INT64_MAX-worldRoamFareMinor||accountRevision(db,actor.uuid(),Asset::Coin)==INT64_MAX)
                return {Status::Overflow};
            const auto refund=randomId(db);
            const auto payload=roamFareTerms(roamFareRefund,fingerprint,proof.holdTx);
            const auto hash=detail::sha256(payload);
            const DomainRequestMetadata meta{std::string(roamFareModule),"world.roam.released",refundKey};
            impl_->record(refund,refundKey,hash,payload,roamFareRefund,actor,
                          "Released exact unattempted roaming fare",stamp,meta,actor.uuid());
            // Cross-epoch release retains the old process's monotonic stamp.
            Statement update(db,"UPDATE world_roam_holds SET state=4,releaseTx=?,changedAt=?,changedTick=? "
                                "WHERE orderId=? AND state=1");
            update.text(1,refund);update.number(2,stamp);
            update.number(3,static_cast<int64_t>(sameEpoch?std::max(f.tick,row.changedTick):row.changedTick));
            update.text(4,f.order);update.done();
            if(sqlite3_changes(db)!=1)return {Status::Conflict};
            const auto after=before+worldRoamFareMinor;
            writeBalance(db,actor.uuid(),Asset::Coin,after);
            impl_->entry(refund,actor.uuid(),Asset::Coin,worldRoamFareMinor,after,stamp);
            (void)impl_->complete(tx,refund,hash,roamFareReceipt(refund,refundKey,hash,
                roamFareRefund,fingerprint,proof.holdTx,worldRoamFareMinor),stamp,Status::Ok,meta);
            auto out=proof;out.state=WorldRoamFareState::Released;out.releaseTx=refund;out.changedAt=stamp;return out;
        }
        if(!sameSession||f.tick<row.changedTick)return {Status::Conflict};
        if(action==WorldRoamFareAction::Begin) {
            if(proof.state==WorldRoamFareState::Begun){tx.commit();return proof;}
            if(proof.state!=WorldRoamFareState::Held||f.tick-row.openedTick>=worldRoamActionWindowMs)
                return {Status::Conflict};
            const auto attempt=randomId(db).substr(3);
            if(!rewardId(attempt))return {Status::StorageError};
            Statement update(db,"UPDATE world_roam_holds SET state=2,attemptId=?,changedAt=?,changedTick=? "
                                "WHERE orderId=? AND state=1");
            update.text(1,attempt);update.number(2,stamp);update.number(3,static_cast<int64_t>(f.tick));
            update.text(4,f.order);update.done();
            if(sqlite3_changes(db)!=1)return {Status::Conflict};
            impl_->inject(FaultPoint::BeforeCommit);tx.commit();impl_->inject(FaultPoint::AfterCommit);
            auto out=proof;out.state=WorldRoamFareState::Begun;out.attempt=attempt;out.changedAt=stamp;out.fresh=true;
            return out;
        }
        if(proof.attempt!=f.attempt)return {Status::Conflict};
        if(proof.state==WorldRoamFareState::Captured) {
            if(proof.arrival!=f.arrival)return {Status::Conflict};
            tx.commit();return proof;
        }
        if(proof.state!=WorldRoamFareState::Begun||f.tick-row.changedTick>=worldRoamActionWindowMs)
            return {Status::Conflict};
        Statement update(db,"UPDATE world_roam_holds SET state=3,arrivalId=?,changedAt=?,changedTick=? "
                            "WHERE orderId=? AND state=2");
        update.text(1,f.arrival);update.number(2,stamp);update.number(3,static_cast<int64_t>(f.tick));
        update.text(4,f.order);update.done();
        if(sqlite3_changes(db)!=1)return {Status::Conflict};
        impl_->inject(FaultPoint::BeforeCommit);tx.commit();impl_->inject(FaultPoint::AfterCommit);
        // State 3 consumes the already removed hold and starts the cooldown.
        auto out=proof;out.state=WorldRoamFareState::Captured;out.arrival=f.arrival;out.changedAt=stamp;return out;
    }catch(const SqlError& e){return {sqlStatus(e)};}
    catch(...){return {Status::StorageError};}
}

namespace {
constexpr std::string_view pairFareModule="core.world-pair";
constexpr std::string_view pairFareDebit="world_pair_hold",pairFareRefund="world_pair_release";
struct StoredPairFare {
    std::string owner,world,invite,epoch,peer;
    std::int64_t session{},peerSession{},x{},y{},z{};
    std::uint64_t openedTick{},changedTick{};
    WorldPairFareProof proof;
};
std::optional<StoredPairFare> pairFareRow(sqlite3* db,std::string_view order) {
    Statement q(db,"SELECT playerUuid,worldId,invitationId,epoch,session,peerId,peerSession,x,y,z,openedTick,changedTick,"
                   "state,holdTx,coalesce(releaseTx,''),coalesce(attemptId,''),coalesce(arrivalId,''),openedAt,changedAt "
                   "FROM world_pair_holds WHERE orderId=?");
    q.text(1,order);
    if(!q.row())return {};
    return StoredPairFare{q.string(0),q.string(1),q.string(2),q.string(3),q.string(5),
        q.integer(4),q.integer(6),q.integer(7),q.integer(8),q.integer(9),
        static_cast<std::uint64_t>(q.integer(10)),static_cast<std::uint64_t>(q.integer(11)),
        {Status::Ok,static_cast<WorldPairFareState>(q.integer(12)),q.string(13),q.string(14),q.string(15),
         q.string(16),q.integer(17),q.integer(18),false}};
}
std::string pairFareFingerprint(std::string_view order,const StoredPairFare& row) {
    // Keep the exact invitation, peer and location private in the native journal.
    return detail::sha256(fields({"world-pair-invitation-v1",order,row.owner,row.world,row.invite,row.epoch,
        std::to_string(row.session),row.peer,std::to_string(row.peerSession),std::to_string(row.x),std::to_string(row.y),
        std::to_string(row.z),std::to_string(row.openedTick)}));
}
std::string pairFareTerms(std::string_view action,std::string_view fingerprint,std::string_view original) {
    return fields({action,fingerprint,original,std::to_string(worldPairFareMinor)});
}
std::string pairFareReceipt(std::string_view tx,std::string_view req,std::string_view hash,
        std::string_view op,std::string_view fingerprint,std::string_view original,std::int64_t delta) {
    return "{\"transactionId\":"+quote(tx)+",\"idempotencyKey\":"+quote(req)+
        ",\"requestHash\":"+quote(hash)+",\"operation\":"+quote(op)+",\"status\":\"committed\","+
        "\"pairInvitationFingerprint\":"+quote(fingerprint)+",\"originalHold\":"+quote(original)+
        ",\"deltaMinor\":"+std::to_string(delta)+"}";
}
bool pairFareLegProof(sqlite3* db,std::string_view tx,std::string_view actor,std::string_view op,
                      std::string_view req,std::string_view fingerprint,std::string_view hold,std::int64_t delta) {
    if(!giftIdValid(tx))return false;
    const auto payload=pairFareTerms(op,fingerprint,op==pairFareRefund?hold:std::string_view{});
    const auto hash=detail::sha256(payload);
    Statement q(db,"SELECT r.payload FROM transactions t JOIN receipts r ON r.transactionId=t.transactionId "
                   "WHERE t.transactionId=? AND t.actorUuid=? AND t.operation=? AND t.executorScope=? AND "
                   "t.moduleId=? AND t.idempotencyKey=? AND t.requestId=? AND t.payload=? AND t.requestHash=? "
                   "AND r.requestHash=t.requestHash AND t.status='committed' AND t.resultCode=0");
    q.text(1,tx);q.text(2,actor);q.text(3,op);q.text(4,requestScope({std::string(pairFareModule)}));
    q.text(5,pairFareModule);q.text(6,req);q.text(7,req);q.text(8,payload);q.text(9,hash);
    auto expected=pairFareReceipt(tx,req,hash,op,fingerprint,hold,delta);
    expected.pop_back();
    expected+=",\"moduleId\":"+quote(pairFareModule)+",\"requestId\":"+quote(req)+"}";
    if(!q.row()||q.string(0)!=expected)return false;
    Statement posting(db,"SELECT uuid,asset,delta FROM entries WHERE transactionId=? LIMIT 2");
    posting.text(1,tx);
    return posting.row()&&posting.string(0)==actor&&posting.string(1)=="coin"&&
        posting.integer(2)==delta&&!posting.row();
}
} // namespace

std::pair<Status,WorldPairFareIntent> Core::worldPairFareJournal(const Actor& actor,std::string_view world,
                                                                  std::string_view order) const {
    if(!rewardId(world)||(!order.empty()&&!rewardId(order)))return {Status::Invalid,{}};
    auto* db=impl_->db;
    std::lock_guard lock(impl_->mutex);
    try {
        if(!authenticated(db,actor))return {Status::PermissionDenied,{}};
        std::string exact(order);
        if(exact.empty()) {
            Statement q(db,"SELECT orderId FROM world_pair_holds WHERE playerUuid=? "
                           "AND state IN (1,2) AND worldId=?");
            q.text(1,actor.uuid());q.text(2,world);
            if(!q.row())return {Status::NotFound,{}};
            exact=q.string(0);
            if(!rewardId(exact)||q.row())return {Status::StorageError,{}};
        }
        const auto r=pairFareRow(db,exact);
        if(!r||r->owner!=actor.uuid()||r->world!=world)return {Status::NotFound,{}};
        return {Status::Ok,{exact,r->world,r->invite,r->peer,r->epoch,{}, {},
            static_cast<std::uint64_t>(r->session),static_cast<std::uint64_t>(r->peerSession),0,
            static_cast<int32_t>(r->x),static_cast<int32_t>(r->y),static_cast<int32_t>(r->z)}};
    }catch(const SqlError& e){return {sqlStatus(e),{}};}
    catch(...){return {Status::StorageError,{}};}
}

WorldPairFareProof Core::worldPairFare(const Actor& actor,WorldPairFareAction action,const WorldPairFareIntent& f) {
    if(action<WorldPairFareAction::Read||action>WorldPairFareAction::Release||
       !rewardId(f.order)||!rewardId(f.world)||!rewardId(f.invite)||!rewardId(f.epoch)||f.order==f.invite||
       !f.session||f.session>INT64_MAX||!f.peerSession||f.peerSession>INT64_MAX||f.tick>INT64_MAX||
       !rewardId(f.peer)||"player_"+f.peer==actor.playerId()||
       f.x < -1048573 || f.x>1048573 || f.z < -1048573 || f.z>1048573 || f.y < -2048 || f.y>=2048)
        return {Status::Invalid};
    if(action==WorldPairFareAction::Capture) {
        if(!rewardId(f.attempt)||!rewardId(f.arrival)||f.attempt==f.arrival||f.arrival==f.order||f.arrival==f.invite)
            return {Status::Invalid};
    }else if(!f.attempt.empty()||!f.arrival.empty())return {Status::Invalid};
    auto* db=impl_->db;
    std::lock_guard lock(impl_->mutex);
    try {
        Transaction tx(db);
        if(!authenticated(db,actor))return {Status::PermissionDenied};
        const auto wall=now();
        if(wall<=0)return {Status::StorageError};
        const auto holdKey="pair-hold:"+f.order,refundKey="pair-release:"+f.order;
        const auto original=pairFareRow(db,f.order);
        if(!original) {
            if(action!=WorldPairFareAction::Hold)return {Status::NotFound};
            {
                Statement active(db,"SELECT 1 FROM world_pair_holds WHERE playerUuid=? AND state IN (1,2)");
                active.text(1,actor.uuid());
                if(active.row())return {Status::Conflict};
                Statement used(db,"SELECT 1 FROM world_pair_holds WHERE invitationId=?");
                used.text(1,f.invite);
                if(used.row())return {Status::Conflict};
            }
            const auto before=amount(db,actor.uuid(),Asset::Coin);
            if(before<worldPairFareMinor)return {Status::InsufficientFunds};
            if(accountRevision(db,actor.uuid(),Asset::Coin)==INT64_MAX)return {Status::Overflow};
            const auto transaction=randomId(db);
            const StoredPairFare row{actor.uuid(),f.world,f.invite,f.epoch,f.peer,static_cast<std::int64_t>(f.session),
                static_cast<std::int64_t>(f.peerSession),f.x,f.y,f.z,f.tick,f.tick,{Status::Ok,WorldPairFareState::Held,transaction,{},{},{},wall,wall}};
            const auto fingerprint=pairFareFingerprint(f.order,row);
            const auto payload=pairFareTerms(pairFareDebit,fingerprint,{});
            const auto hash=detail::sha256(payload);
            const DomainRequestMetadata meta{std::string(pairFareModule),"world.pair.held",holdKey};
            impl_->record(transaction,holdKey,hash,payload,pairFareDebit,actor,
                          "Reserved fixed fare for the exact accepted player-pair invitation",wall,meta,actor.uuid());
            Statement add(db,"INSERT INTO world_pair_holds(orderId,playerUuid,worldId,invitationId,peerId,peerSession,x,y,z,"
                             "epoch,session,state,holdTx,openedAt,changedAt,openedTick,changedTick) "
                             "VALUES(?,?,?,?,?,?,?,?,?,?,?,1,?,?,?,?,?)");
            add.text(1,f.order);add.text(2,actor.uuid());add.text(3,f.world);add.text(4,f.invite);add.text(5,f.peer);
            add.number(6,static_cast<int64_t>(f.peerSession));add.number(7,f.x);add.number(8,f.y);add.number(9,f.z);
            add.text(10,f.epoch);add.number(11,row.session);add.text(12,transaction);
            add.number(13,wall);add.number(14,wall);
            add.number(15,static_cast<int64_t>(f.tick));add.number(16,static_cast<int64_t>(f.tick));add.done();
            const auto after=before-worldPairFareMinor;
            writeBalance(db,actor.uuid(),Asset::Coin,after);
            impl_->inject(FaultPoint::AfterDebit);
            impl_->entry(transaction,actor.uuid(),Asset::Coin,-worldPairFareMinor,after,wall);
            (void)impl_->complete(tx,transaction,hash,pairFareReceipt(transaction,holdKey,hash,
                pairFareDebit,fingerprint,transaction,-worldPairFareMinor),wall,Status::Ok,meta);
            return row.proof;
        }
        const auto& row=*original;
        if(row.owner!=actor.uuid())return {Status::NotFound};
        if(row.world!=f.world||row.invite!=f.invite||row.peer!=f.peer||row.peerSession!=static_cast<int64_t>(f.peerSession)||
           row.x!=f.x||row.y!=f.y||row.z!=f.z)return {Status::Conflict};
        const auto fingerprint=pairFareFingerprint(f.order,row);
        const auto& proof=row.proof;
        if(!pairFareLegProof(db,proof.holdTx,actor.uuid(),pairFareDebit,holdKey,fingerprint,
                             proof.holdTx,-worldPairFareMinor)||
           (proof.state==WorldPairFareState::Released&&!pairFareLegProof(db,proof.releaseTx,actor.uuid(),
                pairFareRefund,refundKey,fingerprint,proof.holdTx,worldPairFareMinor)))return {Status::StorageError};
        if(action==WorldPairFareAction::Read){tx.commit();return proof;}
        const bool sameEpoch=row.epoch==f.epoch;
        const bool sameSession=sameEpoch&&row.session==static_cast<int64_t>(f.session);
        const auto stamp=std::max(wall,proof.changedAt);
        if(action==WorldPairFareAction::Hold) {
            if(!sameSession)return {Status::Conflict};
            tx.commit();return proof;
        }
        if(action==WorldPairFareAction::Release) {
            if(proof.state==WorldPairFareState::Released){tx.commit();return proof;}
            if(proof.state!=WorldPairFareState::Held)return {Status::Conflict};
            const auto before=amount(db,actor.uuid(),Asset::Coin);
            if(before>INT64_MAX-worldPairFareMinor||accountRevision(db,actor.uuid(),Asset::Coin)==INT64_MAX)
                return {Status::Overflow};
            const auto refund=randomId(db);
            const auto payload=pairFareTerms(pairFareRefund,fingerprint,proof.holdTx);
            const auto hash=detail::sha256(payload);
            const DomainRequestMetadata meta{std::string(pairFareModule),"world.pair.released",refundKey};
            impl_->record(refund,refundKey,hash,payload,pairFareRefund,actor,
                          "Released exact unattempted player-pair fare",stamp,meta,actor.uuid());
            // Cross-epoch release retains the old process's monotonic stamp.
            Statement update(db,"UPDATE world_pair_holds SET state=4,releaseTx=?,changedAt=?,changedTick=? "
                                "WHERE orderId=? AND state=1");
            update.text(1,refund);update.number(2,stamp);
            update.number(3,static_cast<int64_t>(sameEpoch?std::max(f.tick,row.changedTick):row.changedTick));
            update.text(4,f.order);update.done();
            if(sqlite3_changes(db)!=1)return {Status::Conflict};
            const auto after=before+worldPairFareMinor;
            writeBalance(db,actor.uuid(),Asset::Coin,after);
            impl_->entry(refund,actor.uuid(),Asset::Coin,worldPairFareMinor,after,stamp);
            (void)impl_->complete(tx,refund,hash,pairFareReceipt(refund,refundKey,hash,
                pairFareRefund,fingerprint,proof.holdTx,worldPairFareMinor),stamp,Status::Ok,meta);
            auto out=proof;out.state=WorldPairFareState::Released;out.releaseTx=refund;out.changedAt=stamp;return out;
        }
        if(!sameSession||f.tick<row.changedTick)return {Status::Conflict};
        if(action==WorldPairFareAction::Begin) {
            if(proof.state==WorldPairFareState::Begun){tx.commit();return proof;}
            if(proof.state!=WorldPairFareState::Held||f.tick-row.openedTick>=worldPairActionWindowMs)
                return {Status::Conflict};
            const auto attempt=randomId(db).substr(3);
            if(!rewardId(attempt))return {Status::StorageError};
            Statement update(db,"UPDATE world_pair_holds SET state=2,attemptId=?,changedAt=?,changedTick=? "
                                "WHERE orderId=? AND state=1");
            update.text(1,attempt);update.number(2,stamp);update.number(3,static_cast<int64_t>(f.tick));
            update.text(4,f.order);update.done();
            if(sqlite3_changes(db)!=1)return {Status::Conflict};
            impl_->inject(FaultPoint::BeforeCommit);tx.commit();impl_->inject(FaultPoint::AfterCommit);
            auto out=proof;out.state=WorldPairFareState::Begun;out.attempt=attempt;out.changedAt=stamp;out.fresh=true;
            return out;
        }
        if(proof.attempt!=f.attempt)return {Status::Conflict};
        if(proof.state==WorldPairFareState::Captured) {
            if(proof.arrival!=f.arrival)return {Status::Conflict};
            tx.commit();return proof;
        }
        if(proof.state!=WorldPairFareState::Begun||f.tick-row.changedTick>=worldPairActionWindowMs)
            return {Status::Conflict};
        Statement update(db,"UPDATE world_pair_holds SET state=3,arrivalId=?,changedAt=?,changedTick=? "
                            "WHERE orderId=? AND state=2");
        update.text(1,f.arrival);update.number(2,stamp);update.number(3,static_cast<int64_t>(f.tick));
        update.text(4,f.order);update.done();
        if(sqlite3_changes(db)!=1)return {Status::Conflict};
        impl_->inject(FaultPoint::BeforeCommit);tx.commit();impl_->inject(FaultPoint::AfterCommit);
        // State 3 consumes the already removed hold. Only the sender pays.
        auto out=proof;out.state=WorldPairFareState::Captured;out.arrival=f.arrival;out.changedAt=stamp;return out;
    }catch(const SqlError& e){return {sqlStatus(e)};}
    catch(...){return {Status::StorageError};}
}

namespace {
constexpr std::string_view expansionModule="core.world-land-expansion";
constexpr std::string_view expansionHold="world_land_hold",expansionRelease="world_land_release";
struct ExpansionTier {std::int64_t reputation{},fee{};};
ExpansionTier expansionTier(std::uint32_t from,std::uint32_t to) noexcept {
    if(from==32&&to==48)return {100,80000};
    if(from==48&&to==64)return {300,200000};
    if(from==64&&to==96)return {800,500000};
    return {};
}
struct ExpansionWalletRow {
    std::string owner;
    WorldLandFareIntent terms;
    WorldLandFareProof proof;
    std::int64_t reputation{};
};
std::optional<ExpansionWalletRow> expansionWalletRow(sqlite3* db,std::string_view order) {
    Statement q(db,"SELECT playerUuid,worldId,sourceId,baseRevision,epoch,session,land,centerX,centerZ,oldWidth,newWidth,"
                   "state,price,repMin,coalesce(holdTx,''),coalesce(releaseTx,''),coalesce(attemptId,''),"
                   "coalesce(worldReceipt,''),coalesce(finalKey,''),openedAt,changedAt "
                   "FROM world_land_expansion_holds WHERE orderId=?");
    q.text(1,order);
    if(!q.row())return {};
    ExpansionWalletRow r;
    r.owner=q.string(0);
    r.terms={std::string(order),q.string(1),q.string(2),q.string(3),q.string(4),{}, {},
             static_cast<std::uint64_t>(q.integer(5)),q.integer(6),static_cast<int32_t>(q.integer(7)),
             static_cast<int32_t>(q.integer(8)),static_cast<uint32_t>(q.integer(9)),static_cast<uint32_t>(q.integer(10))};
    r.proof={Status::Ok,static_cast<WorldLandFareState>(q.integer(11)),q.string(14),q.string(15),q.string(16),
             q.string(17),q.string(18),q.integer(12),q.integer(19),q.integer(20),false};
    r.reputation=q.integer(13);
    return r;
}
bool sameExpansionTerms(const WorldLandFareIntent& a,const WorldLandFareIntent& b) {
    return a.order==b.order&&a.world==b.world&&a.first==b.first&&a.revision==b.revision&&
           a.land==b.land&&a.centerX==b.centerX&&a.centerZ==b.centerZ&&a.oldWidth==b.oldWidth&&a.newWidth==b.newWidth;
}
std::string expansionFingerprint(const ExpansionWalletRow& r) {
    const auto& f=r.terms;
    return detail::sha256(fields({"land-expansion-original-v1",r.owner,f.order,f.world,f.first,f.revision,
        f.epoch,std::to_string(f.session),std::to_string(f.land),std::to_string(f.centerX),std::to_string(f.centerZ),
        std::to_string(f.oldWidth),std::to_string(f.newWidth),std::to_string(r.reputation),std::to_string(r.proof.price)}));
}
std::string expansionPayload(std::string_view operation,std::string_view fingerprint,std::string_view original,
                             std::int64_t amount) {
    return fields({operation,fingerprint,original,std::to_string(amount)});
}
std::string expansionWalletReceipt(std::string_view tx,std::string_view req,std::string_view hash,
        std::string_view op,std::string_view fingerprint,std::string_view hold,std::int64_t delta) {
    return "{\"transactionId\":"+quote(tx)+",\"idempotencyKey\":"+quote(req)+
        ",\"requestHash\":"+quote(hash)+",\"operation\":"+quote(op)+",\"status\":\"committed\","+
        "\"landExpansionFingerprint\":"+quote(fingerprint)+",\"originalHold\":"+quote(hold)+
        ",\"deltaMinor\":"+std::to_string(delta)+"}";
}
bool expansionLegProof(sqlite3* db,const ExpansionWalletRow& r,bool release) {
    const auto& proof=r.proof;
    const std::string_view transaction=release?proof.releaseTx:proof.holdTx;
    const auto op=release?expansionRelease:expansionHold;
    const auto key=(release?"land-release:":"land-hold:")+r.terms.order;
    const auto fp=expansionFingerprint(r);
    const auto terms=expansionPayload(op,fp,release?std::string_view(proof.holdTx):std::string_view{},proof.price);
    const auto hash=detail::sha256(terms);
    if(!giftIdValid(transaction))return false;
    Statement q(db,"SELECT r.payload FROM transactions t JOIN receipts r ON r.transactionId=t.transactionId "
                   "WHERE t.transactionId=? AND t.actorUuid=? AND t.operation=? AND t.executorScope=? "
                   "AND t.moduleId=? AND t.idempotencyKey=? AND t.requestId=? AND t.payload=? "
                   "AND t.requestHash=? AND r.requestHash=t.requestHash AND t.status='committed' AND t.resultCode=0");
    q.text(1,transaction);q.text(2,r.owner);q.text(3,op);q.text(4,requestScope({std::string(expansionModule)}));
    q.text(5,expansionModule);q.text(6,key);q.text(7,key);q.text(8,terms);q.text(9,hash);
    const auto delta=release?proof.price:-proof.price;
    auto expected=expansionWalletReceipt(transaction,key,hash,op,fp,proof.holdTx,delta);
    expected.pop_back();
    expected+=",\"moduleId\":"+quote(expansionModule)+",\"requestId\":"+quote(key)+"}";
    if(!q.row()||q.string(0)!=expected||q.row())return false;
    Statement posting(db,"SELECT uuid,asset,delta FROM entries WHERE transactionId=? LIMIT 2");
    posting.text(1,transaction);
    return posting.row()&&posting.string(0)==r.owner&&posting.string(1)=="coin"&&posting.integer(2)==delta&&!posting.row();
}
} // namespace

std::pair<Status,WorldLandFareIntent> Core::worldLandFareJournal(const Actor& actor,std::string_view world,
                                                                std::string_view order) const {
    if(!rewardId(world)||(!order.empty()&&!rewardId(order)))return {Status::Invalid,{}};
    auto* db=impl_->db;
    std::lock_guard lock(impl_->mutex);
    try {
        if(!authenticated(db,actor))return {Status::PermissionDenied,{}};
        std::string exact(order);
        if(exact.empty()) {
            Statement q(db,"SELECT orderId FROM world_land_expansion_holds WHERE playerUuid=? AND worldId=? AND state IN (1,2)");
            q.text(1,actor.uuid());q.text(2,world);
            if(!q.row())return {Status::NotFound,{}};
            exact=q.string(0);
            if(!rewardId(exact)||q.row())return {Status::StorageError,{}};
        }
        const auto r=expansionWalletRow(db,exact);
        if(!r||r->owner!=actor.uuid()||r->terms.world!=world)return {Status::NotFound,{}};
        return {Status::Ok,r->terms};
    }catch(const SqlError& e){return {sqlStatus(e),{}};}
    catch(...){return {Status::StorageError,{}};}
}

WorldLandFareProof Core::worldLandFare(const Actor& actor,WorldLandFareAction action,const WorldLandFareIntent& f) {
    const auto tier=expansionTier(f.oldWidth,f.newWidth);
    if(action<WorldLandFareAction::Read||action>WorldLandFareAction::CloseBeforeAttempt||!tier.fee ||
       !rewardId(f.order)||!rewardId(f.world)||!rewardId(f.first)||!rewardId(f.revision)||!rewardId(f.epoch)||
       f.order==f.first||f.order==f.revision||!f.session||f.session>INT64_MAX||f.land<=0||
       f.centerX < -1048573 || f.centerX>1048573 || f.centerZ < -1048573 || f.centerZ>1048573)
        return {Status::Invalid};
    const bool capturing=action==WorldLandFareAction::Capture;
    if(capturing?(!rewardId(f.attempt)||f.worldReceipt!=f.order):(!f.attempt.empty()||!f.worldReceipt.empty()))
        return {Status::Invalid};
    auto* db=impl_->db;
    std::lock_guard lock(impl_->mutex);
    try {
        Transaction tx(db);
        if(!authenticated(db,actor))return {Status::PermissionDenied};
        const auto nowAt=now();
        if(nowAt<=0)return {Status::StorageError};
        const auto existing=expansionWalletRow(db,f.order);
        if(!existing) {
            const bool voidOnly=action==WorldLandFareAction::CloseBeforeAttempt;
            if(!voidOnly&&action!=WorldLandFareAction::Hold)return {Status::NotFound};
            const auto before=voidOnly?0:amount(db,actor.uuid(),Asset::Coin);
            if(!voidOnly) {
                Statement busy(db,"SELECT 1 FROM world_land_expansion_holds WHERE "
                    "(playerUuid=? AND state IN (1,2)) OR (worldId=? AND land=? AND baseRevision=? AND state IN (1,2,3))");
                busy.text(1,actor.uuid());busy.text(2,f.world);busy.number(3,f.land);busy.text(4,f.revision);
                if(busy.row())return {Status::Conflict};
                if(amount(db,actor.uuid(),Asset::Reputation)<tier.reputation)return {Status::PermissionDenied};
                if(before<tier.fee)return {Status::InsufficientFunds};
                if(accountRevision(db,actor.uuid(),Asset::Coin)==INT64_MAX)return {Status::Overflow};
            }
            ExpansionWalletRow r{actor.uuid(),f,{},tier.reputation};
            r.proof.status=Status::Ok;
            r.proof.state=voidOnly?WorldLandFareState::Void:WorldLandFareState::Held;
            r.proof.price=tier.fee;r.proof.openedAt=nowAt;r.proof.changedAt=nowAt;
            if(voidOnly) {
                r.proof.finalKey=randomId(db).substr(3);
                if(!rewardId(r.proof.finalKey)||r.proof.finalKey==f.order)return {Status::StorageError};
            } else {
                r.proof.holdTx=randomId(db);
                const auto key="land-hold:"+f.order,fp=expansionFingerprint(r);
                const auto payload=expansionPayload(expansionHold,fp,{},tier.fee),hash=detail::sha256(payload);
                const DomainRequestMetadata meta{std::string(expansionModule),"world.land-expansion.held",key};
                impl_->record(r.proof.holdTx,key,hash,payload,expansionHold,actor,
                              "Reserved fixed fare for an exact World land expansion",nowAt,meta,actor.uuid());
            }
            Statement add(db,"INSERT INTO world_land_expansion_holds(orderId,playerUuid,worldId,sourceId,baseRevision,"
                             "land,centerX,centerZ,oldWidth,newWidth,repMin,price,epoch,session,state,holdTx,finalKey,openedAt,changedAt) "
                             "VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,nullif(?,''),nullif(?,''),?,?)");
            add.text(1,f.order);add.text(2,actor.uuid());add.text(3,f.world);add.text(4,f.first);add.text(5,f.revision);
            add.number(6,f.land);add.number(7,f.centerX);add.number(8,f.centerZ);add.number(9,f.oldWidth);
            add.number(10,f.newWidth);add.number(11,tier.reputation);add.number(12,tier.fee);add.text(13,f.epoch);
            add.number(14,static_cast<int64_t>(f.session));add.number(15,static_cast<int64_t>(r.proof.state));
            add.text(16,r.proof.holdTx);add.text(17,r.proof.finalKey);add.number(18,nowAt);add.number(19,nowAt);add.done();
            if(voidOnly) {
                impl_->inject(FaultPoint::BeforeCommit);tx.commit();impl_->inject(FaultPoint::AfterCommit);
            } else {
                const auto key="land-hold:"+f.order,fp=expansionFingerprint(r);
                const auto payload=expansionPayload(expansionHold,fp,{},tier.fee),hash=detail::sha256(payload);
                const DomainRequestMetadata meta{std::string(expansionModule),"world.land-expansion.held",key};
                const auto after=before-tier.fee;
                writeBalance(db,actor.uuid(),Asset::Coin,after);
                impl_->inject(FaultPoint::AfterDebit);
                impl_->entry(r.proof.holdTx,actor.uuid(),Asset::Coin,-tier.fee,after,nowAt);
                (void)impl_->complete(tx,r.proof.holdTx,hash,expansionWalletReceipt(r.proof.holdTx,key,hash,
                    expansionHold,fp,r.proof.holdTx,-tier.fee),nowAt,Status::Ok,meta);
            }
            return r.proof;
        }
        const auto& r=*existing;
        const auto& old=r.proof;
        if(r.owner!=actor.uuid())return {Status::NotFound};
        if(!sameExpansionTerms(f,r.terms)||old.price!=tier.fee||r.reputation!=tier.reputation)return {Status::Conflict};
        if((old.state!=WorldLandFareState::Void&&!expansionLegProof(db,r,false))||
           (old.state==WorldLandFareState::Released&&!expansionLegProof(db,r,true)))return {Status::StorageError};
        if(action==WorldLandFareAction::Read){tx.commit();return old;}
        const auto stamp=std::max(nowAt,old.changedAt);
        const bool sameSession=f.session==r.terms.session&&f.epoch==r.terms.epoch;
        if(action==WorldLandFareAction::Hold) {
            if(!sameSession||old.state!=WorldLandFareState::Held)return {Status::Conflict};
            tx.commit();return old;
        }
        if(action==WorldLandFareAction::CloseBeforeAttempt) {
            if(old.state==WorldLandFareState::Released||old.state==WorldLandFareState::Void){tx.commit();return old;}
            if(old.state!=WorldLandFareState::Held)return {Status::Conflict};
            const auto before=amount(db,actor.uuid(),Asset::Coin);
            if(before>INT64_MAX-tier.fee||accountRevision(db,actor.uuid(),Asset::Coin)==INT64_MAX)return {Status::Overflow};
            const auto returned=randomId(db),final=returned.substr(3),key="land-release:"+f.order,fp=expansionFingerprint(r);
            if(!rewardId(final)||final==f.order)return {Status::StorageError};
            const auto payload=expansionPayload(expansionRelease,fp,old.holdTx,tier.fee),hash=detail::sha256(payload);
            const DomainRequestMetadata meta{std::string(expansionModule),"world.land-expansion.released",key};
            impl_->record(returned,key,hash,payload,expansionRelease,actor,
                          "Released the exact unattempted land expansion fare",stamp,meta,actor.uuid());
            Statement update(db,"UPDATE world_land_expansion_holds SET state=4,releaseTx=?,finalKey=?,changedAt=? "
                                "WHERE orderId=? AND state=1");
            update.text(1,returned);update.text(2,final);update.number(3,stamp);update.text(4,f.order);update.done();
            if(sqlite3_changes(db)!=1)return {Status::Conflict};
            const auto after=before+tier.fee;
            writeBalance(db,actor.uuid(),Asset::Coin,after);
            impl_->entry(returned,actor.uuid(),Asset::Coin,tier.fee,after,stamp);
            (void)impl_->complete(tx,returned,hash,expansionWalletReceipt(returned,key,hash,
                expansionRelease,fp,old.holdTx,tier.fee),stamp,Status::Ok,meta);
            auto out=old;out.state=WorldLandFareState::Released;out.releaseTx=returned;
            out.finalKey=final;out.changedAt=stamp;return out;
        }
        if(action==WorldLandFareAction::Begin) {
            if(!sameSession)return {Status::Conflict};
            if(old.state==WorldLandFareState::Begun){tx.commit();return old;}
            if(old.state!=WorldLandFareState::Held||
               amount(db,actor.uuid(),Asset::Reputation)<tier.reputation)return {Status::PermissionDenied};
            const auto permit=randomId(db).substr(3);
            if(!rewardId(permit)||permit==f.order)return {Status::StorageError};
            Statement update(db,"UPDATE world_land_expansion_holds SET state=2,attemptId=?,changedAt=? WHERE orderId=? AND state=1");
            update.text(1,permit);update.number(2,stamp);update.text(3,f.order);update.done();
            if(sqlite3_changes(db)!=1)return {Status::Conflict};
            impl_->inject(FaultPoint::BeforeCommit);tx.commit();impl_->inject(FaultPoint::AfterCommit);
            auto out=old;out.state=WorldLandFareState::Begun;out.attempt=permit;out.changedAt=stamp;out.fresh=true;return out;
        }
        if(old.attempt!=f.attempt)return {Status::Conflict};
        if(old.state==WorldLandFareState::Captured) {
            if(old.worldReceipt!=f.worldReceipt)return {Status::Conflict};
            tx.commit();return old;
        }
        if(old.state!=WorldLandFareState::Begun)return {Status::Conflict};
        // At this point the future native bridge must have re-read the same
        // committed World geometry+index and exact original/attempt. The
        // funds already left spendable coin; capture never posts a second debit.
        const auto final=randomId(db).substr(3);
        if(!rewardId(final)||final==f.order||final==f.attempt)return {Status::StorageError};
        Statement update(db,"UPDATE world_land_expansion_holds SET state=3,worldReceipt=?,finalKey=?,changedAt=? "
                            "WHERE orderId=? AND state=2");
        update.text(1,f.worldReceipt);update.text(2,final);update.number(3,stamp);update.text(4,f.order);update.done();
        if(sqlite3_changes(db)!=1)return {Status::Conflict};
        impl_->inject(FaultPoint::BeforeCommit);tx.commit();impl_->inject(FaultPoint::AfterCommit);
        auto out=old;out.state=WorldLandFareState::Captured;out.worldReceipt=f.worldReceipt;
        out.finalKey=final;out.changedAt=stamp;return out;
    }catch(const SqlError& e){return {sqlStatus(e)};}
    catch(...){return {Status::StorageError};}
}

Result Core::receipt(const Actor &actor, std::string_view key,
                     const DomainRequestMetadata &metadata) const {
    if (!textValid(key, 160) || !metadataValid(metadata))
        return {Status::Invalid, {}, false, "Invalid receipt key"};
    std::lock_guard lock(impl_->mutex);
    try {
        if (!authenticated(impl_->db, actor))
            return {Status::PermissionDenied, {}, false, "Caller is not registered"};
        Statement q(impl_->db, "SELECT t.resultCode,r.payload FROM transactions t JOIN receipts r "
                               "ON r.transactionId=t.transactionId WHERE t.executorScope=? AND "
                               "t.actorUuid=? AND t.idempotencyKey=?");
        q.text(1, requestScope(metadata));
        q.text(2, actor.uuid());
        q.text(3, key);
        if (!q.row())
            return {Status::NotFound, {}, false, "Receipt not found"};
        const auto result = static_cast<Status>(q.integer(0));
        return {result, q.string(1), true, result == Status::Ok ? std::string{} : name(result)};
    } catch (const SqlError &e) {
        return {sqlStatus(e), {}, false, e.what()};
    }
}
Result Core::receiptById(const Actor &actor, std::string_view transactionId,
                         const DomainRequestMetadata &metadata) const {
    if (!textValid(transactionId, 80) || !metadataValid(metadata))
        return {Status::Invalid, {}, false, "Invalid transaction identifier"};
    std::lock_guard lock(impl_->mutex);
    try {
        if (!authenticated(impl_->db, actor))
            return {Status::PermissionDenied, {}, false, "Caller is not registered"};
        Statement q(impl_->db, "SELECT t.resultCode,r.payload FROM transactions t JOIN receipts r "
                               "ON r.transactionId=t.transactionId WHERE t.executorScope=? AND "
                               "t.actorUuid=? AND t.transactionId=?");
        q.text(1, requestScope(metadata));
        q.text(2, actor.uuid());
        q.text(3, transactionId);
        if (!q.row())
            return {Status::NotFound, {}, false, "Receipt not found"};
        const auto result = static_cast<Status>(q.integer(0));
        return {result, q.string(1), true, result == Status::Ok ? std::string{} : name(result)};
    } catch (const SqlError &error) {
        return {sqlStatus(error), {}, false, error.what()};
    }
}
Status Core::auditDenied(const DenialRecord &value) {
    const DomainRequestMetadata metadata{value.moduleId, value.action, value.requestId,
                                         value.permissionRevision};
    if (!metadataValid(metadata) || value.action.empty() || !reasonValid(value.reason) ||
        value.result == Status::Ok || value.result < Status::Busy ||
        value.result > Status::StorageError ||
        (!value.targetUuid.empty() && !textValid(value.targetUuid, 80)) ||
        (!value.transactionId.empty() && !textValid(value.transactionId, 80)))
        return Status::Invalid;
    auto actor = value.actorUuid;
    if (actor) {
        const auto canonical = uuid(*actor);
        if (!canonical)
            return Status::Invalid;
        actor = *canonical;
    }
    std::lock_guard lock(impl_->mutex);
    try {
        Transaction tx(impl_->db);
        if (actor && !playerExists(impl_->db, *actor))
            actor.reset();
        if (!value.transactionId.empty()) {
            Statement find(impl_->db, "SELECT 1 FROM transactions WHERE transactionId=?");
            find.text(1, value.transactionId);
            if (!find.row())
                return Status::NotFound;
        }
        impl_->audit(value.transactionId, actor, value.targetUuid, value.action, value.reason, {},
                     value.result, metadata, now());
        tx.commit();
        return Status::Ok;
    } catch (const SqlError &e) {
        return sqlStatus(e);
    }
}
Result Core::recordRejectedRequest(const Actor &actor, std::string_view targetValue,
                                   std::string_view operation, std::string_view payload,
                                   std::string_view reason, std::string_view key, Status result,
                                   const DomainRequestMetadata &metadata) {
    if ((!targetValue.empty() && !textValid(targetValue, 80)) || !textValid(operation, 80) ||
        !textValid(payload, 16384) || !reasonValid(reason) || !textValid(key, 160) ||
        !metadataValid(metadata) || result <= Status::Ok || result > Status::StorageError ||
        (!metadata.canonicalRequestPayload.empty() && metadata.canonicalRequestPayload != payload))
        return {Status::Invalid, {}, false, "Invalid runtime rejection request"};
    const auto target = uuid(targetValue).value_or(std::string(targetValue));
    const auto hash = detail::sha256(payload);
    std::lock_guard lock(impl_->mutex);
    try {
        Transaction tx(impl_->db);
        if (!authenticated(impl_->db, actor))
            return {Status::PermissionDenied, {}, false, "Caller is not registered"};
        Statement find(impl_->db,
                       "SELECT t.transactionId,t.requestHash,t.resultCode,r.payload FROM "
                       "transactions t JOIN receipts r ON r.transactionId=t.transactionId WHERE "
                       "t.executorScope=? AND t.actorUuid=? AND t.idempotencyKey=?");
        find.text(1, requestScope(metadata));
        find.text(2, actor.uuid());
        find.text(3, key);
        if (find.row() && find.string(1) != hash) {
            const auto id = find.string(0), originalReceipt = find.string(3);
            impl_->audit(id, actor.uuid(), target, attributionAction(metadata, operation), reason,
                         hash, Status::Conflict, metadata, now());
            tx.commit();
            return {Status::Conflict, originalReceipt, false,
                    "Idempotency key belongs to a different canonical request"};
        }
        if (auto previous = impl_->replay(actor, key, hash, requestScope(metadata))) {
            if (previous->replayed)
                tx.commit();
            return *previous;
        }
        return impl_->reject(tx, actor, target, operation, key, payload, hash, reason, result,
                             metadata);
    } catch (const SqlError &error) {
        return {sqlStatus(error), {}, false, error.what()};
    }
}
Status Core::registerConsumer(std::string_view consumerId) {
    if (!textValid(consumerId, 80))
        return Status::Invalid;
    std::lock_guard lock(impl_->mutex);
    try {
        Transaction tx(impl_->db);
        Statement consumer(impl_->db, "INSERT INTO outbox_consumers(consumerId,createdAt) "
                                      "VALUES(?,?) ON CONFLICT DO NOTHING");
        consumer.text(1, consumerId);
        consumer.number(2, now());
        consumer.done();
        Statement backfill(impl_->db, "INSERT INTO outbox_delivery(consumerId,eventId) SELECT ?,id "
                                      "FROM outbox WHERE true ON CONFLICT DO NOTHING");
        backfill.text(1, consumerId);
        backfill.done();
        tx.commit();
        return Status::Ok;
    } catch (const SqlError &e) {
        return sqlStatus(e);
    }
}
std::vector<OutboxEvent> Core::outboxFor(std::string_view consumerId, std::size_t limit) const {
    if (!textValid(consumerId, 80) || limit == 0 || limit > 1000)
        throw std::invalid_argument("Invalid outbox consumer or limit");
    std::lock_guard lock(impl_->mutex);
    Statement q(
        impl_->db,
        "SELECT "
        "o.id,o.transactionId,o.targetUuid,o.eventType,o.payload,d.retryCount,d.nextAttemptAt,d."
        "lastError,d.status FROM outbox o JOIN outbox_delivery d ON d.eventId=o.id WHERE "
        "d.consumerId=? AND d.status!='acknowledged' AND d.nextAttemptAt<=? ORDER BY o.id LIMIT ?");
    q.text(1, consumerId);
    q.number(2, now());
    q.number(3, static_cast<std::int64_t>(limit));
    std::vector<OutboxEvent> events;
    while (q.row())
        events.push_back({q.integer(0), q.string(1), q.string(2), q.string(3), q.string(4),
                          static_cast<std::uint64_t>(q.integer(5)), q.integer(6), q.string(7),
                          q.string(8)});
    return events;
}
std::vector<OutboxEvent> Core::consumerEvents(std::string_view consumerId, std::size_t limit) const {
    if (!textValid(consumerId, 80) || limit == 0 || limit > 1000)
        throw std::invalid_argument("Invalid outbox consumer or limit");
    std::lock_guard lock(impl_->mutex);
    Statement q(
        impl_->db,
        "SELECT "
        "o.id,o.transactionId,o.targetUuid,o.eventType,o.payload,d.retryCount,d.nextAttemptAt,d."
        "lastError,d.status,o.createdAt,t.requestId FROM outbox o JOIN outbox_delivery d ON d.eventId=o.id "
        "JOIN transactions t ON t.transactionId=o.transactionId WHERE "
        "d.consumerId=? AND d.status!='acknowledged' AND d.nextAttemptAt<=? ORDER BY o.id LIMIT ?");
    q.text(1, consumerId);
    q.number(2, now());
    q.number(3, static_cast<std::int64_t>(limit));
    std::vector<OutboxEvent> events;
    while (q.row())
        events.push_back({q.integer(0), q.string(1), q.string(2), q.string(3), q.string(4),
                          static_cast<std::uint64_t>(q.integer(5)), q.integer(6), q.string(7),
                          q.string(8), q.integer(9), q.string(10)});
    return events;
}
Status Core::recordOutboxAttempt(std::string_view consumerId, std::int64_t eventId,
                                 std::string_view error, std::int64_t delay, bool offline) {
    if (!textValid(consumerId, 80) || eventId <= 0 || !textValid(error, 512) || delay < 0 ||
        delay > 86400000)
        return Status::Invalid;
    std::lock_guard lock(impl_->mutex);
    try {
        Transaction tx(impl_->db);
        Statement find(
            impl_->db,
            "SELECT status,retryCount FROM outbox_delivery WHERE consumerId=? AND eventId=?");
        find.text(1, consumerId);
        find.number(2, eventId);
        if (!find.row())
            return Status::NotFound;
        if (find.string(0) == "acknowledged") {
            tx.commit();
            return Status::Ok;
        }
        if (find.integer(1) == std::numeric_limits<std::int64_t>::max())
            return Status::Overflow;
        Statement retry(impl_->db, "UPDATE outbox_delivery SET "
                                   "status=?,retryCount=retryCount+1,nextAttemptAt=?,lastError=? "
                                   "WHERE consumerId=? AND eventId=?");
        retry.text(1, offline ? "offline" : "retry");
        retry.number(2, now() + delay);
        retry.text(3, error);
        retry.text(4, consumerId);
        retry.number(5, eventId);
        retry.done();
        tx.commit();
        return Status::Ok;
    } catch (const SqlError &e) {
        return sqlStatus(e);
    }
}
Status Core::acknowledgeOutbox(std::string_view consumerId, std::int64_t eventId) {
    if (!textValid(consumerId, 80) || eventId <= 0)
        return Status::Invalid;
    std::lock_guard lock(impl_->mutex);
    try {
        Transaction tx(impl_->db);
        Statement find(impl_->db, "SELECT o.transactionId FROM outbox_delivery d JOIN outbox o ON "
                                  "o.id=d.eventId WHERE d.consumerId=? AND d.eventId=?");
        find.text(1, consumerId);
        find.number(2, eventId);
        if (!find.row())
            return Status::NotFound;
        const auto id = find.string(0);
        Statement ack(impl_->db, "UPDATE outbox_delivery SET "
                                 "status='acknowledged',acknowledgedAt=coalesce(acknowledgedAt,?) "
                                 "WHERE consumerId=? AND eventId=?");
        ack.number(1, now());
        ack.text(2, consumerId);
        ack.number(3, eventId);
        ack.done();
        Statement aggregate(
            impl_->db, "UPDATE outbox SET acknowledged=1,acknowledgedAt=coalesce(acknowledgedAt,?) "
                       "WHERE id=? AND NOT EXISTS(SELECT 1 FROM outbox_delivery WHERE eventId=? "
                       "AND status!='acknowledged')");
        aggregate.number(1, now());
        aggregate.number(2, eventId);
        aggregate.number(3, eventId);
        aggregate.done();
        Statement pending(impl_->db,
                          "DELETE FROM pending_receipt WHERE transactionId=? AND NOT EXISTS(SELECT "
                          "1 FROM outbox_delivery d JOIN outbox o ON o.id=d.eventId WHERE "
                          "o.transactionId=? AND d.status!='acknowledged') AND NOT EXISTS(SELECT 1 "
                          "FROM outbox WHERE transactionId=? AND acknowledged=0)");
        pending.text(1, id);
        pending.text(2, id);
        pending.text(3, id);
        pending.done();
        tx.commit();
        return Status::Ok;
    } catch (const SqlError &e) {
        return sqlStatus(e);
    }
}
std::vector<OutboxEvent> Core::pendingOutbox(std::size_t limit) const {
    if (limit == 0 || limit > 1000)
        throw std::invalid_argument("Outbox limit must be 1..1000");
    std::lock_guard lock(impl_->mutex);
    Statement q(impl_->db, "SELECT id,transactionId,targetUuid,eventType,payload FROM outbox WHERE "
                           "acknowledged=0 ORDER BY id LIMIT ?");
    q.number(1, static_cast<std::int64_t>(limit));
    std::vector<OutboxEvent> result;
    while (q.row())
        result.push_back(
            {q.integer(0), q.string(1), q.string(2), q.string(3), q.string(4), 0, 0, {}, {}});
    return result;
}
std::vector<OutboxEvent> Core::eventsAfter(std::int64_t afterEventId, std::size_t limit) const {
    if (afterEventId < 0 || limit == 0 || limit > 1000)
        throw std::invalid_argument("Invalid outbox history cursor or limit");
    std::lock_guard lock(impl_->mutex);
    Statement q(impl_->db, "SELECT o.id,o.transactionId,o.targetUuid,o.eventType,o.payload,"
                           "o.acknowledged,o.createdAt,t.requestId FROM outbox o JOIN transactions "
                           "t ON t.transactionId=o.transactionId WHERE o.id>? ORDER BY o.id LIMIT ?");
    q.number(1, afterEventId);
    q.number(2, static_cast<std::int64_t>(limit));
    std::vector<OutboxEvent> events;
    while (q.row())
        events.push_back({q.integer(0),
                          q.string(1),
                          q.string(2),
                          q.string(3),
                          q.string(4),
                          0,
                          0,
                          {},
                          q.integer(5) ? "acknowledged" : "pending",
                          q.integer(6),
                          q.string(7)});
    return events;
}
Status Core::acknowledgeOutbox(std::int64_t id) {
    if (id <= 0)
        return Status::Invalid;
    std::lock_guard lock(impl_->mutex);
    try {
        Transaction tx(impl_->db);
        Statement find(impl_->db, "SELECT transactionId FROM outbox WHERE id=?");
        find.number(1, id);
        if (!find.row())
            return Status::NotFound;
        const auto transaction = find.string(0);
        Statement q(impl_->db,
                    "UPDATE outbox SET acknowledged=1,acknowledgedAt=coalesce(acknowledgedAt,?) "
                    "WHERE id=?");
        q.number(1, now());
        q.number(2, id);
        q.done();
        Statement pending(impl_->db,
                          "DELETE FROM pending_receipt WHERE transactionId=? AND NOT EXISTS(SELECT "
                          "1 FROM outbox WHERE transactionId=? AND acknowledged=0) AND NOT "
                          "EXISTS(SELECT 1 FROM outbox_delivery d JOIN outbox o ON o.id=d.eventId "
                          "WHERE o.transactionId=? AND d.status!='acknowledged')");
        pending.text(1, transaction);
        pending.text(2, transaction);
        pending.text(3, transaction);
        pending.done();
        tx.commit();
        return Status::Ok;
    } catch (const SqlError &e) {
        return sqlStatus(e);
    }
}
Status Core::backup(std::string_view destination) const {
    std::lock_guard lock(impl_->mutex);
    try {
        impl_->onlineBackup(std::string(destination));
        return Status::Ok;
    } catch (const std::invalid_argument &) {
        return Status::Invalid;
    } catch (const SqlError &e) {
        return sqlStatus(e);
    } catch (const std::runtime_error &) {
        return Status::StorageError;
    }
}
} // namespace eternal::core
