#include "EternalSDK/Commerce/acquisition_rules.hpp"
#include "EternalSDK/Encounters/encounter_item.hpp"
#include "Commerce.hpp"
#include "MakeupEconomy.hpp"
#include "EternalSDK/Life/checkin_material.hpp"
#include "EternalSDK/Life/streak_material_policy.hpp"
#include "Schema.hpp"
#include "Sha256.hpp"
#include "SystemMarket.hpp"
#include <algorithm>
#include <chrono>
#include <charconv>
#include <filesystem>
#include <limits>
#include <mutex>
#include <sqlite3.h>
#include <stdexcept>

namespace eternal::commerce {
namespace {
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
    bool active;
    // Operations inside settle() participate in its single write transaction.
    explicit Transaction(sqlite3 *d) : db(d), active(sqlite3_get_autocommit(d) != 0) {
        if (active)
            execute(db, "BEGIN IMMEDIATE");
    }
    ~Transaction() {
        if (active)
            sqlite3_exec(db, "ROLLBACK", nullptr, nullptr, nullptr);
    }
    void commit() {
        if (active)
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
           : base == SQLITE_CONSTRAINT                  ? Status::Conflict
           : base == SQLITE_TOOBIG                      ? Status::Overflow
                                                        : Status::StorageError;
}
bool textValid(std::string_view v, std::size_t max) {
    if (v.empty() || v.size() > max)
        return false;
    for (unsigned char c : v)
        if (c < 0x20 || c == 0x7f)
            return false;
    return true;
}
void verifyDatabase(sqlite3 *db) {
    Statement integrity(db, "PRAGMA integrity_check");
    if (!integrity.row() || integrity.string(0) != "ok")
        throw SqlError(SQLITE_CORRUPT, "Commerce database integrity_check failed");
    Statement foreign(db, "PRAGMA foreign_key_check");
    if (foreign.row())
        throw SqlError(SQLITE_CONSTRAINT, "Commerce database foreign_key_check failed");
}
std::int64_t dayOf(std::int64_t nowMs) {
    constexpr std::int64_t dayMs = 24ll * 3600 * 1000;
    constexpr std::int64_t utc8OffsetMs = 8ll * 3600 * 1000;
    return (nowMs + utc8OffsetMs) / dayMs;
}
// The banking day starts at 04:00 UTC+8; acquisition keeps its own midnight window.
constexpr std::int64_t transferDayMs = 24ll * 3600 * 1000;
constexpr std::int64_t transferDayOffsetMs = 4ll * 3600 * 1000;
std::int64_t transferDayOf(std::int64_t atMs) {
    return (atMs + transferDayOffsetMs) / transferDayMs;
}
std::int64_t transferAllowanceUsed(sqlite3 *db, std::string_view actor, std::int64_t day) {
    const auto first = day * transferDayMs - transferDayOffsetMs;
    // Use committed timestamps, not a legacy midnight bucket. The two policies can
    // overlap for four hours after an upgrade; prior receipts are not repriced.
    Statement usage(db,"SELECT coalesce(sum(taxFreeMinor),0) FROM transfers "
                       "WHERE senderUuid=? AND createdAtMs>=? AND createdAtMs<?");
    usage.text(1,actor); usage.number(2,first); usage.number(3,first+transferDayMs);
    if (!usage.row()) throw SqlError(SQLITE_ERROR,"Missing transfer allowance total");
    return usage.integer(0);
}
std::int64_t transferFee(std::int64_t taxable) {
    if (taxable <= 0) return 0;
    // Rate applies to the whole taxable remainder (not progressive marginal
    // brackets): the published 8,000 liang example charges 240 liang.
    const int percent = taxable < 5000 * minorUnitsPerLiang ? 2
                      : taxable < 20000 * minorUnitsPerLiang ? 3 : 5;
    return std::max(transferMinimumFeeMinor, taxable / 100 * percent
                                            + taxable % 100 * percent / 100);
}
bool nativeAuditReference(std::string_view reference) {
    return reference.starts_with("native:")&&reference.size()==39&&
           reference.substr(7).find_first_not_of("0123456789abcdef")==reference.npos;
}
bool acquisitionProofId(std::string_view value) {
    return value.size()==32&&value.find_first_not_of("0123456789abcdef")==value.npos&&
           value!="00000000000000000000000000000000";
}
bool canonicalStack(std::string_view payload) {
    constexpr std::string_view prefix="bds-le1:";
    return payload.starts_with(prefix) && payload.size()>prefix.size() &&
           payload.size()<=1048576 && (payload.size()-prefix.size())%2==0 &&
           payload.substr(prefix.size()).find_first_not_of("0123456789abcdef")==payload.npos;
}
bool saveEvidenceValid(std::string_view ref) {
    return ref.size()>=3 && ref.size()<=128 &&
           ref.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._:#-") ==
               std::string_view::npos;
}
bool attemptHashValid(std::string_view hash) {
    return hash.size()==64 && hash.find_first_not_of("0123456789abcdef")==hash.npos;
}
// Canonical, local correlation tag. The database content, the tag and live
// observations are not a substitute for actually inspecting saved world data.
std::string auditAttemptHash(CustodyAuditKind kind,const CustodyAuditDetail& record,
                             std::string_view subject,std::string_view source,std::int64_t createdAt) {
    std::string message="commerce-native-audit-v1";
    const auto add=[&](std::string_view field){
        message+=':';
        message+=std::to_string(field.size());
        message+=':';
        message.append(field);
    };
    add(kind==CustodyAuditKind::Intake?"intake":"parcel");
    add(record.reference);
    add(subject);
    add(source);
    add(std::to_string(createdAt));
    add(std::to_string(record.attempt));
    add(record.item);
    add(std::to_string(record.loggedAtMs));
    add(std::to_string(record.slot));
    add(std::to_string(record.quantity));
    add(record.observation);
    add(record.payloadHash);
    if(!record.beforeHash.empty()){
        add("planned-slot-v1");
        add(record.beforeHash);
        add(record.afterHash);
    }
    if(!record.sourceWorld.empty()) {
        add("isolated-acquisition-source-v1");
        add(record.sourceWorld);
    }
    return detail::sha256(message);
}
Status bindNativeSaveProof(sqlite3* db,std::string_view evidence,std::string_view hash,
                           std::string_view intake,std::int64_t parcel,std::int64_t attempt) {
    // Called only inside the transaction that writes this attempt's Owner
    // review. Old references are reserved, without promoting legacy rows.
    Statement bind(db,intake.empty()?R"SQL(
INSERT INTO native_save_proof_bindings(evidenceRef,attemptHash,intakeReference,deliveryId,attempt)
 SELECT ?1,?2,NULL,?3,?4
 WHERE NOT EXISTS(SELECT 1 FROM native_custody_save_reviews WHERE evidenceRef=?1 COLLATE NOCASE)
   AND NOT EXISTS(SELECT 1 FROM native_parcel_save_reviews WHERE evidenceRef=?1 COLLATE NOCASE)
)SQL":R"SQL(
INSERT INTO native_save_proof_bindings(evidenceRef,attemptHash,intakeReference,deliveryId,attempt)
 SELECT ?1,?2,?3,NULL,NULL
 WHERE NOT EXISTS(SELECT 1 FROM native_custody_save_reviews WHERE evidenceRef=?1 COLLATE NOCASE)
   AND NOT EXISTS(SELECT 1 FROM native_parcel_save_reviews WHERE evidenceRef=?1 COLLATE NOCASE)
)SQL");
    bind.text(1,evidence);
    bind.text(2,hash);
    if(intake.empty()){bind.number(3,parcel);bind.number(4,attempt);}
    else bind.text(3,intake);
    bind.done();
    return sqlite3_changes(db)==1?Status::Ok:Status::Conflict;
}
constexpr std::string_view starterPrefix="starter-v1:";
constexpr auto checkinPrefix=eternal::sdk::checkinMaterialPrefix;
bool materialKeyValid(const CheckinMaterialKey& k) {
    const auto hex=[](std::string_view id) {
        return id.size()==32&&id.find_first_not_of('0')!=id.npos&&
            id.find_first_not_of("0123456789abcdef")==id.npos;
    };
    return hex(k.player)&&hex(k.world)&&hex(k.claim)&&hex(k.coreReceipt)&&k.day>=0&&k.originalId>=0&&
        eternal::sdk::checkinMaterial(k.code,k.count);
}
std::string materialSource(const CheckinMaterialKey& k) {
    return std::string(checkinPrefix)+detail::sha256(k.player+":"+k.world+":"+k.claim+":"+k.coreReceipt+
        ":"+std::to_string(k.day)).substr(0,48);
}
std::string materialStack(const CheckinMaterialKey& k) {
    return eternal::sdk::checkinStackInstruction(k.code,k.count);
}
bool materialProof(sqlite3* db,const Delivery& row,const CheckinMaterialKey& k) {
    if(!materialKeyValid(k)||k.originalId!=row.id||k.player!=row.playerUuid||row.source!=materialSource(k)||
       row.item!=eternal::sdk::checkinMaterial(k.code,k.count)->stackItem()||row.nbt!=materialStack(k))return false;
    Statement q(db,"SELECT 1 FROM native_checkin_materials WHERE playerUuid=? AND day=? AND worldId=? "
                   "AND claimId=? AND coreReceipt=? AND itemCode=? AND quantity=? AND deliveryId=?");
    q.text(1,k.player);q.number(2,k.day);q.text(3,k.world);q.text(4,k.claim);q.text(5,k.coreReceipt);
    q.number(6,k.code);q.number(7,k.count);q.number(8,row.id);
    return q.row();
}
std::optional<CheckinMaterialKey> materialOrigin(sqlite3* db,const Delivery& row) {
    Statement q(db,"SELECT playerUuid,claimId,worldId,coreReceipt,day,itemCode,quantity "
                   "FROM native_checkin_materials WHERE deliveryId=?");
    q.number(1,row.id);
    if(!q.row())return {};
    const auto code=q.integer(5),quantity=q.integer(6);
    if(code<1||code>UINT32_MAX||quantity<1||quantity>UINT32_MAX)return {};
    CheckinMaterialKey route{q.string(0),q.string(1),q.string(2),q.string(3),q.integer(4),row.id,
        static_cast<std::uint32_t>(code),static_cast<std::uint32_t>(quantity)};
    if(!materialProof(db,row,route))return {};
    return route;
}
bool materialAuditFits(const CheckinMaterialKey& k,const Delivery& row,const CustodyAuditDetail& audit) {
    return row.createdAtMs>=0&&row.createdAtMs<=253402271999999LL&&
        (row.createdAtMs+14400000)/86400000==k.day&&audit.loggedAtMs>0&&audit.loggedAtMs>=row.createdAtMs&&
        audit.reference==std::to_string(row.id)&&audit.item==row.item&&audit.attempt==row.attemptCount&&
        audit.attempt>0&&audit.quantity==k.count&&audit.slot>=0&&audit.slot<=35&&
        (audit.observation=="memory"||audit.observation=="uncertain")&&
        audit.payloadHash==detail::sha256(row.nbt)&&
        audit.beforeHash==detail::sha256(parcelEmptySlotCanonical)&&attemptHashValid(audit.afterHash)&&
        audit.beforeHash!=audit.afterHash&&
        audit.attemptHash==auditAttemptHash(CustodyAuditKind::Parcel,audit,row.playerUuid,row.source,row.createdAtMs);
}
std::string materialSavedDigest(const CheckinMaterialKey& k,const CustodyAuditDetail& audit,
        std::int64_t reviewedAt,std::string_view reviewer,std::string_view requestId,std::string_view evidenceRef) {
    std::string seal="checkin-material-saved-v1";
    const auto add=[&](std::string_view field){
        seal+=':';seal+=std::to_string(field.size());seal+=':';seal+=field;
    };
    add(k.player);add(k.world);add(k.claim);add(k.coreReceipt);add(std::to_string(k.day));
    add(std::to_string(k.originalId));add(std::to_string(k.code));add(std::to_string(k.count));
    add(audit.attemptHash);add(std::to_string(reviewedAt));add(reviewer);add(requestId);add(evidenceRef);
    return detail::sha256(seal);
}
constexpr auto makeupPrefix=eternal::sdk::makeupMaterialPrefix;
bool validMakeupMaterial(const eternal::sdk::MakeupMaterialOriginal& o) {
    using namespace eternal::sdk;
    if(!acquisitionProofId(o.world)||!acquisitionProofId(o.player)||!acquisitionProofId(o.reservation)||
       !acquisitionProofId(o.feeOrder)||!acquisitionProofId(o.feeReceipt)||o.feeOrder==o.feeReceipt||
       o.missed<0||o.charged<=o.missed||o.charged-o.missed>7||makeupCycle(o.feeAt)!=o.charged||
       !makeupValidTime(o.frozenAt)||o.frozenAt<o.feeAt)return false;
    const auto expected=decodeOriginalMakeupV1(o.feeReceipt);
    const auto* spec=checkinMaterial(o.code,o.count);
    return expected&&expected->item==(spec?spec->item:std::string_view{})&&expected->itemCount==o.count&&
        expected->baseCoinMinor==o.baseCoin&&expected->xp==o.xp&&expected->reputation==o.reputation&&
        expected->extraCoinMinor==o.extraCoin&&(spec||(!o.code&&!o.count));
}
std::string makeupMaterialSource(const eternal::sdk::MakeupMaterialOriginal& o) {
    // Only the natural player/day determines the physical source. Neither a
    // regenerated Life request nor a different World/receipt can duplicate it.
    return std::string(makeupPrefix)+detail::sha256(o.player+":"+std::to_string(o.missed)).substr(0,48);
}
std::optional<MakeupMaterialKey> makeupMaterialOrigin(sqlite3* db,const Delivery& row) {
    using namespace eternal::sdk;
    Statement q(db,R"SQL(
SELECT p.player,p.world,p.reservation,p.feeOrder,p.feeReceipt,p.missed,p.charged,p.feeAt,p.frozenAt,
       p.code,p.quantity,p.seal,coalesce(a.admission,''),coalesce(a.admittedAt,0)
 FROM native_makeup_materials p LEFT JOIN native_makeup_material_attempts a ON a.deliveryId=p.deliveryId
 WHERE p.deliveryId=?
)SQL");
    q.number(1,row.id);
    if(!q.row())return {};
    const auto frozen=decodeOriginalMakeupV1(q.string(4));
    if(!frozen||q.integer(9)<1||q.integer(9)>9||q.integer(10)<1||q.integer(10)>16)return {};
    MakeupMaterialOriginal o{q.string(0),q.string(1),q.string(2),q.string(3),q.string(4),
        q.integer(5),q.integer(6),q.integer(7),q.integer(8),frozen->baseCoinMinor,frozen->xp,
        frozen->reputation,frozen->extraCoinMinor,static_cast<std::uint32_t>(q.integer(9)),
        static_cast<std::uint32_t>(q.integer(10))};
    if(!validMakeupMaterial(o)||o.player!=row.playerUuid||row.source!=makeupMaterialSource(o)||
       checkinMaterial(o.code,o.count)->stackItem()!=row.item||makeupMaterialInstruction(o.code,o.count)!=row.nbt||
       q.string(11)!=detail::sha256(makeupMaterialSealInput(o))||!makeupValidTime(row.createdAtMs)||
       row.createdAtMs<o.frozenAt)return {};
    const auto permit=q.string(12);const auto at=q.integer(13);
    if(row.attemptCount>1||(permit.empty()?(at||row.attemptCount!=0):
       (!acquisitionProofId(permit)||row.attemptCount!=1||at<row.createdAtMs||!makeupValidTime(at))))return {};
    return MakeupMaterialKey{std::move(o),row.id,at,permit};
}
bool makeupMaterialMatches(const MakeupMaterialKey& a,const MakeupMaterialKey& b) {
    return a.id==b.id&&eternal::sdk::makeupMaterialSealInput(a.origin)==
                       eternal::sdk::makeupMaterialSealInput(b.origin);
}
bool makeupMaterialAuditFits(const MakeupMaterialKey& k,const Delivery& row,const CustodyAuditDetail& audit) {
    return acquisitionProofId(k.admission)&&audit.sourceWorld==k.origin.world&&k.id==row.id&&k.admittedAt>=row.createdAtMs&&
        audit.reference==std::to_string(row.id)&&audit.item==row.item&&audit.attempt==1&&row.attemptCount==1&&
        audit.quantity==k.origin.count&&audit.slot>=0&&audit.slot<=35&&audit.loggedAtMs>=k.admittedAt&&
        (audit.observation=="memory"||audit.observation=="uncertain")&&
        audit.payloadHash==detail::sha256(row.nbt)&&audit.beforeHash==detail::sha256(parcelEmptySlotCanonical)&&
        attemptHashValid(audit.afterHash)&&audit.afterHash!=audit.beforeHash&&
        audit.attemptHash==auditAttemptHash(CustodyAuditKind::Parcel,audit,row.playerUuid,row.source,row.createdAtMs);
}
std::string makeupSavedDigest(const MakeupMaterialKey& k,const CustodyAuditDetail& audit,std::int64_t at,
        std::string_view reviewer,std::string_view request,std::string_view evidence) {
    return detail::sha256(eternal::sdk::makeupMaterialSealInput(k.origin)+":"+std::to_string(k.id)+":"+
        k.admission+":"+std::to_string(k.admittedAt)+":"+audit.attemptHash+":"+std::to_string(at)+":"+
        std::string(reviewer)+":"+std::string(request)+":"+std::string(evidence));
}

constexpr auto encounterPrefix=eternal::sdk::encounterItemPrefix;
bool encounterTemplateKey(std::string_view value) {
    return !value.empty()&&value.size()<=64&&value.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_:-./")==value.npos;
}
bool encounterKeyValid(const EncounterItemKey& k) {
    return acquisitionProofId(k.player)&&acquisitionProofId(k.world)&&acquisitionProofId(k.round)&&
        acquisitionProofId(k.plan)&&acquisitionProofId(k.preparation)&&acquisitionProofId(k.approval)&&
        (k.coreReceipt.empty()||(k.requiresWallet&&acquisitionProofId(k.coreReceipt)))&&
        encounterTemplateKey(k.templateKey)&&eternal::sdk::encounterItemAllowed(k.item,k.count)&&
        k.revision>0&&k.originalId>=0;
}
std::string encounterSource(const EncounterItemKey& k) {
    // Stable even if the transaction preparation is restored or substituted.
    return std::string(encounterPrefix)+detail::sha256(k.player+":"+k.round).substr(0,48);
}
std::string encounterStack(const EncounterItemKey& k) {return std::string(encounterPrefix)+std::to_string(k.count);}
std::optional<EncounterItemKey> encounterOrigin(sqlite3* db,const Delivery& row) {
    Statement q(db,R"SQL(
SELECT n.playerUuid,n.worldId,n.roundId,n.planId,n.preparationId,n.approvalId,
       coalesce(w.coreReceipt,''),n.templateKey,n.item,n.revision,n.quantity,n.requiresWallet
 FROM native_encounter_items n LEFT JOIN native_encounter_item_wallet w ON w.deliveryId=n.deliveryId
 WHERE n.deliveryId=?
)SQL");
    q.number(1,row.id);
    if(!q.row())return {};
    const auto count=q.integer(10),wallet=q.integer(11);
    if(count<1||count>64||(wallet!=0&&wallet!=1))return {};
    EncounterItemKey k{q.string(0),q.string(1),q.string(2),q.string(3),q.string(4),q.string(5),q.string(6),
                       q.string(7),q.string(8),q.integer(9),row.id,static_cast<std::uint32_t>(count),wallet==1};
    if(!encounterKeyValid(k)||k.player!=row.playerUuid||k.item!=row.item||
       row.source!=encounterSource(k)||row.nbt!=encounterStack(k))return {};
    return k;
}
bool sameEncounterItem(const EncounterItemKey& k,const EncounterItemKey& original) {
    return (!k.originalId||k.originalId==original.originalId)&&k.player==original.player&&k.round==original.round&&
        k.world==original.world&&k.plan==original.plan&&k.preparation==original.preparation&&
        k.approval==original.approval&&k.templateKey==original.templateKey&&k.revision==original.revision&&
        k.item==original.item&&k.count==original.count&&k.requiresWallet==original.requiresWallet;
}
bool encounterAuditFits(const EncounterItemKey& k,const Delivery& row,const CustodyAuditDetail& audit) {
    return (!k.requiresWallet||!k.coreReceipt.empty())&&row.createdAtMs>0&&audit.loggedAtMs>=row.createdAtMs&&
        audit.reference==std::to_string(row.id)&&audit.item==row.item&&audit.attempt==row.attemptCount&&
        audit.attempt>0&&audit.quantity==k.count&&audit.slot>=0&&audit.slot<=35&&
        (audit.observation=="memory"||audit.observation=="uncertain")&&
        audit.payloadHash==detail::sha256(row.nbt)&&audit.beforeHash==detail::sha256(parcelEmptySlotCanonical)&&
        attemptHashValid(audit.afterHash)&&audit.beforeHash!=audit.afterHash&&
        audit.attemptHash==auditAttemptHash(CustodyAuditKind::Parcel,audit,row.playerUuid,row.source,row.createdAtMs);
}
std::string encounterSavedDigest(const EncounterItemKey& k,const CustodyAuditDetail& audit,std::int64_t reviewed,
        std::string_view reviewer,std::string_view request,std::string_view ref) {
    std::string result="encounter-item-saved-v1";
    const auto add=[&](std::string_view field){result+=":"+std::to_string(field.size())+":";result+=field;};
    add(k.player);add(k.world);add(k.round);add(k.plan);add(k.preparation);add(k.approval);
    add(k.coreReceipt);add(k.requiresWallet?"wallet":"item-only");add(k.templateKey);add(std::to_string(k.revision));
    add(k.item);add(std::to_string(k.count));add(std::to_string(k.originalId));
    add(audit.attemptHash);add(std::to_string(reviewed));add(reviewer);add(request);add(ref);
    return detail::sha256(result);
}
struct StarterStack { std::string_view item, instruction; };
constexpr std::array<StarterStack,4> starterStacks{{
    {"minecraft:bread","starter-v1:8"},{"minecraft:torch","starter-v1:16"},
    {"minecraft:wooden_sword","starter-v1:1"},{"minecraft:leather_boots","starter-v1:1"}
}};
bool starterKeyValid(const StarterItemKey& k) {
    const auto hex=[](std::string_view id) {
        return id.size()==32&&id!="00000000000000000000000000000000"&&
               id.find_first_not_of("0123456789abcdef")==id.npos;
    };
    return hex(k.player)&&hex(k.world)&&hex(k.claim)&&k.line>=1&&k.line<=4&&k.originalId>=0;
}
std::string starterSource(const StarterItemKey& k) {
    // Do not expose a private Life receipt through a delivery's source string.
    return std::string(starterPrefix)+std::to_string(k.line)+":"+
           detail::sha256(k.world+":"+k.player+":"+k.claim).substr(0,48);
}
bool starterProof(sqlite3* db,const Delivery& row,const StarterItemKey& k) {
    if(!starterKeyValid(k)||k.originalId!=row.id||row.playerUuid!=k.player||row.source!=starterSource(k))
        return false;
    const auto& expected=starterStacks[static_cast<std::size_t>(k.line-1)];
    if(row.item!=expected.item||row.nbt!=expected.instruction)return false;
    Statement q(db,"SELECT 1 FROM native_starter_routes r JOIN native_starter_parcels p "
                   "ON r.playerUuid=p.playerUuid WHERE r.playerUuid=? AND r.claimId=? AND r.worldId=? "
                   "AND p.line=? AND p.deliveryId=?");
    q.text(1,k.player);q.text(2,k.claim);q.text(3,k.world);q.number(4,k.line);q.number(5,row.id);
    return q.row();
}
constexpr std::string_view streakPackagePrefix="streak-pack-v1:";
bool isNativeParcel(std::string_view source,std::string_view stack) {
    if(source.starts_with(starterPrefix)||source.starts_with(checkinPrefix)||source.starts_with(encounterPrefix)||source.starts_with(makeupPrefix)||source.starts_with(streakPackagePrefix))return true; // Never use generic completion/retry.
    return ((source.starts_with("consignment:") || source.starts_with("custody-return:native:")) &&
            stack.starts_with("bds-le1:")) ||
           (source.starts_with("market:") && stack.starts_with("market-v1:"));
}
bool inventoryReviewPending(sqlite3 *db,std::string_view player) {
    Statement q(db,"SELECT 1 FROM native_custody_attempts WHERE sellerUuid=?1 AND state='taking' "
                   "UNION ALL SELECT 1 FROM delivery_requests WHERE playerUuid=?1 AND attemptCount>0 "
                   "AND status IN ('delivering','reconciling') AND ("
                   "((source GLOB 'consignment:*' OR source GLOB 'custody-return:native:*') AND nbt GLOB 'bds-le1:*') "
                   "OR (source GLOB 'market:*' AND nbt GLOB 'market-v1:*') "
                   "OR source GLOB 'starter-v1:*' OR source GLOB 'checkin-v1:*' OR source GLOB 'encounter-v1:*' OR ((source GLOB 'makeup-material-v1:*' OR source GLOB 'streak-pack-v1:*') AND NOT EXISTS(SELECT 1 "
                   "FROM native_parcel_save_reviews v WHERE v.deliveryId=delivery_requests.id "
                   "AND v.attempt=delivery_requests.attemptCount AND v.decision='not-delivered'))) LIMIT 1");
    q.text(1,player);
    return q.row();
}
bool parcelHasVerifiedSource(sqlite3 *db,const Delivery &row) {
    const std::string_view source=row.source;
    constexpr std::string_view back="custody-return:";
    constexpr std::string_view consignment="consignment:";
    if(source.starts_with(back)){
        Statement q(db,"SELECT 1 FROM native_custody_attempts n JOIN native_custody_save_reviews v "
                       "ON n.reference=v.reference AND v.decision='taken' "
                       "WHERE n.reference=? AND n.state='returned' AND n.sellerUuid=? AND n.item=? AND n.nbt=?");
        q.text(1,source.substr(back.size()));q.text(2,row.playerUuid);q.text(3,row.item);q.text(4,row.nbt);
        return q.row();
    }
    if(source.starts_with(consignment)){
        const auto number=source.substr(consignment.size());
        std::int64_t id{};
        const auto result=std::from_chars(number.data(),number.data()+number.size(),id);
        if(result.ec!=std::errc{}||result.ptr!=number.data()+number.size()||id<=0)return false;
        Statement q(db,"SELECT 1 FROM consignment_custody c JOIN native_custody_save_reviews v "
                       "ON c.reference=v.reference AND v.decision='taken' "
                       "WHERE c.consignmentId=? AND c.item=? AND c.nbt=?");
        q.number(1,id);q.text(2,row.item);q.text(3,row.nbt);
        return q.row();
    }
    if(source.starts_with("market:")){
        Statement q(db,"SELECT 1 FROM system_market_orders WHERE deliveryId=? AND buyer=? "
                       "AND item=? AND 'market-v1:'||quantity=? AND 'market:'||id=?");
        q.number(1,row.id);q.text(2,row.playerUuid);q.text(3,row.item);q.text(4,row.nbt);q.text(5,source);
        return q.row();
    }
    return false;
}
bool settlementPending(sqlite3 *db, std::string_view resource) {
    Statement pending(db, "SELECT 1 FROM settlements WHERE resource=? AND committed=0");
    pending.text(1, resource);
    return pending.row();
}
bool consignmentSettlementExists(sqlite3* db,std::int64_t id) {
    Statement q(db,"SELECT 1 FROM settlements WHERE resource=? LIMIT 1");
    q.text(1,"buy:"+std::to_string(id));
    return q.row();
}

bool hasFunding(sqlite3 *db, std::int64_t id) {
    Statement q(db, "SELECT 1 FROM gift_receipts WHERE giftId=? AND kind='fund'");
    q.number(1, id);
    return q.row();
}
bool funded(sqlite3 *db, std::int64_t id) {
    Statement q(db, "SELECT 1 FROM gifts g JOIN gift_receipts r ON g.id=r.giftId "
                    "JOIN settlements s ON r.actor=s.actor AND r.requestId=s.requestId "
                    "WHERE g.id=? AND r.kind='fund' AND s.committed=1 "
                    "AND g.creatorUuid=r.actor AND r.amountMinor=g.totalMinor+g.feeMinor "
                    "AND g.totalMinor=g.shareMinor*g.recipients AND g.totalMinor<=?");
    q.number(1, id);
    q.number(2, giftMaxTotalMinor);
    return q.row();
}
void recordGift(sqlite3 *db, std::int64_t id, std::string_view kind, std::string_view actor,
                std::string_view key, std::string_view target, std::int64_t amount) {
    Statement q(db, "INSERT INTO gift_receipts(giftId,kind,actor,requestId,target,amountMinor) "
                    "VALUES(?,?,?,?,?,?)");
    q.number(1, id);
    q.text(2, kind);
    q.text(3, actor);
    q.text(4, key);
    q.text(5, target);
    q.number(6, amount);
    q.done();
}
GiftReceipt giftReceipt(sqlite3 *db, Status status, std::string_view actor, std::string_view key,
                        std::string_view kind) {
    if (status != Status::Ok)
        return {status};
    Statement q(db, "SELECT giftId,id,amountMinor FROM gift_receipts "
                    "WHERE actor=? AND requestId=? AND kind=?");
    q.text(1, actor);
    q.text(2, key);
    q.text(3, kind);
    // Old committed orders have no reliable link. Never infer it from amounts or timestamps.
    if (!q.row())
        return {Status::Conflict};
    return {Status::Ok, q.integer(0), q.integer(1), q.integer(2)};
}
using eternal::sdk::recyclePrices;
} // namespace

std::int64_t computeTieredTax(std::int64_t taxableMinor, std::span<const TaxTier> tiers) {
    if (taxableMinor <= 0)
        return 0;
    std::int64_t remaining = taxableMinor;
    std::int64_t lower = 0;
    std::int64_t tax = 0;
    for (const auto &tier : tiers) {
        if (remaining <= 0)
            break;
        const auto upper =
            tier.upToMinor > 0 ? tier.upToMinor : std::numeric_limits<std::int64_t>::max();
        if (lower >= upper) {
            lower = upper;
            continue;
        }
        const auto bracket = std::min(remaining, upper - lower);
        tax += bracket / 1000 * tier.ratePermille + bracket % 1000 * tier.ratePermille / 1000;
        remaining -= bracket;
        lower = upper;
    }
    return tax;
}

struct Commerce::Impl {
    sqlite3 *db{};
    std::recursive_mutex mutex;

    explicit Impl(std::string path) {
        if (path.empty())
            throw std::invalid_argument("Invalid Commerce DB path");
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
            constexpr std::array migrations{detail::schemaV1, detail::schemaV2, detail::schemaV3,
                                            detail::schemaV4, detail::schemaV5, detail::schemaV6, detail::schemaV7,
                                            detail::schemaV8, detail::schemaV9, detail::schemaV10, detail::schemaV11,
                                            detail::schemaV12, detail::schemaV13, detail::schemaV14, detail::schemaV15,
                                            detail::schemaV16, detail::schemaV17, detail::schemaV18, detail::schemaV19,
                                            detail::schemaV20, detail::schemaV21, detail::schemaV22, detail::schemaV23, detail::schemaV24, detail::schemaV25,
                                            detail::schemaV26, detail::schemaV27, detail::schemaV28, detail::schemaV29, detail::schemaV30, detail::schemaV31, detail::schemaV32};
            static_assert(migrations.size() == detail::schemaVersion);
            if (version < 0 || version > detail::schemaVersion)
                throw std::runtime_error("Unsupported newer Commerce schema");
            if (version == 0) {
                Statement q(db, "SELECT count(*) FROM sqlite_master WHERE type='table' AND "
                                "name NOT LIKE 'sqlite_%'");
                q.row();
                if (q.integer(0) != 0)
                    throw std::runtime_error(
                        "Refusing unrecognized database; only Commerce schema may be migrated");
            } else {
                for (int i = 0; i < version; ++i) {
                    Statement q(db, "SELECT checksum FROM schema_migration WHERE version=?");
                    q.number(1, i + 1);
                    if (!q.row() || q.string(0) != detail::sha256(migrations[i]))
                        throw std::runtime_error("Commerce schema migration checksum mismatch");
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
                execute(db, "PRAGMA foreign_keys=OFF");
                Transaction tx(db);
                for (int i = version; i < detail::schemaVersion; ++i) {
                    execute(db, migrations[i].data());
                    Statement migration(db, "INSERT INTO schema_migration(version,checksum,appliedAt) "
                                            "VALUES(?,?,?)");
                    migration.number(1, i + 1);
                    migration.text(2, detail::sha256(migrations[i]));
                    migration.number(3, now());
                    migration.done();
                }
                // foreign_key_check also runs with enforcement disabled, so
                // an invalid copied reference rolls back the whole migration.
                verifyDatabase(db);
                tx.commit();
                execute(db, "PRAGMA foreign_keys=ON");
                verifyDatabase(db);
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
};

Commerce::Commerce(std::string dbPath) : impl_(std::make_unique<Impl>(std::move(dbPath))) {}
Commerce::~Commerce() = default;

Status Commerce::settle(std::string_view actor, std::string_view requestId,
                        std::string_view resource, std::string_view payload, std::int64_t nowMs,
                        const std::function<Payment(std::int64_t)> &apply,
                        PendingSettlementReplay replay) {
    std::lock_guard lock(impl_->mutex);
    auto *db = impl_->db;
    try {
        if (!sqlite3_get_autocommit(db))
            return Status::Busy;
        if(resource.starts_with("acquisition:")) {
            Statement sealed(db,"SELECT 1 FROM acquisition_payout_approvals WHERE orderId="
                                "CAST(substr(?1,13) AS INTEGER) LIMIT 1");
            sealed.text(1,resource);if(sealed.row())return Status::Conflict;
        }
        const auto hash = detail::sha256(payload);
        // Persist the key before Core can commit. Only the same request may resume an
        // uncertain payment, using its original business day and expiry checks.
        Statement add(db, "INSERT INTO settlements(actor,requestId,resource,payloadHash,createdAtMs) "
                          "VALUES(?,?,?,?,?) ON CONFLICT(actor,requestId) DO NOTHING");
        add.text(1, actor);
        add.text(2, requestId);
        add.text(3, resource);
        add.text(4, hash);
        add.number(5, nowMs);
        add.done();
        const bool retry = sqlite3_changes(db) == 0;
        Transaction tx(db);
        {
            Statement prior(db, "SELECT resource,payloadHash,createdAtMs,committed FROM settlements "
                                "WHERE actor=? AND requestId=?");
            prior.text(1, actor);
            prior.text(2, requestId);
            if (!prior.row() || prior.string(0) != resource || prior.string(1) != hash)
                return Status::Conflict;
            if (prior.integer(3))
                return Status::Ok;
            // An uncertain market checkout may have charged already, or it
            // may have stopped before reaching Core. An ordinary retry must
            // neither charge nor discard that unresolved original intent.
            if(retry&&replay==PendingSettlementReplay::ReconcileOnly)
                return Status::Busy;
            nowMs = prior.integer(2);
        }
        execute(db, "SAVEPOINT business");
        const auto payment = apply(nowMs);
        if (payment == Payment::Unknown || (retry && payment == Payment::Rejected))
            return Status::Busy;
        if (payment == Payment::Rejected)
            execute(db, "ROLLBACK TO business");
        execute(db, "RELEASE business");
        Statement finish(db, payment == Payment::Committed
                                 ? "UPDATE settlements SET committed=1 WHERE actor=? AND requestId=?"
                                 : "DELETE FROM settlements WHERE actor=? AND requestId=?");
        finish.text(1, actor);
        finish.text(2, requestId);
        finish.done();
        tx.commit();
        return payment == Payment::Committed ? Status::Ok : Status::Conflict;
    } catch (const SqlError &e) {
        return sqlStatus(e);
    }
}

GiftReceipt Commerce::fundGift(std::string_view creator, std::string_view key,
                               std::int64_t shareMinor, std::int64_t recipients,
                               std::int64_t nowMs, const GiftDebit &debit) {
    if (!textValid(creator, 64) || !textValid(key, 64) || nowMs < 0 || !debit)
        return {Status::Invalid};
    std::lock_guard lock(impl_->mutex);
    try {
        // Keep the pre-v8 wire payload and resource for same-key debit recovery.
        const auto resource = "gift:" + std::string(creator) + ":" + std::string(key);
        const auto payload = std::to_string(shareMinor) + " " + std::to_string(recipients);
        const auto status = settle(creator, key, resource, payload, nowMs, [&](auto time) {
            const auto result = createGift(creator, shareMinor, recipients, time);
            if (result.status != Status::Ok)
                return Payment::Rejected;
            const auto amount = result.gift->totalMinor + result.gift->feeMinor;
            recordGift(impl_->db, result.gift->id, "fund", creator, key, creator, amount);
            return debit(amount);
        });
        return giftReceipt(impl_->db, status, creator, key, "fund");
    } catch (const SqlError &e) {
        return {sqlStatus(e)};
    }
}

GiftReceipt Commerce::reserveGiftShare(std::int64_t id, std::string_view player,
                                      std::string_view key, std::int64_t nowMs) {
    if (id <= 0 || !textValid(player, 64) || !textValid(key, 64) || nowMs < 0)
        return {Status::Invalid};
    std::lock_guard lock(impl_->mutex);
    auto *db = impl_->db;
    try {
        // Registration has no remote side effect. Commit key, roster and ticket in
        // one local transaction so an interrupted registration cannot strand a lock.
        Transaction tx(db);
        const auto resource = "gift:" + std::to_string(id);
        const auto hash = detail::sha256("claim");
        Statement prior(db, "SELECT resource,payloadHash,committed FROM settlements "
                            "WHERE actor=? AND requestId=?");
        prior.text(1, player);
        prior.text(2, key);
        if (prior.row()) {
            if (prior.string(0) != resource || prior.string(1) != hash || !prior.integer(2))
                return {Status::Conflict};
            return giftReceipt(db, Status::Ok, player, key, "claim");
        }
        if (!funded(db, id) || settlementPending(db, resource))
            return {Status::Conflict};
        const auto result = gift(id);
        if (result.status != Status::Ok || nowMs < result.gift->createdAtMs)
            return {Status::Conflict};
        const auto status = addParticipant(id, player, nowMs, true);
        if (status != Status::Ok)
            return {status};
        Statement local(db, "INSERT INTO settlements(actor,requestId,resource,payloadHash,"
                            "createdAtMs,committed) VALUES(?,?,?,?,?,1)");
        local.text(1, player);
        local.text(2, key);
        local.text(3, resource);
        local.text(4, hash);
        local.number(5, nowMs);
        local.done();
        recordGift(db, id, "claim", player, key, player, result.gift->shareMinor);
        tx.commit();
        return giftReceipt(db, Status::Ok, player, key, "claim");
    } catch (const SqlError &e) {
        return {sqlStatus(e)};
    }
}

GiftReceipt Commerce::settleGift(std::int64_t id, std::int64_t ticket, std::string_view owner,
                                std::string_view key, std::int64_t nowMs,
                                const GiftCredit &credit) {
    if (id <= 0 || ticket < 0 || !textValid(owner, 64) || !textValid(key, 64) || nowMs < 0 || !credit)
        return {Status::Invalid};
    std::lock_guard lock(impl_->mutex);
    auto *db = impl_->db;
    try {
        const auto resource = "gift:" + std::to_string(id);
        const auto payload = ticket ? "pay:" + std::to_string(ticket) : std::string("refund");
        const auto status = settle(owner, key, resource, payload, nowMs, [&](auto time) {
            if (!funded(db, id))
                return Payment::Rejected;
            if (ticket) {
                Statement q(db, "SELECT c.target,c.amountMinor FROM gift_receipts c "
                                "JOIN gift_participants p ON p.giftId=c.giftId AND p.playerUuid=c.target "
                                "JOIN gifts g ON g.id=c.giftId WHERE c.id=? AND c.giftId=? "
                                "AND c.kind='claim' AND c.amountMinor=p.shareMinor "
                                "AND p.shareMinor=g.shareMinor AND p.claimedAtMs<g.expiresAtMs "
                                "AND NOT EXISTS(SELECT 1 FROM gift_receipts r WHERE r.giftId=c.giftId "
                                "AND r.kind='pay' AND r.target=c.target)");
                q.number(1, ticket);
                q.number(2, id);
                if (!q.row())
                    return Payment::Rejected;
                const auto target = q.string(0);
                recordGift(db, id, "pay", owner, key, target, q.integer(1));
                return credit(target, q.integer(1));
            }

            // The 2% fee is a sink. Never refund a reserved (even if not yet credited) share.
            Statement q(db, "SELECT creatorUuid,shareMinor,recipients-"
                            "(SELECT count(*) FROM gift_participants WHERE giftId=gifts.id) "
                            "FROM gifts WHERE id=? AND status='open' AND expiresAtMs<=?");
            q.number(1, id);
            q.number(2, time);
            if (!q.row() || q.integer(2) <= 0)
                return Payment::Rejected;
            const auto target = q.string(0);
            const auto amount = q.integer(1) * q.integer(2);
            Statement close(db, "UPDATE gifts SET status='expired' WHERE id=?");
            close.number(1, id);
            close.done();
            recordGift(db, id, "refund", owner, key, target, amount);
            return credit(target, amount);
        });
        return giftReceipt(db, status, owner, key, ticket ? "pay" : "refund");
    } catch (const SqlError &e) {
        return {sqlStatus(e)};
    }
}

GiftReceipt Commerce::nextGiftDue(std::int64_t nowMs) const {
    if (nowMs < 0)
        return {Status::Invalid};
    std::lock_guard lock(impl_->mutex);
    try {
        // This is an advisory queue only. Always revalidate under the settlement lock.
        Statement q(impl_->db,
            "WITH due AS ("
            "SELECT g.id AS gid,0 AS ticket,g.shareMinor*(g.recipients-"
            "(SELECT count(*) FROM gift_participants WHERE giftId=g.id)) AS amount "
            "FROM gifts g JOIN gift_receipts r ON r.giftId=g.id AND r.kind='fund' "
            "WHERE g.status='open' AND g.expiresAtMs<=? "
            "UNION ALL SELECT c.giftId,c.id,c.amountMinor FROM gift_receipts c "
            "WHERE c.kind='claim' AND NOT EXISTS(SELECT 1 FROM gift_receipts p "
            "WHERE p.giftId=c.giftId AND p.kind='pay' AND p.target=c.target)) "
            "SELECT gid,ticket,amount FROM due WHERE amount>0 AND NOT EXISTS("
            "SELECT 1 FROM settlements WHERE committed=0 AND resource='gift:'||gid) "
            "ORDER BY gid,ticket LIMIT 1");
        q.number(1, nowMs);
        if (!q.row())
            return {Status::NotFound};
        return {Status::Ok, q.integer(0), q.integer(1), q.integer(2)};
    } catch (const SqlError &e) {
        return {sqlStatus(e)};
    }
}

GiftResult Commerce::createGift(std::string_view creatorUuid, std::int64_t shareMinor,
                                std::int64_t recipients, std::int64_t nowMs) {
    std::lock_guard lock(impl_->mutex);
    try {
        if (!textValid(creatorUuid, 64) || shareMinor < giftMinShareMinor ||
            recipients < giftMinRecipients || recipients > giftMaxRecipients || nowMs < 0)
            return {Status::Invalid, std::nullopt, "Invalid gift parameters"};
        if (nowMs > std::numeric_limits<std::int64_t>::max() - giftLifetimeMs)
            return {Status::Overflow, std::nullopt, "Gift expiry out of range"};
        if (shareMinor > giftMaxTotalMinor / recipients)
            return {Status::Overflow, std::nullopt, "Gift total exceeds maximum"};
        const auto totalMinor = shareMinor * recipients;
        if (totalMinor > giftMaxTotalMinor)
            return {Status::Invalid, std::nullopt, "Gift total exceeds maximum"};
        const auto feeMinor = totalMinor * giftFeePermille / 1000;
        const auto expiresAtMs = nowMs + giftLifetimeMs;
        Transaction tx(impl_->db);
        Statement q(impl_->db,
                    "INSERT INTO gifts(creatorUuid,shareMinor,recipients,totalMinor,feeMinor,"
                    "expiresAtMs,status,createdAtMs) VALUES(?,?,?,?,?,?,'open',?)");
        q.text(1, creatorUuid);
        q.number(2, shareMinor);
        q.number(3, recipients);
        q.number(4, totalMinor);
        q.number(5, feeMinor);
        q.number(6, expiresAtMs);
        q.number(7, nowMs);
        q.done();
        const auto id = sqlite3_last_insert_rowid(impl_->db);
        tx.commit();
        return {Status::Ok,
                Gift{id, std::string(creatorUuid), shareMinor, recipients, totalMinor, feeMinor,
                     expiresAtMs, "open", nowMs},
                ""};
    } catch (const SqlError &e) {
        return {sqlStatus(e), std::nullopt, e.what()};
    }
}

GiftResult Commerce::gift(std::int64_t id) const {
    std::lock_guard lock(impl_->mutex);
    try {
        if (id <= 0)
            return {Status::Invalid, std::nullopt, "Invalid gift id"};
        Statement q(impl_->db,
                    "SELECT id,creatorUuid,shareMinor,recipients,totalMinor,feeMinor,expiresAtMs,"
                    "status,createdAtMs FROM gifts WHERE id=?");
        q.number(1, id);
        if (!q.row())
            return {Status::NotFound, std::nullopt, "Gift not found"};
        return {Status::Ok,
                Gift{q.integer(0), q.string(1), q.integer(2), q.integer(3), q.integer(4),
                     q.integer(5), q.integer(6), q.string(7), q.integer(8)},
                ""};
    } catch (const SqlError &e) {
        return {sqlStatus(e), std::nullopt, e.what()};
    }
}

Status Commerce::claimGift(std::int64_t id, std::string_view playerUuid, std::int64_t nowMs) {
    return addParticipant(id, playerUuid, nowMs, false);
}

Status Commerce::addParticipant(std::int64_t id, std::string_view playerUuid, std::int64_t nowMs,
                                bool funded) {
    std::lock_guard lock(impl_->mutex);
    try {
        if (id <= 0 || !textValid(playerUuid, 64) || nowMs < 0)
            return Status::Invalid;
        Transaction tx(impl_->db);
        if (hasFunding(impl_->db, id) != funded)
            return Status::Conflict;
        Statement q(impl_->db,
                    "SELECT shareMinor,recipients,expiresAtMs,status FROM gifts WHERE id=?");
        q.number(1, id);
        if (!q.row())
            return Status::NotFound;
        const auto shareMinor = q.integer(0);
        const auto recipients = q.integer(1);
        const auto expiresAtMs = q.integer(2);
        const auto status = q.string(3);
        if (status != "open")
            return Status::Conflict;
        if (nowMs >= expiresAtMs)
            return Status::Expired;
        Statement claimed(impl_->db, "SELECT count(*) FROM gift_participants WHERE giftId=?");
        claimed.number(1, id);
        claimed.row();
        if (claimed.integer(0) >= recipients)
            return Status::Conflict;
        Statement insert(impl_->db,
                         "INSERT INTO gift_participants(giftId,playerUuid,shareMinor,claimedAtMs) "
                         "VALUES(?,?,?,?)");
        insert.number(1, id);
        insert.text(2, playerUuid);
        insert.number(3, shareMinor);
        insert.number(4, nowMs);
        insert.done();
        Statement after(impl_->db, "SELECT count(*) FROM gift_participants WHERE giftId=?");
        after.number(1, id);
        after.row();
        if (after.integer(0) >= recipients) {
            Statement settle(impl_->db, "UPDATE gifts SET status='settled' WHERE id=?");
            settle.number(1, id);
            settle.done();
        }
        tx.commit();
        return Status::Ok;
    } catch (const SqlError &e) {
        return sqlStatus(e);
    }
}

Status Commerce::expireGift(std::int64_t id, std::int64_t nowMs) {
    std::lock_guard lock(impl_->mutex);
    try {
        if (id <= 0 || nowMs < 0)
            return Status::Invalid;
        Transaction tx(impl_->db);
        if (hasFunding(impl_->db, id))
            return Status::Conflict; // A funded gift must refund its remaining principal.
        Statement q(impl_->db, "SELECT expiresAtMs,status FROM gifts WHERE id=?");
        q.number(1, id);
        if (!q.row())
            return Status::NotFound;
        if (q.string(1) != "open")
            return Status::Conflict;
        if (nowMs < q.integer(0))
            return Status::Ok;
        Statement update(impl_->db, "UPDATE gifts SET status='expired' WHERE id=?");
        update.number(1, id);
        update.done();
        tx.commit();
        return Status::Ok;
    } catch (const SqlError &e) {
        return sqlStatus(e);
    }
}

TransferResult Commerce::recordTransfer(std::string_view senderUuid, std::int64_t amountMinor,
                                        std::string_view idempotencyKey, std::int64_t nowMs) {
    std::lock_guard lock(impl_->mutex);
    try {
        if (!textValid(senderUuid, 64) || amountMinor <= 0 || !textValid(idempotencyKey, 160) ||
            nowMs < 0 || nowMs > std::numeric_limits<std::int64_t>::max() - transferDayMs)
            return {Status::Invalid, 0, 0, 0, 0, 0, false, "Invalid transfer parameters"};
        const auto day = transferDayOf(nowMs);
        Transaction tx(impl_->db);
        Statement existing(impl_->db,
                           "SELECT id,taxFreeMinor,taxableMinor,taxMinor,netMinor,amountMinor FROM transfers "
                           "WHERE senderUuid=? AND idempotencyKey=?");
        existing.text(1, senderUuid);
        existing.text(2, idempotencyKey);
        if (existing.row()) {
            if (existing.integer(5) != amountMinor)
                return {Status::Conflict, 0, 0, 0, 0, 0, false, "Transfer key changed amount"};
            TransferResult replayed{Status::Ok, existing.integer(0), existing.integer(1),
                                    existing.integer(2), existing.integer(3), existing.integer(4),
                                    true, ""};
            tx.commit();
            return replayed;
        }
        const auto used = transferAllowanceUsed(impl_->db, senderUuid, day);
        const auto remaining = std::max<std::int64_t>(0, transferDailyExemptMinor - used);
        const auto taxFree = std::min(amountMinor, remaining);
        const auto taxable = amountMinor - taxFree;
        const auto tax = transferFee(taxable);
        if (tax >= amountMinor)
            return {Status::Invalid, 0, 0, 0, 0, 0, false, "Gross transfer must leave positive net"};
        const auto net = amountMinor - tax;
        Statement upsert(impl_->db,
                         "INSERT INTO transfer_allowance(playerUuid,day,exemptUsedMinor) "
                         "VALUES(?,?,?) ON CONFLICT(playerUuid,day) DO UPDATE SET "
                         "exemptUsedMinor=excluded.exemptUsedMinor");
        upsert.text(1, senderUuid);
        upsert.number(2, day);
        upsert.number(3, used + taxFree);
        upsert.done();
        Statement insert(impl_->db,
                         "INSERT INTO transfers(senderUuid,amountMinor,taxFreeMinor,taxableMinor,"
                         "taxMinor,netMinor,idempotencyKey,day,createdAtMs) "
                         "VALUES(?,?,?,?,?,?,?,?,?)");
        insert.text(1, senderUuid);
        insert.number(2, amountMinor);
        insert.number(3, taxFree);
        insert.number(4, taxable);
        insert.number(5, tax);
        insert.number(6, net);
        insert.text(7, idempotencyKey);
        insert.number(8, day);
        insert.number(9, nowMs);
        insert.done();
        const auto id = sqlite3_last_insert_rowid(impl_->db);
        tx.commit();
        return {Status::Ok, id, taxFree, taxable, tax, net, false, ""};
    } catch (const SqlError &e) {
        return {sqlStatus(e), 0, 0, 0, 0, 0, false, e.what()};
    }
}

TransferResult Commerce::previewTransfer(std::string_view senderUuid, std::int64_t amountMinor,
                                         std::int64_t nowMs) const {
    std::lock_guard lock(impl_->mutex);
    try {
        if (!textValid(senderUuid, 64) || amountMinor <= 0 || nowMs < 0 || nowMs > std::numeric_limits<std::int64_t>::max() - transferDayMs)
            return {Status::Invalid, 0, 0, 0, 0, 0, false, "Invalid transfer parameters"};
        const auto day = transferDayOf(nowMs);
        const auto used = transferAllowanceUsed(impl_->db, senderUuid, day);
        const auto remaining = std::max<std::int64_t>(0, transferDailyExemptMinor - used);
        const auto taxFree = std::min(amountMinor, remaining);
        const auto taxable = amountMinor - taxFree;
        const auto tax = transferFee(taxable);
        if (tax >= amountMinor)
            return {Status::Invalid, 0, 0, 0, 0, 0, false, "Gross transfer must leave positive net"};
        const auto net = amountMinor - tax;
        return {Status::Ok, 0, taxFree, taxable, tax, net, false, ""};
    } catch (const SqlError &e) {
        return {sqlStatus(e), 0, 0, 0, 0, 0, false, e.what()};
    }
}

Status Commerce::recordCustody(std::string_view reference, std::string_view sellerUuid,
                               std::string_view item, std::string_view nbt,
                               std::string_view displayName, std::int64_t receivedAtMs) {
    std::lock_guard lock(impl_->mutex);
    if (!textValid(reference, 64) || reference == "cancel" || reference.find(' ') != std::string_view::npos ||
        !textValid(sellerUuid, 64) || !textValid(item, 256) || !textValid(nbt, 1048576) ||
        !textValid(displayName, 256) || receivedAtMs < 0)
        return Status::Invalid;
    try {
        Transaction tx(impl_->db);
        Statement add(impl_->db, "INSERT INTO consignment_custody(reference,sellerUuid,item,nbt,"
                                 "displayName,receivedAtMs) VALUES(?,?,?,?,?,?) "
                                 "ON CONFLICT(reference) DO NOTHING");
        add.text(1, reference);
        add.text(2, sellerUuid);
        add.text(3, item);
        add.text(4, nbt);
        add.text(5, displayName);
        add.number(6, receivedAtMs);
        add.done();
        if (sqlite3_changes(impl_->db) == 0) {
            Statement old(impl_->db, "SELECT sellerUuid,item,nbt,displayName FROM "
                                     "consignment_custody WHERE reference=?");
            old.text(1, reference);
            if (!old.row() || old.string(0) != sellerUuid || old.string(1) != item ||
                old.string(2) != nbt || old.string(3) != displayName)
                return Status::Conflict;
        }
        tx.commit();
        return Status::Ok;
    } catch (const SqlError &e) {
        return sqlStatus(e);
    }
}

Status Commerce::prepareNativeCustody(std::string_view reference, std::string_view seller,
                                      std::string_view item, std::string_view nbt,
                                      std::string_view displayName, int slot, int stackCount, std::int64_t at,
                                      std::string_view sourceWorld) {
    std::lock_guard lock(impl_->mutex);
    if (!nativeAuditReference(reference) || !textValid(seller, 64) ||
        !textValid(item, 256) || !canonicalStack(nbt) ||
        !textValid(displayName, 256) || slot < 0 || slot > 8 || stackCount < 1 || stackCount > 64 || at < 0)
        return Status::Invalid;
    if(!sourceWorld.empty()&&(!acquisitionProofId(sourceWorld)||!acquisitionProofId(seller)||
       nbt.size()>1048576))return Status::Invalid;
    try {
        // Native inventory must never be touched on the strength of an
        // uncommitted outer settlement which could subsequently roll back.
        if (!sqlite3_get_autocommit(impl_->db)) return Status::Conflict;
        Transaction tx(impl_->db);
        if (inventoryReviewPending(impl_->db,seller)) return Status::Busy;
        Statement add(impl_->db, "INSERT INTO native_custody_attempts(reference,sellerUuid,item,nbt,"
                      "displayName,slot,startedAtMs,state,stackCount,beforeHash,afterHash) "
                      "VALUES(?,?,?,?,?,?,?,'taking',?,?,?) "
                      "ON CONFLICT(reference) DO NOTHING");
        add.text(1, reference); add.text(2, seller); add.text(3, item); add.text(4, nbt);
        add.text(5, displayName); add.number(6, slot); add.number(7, at); add.number(8,stackCount);
        add.text(9,detail::sha256(nbt)); add.text(10,detail::sha256(parcelEmptySlotCanonical));
        add.done();
        if (sqlite3_changes(impl_->db) != 1) return Status::Conflict;
        if(!sourceWorld.empty()) {
            Statement bind(impl_->db,"INSERT INTO acquisition_payout_intake_worlds VALUES(?,?)");
            bind.text(1,reference);bind.text(2,sourceWorld);bind.done();
        }
        tx.commit();
        return Status::Ok;
    } catch (const SqlError &e) { return sqlStatus(e); }
}

Status Commerce::cancelNativeCustody(std::string_view reference,std::string_view seller,
                                     std::int64_t at) {
    return finishNativeCustody(reference,seller,false,at);
}

Status Commerce::observeNativeCustody(std::string_view reference,std::string_view seller,
                                      std::int64_t at) {
    std::lock_guard lock(impl_->mutex);
    if (!textValid(reference,64)||!textValid(seller,64)||at<0)return Status::Invalid;
    try {
        Statement q(impl_->db,"UPDATE native_custody_attempts SET saveObservation='memory-applied' "
                              "WHERE reference=? AND sellerUuid=? AND state='taking' AND startedAtMs<=?");
        q.text(1,reference);q.text(2,seller);q.number(3,at);q.done();
        return sqlite3_changes(impl_->db)==1?Status::Ok:Status::Conflict;
    } catch (const SqlError& e) { return sqlStatus(e); }
}

Status Commerce::finishNativeCustody(std::string_view reference, std::string_view seller,
                                     bool confirmedTaken, std::int64_t at) {
    std::lock_guard lock(impl_->mutex);
    if (!reference.starts_with("native:") || !textValid(reference, 64) ||
        !textValid(seller, 64) || at < 0) return Status::Invalid;
    try {
        Transaction tx(impl_->db);
        Statement change(impl_->db, "UPDATE native_custody_attempts SET state=?,finishedAtMs=? "
                          "WHERE reference=? AND sellerUuid=? AND state='taking' AND startedAtMs<=?");
        change.text(1, confirmedTaken ? "held" : "not-taken"); change.number(2, at);
        change.text(3, reference); change.text(4, seller); change.number(5, at);
        change.done();
        if (sqlite3_changes(impl_->db) != 1) return Status::Conflict;
        if (confirmedTaken) {
            Statement insert(impl_->db, "INSERT INTO consignment_custody(reference,sellerUuid,item,"
                             "nbt,displayName,receivedAtMs) SELECT reference,sellerUuid,item,nbt,"
                             "displayName,finishedAtMs FROM native_custody_attempts WHERE reference=?");
            insert.text(1, reference);
            insert.done();
            if (sqlite3_changes(impl_->db) != 1) return Status::Conflict;
        }
        tx.commit();
        return Status::Ok;
    } catch (const SqlError &e) { return sqlStatus(e); }
}

DeliveryResult Commerce::returnUnlistedNativeCustody(std::string_view reference,
                                                     std::string_view seller, std::int64_t at) {
    std::lock_guard lock(impl_->mutex);
    if (!reference.starts_with("native:") || reference.size() != 39 ||
        !textValid(reference,64) || !textValid(seller,64) || at < 0)
        return {Status::Invalid, {}, "Invalid custody reference"};
    try {
        Transaction tx(impl_->db);
        const auto source = "custody-return:" + std::string(reference);
        const auto prior = deliveryBySource(source);
        if (prior.delivery) {
            return prior.delivery->playerUuid == seller ? prior :
                DeliveryResult{Status::NotFound, {}, "No personal custody"};
        }
        Statement change(impl_->db, "UPDATE native_custody_attempts SET state='returned' "
            "WHERE reference=? AND sellerUuid=? AND state='held' AND EXISTS(SELECT 1 "
            "FROM native_custody_save_reviews v WHERE v.reference=native_custody_attempts.reference "
            "AND v.decision='taken') AND EXISTS(SELECT 1 FROM consignment_custody c WHERE c.reference=? AND c.consignmentId IS NULL) AND NOT EXISTS("
            "SELECT 1 FROM acquisition_custody ac JOIN acquisitions a ON a.id=ac.acquisitionId "
            "WHERE ac.reference=native_custody_attempts.reference AND a.status IN ('open','fulfilled'))");
        change.text(1,reference); change.text(2,seller); change.text(3,reference); change.done();
        if (sqlite3_changes(impl_->db)!=1) return {Status::NotFound, {}, "No unlisted custody"};
        Statement add(impl_->db,"INSERT INTO delivery_requests(playerUuid,item,nbt,source,createdAtMs,updatedAtMs) "
            "SELECT sellerUuid,item,nbt,?,?,? FROM native_custody_attempts WHERE reference=?");
        add.text(1,source); add.number(2,at); add.number(3,at); add.text(4,reference); add.done();
        if (sqlite3_changes(impl_->db)!=1) return {Status::Conflict, {}, "Return not queued"};
        const auto queued=deliveryBySource(source);
        if (!queued.delivery) return queued;
        tx.commit();
        return queued;
    } catch (const SqlError &e) { return {sqlStatus(e), {}, "Return unavailable"}; }
}

Status Commerce::preflightMakeupMaterial(std::string_view player,std::string_view reservation,std::int64_t missed) const {
    if(!acquisitionProofId(player)||!acquisitionProofId(reservation)||missed<0||missed>2932896)
        return Status::Invalid;
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;
        if(!sqlite3_get_autocommit(db)||sqlite3_db_readonly(db,"main")!=0)return Status::Conflict;
        Statement prior(db,"SELECT 1 FROM native_makeup_materials WHERE (player=? AND missed=?) OR reservation=?");
        prior.text(1,player);prior.number(2,missed);prior.text(3,reservation);
        if(prior.row())return Status::Conflict;
        // A surviving parcel/orphan from separately restored data must not
        // become a new fee for the same natural player and day.
        eternal::sdk::MakeupMaterialOriginal key{};
        key.player=player;key.missed=missed;
        Statement parcel(db,"SELECT 1 FROM delivery_requests WHERE source=?");
        parcel.text(1,makeupMaterialSource(key));
        return parcel.row()?Status::Conflict:Status::Ok;
    }catch(const SqlError& e){return sqlStatus(e);}
}
DeliveryResult Commerce::reserveMakeupMaterial(const MakeupMaterialKey& k,std::int64_t at) {
    using namespace eternal::sdk;
    const auto& o=k.origin;
    if(!validMakeupMaterial(o)||!o.code||k.id<0||!makeupValidTime(at)||at<o.frozenAt)
        return {Status::Invalid};
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;
        if(!sqlite3_get_autocommit(db))return {Status::Conflict};
        Transaction tx(db);
        Statement prior(db,"SELECT deliveryId FROM native_makeup_materials WHERE player=? AND missed=?");
        prior.text(1,o.player);prior.number(2,o.missed);
        auto id=prior.row()?prior.integer(0):0;
        if(k.id&&k.id!=id)return {Status::Conflict}; // Persisted Life original was lost, never create another.
        if(!id) {
            if(!k.admission.empty()||k.admittedAt)return {Status::Conflict};
            const auto source=makeupMaterialSource(o);
            Statement occupied(db,"SELECT 1 FROM delivery_requests WHERE source=?");
            occupied.text(1,source);if(occupied.row())return {Status::Conflict};
            Statement add(db,"INSERT INTO delivery_requests(playerUuid,item,nbt,source,createdAtMs,updatedAtMs) VALUES(?,?,?,?,?,?)");
            add.text(1,o.player);add.text(2,checkinMaterial(o.code,o.count)->stackItem());
            add.text(3,makeupMaterialInstruction(o.code,o.count));add.text(4,source);
            add.number(5,at);add.number(6,at);add.done();id=sqlite3_last_insert_rowid(db);
            Statement pin(db,"INSERT INTO native_makeup_materials VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?)");
            pin.text(1,o.player);pin.number(2,o.missed);pin.text(3,o.world);pin.text(4,o.reservation);
            pin.text(5,o.feeOrder);pin.text(6,o.feeReceipt);pin.number(7,o.charged);pin.number(8,o.feeAt);
            pin.number(9,o.frozenAt);pin.number(10,o.code);pin.number(11,o.count);
            pin.text(12,detail::sha256(makeupMaterialSealInput(o)));pin.number(13,id);pin.done();
        }
        auto result=delivery(id);
        if(!result.delivery)return result;
        const auto actual=makeupMaterialOrigin(db,*result.delivery);
        auto key=k;key.id=id;
        if(!actual||!makeupMaterialMatches(*actual,key)||
           (!actual->admission.empty()&&(actual->admission!=key.admission||actual->admittedAt!=key.admittedAt)))
            return {Status::Conflict}; // Never re-bind a tried parcel after a one-sided Life restore.
        tx.commit();
        return result;
    }catch(const SqlError& e){return {sqlStatus(e)};}
}

CheckinMaterialSavedProof Commerce::readMakeupMaterialProof(const MakeupMaterialKey& k,std::int64_t attempt) const {
    if(!validMakeupMaterial(k.origin)||!k.origin.code||k.id<=0||!acquisitionProofId(k.admission)||
       k.admittedAt<k.origin.frozenAt||(attempt!=0&&attempt!=1))return {Status::Invalid};
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;auto result=delivery(k.id);
        if(!result.delivery)return {result.status};
        const auto& row=*result.delivery;
        const auto origin=makeupMaterialOrigin(db,row);
        if(!origin||!makeupMaterialMatches(k,*origin))return {Status::Conflict};
        if(row.status!="delivered")return {Status::Busy};
        if(origin->admission!=k.admission||origin->admittedAt!=k.admittedAt)return {Status::Conflict};
        Statement q(db,R"SQL(
SELECT p.slot,p.beforeHash,p.afterHash,s.observedAt,s.observation,s.reviewedAt,s.seal,b.attemptHash,
       v.reviewer,v.requestId,v.evidenceRef
 FROM native_makeup_material_saved s
 JOIN native_parcel_slot_plans p ON p.deliveryId=s.deliveryId AND p.attempt=s.attempt
 JOIN native_save_proof_bindings b ON b.deliveryId=s.deliveryId AND b.attempt=s.attempt
 JOIN native_parcel_save_reviews v ON v.deliveryId=s.deliveryId AND v.attempt=s.attempt
 WHERE s.deliveryId=? AND s.attempt=1 AND v.decision='delivered' AND b.intakeReference IS NULL
   AND s.reviewedAt=v.reviewedAtMs AND b.evidenceRef=v.evidenceRef COLLATE BINARY
)SQL");
        q.number(1,row.id);
        if(!q.row())return {Status::Conflict};
        CustodyAuditDetail audit{Status::Ok,std::to_string(row.id),row.item,q.string(4),detail::sha256(row.nbt),
            1,q.integer(0),k.origin.count,q.integer(3)};
        audit.beforeHash=q.string(1);audit.afterHash=q.string(2);audit.attemptHash=q.string(7);audit.sourceWorld=k.origin.world;
        const auto reviewed=q.integer(5);const auto digest=q.string(6);
        const auto reviewer=q.string(8),request=q.string(9),evidence=q.string(10);
        if(!makeupMaterialAuditFits(k,row,audit)||reviewed!=row.updatedAtMs||reviewed<audit.loggedAtMs||
           !acquisitionProofId(reviewer)||!acquisitionProofId(request)||!saveEvidenceValid(evidence)||
           digest!=makeupSavedDigest(k,audit,reviewed,reviewer,request,evidence))return {Status::Conflict};
        return {Status::Ok,1,audit.slot,reviewed,audit.beforeHash,audit.afterHash,digest};
    }catch(const SqlError& e){return {sqlStatus(e)};}
}

DeliveryResult Commerce::reserveCheckinMaterial(const CheckinMaterialKey& k,std::int64_t at) {
    if(!materialKeyValid(k)||at<0)return {Status::Invalid,{},"Invalid check-in material route"};
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;
        if(!sqlite3_get_autocommit(db))return {Status::Conflict,{},"Nested check-in material transaction"};
        Transaction tx(db);
        Statement prior(db,"SELECT deliveryId FROM native_checkin_materials WHERE playerUuid=? AND day=?");
        prior.text(1,k.player);prior.number(2,k.day);
        std::int64_t id{};
        if(prior.row()) {
            id=prior.integer(0);
            if(k.originalId&&k.originalId!=id)return {Status::Conflict,{},"Check-in parcel original mismatch"};
        }else{
            // If Life knows the original and Commerce lost it: fail closed, not another item.
            if(k.originalId)return {Status::Conflict,{},"Check-in parcel original missing"};
            const auto source=materialSource(k);
            Statement old(db,"SELECT 1 FROM delivery_requests WHERE source=?");
            old.text(1,source);
            if(old.row())return {Status::Conflict,{},"Unlinked check-in parcel"};
            Statement add(db,"INSERT INTO delivery_requests(playerUuid,item,nbt,source,createdAtMs,updatedAtMs) "
                             "VALUES(?,?,?,?,?,?)");
            add.text(1,k.player);add.text(2,eternal::sdk::checkinMaterial(k.code,k.count)->stackItem());
            add.text(3,materialStack(k));add.text(4,source);add.number(5,at);add.number(6,at);add.done();
            id=sqlite3_last_insert_rowid(db);
            Statement pin(db,"INSERT INTO native_checkin_materials VALUES(?,?,?,?,?,?,?,?)");
            pin.text(1,k.player);pin.number(2,k.day);pin.text(3,k.world);pin.text(4,k.claim);
            pin.text(5,k.coreReceipt);pin.number(6,k.code);pin.number(7,k.count);pin.number(8,id);pin.done();
        }
        auto row=delivery(id);
        if(!row.delivery)return row;
        auto key=k;key.originalId=id;
        if(!materialProof(db,*row.delivery,key))return {Status::Conflict,{},"Check-in parcel source mismatch"};
        tx.commit();
        return row;
    }catch(const SqlError& e){return {sqlStatus(e),{},"Check-in parcel unavailable"};}
}
CheckinMaterialSavedProof Commerce::readCheckinMaterialSavedProof(const CheckinMaterialKey& k,
        std::int64_t expectedAttempt) const {
    if(!materialKeyValid(k)||k.originalId<=0||expectedAttempt<0)return {Status::Invalid};
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;
        const auto result=delivery(k.originalId);
        if(!result.delivery)return {result.status};
        const auto& row=*result.delivery;
        if(!materialProof(db,row,k))return {Status::Conflict};
        if(expectedAttempt&&row.attemptCount!=expectedAttempt)return {Status::Conflict};
        if(row.status!="delivered"){
            if(row.status=="pending"||row.status=="delivering"||row.status=="reconciling")
                return {Status::Busy};
            return {Status::Conflict};
        }
        Statement evidence(db,R"SQL(
SELECT p.slot,p.beforeHash,p.afterHash,s.observedAtMs,s.observation,s.reviewedAtMs,
       s.proofDigest,b.attemptHash,v.reviewer,v.requestId,v.evidenceRef
 FROM native_checkin_material_saved_proofs s
 JOIN native_parcel_slot_plans p ON p.deliveryId=s.deliveryId AND p.attempt=s.attempt
 JOIN native_save_proof_bindings b ON b.deliveryId=s.deliveryId AND b.attempt=s.attempt
 JOIN native_parcel_save_reviews v ON v.deliveryId=s.deliveryId AND v.attempt=s.attempt
 WHERE s.deliveryId=? AND s.attempt=? AND b.intakeReference IS NULL
       AND v.decision='delivered' AND v.reviewedAtMs=s.reviewedAtMs AND v.evidenceRef=b.evidenceRef COLLATE BINARY
)SQL");
        evidence.number(1,row.id);evidence.number(2,row.attemptCount);
        if(!evidence.row())return {Status::Conflict};
        CustodyAuditDetail audit{Status::Ok,std::to_string(row.id),row.item,evidence.string(4),
            detail::sha256(row.nbt),row.attemptCount,evidence.integer(0),k.count,evidence.integer(3)};
        audit.beforeHash=evidence.string(1);audit.afterHash=evidence.string(2);audit.attemptHash=evidence.string(7);
        const auto reviewed=evidence.integer(5);
        const auto digest=evidence.string(6),reviewer=evidence.string(8),request=evidence.string(9),ref=evidence.string(10);
        if(!materialAuditFits(k,row,audit)||reviewed<audit.loggedAtMs||reviewed!=row.updatedAtMs||
           !acquisitionProofId(reviewer)||!acquisitionProofId(request)||!saveEvidenceValid(ref)||
           digest!=materialSavedDigest(k,audit,reviewed,reviewer,request,ref))return {Status::Conflict};
        return {Status::Ok,audit.attempt,audit.slot,reviewed,audit.beforeHash,audit.afterHash,digest};
    }catch(const SqlError& e){return {sqlStatus(e)};}
}

DeliveryResult Commerce::reserveEncounterItem(const EncounterItemKey& key,std::int64_t nowMs) {
    if(!encounterKeyValid(key)||!key.coreReceipt.empty()||nowMs<=0)return {Status::Invalid};
    std::lock_guard lock(impl_->mutex);
    auto* db=impl_->db;
    try {
        if(!sqlite3_get_autocommit(db))return {Status::Conflict};
        Transaction tx(db);
        std::int64_t id{};
        {
            Statement prior(db,"SELECT deliveryId FROM native_encounter_items WHERE playerUuid=? AND roundId=?");
            prior.text(1,key.player);prior.text(2,key.round);
            if(prior.row())id=prior.integer(0);
        }
        if(id&&key.originalId&&id!=key.originalId)return {Status::Conflict};
        if(!id){
            if(key.originalId)return {Status::Conflict};
            const auto source=encounterSource(key);
            // Never adopt a previously existing but unlinked source.
            Statement old(db,"SELECT 1 FROM delivery_requests WHERE source=?");
            old.text(1,source);
            if(old.row())return {Status::Conflict};
            Statement add(db,"INSERT INTO delivery_requests(playerUuid,item,nbt,source,createdAtMs,updatedAtMs)"
                             " VALUES(?,?,?,?,?,?)");
            add.text(1,key.player);add.text(2,key.item);add.text(3,encounterStack(key));
            add.text(4,source);add.number(5,nowMs);add.number(6,nowMs);add.done();
            id=sqlite3_last_insert_rowid(db);
            Statement pin(db,"INSERT INTO native_encounter_items VALUES(?,?,?,?,?,?,?,?,?,?,?,?)");
            pin.text(1,key.player);pin.text(2,key.round);pin.text(3,key.world);pin.text(4,key.plan);
            pin.text(5,key.preparation);pin.text(6,key.approval);pin.text(7,key.templateKey);pin.number(8,key.revision);
            pin.text(9,key.item);pin.number(10,key.count);pin.number(11,key.requiresWallet?1:0);pin.number(12,id);pin.done();
        }
        const auto row=delivery(id);
        if(!row.delivery)return {Status::Conflict};
        const auto original=encounterOrigin(db,*row.delivery);
        if(!original||!sameEncounterItem(key,*original))return {Status::Conflict};
        tx.commit();
        return row;
    }catch(const SqlError& e){return {sqlStatus(e)};}
}
DeliveryResult Commerce::encounterItemForPickup(const EncounterItemKey& key) const {
    if(!encounterKeyValid(key)||key.originalId<=0||(key.requiresWallet&&key.coreReceipt.empty()))return {Status::Invalid};
    std::lock_guard lock(impl_->mutex);
    try {
        const auto row=delivery(key.originalId);
        if(!row.delivery)return row;
        const auto original=encounterOrigin(impl_->db,*row.delivery);
        if(!original||!sameEncounterItem(key,*original)||
           (!original->coreReceipt.empty()&&original->coreReceipt!=key.coreReceipt)||
           (key.requiresWallet&&original->coreReceipt.empty()&&row.delivery->attemptCount>0))
            return {Status::Conflict};
        return row;
    }catch(const SqlError& e){return {sqlStatus(e)};}
}
CheckinMaterialSavedProof Commerce::readEncounterItemSavedProof(const EncounterItemKey& key,std::int64_t attempt) const {
    if(attempt<0)return {Status::Invalid};
    std::lock_guard lock(impl_->mutex);
    try {
        const auto row=encounterItemForPickup(key);
        if(!row.delivery)return {row.status};
        const auto& d=*row.delivery;
        if(attempt&&attempt!=d.attemptCount)return {Status::Conflict};
        if(d.status!="delivered")
            return {(d.status=="pending"||d.status=="delivering"||d.status=="reconciling")?Status::Busy:Status::Conflict};
        Statement proof(impl_->db,R"SQL(
SELECT p.slot,p.beforeHash,p.afterHash,s.observedAtMs,s.observation,s.reviewedAtMs,
       s.proofDigest,b.attemptHash,v.reviewer,v.requestId,v.evidenceRef
 FROM native_encounter_item_saved_proofs s
 JOIN native_parcel_slot_plans p ON p.deliveryId=s.deliveryId AND p.attempt=s.attempt
 JOIN native_save_proof_bindings b ON b.deliveryId=s.deliveryId AND b.attempt=s.attempt
 JOIN native_parcel_save_reviews v ON v.deliveryId=s.deliveryId AND v.attempt=s.attempt
 WHERE s.deliveryId=? AND s.attempt=? AND b.intakeReference IS NULL
       AND v.decision='delivered' AND v.reviewedAtMs=s.reviewedAtMs AND v.evidenceRef=b.evidenceRef COLLATE BINARY
)SQL");
        proof.number(1,d.id);proof.number(2,d.attemptCount);
        if(!proof.row())return {Status::Conflict};
        CustodyAuditDetail audit{Status::Ok,std::to_string(d.id),d.item,proof.string(4),detail::sha256(d.nbt),
                                 d.attemptCount,proof.integer(0),key.count,proof.integer(3)};
        audit.beforeHash=proof.string(1);audit.afterHash=proof.string(2);audit.attemptHash=proof.string(7);
        const auto reviewed=proof.integer(5);
        const auto digest=proof.string(6),reviewer=proof.string(8),request=proof.string(9),ref=proof.string(10);
        if(!encounterAuditFits(key,d,audit)||reviewed<audit.loggedAtMs||reviewed!=d.updatedAtMs||
           !acquisitionProofId(reviewer)||!acquisitionProofId(request)||!saveEvidenceValid(ref)||
           digest!=encounterSavedDigest(key,audit,reviewed,reviewer,request,ref))return {Status::Conflict};
        return {Status::Ok,audit.attempt,audit.slot,reviewed,audit.beforeHash,audit.afterHash,digest};
    }catch(const SqlError& e){return {sqlStatus(e)};}
}

DeliveryResult Commerce::reserveStarterItem(const StarterItemKey& k,std::int64_t at) {
    if(!starterKeyValid(k)||at<0)return {Status::Invalid,{},"Invalid starter route"};
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;
        if(!sqlite3_get_autocommit(db))return {Status::Conflict,{},"Nested starter transaction"};
        Transaction tx(db);
        if(!k.originalId) {
            Statement add(db,"INSERT INTO native_starter_routes(playerUuid,claimId,worldId) VALUES(?,?,?) "
                             "ON CONFLICT(playerUuid) DO NOTHING");
            add.text(1,k.player);add.text(2,k.claim);add.text(3,k.world);add.done();
        }
        Statement route(db,"SELECT 1 FROM native_starter_routes WHERE playerUuid=? AND claimId=? AND worldId=?");
        route.text(1,k.player);route.text(2,k.claim);route.text(3,k.world);
        if(!route.row())return {Status::Conflict,{},"Starter route mismatch"};
        Statement get(db,"SELECT deliveryId FROM native_starter_parcels WHERE playerUuid=? AND line=?");
        get.text(1,k.player);get.number(2,k.line);
        std::int64_t id{};
        if(get.row()){
            id=get.integer(0);
            if(k.originalId&&k.originalId!=id)return {Status::Conflict,{},"Starter original mismatch"};
        }else{
            // A missing linked original (e.g. one database restored alone) is never permission to mint another.
            if(k.originalId)return {Status::Conflict,{},"Missing starter original"};
            const auto source=starterSource(k);
            Statement old(db,"SELECT 1 FROM delivery_requests WHERE source=?");
            old.text(1,source);
            if(old.row())return {Status::Conflict,{},"Unlinked starter delivery"};
            const auto& stack=starterStacks[static_cast<std::size_t>(k.line-1)];
            Statement insert(db,"INSERT INTO delivery_requests(playerUuid,item,nbt,source,createdAtMs,updatedAtMs) "
                                "VALUES(?,?,?,?,?,?)");
            insert.text(1,k.player);insert.text(2,stack.item);insert.text(3,stack.instruction);
            insert.text(4,source);insert.number(5,at);insert.number(6,at);insert.done();
            id=sqlite3_last_insert_rowid(db);
            Statement link(db,"INSERT INTO native_starter_parcels(playerUuid,line,deliveryId) VALUES(?,?,?)");
            link.text(1,k.player);link.number(2,k.line);link.number(3,id);link.done();
        }
        auto row=delivery(id);
        if(!row.delivery)return row;
        auto original=k;original.originalId=id;
        if(!starterProof(db,*row.delivery,original))return {Status::Conflict,{},"Starter original invalid"};
        tx.commit();
        return row;
    }catch(const SqlError& e){return {sqlStatus(e),{},"Starter reservation unavailable"};}
}

StarterBatchState Commerce::starterBatchState(const std::array<StarterItemKey,4>& keys) const {
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;
        StarterBatchState out{Status::Ok};
        for(std::size_t i=0;i<keys.size();++i) {
            const auto& k=keys[i];
            if(!starterKeyValid(k)||k.line!=static_cast<std::int64_t>(i+1)||k.originalId<=0||
               k.player!=keys[0].player||k.claim!=keys[0].claim||k.world!=keys[0].world)return {Status::Invalid};
            const auto row=delivery(k.originalId);
            if(!row.delivery||!starterProof(db,*row.delivery,k))return {Status::Conflict};
            const auto& d=*row.delivery;
            const auto bit=std::uint32_t(1u<<i);
            if(d.status=="delivered"){
                // Re-read the independently reviewed, planned original. A bare delivered label
                // (restored or inconsistent database) is not a saved proof for this aggregate.
                Statement proof(db,R"SQL(
SELECT p.slot,p.beforeHash,p.afterHash,b.attemptHash,v.reviewedAtMs,v.evidenceRef
 FROM native_parcel_slot_plans p
 JOIN native_save_proof_bindings b ON b.deliveryId=p.deliveryId AND b.attempt=p.attempt
 JOIN native_parcel_save_reviews v ON v.deliveryId=p.deliveryId AND v.attempt=p.attempt
 WHERE p.deliveryId=? AND p.attempt=? AND b.intakeReference IS NULL
   AND v.decision='delivered' AND v.evidenceRef=b.evidenceRef COLLATE BINARY
)SQL");
                proof.number(1,d.id);proof.number(2,d.attemptCount);
                if(d.attemptCount<=0||!proof.row()||proof.integer(0)<0||proof.integer(0)>=36||
                   proof.string(1)!=detail::sha256(parcelEmptySlotCanonical)||!attemptHashValid(proof.string(2))||
                   proof.string(2)==proof.string(1)||!attemptHashValid(proof.string(3))||
                   proof.integer(4)!=d.updatedAtMs||!saveEvidenceValid(proof.string(5)))return {Status::Conflict};
                out.saved|=bit;
            }else if(d.status=="pending"&&d.attemptCount==0)out.ready|=bit;
            else if(d.status=="pending"&&d.attemptCount>0){
                // No implicit retries even after a not-delivered review. The existing explicit
                // attempt-number recovery is still available to the owner and player.
                Statement proof(db,"SELECT 1 FROM native_parcel_save_reviews v JOIN native_save_proof_bindings b "
                    "ON b.deliveryId=v.deliveryId AND b.attempt=v.attempt WHERE v.deliveryId=? AND v.attempt=? "
                    "AND v.decision='not-delivered' AND v.evidenceRef=b.evidenceRef COLLATE BINARY AND b.intakeReference IS NULL");
                proof.number(1,d.id);proof.number(2,d.attemptCount);
                if(!proof.row())return {Status::Conflict};
                out.reviewedMissing|=bit;
            }else if((d.status=="delivering"||d.status=="reconciling")&&d.attemptCount>0)out.unknown|=bit;
            else return {Status::Conflict};
        }
        return out;
    }catch(const SqlError& e){return {sqlStatus(e)};}
}
Status Commerce::stageStarterBatch(const std::array<StarterItemKey,4>& keys,std::uint32_t mask,
                                  const std::array<ParcelSlotPlan,4>& plans,std::int64_t at) {
    if(!mask||mask>15||at<=0)return Status::Invalid;
    const auto before=detail::sha256(parcelEmptySlotCanonical);
    std::uint64_t slots{};
    for(std::size_t i=0;i<plans.size();++i)if(mask&(1u<<i)){
        const auto& p=plans[i];
        if(p.slot<0||p.slot>=36||p.beforeHash!=before||!attemptHashValid(p.afterHash)||
           p.afterHash==before||(slots&(UINT64_C(1)<<p.slot)))return Status::Invalid;
        slots|=UINT64_C(1)<<p.slot;
    }
    std::lock_guard lock(impl_->mutex);
    try{
        auto* db=impl_->db;
        if(!sqlite3_get_autocommit(db))return Status::Conflict;
        Transaction tx(db);
        const auto state=starterBatchState(keys);
        if(state.status!=Status::Ok)return state.status;
        if(state.unknown||state.reviewedMissing||state.ready!=mask)return Status::Conflict;
        if(inventoryReviewPending(db,keys[0].player))return Status::Busy;
        // All remaining first-write plans must become visible together, before
        // touching a single slot. Other deliveries still see the global lock.
        for(std::size_t i=0;i<keys.size();++i)if(mask&(1u<<i)){
            const auto id=keys[i].originalId;
            Statement update(db,"UPDATE delivery_requests SET status='reconciling',attemptCount=1,updatedAtMs=?,"
                "lastError='Original starter batch slot reserved; saved player data not verified' "
                "WHERE id=? AND status='pending' AND attemptCount=0");
            update.number(1,at);update.number(2,id);update.done();
            if(sqlite3_changes(db)!=1)return Status::Conflict;
            Statement plan(db,"INSERT INTO native_parcel_slot_plans(deliveryId,attempt,slot,beforeHash,afterHash) VALUES(?,1,?,?,?)");
            plan.number(1,id);plan.number(2,plans[i].slot);plan.text(3,before);plan.text(4,plans[i].afterHash);plan.done();
        }
        tx.commit();
        return Status::Ok;
    }catch(const SqlError& e){return sqlStatus(e);}
}

DeliveryResult Commerce::pendingNativeParcel(std::string_view player,std::int64_t id) const {
    std::lock_guard lock(impl_->mutex);
    if(!textValid(player,64)||id<=0)return {Status::Invalid,{},"Invalid parcel"};
    try {
        auto row=delivery(id);
        if(!row.delivery)return row;
        const auto& item=*row.delivery;
        if(item.playerUuid!=player||item.source.starts_with(starterPrefix)||item.source.starts_with(checkinPrefix)||item.source.starts_with(encounterPrefix)||item.source.starts_with(makeupPrefix)||item.source.starts_with(streakPackagePrefix)||!isNativeParcel(item.source,item.nbt))
            return {Status::NotFound,{},"Parcel not found"};
        if(item.status!="pending"||!parcelHasVerifiedSource(impl_->db,item)||
           inventoryReviewPending(impl_->db,player))
            return {Status::Conflict,{},"Parcel not ready for confirmation"};
        return row;
    } catch(const SqlError& e) {return {sqlStatus(e),{},"Parcel not available"};}
}

InboxPage Commerce::personalInbox(std::string_view player,InboxKind kind,std::int64_t before,
                                  std::int64_t nowMs,std::string_view candidateDigest) const {
    if(!textValid(player,64)||before<0||nowMs<0)return {Status::Invalid,0,{}};
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;
        InboxPage result{Status::Ok,0,{}};
        if(kind==InboxKind::Parcels) {
            Statement q(db,R"SQL(
SELECT d.id,d.item,
       CASE WHEN d.status='delivered' THEN 'received'
            WHEN d.status='pending' AND (
             (d.source GLOB 'market:*' AND EXISTS(
                SELECT 1 FROM system_market_orders o WHERE o.deliveryId=d.id AND o.buyer=d.playerUuid
                AND o.item=d.item AND 'market-v1:'||o.quantity=d.nbt AND 'market:'||o.id=d.source))
             OR (d.source GLOB 'consignment:*' AND EXISTS(
                SELECT 1 FROM consignment_custody c JOIN native_custody_save_reviews v
                   ON v.reference=c.reference AND v.decision='taken'
                WHERE c.consignmentId=CAST(substr(d.source,13) AS INTEGER)
                AND 'consignment:'||c.consignmentId=d.source AND c.item=d.item AND c.nbt=d.nbt))
             OR (d.source GLOB 'custody-return:native:*' AND EXISTS(
                SELECT 1 FROM native_custody_attempts n JOIN native_custody_save_reviews v
                   ON v.reference=n.reference AND v.decision='taken'
                WHERE n.reference=substr(d.source,16) AND n.state='returned' AND n.sellerUuid=d.playerUuid
                AND n.item=d.item AND n.nbt=d.nbt)))
             THEN CASE WHEN ?4=1 THEN 'inventory-review' ELSE 'available' END ELSE 'delivery-review' END
  FROM delivery_requests d
 WHERE d.playerUuid=?1 AND (?2=0 OR d.id<?2) AND (
       ((d.source GLOB 'consignment:*' OR d.source GLOB 'custody-return:native:*') AND d.nbt GLOB 'bds-le1:*')
       OR (d.source GLOB 'market:*' AND d.nbt GLOB 'market-v1:*'))
 ORDER BY d.id DESC LIMIT ?3
)SQL");
            q.text(1,player);q.number(2,before);q.number(3,inboxPageSize+1);
            q.number(4,inventoryReviewPending(db,player)?1:0);
            while(q.row()) {
                if(result.rows.size()==inboxPageSize){result.next=result.rows.back().id;break;}
                result.rows.push_back({q.integer(0),q.string(1),q.string(2),0,0,0});
            }
            return result;
        }
        if(kind==InboxKind::MarketOrders) {
            const auto approval=systemMarketApproval();
            if(approval.status!=Status::Ok && approval.status!=Status::NotFound)
                return {approval.status,0,{}};
            const auto active=approval.approved&&approval.digest==candidateDigest?approval.revision:0;
            Statement q(db,R"SQL(
SELECT o.id,o.item,o.quantity,o.totalMinor,coalesce(d.id,0),
       CASE WHEN d.status='delivered' THEN 'received'
            WHEN d.status='pending' THEN CASE WHEN ?6=1 THEN 'inventory-review' ELSE 'available' END
            WHEN o.deliveryId IS NOT NULL THEN 'delivery-review'
            WHEN r.rejectedClosedAtMs IS NOT NULL THEN 'rejected-closed'
            WHEN r.rejectedReason IS NOT NULL THEN 'rejected-review'
            WHEN r.orderId IS NOT NULL AND r.rejectedReason IS NULL AND r.parcelId IS NULL
                 AND r.recoveredAtMs IS NULL THEN 'paid-awaiting-parcel'
            WHEN EXISTS(SELECT 1 FROM settlements s WHERE s.actor=o.buyer
              AND s.resource='market:'||o.id AND s.committed=0) THEN 'payment-review'
            WHEN o.expiresAtMs<=?3 THEN 'expired'
            WHEN ?4=0 OR o.approvalId IS NULL OR o.approvalId<>?4 THEN 'quote-unavailable'
            ELSE 'quoted' END
  FROM system_market_orders o LEFT JOIN delivery_requests d ON d.id=o.deliveryId
                AND d.playerUuid=o.buyer AND d.source='market:'||o.id
                AND d.item=o.item AND d.nbt='market-v1:'||o.quantity
  LEFT JOIN system_market_recoveries r ON r.orderId=o.id
 WHERE o.buyer=?1 AND (?2=0 OR o.id<?2)
 ORDER BY o.id DESC LIMIT ?5
)SQL");
            q.text(1,player);q.number(2,before);q.number(3,nowMs);q.number(4,active);q.number(5,inboxPageSize+1);
            q.number(6,inventoryReviewPending(db,player)?1:0);
            while(q.row()) {
                if(result.rows.size()==inboxPageSize){result.next=result.rows.back().id;break;}
                result.rows.push_back({q.integer(0),q.string(1),q.string(5),q.integer(2),q.integer(3),q.integer(4)});
            }
            return result;
        }
        if(kind!=InboxKind::AcquisitionOrders)return {Status::Invalid,0,{}};
        Statement q(db,R"SQL(
SELECT a.id,a.item,k.quantity,a.amountMinor,
       CASE WHEN a.status='fulfilled' THEN 'paid'
            WHEN a.status='cancelled' THEN 'cancelled'
            WHEN EXISTS(SELECT 1 FROM settlements s WHERE s.resource='acquisition:'||a.id
                 AND s.committed=0) THEN 'payment-review'
            ELSE 'collection-open' END
  FROM acquisitions a JOIN acquisition_details k ON k.acquisitionId=a.id
 WHERE a.requesterUuid=?1 AND (?2=0 OR a.id<?2)
 ORDER BY a.id DESC LIMIT ?3
)SQL");
        q.text(1,player);q.number(2,before);q.number(3,inboxPageSize+1);
        while(q.row()) {
            if(result.rows.size()==inboxPageSize){result.next=result.rows.back().id;break;}
            result.rows.push_back({q.integer(0),q.string(1),q.string(4),q.integer(2),q.integer(3),0});
        }
        return result;
    } catch (const SqlError& e) { return {sqlStatus(e),0,{}}; }
}

std::vector<Delivery> Commerce::listNativeParcels(std::string_view player, std::size_t limit) const {
    std::lock_guard lock(impl_->mutex);
    if (!textValid(player,64) || !limit || limit>50) return {};
    Statement q(impl_->db,
        "SELECT id,item,status,createdAtMs FROM delivery_requests "
        "WHERE playerUuid=? AND status IN ('pending','delivering','reconciling') "
        "AND (((source GLOB 'consignment:*' OR source GLOB 'custody-return:native:*') "
        "AND nbt GLOB 'bds-le1:*') OR (source GLOB 'market:*' AND nbt GLOB 'market-v1:*')) ORDER BY id LIMIT ?");
    q.text(1,player); q.number(2,static_cast<std::int64_t>(limit));
    std::vector<Delivery> rows;
    while (q.row()) {
        Delivery row;
        row.id=q.integer(0); row.item=q.string(1); row.status=q.string(2); row.createdAtMs=q.integer(3);
        rows.push_back(std::move(row));
    }
    return rows;
}

CustodyAuditPage Commerce::custodyAuditQueue(CustodyAuditKind kind,std::int64_t before) const {
    if(before<0)return {Status::Invalid,0,{}};
    std::lock_guard lock(impl_->mutex);
    try {
        CustodyAuditPage page{Status::Ok,0,{}};
        auto* db=impl_->db;
        if(kind==CustodyAuditKind::Intake) {
            Statement q(db,R"SQL(
SELECT n.rowid,n.reference,n.item FROM native_custody_attempts n
 WHERE (?1=0 OR n.rowid<?1) AND length(n.reference)=39 AND n.reference GLOB 'native:*'
   AND substr(n.reference,8) NOT GLOB '*[^a-f0-9]*' AND n.nbt GLOB 'bds-le1:*'
   AND n.state IN ('taking','held','returned')
   AND NOT EXISTS(SELECT 1 FROM native_custody_save_reviews v WHERE v.reference=n.reference)
 ORDER BY n.rowid DESC LIMIT ?2
)SQL");
            q.number(1,before);q.number(2,custodyAuditPageSize+1);
            while(q.row()){
                if(page.rows.size()==custodyAuditPageSize){page.next=page.rows.back().cursor;break;}
                page.rows.push_back({q.integer(0),0,q.string(1),q.string(2)});
            }
            return page;
        }
        if(kind!=CustodyAuditKind::Parcel)return {Status::Invalid,0,{}};
        Statement q(db,R"SQL(
SELECT id,attemptCount,item FROM delivery_requests
 WHERE (?1=0 OR id<?1) AND status='reconciling' AND attemptCount>0
 AND (((source GLOB 'consignment:*' OR source GLOB 'custody-return:native:*') AND nbt GLOB 'bds-le1:*')
      OR (source GLOB 'market:*' AND nbt GLOB 'market-v1:*')
      OR source GLOB 'starter-v1:*' OR source GLOB 'checkin-v1:*' OR source GLOB 'encounter-v1:*' OR source GLOB 'makeup-material-v1:*' OR source GLOB 'streak-pack-v1:*')
 AND NOT EXISTS(SELECT 1 FROM native_parcel_save_reviews v
                WHERE v.deliveryId=delivery_requests.id AND v.attempt=delivery_requests.attemptCount)
 ORDER BY id DESC LIMIT ?2
)SQL");
        q.number(1,before);q.number(2,custodyAuditPageSize+1);
        while(q.row()){
            if(page.rows.size()==custodyAuditPageSize){page.next=page.rows.back().cursor;break;}
            const auto id=q.integer(0);
            page.rows.push_back({id,q.integer(1),std::to_string(id),q.string(2)});
        }
        return page;
    } catch(const SqlError& e){return {sqlStatus(e),0,{}};}
}
CustodyAuditDetail Commerce::intakeAuditDetail(std::string_view reference) const {
    if(!nativeAuditReference(reference))return {Status::Invalid};
    std::lock_guard lock(impl_->mutex);
    try {
        Statement q(impl_->db,R"SQL(
SELECT item,slot,stackCount,startedAtMs,
       CASE WHEN state<>'taking' THEN 'legacy'
            WHEN saveObservation='memory-applied' THEN 'memory'
            ELSE 'uncertain' END,
       CASE WHEN length(nbt)<=1048576 THEN nbt ELSE '' END,sellerUuid,
       beforeHash,afterHash,(beforeHash IS NOT NULL OR afterHash IS NOT NULL),coalesce(w.world,'')
 FROM native_custody_attempts n LEFT JOIN acquisition_payout_intake_worlds w ON w.reference=n.reference
 WHERE n.reference=? AND n.state IN ('taking','held','returned') AND n.nbt GLOB 'bds-le1:*'
 AND NOT EXISTS(SELECT 1 FROM native_custody_save_reviews v WHERE v.reference=n.reference)
)SQL");
        q.text(1,reference);
        if(!q.row())return {Status::NotFound};
        const auto payload=q.string(5);
        if(payload.empty())return {Status::StorageError};
        CustodyAuditDetail record{Status::Ok,std::string(reference),q.string(0),q.string(4),
                                  detail::sha256(payload),0,q.integer(1),q.integer(2),q.integer(3)};
        // Only pre-021 rows have two NULLs. A malformed plan must never
        // silently downgrade to the historical, unplanned review format.
        if(q.integer(9)){
            record.beforeHash=q.string(7);
            record.afterHash=q.string(8);
            if(!canonicalStack(payload)||record.quantity<1||record.quantity>64||
               record.slot<0||record.slot>8||record.beforeHash!=record.payloadHash||
               record.afterHash!=detail::sha256(parcelEmptySlotCanonical))
                return {Status::StorageError};
        }
        record.sourceWorld=q.string(10);
        if(!record.sourceWorld.empty()&&(!q.integer(9)||!acquisitionProofId(record.sourceWorld)))
            return {Status::StorageError};
        record.attemptHash=auditAttemptHash(CustodyAuditKind::Intake,record,q.string(6),{},record.loggedAtMs);
        return record;
    } catch(const SqlError& e){return {sqlStatus(e)};}
}
CustodyAuditDetail Commerce::parcelAuditDetail(std::int64_t id,std::int64_t attempt) const {
    if(id<=0||attempt<=0)return {Status::Invalid};
    std::lock_guard lock(impl_->mutex);
    try {
        Statement q(impl_->db,R"SQL(
SELECT item,updatedAtMs,
       CASE WHEN lastError='Inventory changed in memory; saved player data not verified' THEN 'memory'
            WHEN lastError='Legacy inventory attempt lacks save evidence' THEN 'legacy'
            ELSE 'uncertain' END,
       CASE WHEN length(nbt)<=1048576 THEN nbt ELSE '' END,playerUuid,source,createdAtMs,
       coalesce(p.slot,-1),coalesce(p.beforeHash,''),coalesce(p.afterHash,''),coalesce(m.world,sp.world,''),coalesce(sl.quantity,0),coalesce(sl.slot,-1),coalesce(sl.afterHash,''),coalesce(sp.preparedAt,-1)
 FROM delivery_requests d LEFT JOIN native_parcel_slot_plans p
      ON p.deliveryId=d.id AND p.attempt=d.attemptCount
 LEFT JOIN native_makeup_materials m ON m.deliveryId=d.id
 LEFT JOIN native_streak_package_lines sl ON sl.deliveryId=d.id
 LEFT JOIN native_streak_packages sp ON sp.orderId=sl.orderId
 WHERE d.id=? AND d.attemptCount=? AND d.status='reconciling'
 AND (((source GLOB 'consignment:*' OR source GLOB 'custody-return:native:*') AND nbt GLOB 'bds-le1:*')
      OR (source GLOB 'market:*' AND nbt GLOB 'market-v1:*')
      OR source GLOB 'starter-v1:*' OR source GLOB 'checkin-v1:*' OR source GLOB 'encounter-v1:*' OR source GLOB 'makeup-material-v1:*' OR source GLOB 'streak-pack-v1:*')
 AND NOT EXISTS(SELECT 1 FROM native_parcel_save_reviews v WHERE v.deliveryId=d.id AND v.attempt=d.attemptCount)
)SQL");
        q.number(1,id);q.number(2,attempt);
        if(!q.row())return {Status::NotFound};
        const auto payload=q.string(3);
        constexpr std::string_view market="market-v1:";
        std::int64_t quantity{};
        if (payload.starts_with(encounterPrefix)) {
            if (const auto count=eternal::sdk::encounterNativeStack(q.string(0),payload)) quantity=*count;
        } else if (payload.starts_with(checkinPrefix)) {
            if (const auto stack=eternal::sdk::checkinNativeStack(q.string(0),payload)) quantity=stack->count;
        } else if(payload.starts_with(makeupPrefix)){
            if(const auto stack=eternal::sdk::makeupNativeStack(q.string(0),payload))quantity=stack->count;
        } else if(payload.starts_with(streakPackagePrefix)){
            quantity=q.integer(11);
        } else if(payload.starts_with(market)||payload.starts_with(starterPrefix)){
            const auto prefix=payload.starts_with(market)?market:starterPrefix;
            const auto value=std::string_view(payload).substr(prefix.size());
            const auto parsed=std::from_chars(value.data(),value.data()+value.size(),quantity);
            if(parsed.ec!=std::errc{}||parsed.ptr!=value.data()+value.size()||quantity<1||quantity>64)
                quantity=0;
        }
        if(payload.empty())return {Status::StorageError};
        CustodyAuditDetail record{Status::Ok,std::to_string(id),q.string(0),q.string(2),
                                  detail::sha256(payload),attempt,q.integer(7),quantity,q.integer(1)};
        record.beforeHash=q.string(8);record.afterHash=q.string(9);
        record.sourceWorld=q.string(10);
        if(q.string(5).starts_with(streakPackagePrefix)&&
           (!acquisitionProofId(record.sourceWorld)||attempt!=1||quantity<1||quantity>64||
            payload!=std::string(streakPackagePrefix)+std::to_string(quantity)||record.slot!=q.integer(12)||
            record.slot<0||record.slot>35||record.afterHash!=q.string(13)||!attemptHashValid(record.afterHash)||
            record.beforeHash!=detail::sha256(parcelEmptySlotCanonical)||record.beforeHash==record.afterHash||
            q.integer(14)!=record.loggedAtMs||q.integer(6)!=record.loggedAtMs))return {Status::Conflict};
        if(q.string(5).starts_with(streakPackagePrefix)){
            record.streakPackagePlayer=q.string(4);
            if(!acquisitionProofId(record.streakPackagePlayer))return {Status::Conflict};
        }
        if(payload.starts_with(makeupPrefix)&&(!acquisitionProofId(record.sourceWorld)||quantity<=0))
            return {Status::Conflict};
        record.attemptHash=auditAttemptHash(CustodyAuditKind::Parcel,record,q.string(4),q.string(5),q.integer(6));
        return record;
    } catch(const SqlError& e){return {sqlStatus(e)};}
}

std::vector<std::string> Commerce::uncertainNativeCustody(std::size_t limit) const {
    std::lock_guard lock(impl_->mutex);
    std::vector<std::string> rows;
    if (!limit || limit>50) return rows;
    Statement q(impl_->db, "SELECT n.reference,n.item,n.slot,n.state,n.saveObservation FROM native_custody_attempts n "
        "WHERE n.state IN ('taking','held','returned') AND NOT EXISTS "
        "(SELECT 1 FROM native_custody_save_reviews v WHERE v.reference=n.reference) "
        "ORDER BY (n.state!='taking'),n.startedAtMs,n.reference LIMIT ?");
    q.number(1,static_cast<std::int64_t>(limit));
    while (q.row()) rows.push_back(q.string(0)+" "+q.string(1)+" slot:"+std::to_string(q.integer(2))+
        " "+q.string(3)+" "+q.string(4));
    return rows;
}

Status Commerce::reviewNativeCustody(std::string_view reference, bool confirmedTaken,
                                    std::string_view reviewer, std::string_view requestId,
                                    std::int64_t at,std::string_view evidenceRef,
                                    std::string_view attemptHash) {
    std::lock_guard lock(impl_->mutex);
    if (!nativeAuditReference(reference)||!textValid(reviewer,64)||!textValid(requestId,64)||
        at<0||!saveEvidenceValid(evidenceRef)||(!attemptHash.empty()&&!attemptHashValid(attemptHash)))
        return Status::Invalid;
    try {
        Transaction tx(impl_->db);
        const auto decision=confirmedTaken?"taken":"not-taken";
        Statement prior(impl_->db,"SELECT v.reference,v.decision,v.evidenceRef,coalesce(b.attemptHash,'') "
                                 "FROM native_custody_save_reviews v LEFT JOIN native_save_proof_bindings b "
                                 "ON b.intakeReference=v.reference WHERE v.reviewer=? AND v.requestId=?");
        prior.text(1,reviewer);prior.text(2,requestId);
        if (prior.row())
            return prior.string(0)==reference&&prior.string(1)==decision&&prior.string(2)==evidenceRef&&
                   prior.string(3)==attemptHash?Status::Ok:Status::Conflict;
        if(!attemptHashValid(attemptHash))return Status::Invalid;
        const auto current=intakeAuditDetail(reference);
        if(current.status!=Status::Ok)return current.status;
        if(at<current.loggedAtMs||current.attemptHash!=attemptHash)return Status::Conflict;
        const auto binding=bindNativeSaveProof(impl_->db,evidenceRef,attemptHash,reference,0,0);
        if(binding!=Status::Ok)return binding;
        std::string seller,state;
        {
            Statement item(impl_->db,"SELECT sellerUuid,state FROM native_custody_attempts "
                                    "WHERE reference=? AND startedAtMs<=?");
            item.text(1,reference);item.number(2,at);
            if (!item.row())return Status::NotFound;
            seller=item.string(0);state=item.string(1);
        }
        if(state=="taking"){
            const auto applied=finishNativeCustody(reference,seller,confirmedTaken,at);
            if (applied!=Status::Ok)return applied;
        } else if ((state!="held"&&state!="returned")||!confirmedTaken) {
            // A linked legacy sale/return may already own a money receipt. Never
            // rewrite it on a negative review; keep it frozen for remediation.
            return Status::Conflict;
        }
        Statement audit(impl_->db,"INSERT INTO native_custody_save_reviews"
            "(reference,reviewer,requestId,decision,evidenceRef,reviewedAtMs) VALUES(?,?,?,?,?,?)");
        audit.text(1,reference);audit.text(2,reviewer);audit.text(3,requestId);audit.text(4,decision);
        audit.text(5,evidenceRef);audit.number(6,at);audit.done();
        tx.commit();
        return Status::Ok;
    } catch (const SqlError& e) { return sqlStatus(e); }
}

ConsignmentResult Commerce::listCustody(std::string_view sellerUuid, std::string_view reference,
                                       std::int64_t priceMinor, std::string_view requestId,
                                       std::int64_t nowMs) {
    std::lock_guard lock(impl_->mutex);
    if (!textValid(reference, 64) || !textValid(sellerUuid, 64) || !textValid(requestId, 64) ||
        priceMinor <= 0 || nowMs < 0)
        return {Status::Invalid, std::nullopt, "Invalid listing request"};
    try {
        Transaction tx(impl_->db);
        Statement q(impl_->db, "SELECT item,nbt,displayName,coalesce(consignmentId,0),"
                               "coalesce(listingRequest,''),receivedAtMs FROM consignment_custody "
                               "WHERE reference=? AND sellerUuid=? AND NOT EXISTS (SELECT 1 FROM native_custody_attempts n "
                               "WHERE n.reference=consignment_custody.reference AND n.state='returned') "
                               "AND (reference NOT GLOB 'native:*' OR EXISTS(SELECT 1 FROM native_custody_save_reviews v "
                               "WHERE v.reference=consignment_custody.reference AND v.decision='taken')) AND NOT EXISTS ("
                               "SELECT 1 FROM acquisition_custody ac JOIN acquisitions a ON a.id=ac.acquisitionId "
                               "WHERE ac.reference=consignment_custody.reference AND a.status IN ('open','fulfilled'))");
        q.text(1, reference);
        q.text(2, sellerUuid);
        if (!q.row())
            return {Status::NotFound, std::nullopt, "Missing custody receipt"};
        if (q.integer(3)) {
            auto prior = consignment(q.integer(3));
            if (!prior.consignment || prior.consignment->priceMinor != priceMinor ||
                q.string(4) != requestId)
                return {Status::Conflict, std::nullopt, "Custody already listed"};
            return prior;
        }
        if (q.integer(5) > nowMs)
            return {Status::Invalid, std::nullopt, "Listing predates custody"};
        auto sale = listConsignment(sellerUuid, q.string(0), q.string(1), q.string(2), priceMinor,
                                    nowMs);
        if (!sale.consignment)
            return sale;
        Statement bind(impl_->db, "UPDATE consignment_custody SET consignmentId=?,listingRequest=? "
                                  "WHERE reference=? AND consignmentId IS NULL");
        bind.number(1, sale.consignment->id);
        bind.text(2, requestId);
        bind.text(3, reference);
        bind.done();
        if (sqlite3_changes(impl_->db) != 1)
            return {Status::Conflict, std::nullopt, "Custody already consumed"};
        tx.commit();
        return sale;
    } catch (const SqlError &e) {
        return {sqlStatus(e), std::nullopt, e.what()};
    }
}

ConsignmentResult Commerce::listConsignment(std::string_view sellerUuid, std::string_view item,
                                            std::string_view nbt, std::string_view displayName,
                                            std::int64_t priceMinor, std::int64_t nowMs) {
    std::lock_guard lock(impl_->mutex);
    try {
        if (!textValid(sellerUuid, 64) || !textValid(item, 256) || !textValid(nbt, 1048576) ||
            !textValid(displayName, 256) || priceMinor <= 0 || nowMs < 0)
            return {Status::Invalid, std::nullopt, "Invalid consignment parameters"};
        if (nowMs > std::numeric_limits<std::int64_t>::max() - consignmentLifetimeMs)
            return {Status::Overflow, std::nullopt, "Listing expiry overflow"};
        const auto expiresAtMs = nowMs + consignmentLifetimeMs;
        Transaction tx(impl_->db);
        Statement insert(impl_->db,
                         "INSERT INTO consignments(sellerUuid,item,nbt,displayName,priceMinor,"
                         "listedAtMs,expiresAtMs,status) VALUES(?,?,?,?,?,?,?,'listed')");
        insert.text(1, sellerUuid);
        insert.text(2, item);
        insert.text(3, nbt);
        insert.text(4, displayName);
        insert.number(5, priceMinor);
        insert.number(6, nowMs);
        insert.number(7, expiresAtMs);
        insert.done();
        const auto id = sqlite3_last_insert_rowid(impl_->db);
        tx.commit();
        return {Status::Ok,
                Consignment{id, std::string(sellerUuid), std::string(item), std::string(nbt),
                            std::string(displayName), priceMinor, nowMs, expiresAtMs, "listed",
                            "", 0},
                ""};
    } catch (const SqlError &e) {
        return {sqlStatus(e), std::nullopt, e.what()};
    }
}

ConsignmentResult Commerce::consignment(std::int64_t id) const {
    std::lock_guard lock(impl_->mutex);
    try {
        if (id <= 0)
            return {Status::Invalid, std::nullopt, "Invalid consignment id"};
        Statement q(impl_->db,
                    "SELECT id,sellerUuid,item,nbt,displayName,priceMinor,listedAtMs,expiresAtMs,"
                    "status,coalesce(buyerUuid,''),coalesce(soldAtMs,0) FROM consignments "
                    "WHERE id=?");
        q.number(1, id);
        if (!q.row())
            return {Status::NotFound, std::nullopt, "Consignment not found"};
        return {Status::Ok,
                Consignment{q.integer(0), q.string(1), q.string(2), q.string(3), q.string(4),
                            q.integer(5), q.integer(6), q.integer(7), q.string(8), q.string(9),
                            q.integer(10)},
                ""};
    } catch (const SqlError &e) {
        return {sqlStatus(e), std::nullopt, e.what()};
    }
}

namespace {
// A sale or a return owns exactly one source. Missing pre-009 custody or
// mismatched item data must roll the order back rather than invent an item.
bool queueConsignment(sqlite3 *db, std::int64_t id, std::int64_t nowMs) {
    Statement add(db,
        "INSERT INTO delivery_requests(playerUuid,item,nbt,source,createdAtMs,updatedAtMs) "
        "SELECT CASE WHEN c.status='sold' THEN c.buyerUuid ELSE c.sellerUuid END,"
        "k.item,k.nbt,'consignment:'||c.id,?,? FROM consignments c "
        "JOIN consignment_custody k ON k.consignmentId=c.id AND k.sellerUuid=c.sellerUuid "
        "AND k.item=c.item AND k.nbt=c.nbt WHERE c.id=? AND "
        "c.status IN ('sold','returned','cancelled') AND (k.reference NOT GLOB 'native:*' "
        "OR EXISTS(SELECT 1 FROM native_custody_save_reviews v WHERE v.reference=k.reference "
        "AND v.decision='taken'))");
    add.number(1, nowMs);
    add.number(2, nowMs);
    add.number(3, id);
    add.done();
    return sqlite3_changes(db) == 1;
}
} // namespace

Status Commerce::returnDueConsignments(std::int64_t nowMs, std::size_t limit) {
    std::lock_guard lock(impl_->mutex);
    if (nowMs < 0 || !limit || limit > 1000)
        return Status::Invalid;
    try {
        Transaction tx(impl_->db);
        std::vector<std::int64_t> ids;
        Statement q(impl_->db,
            "SELECT c.id FROM consignments c JOIN consignment_custody k ON k.consignmentId=c.id "
            "WHERE c.status='listed' AND c.expiresAtMs<=? AND (k.reference NOT GLOB 'native:*' "
            "OR EXISTS(SELECT 1 FROM native_custody_save_reviews v WHERE v.reference=k.reference AND v.decision='taken')) "
            "AND NOT EXISTS "
            "(SELECT 1 FROM settlements WHERE resource='buy:'||c.id) "
            "ORDER BY c.expiresAtMs,c.id LIMIT ?");
        q.number(1, nowMs);
        q.number(2, static_cast<std::int64_t>(limit));
        while (q.row())
            ids.push_back(q.integer(0));
        for (auto id : ids) {
            const auto result = returnExpiredConsignment(id, nowMs);
            if (result != Status::Ok)
                return result;
        }
        tx.commit();
        return Status::Ok;
    } catch (const SqlError &e) {
        return sqlStatus(e);
    }
}

Status Commerce::returnVerifiedNativeConsignments(std::int64_t now,std::string_view exactWorld,ConsignmentExpiryCursor& cursor) {
    if(!acquisitionProofId(exactWorld)||now<=0||now>253402271999999LL||cursor.expiresAt<0||cursor.listingId<0)
        return Status::Invalid;
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;
        if(!sqlite3_get_autocommit(db))return Status::Busy;
        constexpr std::size_t limit=4, byteBudget=1048576;
        std::array<ConsignmentExpiryCursor,limit> candidates{};
        std::size_t n=0, bytes=0;
        {
            // status/expiresAtMs + implicit rowid order: bound the oldest-page
            // work even if valid fresh listings coexist with many broken rows.
            Statement page(db,"SELECT expiresAtMs,id FROM consignments WHERE status='listed' "
                "AND expiresAtMs<=?1 AND (expiresAtMs,id)>(?2,?3) ORDER BY expiresAtMs,id LIMIT 4");
            page.number(1,now);page.number(2,cursor.expiresAt);page.number(3,cursor.listingId);
            while(n<limit&&page.row())candidates[n++]={page.integer(0),page.integer(1)};
        }
        if(!n){cursor={};return Status::Ok;}
        bool exhaustedBudget=false;
        for(std::size_t i=0;i<n;++i) {
            const auto c=candidates[i];
            Transaction tx(db);
            // Existence of an original sale intent always wins over the wall
            // clock, including one for which no external debit proof is available.
            if(consignmentSettlementExists(db,c.listingId)){cursor=c;continue;}
            Statement item(db,R"SQL(
SELECT c.sellerUuid,c.item,c.listedAtMs,c.expiresAtMs,n.reference,n.slot,n.stackCount,n.startedAtMs,n.finishedAtMs,
       n.saveObservation,n.beforeHash,n.afterHash,length(CAST(n.nbt AS BLOB)),v.reviewedAtMs,
       v.reviewer,v.requestId,v.evidenceRef,b.attemptHash,coalesce(w.world,'')
 FROM consignments c
 JOIN consignment_custody k ON k.consignmentId=c.id AND k.sellerUuid=c.sellerUuid
       AND k.item=c.item AND k.nbt=c.nbt
 JOIN native_custody_attempts n ON n.reference=k.reference AND n.sellerUuid=k.sellerUuid
       AND n.item=k.item AND n.nbt=k.nbt AND n.state='held'
 JOIN native_custody_save_reviews v ON v.reference=n.reference AND v.decision='taken'
 JOIN native_save_proof_bindings b ON b.intakeReference=n.reference AND b.evidenceRef=v.evidenceRef
 JOIN acquisition_payout_intake_worlds w ON w.reference=n.reference AND w.world=?2
 WHERE c.id=?1 AND c.status='listed' AND c.buyerUuid IS NULL AND c.soldAtMs IS NULL
   AND NOT EXISTS(SELECT 1 FROM delivery_requests d WHERE d.source='consignment:'||c.id)
   AND NOT EXISTS(SELECT 1 FROM acquisition_custody a JOIN acquisitions r ON r.id=a.acquisitionId
       WHERE a.reference=n.reference AND r.status IN ('open','fulfilled'))
)SQL");
            item.number(1,c.listingId);item.text(2,exactWorld);
            if(!item.row()){cursor=c;continue;}
            const auto seller=item.string(0),reference=item.string(4),world=item.string(18),observed=item.string(9);
            const auto listed=item.integer(2),end=item.integer(3),start=item.integer(7),
                       reviewed=item.integer(13),length=item.integer(12);
            if(!acquisitionProofId(seller)||!nativeAuditReference(reference)||!acquisitionProofId(item.string(14))||
               !acquisitionProofId(item.string(15))||!saveEvidenceValid(item.string(16))||
               world!=exactWorld||start<=0||reviewed<start||
               reviewed!=item.integer(8)||listed<reviewed||listed>INT64_MAX-consignmentLifetimeMs||
               listed+consignmentLifetimeMs!=end||end!=c.expiresAt||end>now||
               item.integer(5)<0||item.integer(5)>8||item.integer(6)<1||item.integer(6)>64||
               length<=0||length>static_cast<std::int64_t>(byteBudget)||
               (observed!="memory-applied"&&observed!="unknown")){
                cursor=c;continue;
            }
            const auto size=static_cast<std::size_t>(length);
            if(size>byteBudget-bytes){exhaustedBudget=true;break;} // resume from previous cursor, not skip this row
            bytes+=size;
            Statement payload(db,"SELECT nbt FROM native_custody_attempts WHERE reference=?");
            payload.text(1,reference);
            if(!payload.row()){cursor=c;continue;}
            const auto contents=payload.string(0);
            if(contents.size()!=size||!canonicalStack(contents)){cursor=c;continue;}
            CustodyAuditDetail proof{Status::Ok,reference,item.string(1),
                observed=="memory-applied"?"memory":"uncertain",detail::sha256(contents),0,
                item.integer(5),item.integer(6),start};
            proof.beforeHash=item.string(10);proof.afterHash=item.string(11);proof.sourceWorld=world;
            if(proof.beforeHash!=proof.payloadHash||proof.afterHash!=detail::sha256(parcelEmptySlotCanonical)||
               item.string(17)!=auditAttemptHash(CustodyAuditKind::Intake,proof,seller,{},start)){
                cursor=c;continue;
            }
            const auto returned=returnExpiredConsignment(c.listingId,now);
            if(returned==Status::Busy||returned==Status::StorageError)return returned;
            // Damaged or occupied original rows are not allowed to starve the
            // next due listing; wrap later, never manipulate the bad row.
            if(returned==Status::Ok)tx.commit();
            cursor=c;
        }
        if(n<limit&&!exhaustedBudget)cursor={};
        return Status::Ok;
    }catch(const SqlError& e){return sqlStatus(e);}
}

MarketListingsResult Commerce::marketListings(std::string_view filter,
                                                   std::string_view seller,
                                                   std::int64_t nowMs) const {
    std::lock_guard lock(impl_->mutex);
    if (nowMs < 0 || (!filter.empty() && !textValid(filter,64)) ||
        (!seller.empty() && !textValid(seller,64)))
        return {Status::Invalid,{}};
    try {
        // The shelf never includes old command placeholders, stock whose trusted
        // custody record doesn't match, or a purchase being reconciled.
        Statement q(impl_->db,R"SQL(
SELECT c.id,c.priceMinor,c.expiresAtMs,c.item,c.displayName,
       CASE WHEN k.reference GLOB 'native:*' AND NOT EXISTS(
            SELECT 1 FROM native_custody_save_reviews v WHERE v.reference=k.reference AND v.decision='taken')
            THEN 'save-review'
            WHEN EXISTS(SELECT 1 FROM settlements
         WHERE resource='buy:'||c.id AND committed=0) THEN 'reconciling'
            WHEN c.status='listed' AND c.expiresAtMs<=?2 THEN 'return-due' ELSE c.status END
  FROM consignments c
  JOIN consignment_custody k ON k.consignmentId=c.id AND k.sellerUuid=c.sellerUuid
                            AND k.item=c.item AND k.nbt=c.nbt
 WHERE ((?1='' AND c.status='listed' AND c.expiresAtMs>?2
         AND (k.reference NOT GLOB 'native:*' OR EXISTS(SELECT 1 FROM native_custody_save_reviews v
              WHERE v.reference=k.reference AND v.decision='taken'))
         AND NOT EXISTS(SELECT 1 FROM settlements WHERE resource='buy:'||c.id AND committed=0))
        OR (?1<>'' AND c.sellerUuid=?1))
   AND (?3='' OR instr(lower(c.item),lower(?3))>0 OR instr(c.displayName,?3)>0)
 ORDER BY c.id DESC LIMIT 12
)SQL");
        q.text(1,seller);q.number(2,nowMs);q.text(3,filter);
        MarketListingsResult result{Status::Ok,{}};
        while (q.row())
            result.rows.push_back({q.integer(0),q.integer(1),q.integer(2),
                                   q.string(3),q.string(4),q.string(5)});
        return result;
    } catch (const SqlError& e) { return {sqlStatus(e),{}}; }
}

Status Commerce::buyConsignment(std::int64_t id, std::string_view buyerUuid, std::int64_t nowMs) {
    std::lock_guard lock(impl_->mutex);
    try {
        if (id <= 0 || !textValid(buyerUuid, 64) || nowMs < 0)
            return Status::Invalid;
        Transaction tx(impl_->db);
        Statement q(impl_->db,
                    "SELECT sellerUuid,status,expiresAtMs FROM consignments WHERE id=?");
        q.number(1, id);
        if (!q.row())
            return Status::NotFound;
        if (q.string(1) != "listed")
            return Status::Conflict;
        if (nowMs >= q.integer(2))
            return Status::Expired;
        if (q.string(0) == buyerUuid)
            return Status::Conflict;
        Statement buy(impl_->db,
                      "UPDATE consignments SET status='sold',buyerUuid=?,soldAtMs=? WHERE id=? "
                      "AND status='listed'");
        buy.text(1, buyerUuid);
        buy.number(2, nowMs);
        buy.number(3, id);
        buy.done();
        if (sqlite3_changes(impl_->db) != 1 || !queueConsignment(impl_->db, id, nowMs))
            return Status::Conflict;
        tx.commit();
        return Status::Ok;
    } catch (const SqlError &e) {
        return sqlStatus(e);
    }
}

namespace {
std::string consignmentTermsHash(std::string_view buyer,std::int64_t id,std::string_view seller,
        std::string_view item,std::int64_t price,std::int64_t qty,std::string_view reference,
        std::string_view payload,std::int64_t listed,std::int64_t expires) {
    std::string terms="native-consignment-checkout-v1";
    const auto add=[&](std::string_view field) {
        terms+=':'; terms+=std::to_string(field.size()); terms+=':'; terms+=field;
    };
    add(buyer);add(std::to_string(id));add(seller);add(item);add(std::to_string(price));
    add(std::to_string(qty));add(reference);add(detail::sha256(payload));
    add(std::to_string(listed));add(std::to_string(expires));
    return detail::sha256(terms);
}
}

ConsignmentCheckoutPage Commerce::consignmentCheckout(std::string_view buyer,std::int64_t at,
        std::int64_t id,std::string_view ownPendingKey) const {
    if(!acquisitionProofId(buyer)||id<0||at<0||
       (!ownPendingKey.empty()&&(!id||!acquisitionProofId(ownPendingKey))))return {Status::Invalid};
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;
        if(!ownPendingKey.empty()&&sqlite3_get_autocommit(db))return {Status::Conflict};
        // The game-thread shelf reads at most twelve 64-KiB canonical snapshots.
        // Larger custody remains in the existing inventory flow, not this form.
        Statement quote(db,R"SQL(
SELECT c.id,c.sellerUuid,c.item,c.priceMinor,n.stackCount,n.reference,n.nbt,c.listedAtMs,c.expiresAtMs
 FROM consignments c
 JOIN consignment_custody k ON k.consignmentId=c.id AND k.sellerUuid=c.sellerUuid AND k.item=c.item AND k.nbt=c.nbt
 JOIN native_custody_attempts n ON n.reference=k.reference AND n.sellerUuid=k.sellerUuid
      AND n.item=k.item AND n.nbt=k.nbt AND n.state='held' AND n.stackCount BETWEEN 1 AND 64
 JOIN native_custody_save_reviews v ON v.reference=n.reference AND v.decision='taken'
 WHERE (?1=0 OR c.id=?1) AND c.status='listed' AND c.sellerUuid<>?2
   AND c.listedAtMs<=?3 AND c.expiresAtMs>?3 AND length(CAST(n.nbt AS BLOB))<=65536
   AND NOT EXISTS(SELECT 1 FROM settlements s WHERE s.resource='buy:'||c.id AND s.committed=0
       AND (?4='' OR s.actor<>?2 OR s.requestId<>?4))
   AND NOT EXISTS(SELECT 1 FROM delivery_requests d WHERE d.source='consignment:'||c.id)
   AND (?4='' OR EXISTS(SELECT 1 FROM settlements s WHERE s.resource='buy:'||c.id
       AND s.actor=?2 AND s.requestId=?4 AND s.committed=0))
 ORDER BY c.id DESC LIMIT 12
)SQL");
        quote.number(1,id);quote.text(2,buyer);quote.number(3,at);quote.text(4,ownPendingKey);
        ConsignmentCheckoutPage page{Status::Ok,{}};
        while(quote.row()){
            const auto number=quote.integer(0),price=quote.integer(3),qty=quote.integer(4);
            const auto seller=quote.string(1),item=quote.string(2),reference=quote.string(5),payload=quote.string(6);
            if(number<=0||price<=0||qty<1||qty>64||
               !acquisitionProofId(seller)||!nativeAuditReference(reference)||!canonicalStack(payload)||
               item.empty()||item.size()>96||item.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_:./-")!=item.npos)
                continue;
            page.rows.push_back({number,price,qty,item,seller,
                consignmentTermsHash(buyer,number,seller,item,price,qty,reference,payload,
                                     quote.integer(7),quote.integer(8))});
        }
        return page;
    } catch(const SqlError& e){return {sqlStatus(e)};}
}

ConsignmentRecoveryIntent Commerce::consignmentRecoveryIntent(std::int64_t id,std::string_view buyer) const {
    if(id<=0||!acquisitionProofId(buyer))return {Status::Invalid};
    std::lock_guard lock(impl_->mutex);
    try {
        Statement q(impl_->db,R"SQL(
SELECT s.requestId,c.sellerUuid,c.priceMinor,s.createdAtMs,s.payloadHash,
       c.listedAtMs,c.expiresAtMs,coalesce(r.deliveryId,0),
       c.item,n.stackCount,n.reference,
       CASE WHEN length(CAST(n.nbt AS BLOB))<=65536 THEN n.nbt ELSE '' END
  FROM consignments c JOIN settlements s ON s.resource=? AND s.actor=?
  JOIN consignment_custody k ON k.consignmentId=c.id AND k.sellerUuid=c.sellerUuid
       AND k.item=c.item AND k.nbt=c.nbt
  JOIN native_custody_attempts n ON n.reference=k.reference AND n.sellerUuid=k.sellerUuid
       AND n.state='held' AND n.item=k.item AND n.nbt=k.nbt
  JOIN native_custody_save_reviews v ON v.reference=n.reference AND v.decision='taken'
  LEFT JOIN consignment_purchase_recoveries r ON r.consignmentId=c.id AND r.buyer=s.actor
       AND r.settlementKey=s.requestId
  LEFT JOIN delivery_requests d ON d.id=r.deliveryId AND d.playerUuid=s.actor
       AND d.source=? AND d.item=c.item AND d.nbt=c.nbt
 WHERE c.id=? AND ((s.committed=0 AND c.status='listed' AND r.deliveryId IS NULL) OR
       (s.committed=1 AND c.status='sold' AND c.buyerUuid=s.actor AND d.id IS NOT NULL))
)SQL");
        const auto order=std::to_string(id);
        q.text(1,"buy:"+order); q.text(2,buyer); q.text(3,"consignment:"+order); q.number(4,id);
        if(!q.row())return {Status::NotFound};
        const auto key=q.string(0),seller=q.string(1),digest=q.string(4);
        const auto gross=q.integer(2),started=q.integer(3),listed=q.integer(5),
                   expiry=q.integer(6),delivery=q.integer(7);
        if(!acquisitionProofId(key)||!acquisitionProofId(seller)||seller==buyer||gross<=0||
           started<listed||started>=expiry)return {Status::Conflict};
        // Old text purchases signed the canonical order ID. New form
        // purchases also sign the original verified whole-stack terms; a
        // recovery may never replace them with a different sale's custody.
        if(digest!=detail::sha256(order)){
            const auto item=q.string(8),reference=q.string(10),payload=q.string(11);
            const auto qty=q.integer(9);
            if(qty<1||qty>64||!nativeAuditReference(reference)||!canonicalStack(payload)||
               digest!=detail::sha256("consignment-checkout:"+consignmentTermsHash(
                   buyer,id,seller,item,gross,qty,reference,payload,listed,expiry)))return {Status::Conflict};
        }
        if(q.row())return {Status::Conflict};
        return {Status::Ok,key,seller,digest,gross,started,delivery};
    } catch(const SqlError& e) {return {sqlStatus(e)};}
}

Status Commerce::recoverConsignment(std::int64_t id,std::string_view buyer,
        const ConsignmentRecoveryIntent& original,std::string_view receipt,std::int64_t completedAt,
        std::int64_t now) {
    if(id<=0||!acquisitionProofId(buyer)||!acquisitionProofId(receipt)||
       original.status!=Status::Ok||completedAt<=0||completedAt<original.startedAtMs||now<completedAt)
        return Status::Invalid;
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;
        if(!sqlite3_get_autocommit(db))return Status::Busy;
        Transaction tx(db);
        const auto current=consignmentRecoveryIntent(id,buyer);
        if(current.status!=Status::Ok)return current.status;
        if(current.settlementKey!=original.settlementKey||current.seller!=original.seller||
           current.grossMinor!=original.grossMinor||current.startedAtMs!=original.startedAtMs||
           current.settlementDigest!=original.settlementDigest)return Status::Conflict;
        if(current.deliveryId) {
            Statement replay(db,"SELECT 1 FROM consignment_purchase_recoveries WHERE consignmentId=? "
                "AND buyer=? AND settlementKey=? AND receiptId=? AND deliveryId=? AND completedAtMs=?");
            replay.number(1,id); replay.text(2,buyer); replay.text(3,current.settlementKey);
            replay.text(4,receipt); replay.number(5,current.deliveryId); replay.number(6,completedAt);
            return replay.row()?Status::Ok:Status::Conflict;
        }
        if(original.deliveryId)return Status::Conflict;
        // If any parcel (including a legacy one) already owns this source, keep it unchanged.
        const auto order=std::to_string(id),source="consignment:"+order;
        Statement occupied(db,"SELECT 1 FROM delivery_requests WHERE source=?");
        occupied.text(1,source);
        if(occupied.row())return Status::Conflict;
        // Use the original reservation time; a locked sale may safely recover after shelf expiry.
        const auto sold=buyConsignment(id,buyer,current.startedAtMs);
        if(sold!=Status::Ok)return sold;
        Statement parcel(db,"SELECT id FROM delivery_requests WHERE source=? AND playerUuid=? AND status='pending'");
        parcel.text(1,source);parcel.text(2,buyer);
        if(!parcel.row())return Status::Conflict;
        Statement proof(db,"INSERT INTO consignment_purchase_recoveries VALUES(?,?,?,?,?,?,?)");
        proof.number(1,id); proof.text(2,buyer); proof.text(3,current.settlementKey); proof.text(4,receipt);
        proof.number(5,parcel.integer(0)); proof.number(6,completedAt); proof.number(7,now); proof.done();
        Statement finish(db,"UPDATE settlements SET committed=1 WHERE actor=? AND requestId=? "
            "AND resource=? AND committed=0 AND createdAtMs=? AND payloadHash=?");
        finish.text(1,buyer); finish.text(2,current.settlementKey); finish.text(3,"buy:"+order);
        finish.number(4,current.startedAtMs); finish.text(5,current.settlementDigest); finish.done();
        if(sqlite3_changes(db)!=1)return Status::Conflict;
        tx.commit();
        return Status::Ok;
    } catch(const SqlError& e) {return sqlStatus(e);}
}

Status Commerce::cancelConsignment(std::int64_t id, std::string_view sellerUuid,
                                   std::int64_t nowMs) {
    std::lock_guard lock(impl_->mutex);
    try {
        if (id <= 0 || !textValid(sellerUuid, 64) || nowMs < 0)
            return Status::Invalid;
        Transaction tx(impl_->db);
        if (consignmentSettlementExists(impl_->db,id))
            return Status::Busy;
        Statement q(impl_->db,
                    "SELECT sellerUuid,status,expiresAtMs FROM consignments WHERE id=?");
        q.number(1, id);
        if (!q.row())
            return Status::NotFound;
        if (q.string(1) != "listed")
            return Status::Conflict;
        if (q.string(0) != sellerUuid)
            return Status::Conflict;
        Statement update(impl_->db,
                         "UPDATE consignments SET status='cancelled' WHERE id=? AND "
                         "status='listed'");
        update.number(1, id);
        update.done();
        if (sqlite3_changes(impl_->db) != 1 || !queueConsignment(impl_->db, id, nowMs))
            return Status::Conflict;
        tx.commit();
        return Status::Ok;
    } catch (const SqlError &e) {
        return sqlStatus(e);
    }
}

Status Commerce::returnExpiredConsignment(std::int64_t id, std::int64_t nowMs) {
    std::lock_guard lock(impl_->mutex);
    try {
        if (id <= 0 || nowMs < 0)
            return Status::Invalid;
        Transaction tx(impl_->db);
        if (consignmentSettlementExists(impl_->db,id))
            return Status::Busy;
        Statement q(impl_->db, "SELECT status,expiresAtMs FROM consignments WHERE id=?");
        q.number(1, id);
        if (!q.row())
            return Status::NotFound;
        if (q.string(0) != "listed")
            return Status::Conflict;
        if (nowMs < q.integer(1))
            return Status::Ok;
        Statement update(impl_->db,
                         "UPDATE consignments SET status='returned' WHERE id=? AND "
                         "status='listed'");
        update.number(1, id);
        update.done();
        if (sqlite3_changes(impl_->db) != 1 || !queueConsignment(impl_->db, id, nowMs))
            return Status::Conflict;
        tx.commit();
        return Status::Ok;
    } catch (const SqlError &e) {
        return sqlStatus(e);
    }
}

AcquisitionResult Commerce::requestAcquisition(std::string_view requesterUuid,
                                               std::string_view item, std::int64_t amountMinor,
                                               std::string_view idempotencyKey,
                                               std::int64_t nowMs) {
    std::lock_guard lock(impl_->mutex);
    try {
        if (!textValid(requesterUuid, 64) || !textValid(item, 256) || amountMinor <= 0 ||
            !textValid(idempotencyKey, 160) || nowMs < 0)
            return {Status::Invalid, std::nullopt, 0, false, "Invalid acquisition parameters"};
        const auto day = dayOf(nowMs);
        Transaction tx(impl_->db);
        Statement existing(impl_->db,
                           "SELECT id,item,amountMinor,status,createdAtMs FROM acquisitions "
                           "WHERE requesterUuid=? AND idempotencyKey=?");
        existing.text(1, requesterUuid);
        existing.text(2, idempotencyKey);
        std::int64_t used = 0;
        Statement q(impl_->db,
                    "SELECT usedMinor FROM acquisition_quota WHERE playerUuid=? AND day=?");
        q.text(1, requesterUuid);
        q.number(2, day);
        if (q.row())
            used = q.integer(0);
        const auto remaining = std::max<std::int64_t>(0, acquisitionDailyQuotaMinor - used);
        if (existing.row()) {
            if (existing.string(1) != item || existing.integer(2) != amountMinor)
                return {Status::Conflict, std::nullopt, remaining, false, "Acquisition key payload mismatch"};
            Statement quoted(impl_->db, "SELECT 1 FROM acquisition_details WHERE acquisitionId=?");
            quoted.number(1, existing.integer(0));
            if (quoted.row())
                return {Status::Conflict, std::nullopt, remaining, false, "Acquisition key belongs to quoted request"};
            Acquisition acq{existing.integer(0), std::string(requesterUuid), existing.string(1),
                            existing.integer(2), existing.string(3), existing.integer(4)};
            tx.commit();
            return {Status::Ok, acq, remaining, true, ""};
        }
        if (amountMinor > remaining)
            return {Status::Conflict, std::nullopt, remaining, false,
                    "Acquisition quota exceeded"};
        Statement upsert(impl_->db,
                         "INSERT INTO acquisition_quota(playerUuid,day,usedMinor) VALUES(?,?,?) "
                         "ON CONFLICT(playerUuid,day) DO UPDATE SET "
                         "usedMinor=usedMinor+excluded.usedMinor");
        upsert.text(1, requesterUuid);
        upsert.number(2, day);
        upsert.number(3, amountMinor);
        upsert.done();
        Statement insert(impl_->db,
                         "INSERT INTO acquisitions(requesterUuid,item,amountMinor,idempotencyKey,"
                         "day,status,createdAtMs) VALUES(?,?,?,?,?,?,?)");
        insert.text(1, requesterUuid);
        insert.text(2, item);
        insert.number(3, amountMinor);
        insert.text(4, idempotencyKey);
        insert.number(5, day);
        insert.text(6, "open");
        insert.number(7, nowMs);
        insert.done();
        const auto id = sqlite3_last_insert_rowid(impl_->db);
        tx.commit();
        return {Status::Ok,
                Acquisition{id, std::string(requesterUuid), std::string(item), amountMinor, "open",
                            nowMs},
                remaining - amountMinor, false, ""};
    } catch (const SqlError &e) {
        return {sqlStatus(e), std::nullopt, 0, false, e.what()};
    }
}

std::int64_t Commerce::remainingAcquisitionQuota(std::string_view requesterUuid,
                                                 std::int64_t nowMs) const {
    std::lock_guard lock(impl_->mutex);
    try {
        if (!textValid(requesterUuid, 64) || nowMs < 0)
            return 0;
        const auto day = dayOf(nowMs);
        std::int64_t used = 0;
        Statement q(impl_->db,
                    "SELECT usedMinor FROM acquisition_quota WHERE playerUuid=? AND day=?");
        q.text(1, requesterUuid);
        q.number(2, day);
        if (q.row())
            used = q.integer(0);
        return std::max<std::int64_t>(0, acquisitionDailyQuotaMinor - used);
    } catch (const SqlError &) {
        return 0;
    }
}

Status Commerce::cancelAcquisition(std::int64_t id, std::string_view requesterUuid,
                                   std::int64_t nowMs) {
    std::lock_guard lock(impl_->mutex);
    try {
        if (id <= 0 || !textValid(requesterUuid, 64) || nowMs < 0)
            return Status::Invalid;
        Transaction tx(impl_->db);
        Statement q(impl_->db,
                    "SELECT requesterUuid,amountMinor,status,day FROM acquisitions WHERE id=?");
        q.number(1, id);
        if (!q.row())
            return Status::NotFound;
        if (q.string(0) != requesterUuid || q.string(2) != "open")
            return Status::Conflict;
        if (settlementPending(impl_->db, "acquisition:" + std::to_string(id)))
            return Status::Busy;
        Statement details(impl_->db, "SELECT 1 FROM acquisition_details WHERE acquisitionId=?");
        details.number(1, id);
        const bool quoted = details.row();
        const auto amountMinor = q.integer(1);
        const auto day = q.integer(3);
        Statement update(impl_->db,
                         "UPDATE acquisitions SET status='cancelled' WHERE id=? AND "
                         "status='open'");
        update.number(1, id);
        update.done();
        if (sqlite3_changes(impl_->db) != 1)
            return Status::Conflict;
        if (!quoted) {
            Statement refund(impl_->db,
                             "UPDATE acquisition_quota SET usedMinor=usedMinor-? WHERE "
                             "playerUuid=? AND day=?");
            refund.number(1, amountMinor);
            refund.text(2, requesterUuid);
            refund.number(3, day);
            refund.done();
        }
        tx.commit();
        return Status::Ok;
    } catch (const SqlError &e) {
        return sqlStatus(e);
    }
}

QuotedAcquisitionResult Commerce::quotedAcquisition(std::int64_t id) const {
    std::lock_guard lock(impl_->mutex);
    try {
        if (id <= 0) return {Status::Invalid, std::nullopt};
        Statement q(impl_->db, "SELECT a.requesterUuid,a.item,d.category,d.quantity,a.amountMinor,a.status "
            "FROM acquisitions a JOIN acquisition_details d ON d.acquisitionId=a.id WHERE a.id=?");
        q.number(1,id);
        if (!q.row()) return {Status::NotFound,std::nullopt};
        return {Status::Ok,QuotedAcquisition{id,q.string(0),q.string(1),q.string(2),
            q.integer(3),q.integer(4),q.string(5),false}};
    } catch (const SqlError &e) { return {sqlStatus(e),std::nullopt}; }
}

QuotedAcquisitionResult Commerce::requestQuotedAcquisition(std::string_view requesterUuid,
    std::string_view item, std::int64_t quantity, std::string_view key, std::int64_t nowMs) {
    std::lock_guard lock(impl_->mutex);
    try {
        const auto price = std::find_if(std::begin(recyclePrices),std::end(recyclePrices),
            [&](const auto &row){return row.item==item;});
        if (!textValid(requesterUuid,64) || !textValid(key,160) || nowMs<0 ||
            nowMs>std::numeric_limits<std::int64_t>::max()-28800000 ||
            price==std::end(recyclePrices) || quantity<=0 || quantity>price->quota ||
            quantity%price->batch!=0) return {Status::Invalid,std::nullopt};
        Transaction tx(impl_->db);
        Statement prior(impl_->db,"SELECT id FROM acquisitions WHERE requesterUuid=? AND idempotencyKey=?");
        prior.text(1,requesterUuid);prior.text(2,key);
        if (prior.row()) {
            auto result=quotedAcquisition(prior.integer(0));
            if (result.status!=Status::Ok || !result.order || result.order->item!=item ||
                result.order->quantity!=quantity) return {Status::Conflict,std::nullopt};
            result.order->replayed=true;tx.commit();return result;
        }
        const auto day=dayOf(nowMs);
        Statement player(impl_->db,"SELECT coalesce(sum(d.quantity),0) FROM acquisition_details d "
            "JOIN acquisitions a ON a.id=d.acquisitionId WHERE a.requesterUuid=? AND a.day=? "
            "AND d.category=? AND a.status IN ('open','fulfilled')");
        player.text(1,requesterUuid);player.number(2,day);player.text(3,price->category);
        if (!player.row() || player.integer(0)>price->quota-quantity)
            return {Status::Conflict,std::nullopt};
        Statement global(impl_->db,"SELECT coalesce(sum(d.quantity),0) FROM acquisition_details d "
            "JOIN acquisitions a ON a.id=d.acquisitionId WHERE a.day=? AND d.category=? "
            "AND a.status IN ('open','fulfilled')");
        global.number(1,day);global.text(2,price->category);
        if (!global.row()) return {Status::StorageError,std::nullopt};
        auto amount=quantity/price->batch*price->priceMinor;
        // Quote is immutable once reserved; reservations count to prevent concurrent overbooking.
        if (global.integer(0)>1280-quantity) amount=amount*80/100;
        Statement insert(impl_->db,"INSERT INTO acquisitions(requesterUuid,item,amountMinor,idempotencyKey,"
            "day,status,createdAtMs) VALUES(?,?,?,?,?,'open',?)");
        insert.text(1,requesterUuid);insert.text(2,item);insert.number(3,amount);
        insert.text(4,key);insert.number(5,day);insert.number(6,nowMs);insert.done();
        const auto id=sqlite3_last_insert_rowid(impl_->db);
        Statement detail(impl_->db,"INSERT INTO acquisition_details(acquisitionId,category,quantity) VALUES(?,?,?)");
        detail.number(1,id);detail.text(2,price->category);detail.number(3,quantity);detail.done();
        tx.commit();
        return {Status::Ok,QuotedAcquisition{id,std::string(requesterUuid),std::string(item),
            std::string(price->category),quantity,amount,"open",false}};
    } catch (const SqlError &e) {return {sqlStatus(e),std::nullopt};}
}

namespace {
bool validPayoutOrigin(const AcquisitionOrigin& o) {
    return acquisitionProofId(o.world)&&acquisitionProofId(o.seller)&&acquisitionProofId(o.quote)&&
        nativeAuditReference(o.custody)&&acquisitionProofId(o.approval)&&attemptHashValid(o.seal)&&
        o.order>0&&eternal::sdk::validSingleStackAcquisition(o.item,o.quantity,o.amount)&&
        eternal::sdk::acquisitionQuoteDay(o.quotedAt)>=0&&o.approvedAt>=o.quotedAt&&
        eternal::sdk::acquisitionQuoteDay(o.quotedAt)==eternal::sdk::acquisitionQuoteDay(o.approvedAt);
}
AcquisitionPayout payout(sqlite3* db,std::int64_t order,std::string_view world,std::string_view seller) {
    Statement q(db,R"SQL(
SELECT p.worldId,p.seller,p.quote,p.custody,p.approval,p.item,p.seal,p.quantity,p.amount,p.quotedAt,p.approvedAt,
       coalesce(a.attempt,''),coalesce(a.stagedAt,0),coalesce(r.receipt,''),coalesce(r.completedAt,0),o.status
 FROM acquisition_payout_approvals p JOIN acquisitions o ON o.id=p.orderId
 LEFT JOIN acquisition_payout_attempts a ON a.orderId=p.orderId
 LEFT JOIN acquisition_payout_receipts r ON r.orderId=p.orderId
 WHERE p.orderId=? AND p.worldId=? AND p.seller=?
)SQL");
    q.number(1,order);q.text(2,world);q.text(3,seller);
    if(!q.row())return {Status::NotFound};
    AcquisitionPayout out{Status::Ok,{q.string(0),q.string(1),q.string(2),q.string(3),
        q.string(4),q.string(5),q.string(6),order,q.integer(7),q.integer(8),q.integer(9),q.integer(10)},
        q.string(11),q.string(13),q.integer(12),q.integer(14)};
    if(!validPayoutOrigin(out.origin))return {Status::StorageError};
    if(q.string(15)=="cancelled"&&out.attempt.empty()&&out.receipt.empty())return {Status::NotFound};
    if(q.string(15)!=(out.receipt.empty()?"open":"fulfilled")||
       (out.attempt.empty()?out.stagedAt!=0:(!acquisitionProofId(out.attempt)||out.stagedAt<out.origin.approvedAt||
          eternal::sdk::acquisitionQuoteDay(out.stagedAt)!=eternal::sdk::acquisitionQuoteDay(out.origin.quotedAt)))||
       (out.receipt.empty()?out.completedAt!=0:(!acquisitionProofId(out.receipt)||out.attempt.empty()||
          out.completedAt<out.stagedAt||
          eternal::sdk::acquisitionQuoteDay(out.completedAt)!=eternal::sdk::acquisitionQuoteDay(out.origin.quotedAt))))
        return {Status::StorageError};
    return out;
}
// Exact planned selected-slot emptying + independent taken review, one unlisted
// stack, immutable native payload and one quote from the same seller. Never infer
// inventory saving from the live slot, result text or an older unattested receipt.
std::optional<AcquisitionOrigin> buildPayoutOrigin(sqlite3* db,std::int64_t order,std::string_view world,
    std::string_view assessment,std::string_view reviewer,std::string_view approval,std::int64_t approvedAt) {
    Statement q(db,R"SQL(
SELECT a.requesterUuid,a.item,a.idempotencyKey,a.amountMinor,a.createdAtMs,a.day,d.quantity,d.category,
       n.reference,n.slot,n.startedAtMs,n.finishedAtMs,n.beforeHash,n.afterHash,n.saveObservation,
       v.reviewer,v.requestId,v.reviewedAtMs,v.evidenceRef,b.attemptHash,c.attachedAtMs,n.nbt
 FROM acquisitions a JOIN acquisition_details d ON d.acquisitionId=a.id
 JOIN acquisition_custody c ON c.acquisitionId=a.id
 JOIN native_custody_attempts n ON n.reference=c.reference AND n.sellerUuid=a.requesterUuid
      AND n.item=a.item AND n.state='held' AND n.stackCount=d.quantity
 JOIN acquisition_payout_intake_worlds w ON w.reference=n.reference AND w.world=?2
 JOIN native_custody_save_reviews v ON v.reference=c.reference AND v.decision='taken'
 JOIN native_save_proof_bindings b ON b.intakeReference=v.reference AND b.evidenceRef=v.evidenceRef
 JOIN consignment_custody k ON k.reference=n.reference AND k.sellerUuid=n.sellerUuid AND
      k.item=n.item AND k.nbt=n.nbt AND k.consignmentId IS NULL
 WHERE a.id=? AND a.status='open' AND length(n.nbt)<=16384
   AND (SELECT count(*) FROM acquisition_custody c2 WHERE c2.acquisitionId=a.id)=1
)SQL");
    q.number(1,order);q.text(2,world);
    if(!q.row())return {};
    AcquisitionOrigin o{std::string(world),q.string(0),q.string(2),q.string(8),std::string(approval),
                        q.string(1),std::string(64,'0'),order,q.integer(6),q.integer(3),q.integer(4),approvedAt};
    const auto payload=q.string(21);
    const auto reviewedAt=q.integer(17),startedAt=q.integer(10),finishedAt=q.integer(11),attachedAt=q.integer(20);
    const auto observed=q.string(14);
    const auto* price=eternal::sdk::recyclePrice(o.item);
    if(!validPayoutOrigin(o)||!price||price->category!=q.string(7)||
       q.integer(5)!=eternal::sdk::acquisitionQuoteDay(o.quotedAt)||!canonicalStack(payload)||
       !acquisitionProofId(q.string(15))||!acquisitionProofId(q.string(16))||
       !saveEvidenceValid(q.string(18))||startedAt<=0||finishedAt!=reviewedAt||
       reviewedAt<startedAt||attachedAt<reviewedAt||attachedAt<o.quotedAt||attachedAt>approvedAt||
       q.integer(9)<0||q.integer(9)>8||(observed!="memory-applied"&&observed!="unknown"))return {};
    CustodyAuditDetail plan{Status::Ok,o.custody,o.item,observed=="memory-applied"?"memory":"uncertain",
        detail::sha256(payload),0,q.integer(9),o.quantity,startedAt};
    plan.beforeHash=q.string(12);plan.afterHash=q.string(13);plan.sourceWorld=world;
    if(plan.payloadHash!=plan.beforeHash||plan.afterHash!=detail::sha256(parcelEmptySlotCanonical)||
       q.string(19)!=auditAttemptHash(CustodyAuditKind::Intake,plan,o.seller,{},startedAt))return {};
    std::string seal="isolated-acquisition-exact-v1";
    const auto add=[&](std::string_view value) {
        seal+=':';seal+=std::to_string(value.size());seal+=':';seal+=value;
    };
    add(o.world);add(o.seller);add(o.quote);add(o.custody);add(o.approval);add(o.item);
    add(std::to_string(o.order));add(std::to_string(o.quantity));add(std::to_string(o.amount));
    add(std::to_string(o.quotedAt));add(std::to_string(o.approvedAt));
    add(reviewer);add(assessment);add(q.string(15));add(q.string(16));add(q.string(18));add(q.string(19));
    add(std::to_string(reviewedAt));add(std::to_string(attachedAt));
    o.seal=detail::sha256(seal);
    return o;
}
bool exactPayoutCustody(sqlite3* db,const AcquisitionOrigin& origin) {
    Statement a(db,"SELECT reviewer,assessment FROM acquisition_payout_approvals WHERE orderId=?");
    a.number(1,origin.order);if(!a.row())return false;
    const auto fresh=buildPayoutOrigin(db,origin.order,origin.world,a.string(1),a.string(0),
                                       origin.approval,origin.approvedAt);
    return fresh&&*fresh==origin;
}
}
AcquisitionPayout Commerce::approveAcquisitionPayout(std::int64_t order,std::string_view world,
    std::string_view assessment,std::string_view reviewer,std::string_view approval,std::int64_t at) {
    if(order<=0||!acquisitionProofId(world)||!attemptHashValid(assessment)||
       assessment==std::string(64,'0')||!acquisitionProofId(reviewer)||!acquisitionProofId(approval)||at<=0)
        return {Status::Invalid};
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;
        Transaction tx(db);
        Statement prior(db,"SELECT p.seller,p.assessment FROM acquisition_payout_approvals p WHERE p.orderId=?");
        prior.number(1,order);
        if(prior.row()) {
            if(prior.string(1)!=assessment)return {Status::Conflict};
            auto original=payout(db,order,world,prior.string(0));
            if(original.status==Status::Ok&&original.receipt.empty()&&!exactPayoutCustody(db,original.origin))
                return {Status::Conflict};
            return original;
        }
        Statement legacy(db,"SELECT 1 FROM settlements WHERE resource=? LIMIT 1");
        legacy.text(1,"acquisition:"+std::to_string(order));
        if(legacy.row())return {Status::Conflict};
        auto o=buildPayoutOrigin(db,order,world,assessment,reviewer,approval,at);
        if(!o)return {Status::Conflict};
        Statement pin(db,"INSERT INTO acquisition_payout_approvals VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?)");
        pin.number(1,order);pin.text(2,world);pin.text(3,o->seller);pin.text(4,o->quote);pin.text(5,o->custody);
        pin.text(6,approval);pin.text(7,o->item);pin.number(8,o->quantity);pin.number(9,o->amount);
        pin.number(10,o->quotedAt);pin.number(11,at);pin.text(12,reviewer);pin.text(13,assessment);
        // See dedicated seal column; bind the exact proof on its original row.
        pin.text(14,o->seal);pin.done();
        tx.commit();
        return {Status::Ok,std::move(*o)};
    }catch(const SqlError& e){return {sqlStatus(e)};}
}
AcquisitionPayout Commerce::acquisitionPayout(std::int64_t order,std::string_view world,std::string_view seller) const {
    if(order<=0||!acquisitionProofId(world)||!acquisitionProofId(seller))return {Status::Invalid};
    std::lock_guard lock(impl_->mutex);
    try {
        auto out=payout(impl_->db,order,world,seller);
        if(out.status==Status::Ok&&out.receipt.empty()&&!exactPayoutCustody(impl_->db,out.origin))
            return {Status::Conflict};
        return out;
    }catch(const SqlError& e){return {sqlStatus(e)};}
}
AcquisitionPayout Commerce::stageAcquisitionPayout(const AcquisitionOrigin& origin,std::string_view attempt,std::int64_t at) {
    if(!validPayoutOrigin(origin)||!acquisitionProofId(attempt)||at<origin.approvedAt||
       eternal::sdk::acquisitionQuoteDay(at)!=eternal::sdk::acquisitionQuoteDay(origin.quotedAt))
        return {Status::Invalid};
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;Transaction tx(db);
        auto out=payout(db,origin.order,origin.world,origin.seller);
        if(out.status!=Status::Ok)return out;
        if(out.origin!=origin||!out.attempt.empty()||!exactPayoutCustody(db,origin))return {Status::Conflict};
        Statement s(db,"INSERT INTO acquisition_payout_attempts VALUES(?,?,?)");
        s.number(1,origin.order);s.text(2,attempt);s.number(3,at);s.done();
        tx.commit();
        out.attempt=attempt;out.stagedAt=at;
        return out;
    }catch(const SqlError& e){return {sqlStatus(e)};}
}
AcquisitionPayout Commerce::finishAcquisitionPayout(const AcquisitionPayout& evidence) {
    const auto& o=evidence.origin;
    if(!validPayoutOrigin(o)||!acquisitionProofId(evidence.attempt)||!acquisitionProofId(evidence.receipt)||
       evidence.stagedAt<o.approvedAt||evidence.completedAt<evidence.stagedAt||
       eternal::sdk::acquisitionQuoteDay(evidence.completedAt)!=eternal::sdk::acquisitionQuoteDay(o.quotedAt))
        return {Status::Invalid};
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;Transaction tx(db);
        auto out=payout(db,o.order,o.world,o.seller);
        if(out.status!=Status::Ok)return out;
        if(out.origin!=o||out.attempt!=evidence.attempt||out.stagedAt!=evidence.stagedAt)return {Status::Conflict};
        if(!out.receipt.empty())return out.receipt==evidence.receipt&&out.completedAt==evidence.completedAt?
                                       out:AcquisitionPayout{Status::Conflict};
        if(!exactPayoutCustody(db,o))return {Status::Conflict};
        Statement r(db,"INSERT INTO acquisition_payout_receipts VALUES(?,?,?)");
        r.number(1,o.order);r.text(2,evidence.receipt);r.number(3,evidence.completedAt);r.done();
        Statement f(db,"UPDATE acquisitions SET status='fulfilled' WHERE id=? AND status='open'");
        f.number(1,o.order);f.done();if(sqlite3_changes(db)!=1)return {Status::Conflict};
        tx.commit();
        return evidence;
    }catch(const SqlError& e){return {sqlStatus(e)};}
}

std::int64_t Commerce::acquisitionCustodyCount(std::int64_t order) const {
    std::lock_guard lock(impl_->mutex);
    if (order<=0) return -1;
    try {
        Statement q(impl_->db,"SELECT CASE WHEN count(v.reference)<>count(c.reference) THEN -1 "
            "ELSE coalesce(sum(n.stackCount),0) END FROM acquisition_custody c "
            "JOIN native_custody_attempts n ON n.reference=c.reference "
            "LEFT JOIN native_custody_save_reviews v ON v.reference=c.reference AND v.decision='taken' "
            "AND n.state='held' WHERE c.acquisitionId=?");
        q.number(1,order);
        return q.row() ? q.integer(0) : -1;
    } catch (...) { return -1; }
}

Status Commerce::attachAcquisitionCustody(std::int64_t order, std::string_view buyer,
                                          std::string_view reference, std::int64_t at) {
    std::lock_guard lock(impl_->mutex);
    if (order<=0 || at<0 || !textValid(buyer,64) || !textValid(reference,64) ||
        !reference.starts_with("native:")) return Status::Invalid;
    try {
        Transaction tx(impl_->db);
        const auto row=quotedAcquisition(order);
        if (!row.order || row.order->requesterUuid!=buyer) return Status::NotFound;
        if (row.order->status!="open" || settlementPending(impl_->db,"acquisition:"+std::to_string(order)))
            return Status::Conflict;
        Statement previous(impl_->db,"SELECT c.acquisitionId,a.status FROM acquisition_custody c "
                                      "JOIN acquisitions a ON a.id=c.acquisitionId WHERE c.reference=?");
        previous.text(1,reference);
        if (previous.row()) {
            if (previous.integer(0)==order) return Status::Ok;
            if (previous.string(1)!="cancelled") return Status::Conflict;
        }
        Statement item(impl_->db,"SELECT n.stackCount FROM native_custody_attempts n "
            "JOIN consignment_custody k ON k.reference=n.reference AND k.sellerUuid=n.sellerUuid "
            "AND k.nbt=n.nbt AND k.item=n.item WHERE n.reference=? AND n.sellerUuid=? "
            "AND n.item=? AND n.state='held' AND k.consignmentId IS NULL "
            "AND EXISTS(SELECT 1 FROM native_custody_save_reviews v WHERE v.reference=n.reference AND v.decision='taken')");
        item.text(1,reference); item.text(2,buyer); item.text(3,row.order->item);
        if (!item.row() || item.integer(0)<1) return Status::NotFound;
        const auto held=acquisitionCustodyCount(order);
        if (held<0 || held>row.order->quantity-item.integer(0)) return Status::Conflict;
        Statement add(impl_->db,"INSERT INTO acquisition_custody(reference,acquisitionId,attachedAtMs) VALUES(?,?,?) "
            "ON CONFLICT(reference) DO UPDATE SET acquisitionId=excluded.acquisitionId,attachedAtMs=excluded.attachedAtMs");
        add.text(1,reference); add.number(2,order); add.number(3,at); add.done();
        if (sqlite3_changes(impl_->db)!=1) return Status::Conflict;
        tx.commit();
        return Status::Ok;
    } catch (const SqlError& e) {return sqlStatus(e);}
}

Status Commerce::fulfillQuotedAcquisition(std::int64_t id, bool requireNativeCustody) {
    std::lock_guard lock(impl_->mutex);
    try {
        // Must be inside settle(), so the business transition rolls back on uncertain/rejected Core payment.
        if (id<=0 || sqlite3_get_autocommit(impl_->db) ||
            !settlementPending(impl_->db,"acquisition:"+std::to_string(id))) return Status::Conflict;
        Statement exclusive(impl_->db,"SELECT 1 FROM acquisition_payout_approvals WHERE orderId=?");
        exclusive.number(1,id);
        if(exclusive.row())return Status::Conflict; // Legacy approval cannot use a sealed auto-payout order.
        const auto order=quotedAcquisition(id);
        const auto held=acquisitionCustodyCount(id);
        if (!order.order || held<0 || ((requireNativeCustody || held>0) && held!=order.order->quantity))
            return Status::Conflict;
        Statement update(impl_->db,"UPDATE acquisitions SET status='fulfilled' WHERE id=? AND status='open' "
            "AND EXISTS(SELECT 1 FROM acquisition_details WHERE acquisitionId=acquisitions.id)");
        update.number(1,id);update.done();
        return sqlite3_changes(impl_->db)==1?Status::Ok:Status::Conflict;
    } catch (const SqlError &e) {return sqlStatus(e);}
}

AcquisitionCreditIntent Commerce::acquisitionCreditIntent(std::int64_t id,std::string_view actor,
                                                           std::string_view key) const {
    if(id<=0||!acquisitionProofId(actor)||!acquisitionProofId(key))return {Status::Invalid};
    std::lock_guard lock(impl_->mutex);
    try {
        Statement q(impl_->db,R"SQL(
SELECT a.requesterUuid,a.amountMinor,a.status,s.payloadHash,s.createdAtMs,s.committed,
       r.acquisitionId IS NOT NULL
  FROM settlements s JOIN acquisitions a ON a.id=?
  JOIN acquisition_details d ON d.acquisitionId=a.id
  LEFT JOIN acquisition_rejection_proofs r ON r.acquisitionId=a.id AND r.actor=s.actor
       AND r.settlementKey=s.requestId
 WHERE s.actor=? AND s.requestId=? AND s.resource=?
)SQL");
        q.number(1,id);q.text(2,actor);q.text(3,key);q.text(4,"acquisition:"+std::to_string(id));
        if(!q.row())return {Status::NotFound};
        const auto order=std::to_string(id);
        const auto stored=q.string(3);
        const auto custody=stored==detail::sha256(order+" custody");
        const auto settled=q.integer(5)==1,rejected=q.integer(6)==1;
        auto seller=q.string(0);
        const auto amount=q.integer(1),started=q.integer(4);
        if((!custody&&stored!=detail::sha256(order+" items-received"))||
           (rejected&&(!custody||settled)) ||
           q.string(2)!=(settled?"fulfilled":rejected?"cancelled":"open")||
           !acquisitionProofId(seller)||amount<=0||started<0)return {Status::Conflict};
        return {Status::Ok,std::move(seller),amount,started,custody,settled,rejected};
    } catch(const SqlError& e) {return {sqlStatus(e)};}
}
Status Commerce::recoverAcquisitionCredit(std::int64_t id,std::string_view actor,std::string_view key,
        const AcquisitionCreditIntent& original,const AcquisitionCreditProof& evidence) {
    if(id<=0||!acquisitionProofId(actor)||!acquisitionProofId(key)||original.status!=Status::Ok||
       evidence.status!=Status::Ok||!acquisitionProofId(evidence.receiptId)||
       !acquisitionProofId(evidence.originalRequestId)||evidence.completedAtMs<=0||
       evidence.completedAtMs<original.startedAtMs)
        return Status::Invalid;
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;
        if(!sqlite3_get_autocommit(db))return Status::Busy;
        Transaction tx(db);
        const auto current=acquisitionCreditIntent(id,actor,key);
        if(current.status!=Status::Ok)return current.status;
        if(current.seller!=original.seller||current.amountMinor!=original.amountMinor||
           current.startedAtMs!=original.startedAtMs||current.custody!=original.custody)
            return Status::Conflict;
        if(current.settled) {
            const auto saved=acquisitionCredit(id,actor,key);
            if(saved.status!=Status::Ok)return saved.status;
            if(saved.receiptId!=evidence.receiptId||saved.originalRequestId!=evidence.originalRequestId||
               saved.completedAtMs!=evidence.completedAtMs)return Status::Conflict;
            tx.commit();
            return Status::Ok;
        }
        if(original.settled||original.rejected||current.rejected)return Status::Conflict;
        // Re-run only the local held-custody consistency check and status update.
        // The exact pending key was confirmed above; nothing can issue a credit.
        const auto fulfill=fulfillQuotedAcquisition(id,current.custody);
        if(fulfill!=Status::Ok)return fulfill;
        const auto saved=recordAcquisitionCredit(id,actor,key,current.custody,evidence.receiptId,
                                                evidence.originalRequestId,evidence.completedAtMs);
        if(saved!=Status::Ok)return saved;
        Statement finish(db,"UPDATE settlements SET committed=1 WHERE actor=? AND requestId=? "
                            "AND resource=? AND payloadHash=? AND createdAtMs=? AND committed=0");
        finish.text(1,actor);finish.text(2,key);finish.text(3,"acquisition:"+std::to_string(id));
        finish.text(4,detail::sha256(std::to_string(id)+(current.custody?" custody":" items-received")));
        finish.number(5,current.startedAtMs);finish.done();
        if(sqlite3_changes(db)!=1)return Status::Conflict;
        tx.commit();
        return Status::Ok;
    } catch(const SqlError& e) {return sqlStatus(e);}
}
Status Commerce::closeRejectedAcquisition(std::int64_t id,std::string_view actor,std::string_view key,
        const AcquisitionCreditIntent& original,const AcquisitionRejectionProof& evidence,std::int64_t at) {
    if(id<=0||!acquisitionProofId(actor)||!acquisitionProofId(key)||original.status!=Status::Ok||
       !original.custody||original.settled||
       !acquisitionProofId(evidence.receiptId)||!acquisitionProofId(evidence.originalRequestId)||
       evidence.completedAtMs<=0||evidence.completedAtMs<original.startedAtMs||at<evidence.completedAtMs)
        return Status::Invalid;
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;
        if(!sqlite3_get_autocommit(db))return Status::Busy;
        Transaction tx(db);
        const auto current=acquisitionCreditIntent(id,actor,key);
        if(current.status!=Status::Ok)return current.status;
        if(current.seller!=original.seller||current.amountMinor!=original.amountMinor||
           current.startedAtMs!=original.startedAtMs||!current.custody||current.settled)
            return Status::Conflict;
        if(current.rejected) {
            Statement prior(db,"SELECT 1 FROM acquisition_rejection_proofs WHERE acquisitionId=? "
                "AND actor=? AND settlementKey=? AND receiptId=? AND originalRequestId=? AND completedAtMs=?");
            prior.number(1,id); prior.text(2,actor); prior.text(3,key);
            prior.text(4,evidence.receiptId); prior.text(5,evidence.originalRequestId);
            prior.number(6,evidence.completedAtMs);
            return prior.row()?Status::Ok:Status::Conflict;
        }
        if(original.rejected)return Status::Conflict;
        const auto order=quotedAcquisition(id);
        if(order.status!=Status::Ok||!order.order)return order.status==Status::Ok?Status::Conflict:order.status;
        Statement held(db,R"SQL(
SELECT count(c.reference),count(k.reference),count(v.reference),coalesce(sum(n.stackCount),0)
  FROM acquisition_custody c
  JOIN acquisitions a ON a.id=c.acquisitionId
  LEFT JOIN native_custody_attempts n ON n.reference=c.reference AND n.state='held'
       AND n.sellerUuid=a.requesterUuid AND n.item=a.item AND n.stackCount BETWEEN 1 AND 64
  LEFT JOIN consignment_custody k ON k.reference=n.reference AND k.sellerUuid=n.sellerUuid
       AND k.item=n.item AND k.nbt=n.nbt AND k.consignmentId IS NULL
  LEFT JOIN native_custody_save_reviews v ON v.reference=n.reference AND v.decision='taken'
 WHERE c.acquisitionId=?
)SQL");
        held.number(1,id);
        if(!held.row()||held.integer(0)!=held.integer(1)||held.integer(0)!=held.integer(2)||
           held.integer(3)!=order.order->quantity)return Status::Conflict;
        Statement credit(db,"SELECT 1 FROM acquisition_credit_proofs WHERE acquisitionId=?");
        credit.number(1,id);
        if(credit.row())return Status::Conflict;
        Statement proof(db,"INSERT INTO acquisition_rejection_proofs VALUES(?,?,?,?,?,?,?)");
        proof.number(1,id); proof.text(2,actor); proof.text(3,key); proof.text(4,evidence.receiptId);
        proof.text(5,evidence.originalRequestId); proof.number(6,evidence.completedAtMs); proof.number(7,at);
        proof.done();
        // Cancellation makes the existing verified stacks withdrawable. Keep
        // the settlements row uncommitted; it is a terminal no-replay tombstone.
        Statement change(db,"UPDATE acquisitions SET status='cancelled' WHERE id=? AND status='open'");
        change.number(1,id); change.done();
        if(sqlite3_changes(db)!=1)return Status::Conflict;
        tx.commit();
        return Status::Ok;
    } catch(const SqlError& e) {return sqlStatus(e);}
}
Status Commerce::recordAcquisitionCredit(std::int64_t id,std::string_view actor,std::string_view key,
        bool custody,std::string_view receipt,std::string_view originalRequestId,std::int64_t completedAt) {
    if(id<=0||!acquisitionProofId(actor)||!acquisitionProofId(key)||!acquisitionProofId(receipt)||
       !acquisitionProofId(originalRequestId)||completedAt<=0)return Status::Invalid;
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;
        if(sqlite3_get_autocommit(db))return Status::Conflict;
        const auto resource="acquisition:"+std::to_string(id);
        const auto digest=detail::sha256(std::to_string(id)+(custody?" custody":" items-received"));
        Statement prior(db,"SELECT 1 FROM settlements s JOIN acquisitions a ON a.id=? "
                           "WHERE s.actor=? AND s.requestId=? AND s.resource=? AND s.payloadHash=? "
                           "AND s.committed=0 AND a.status='fulfilled'");
        prior.number(1,id);prior.text(2,actor);prior.text(3,key);prior.text(4,resource);prior.text(5,digest);
        if(!prior.row())return Status::Conflict;
        Statement proof(db,"INSERT INTO acquisition_credit_proofs VALUES(?,?,?,?,?,?)");
        proof.number(1,id);proof.text(2,actor);proof.text(3,key);proof.text(4,receipt);
        proof.text(5,originalRequestId);proof.number(6,completedAt);proof.done();
        return sqlite3_changes(db)==1?Status::Ok:Status::Conflict;
    } catch(const SqlError& e) {return sqlStatus(e);}
}
AcquisitionCreditProof Commerce::acquisitionCredit(std::int64_t id,std::string_view actor,std::string_view key) const {
    if(id<=0||!acquisitionProofId(actor)||!acquisitionProofId(key))return {Status::Invalid};
    std::lock_guard lock(impl_->mutex);
    try {
        Statement proof(impl_->db,"SELECT p.receiptId,p.originalRequestId,p.completedAtMs "
                                  "FROM acquisition_credit_proofs p JOIN acquisitions a ON a.id=p.acquisitionId "
                                  "JOIN settlements s ON s.actor=p.actor AND s.requestId=p.settlementKey "
                                  "WHERE p.acquisitionId=? AND p.actor=? AND p.settlementKey=? AND s.resource=? "
                                  "AND s.committed=1 AND a.status='fulfilled'");
        proof.number(1,id);proof.text(2,actor);proof.text(3,key);proof.text(4,"acquisition:"+std::to_string(id));
        if(!proof.row())return {Status::NotFound};
        auto receipt=proof.string(0),request=proof.string(1);const auto at=proof.integer(2);
        if(!acquisitionProofId(receipt)||!acquisitionProofId(request)||at<=0)return {Status::StorageError};
        return {Status::Ok,std::move(receipt),std::move(request),at};
    } catch(const SqlError& e) {return {sqlStatus(e)};}
}

namespace {
bool marketDigest(std::string_view digest) {
    return digest.size()==64 && digest.find_first_not_of("0123456789abcdef")==digest.npos;
}
}
namespace {
bool meetsCurrentDirectRecycleFloor(const MakeupEconomyPolicy& rule) {
    for(std::size_t i=0;i<makeupBranchCount;++i){
        const auto& drop=eternal::sdk::checkinV1Drops[i];
        for(const auto& buy:recyclePrices){
            // A player can aggregate prior draws/bought surplus to make
            // whole batches. Compute a conservative proportional ceiling.
            if(buy.item==drop.id&&rule.branchMinor[i]<(buy.priceMinor*drop.max+buy.batch-1)/buy.batch)
                return false;
        }
    }
    return true;
}
}
MakeupEconomyApproval Commerce::makeupEconomyApproval(std::string_view world) const {
    if(!makeupHex(world,32))return {Status::Invalid};
    std::lock_guard lock(impl_->mutex);
    try {
        Statement q(impl_->db,"SELECT decision,scopeDigest,systemSnapshot,assessmentHash,firstDay,endDay,"
                             "expectedUpperNumerator,canonicalPlan,reviewId,reviewedAtMs FROM makeup_economy_reviews "
                             "WHERE worldId=? ORDER BY reviewId DESC LIMIT 1");
        q.text(1,world);
        if(!q.row())return {};
        const auto digest=q.string(1);
        if(!makeupHex(digest,64)||digest!=detail::sha256(q.string(7)))return {Status::StorageError};
        return {Status::Ok,q.string(0)=="approve",digest,q.string(2),q.string(3),q.integer(4),q.integer(5),q.integer(6),
                q.integer(8),q.integer(9)};
    }catch(const SqlError& e){return {sqlStatus(e)};}
}
MakeupEconomyApproval Commerce::makeupReservationApproval(const MakeupEconomyPolicy& candidate,std::int64_t at) const {
    if(at<259200000||at>253402271999999LL)return {Status::Invalid};
    const auto day=(at+14400000)/86400000;
    const auto ceiling=makeupExpectedUpperNumerator(candidate);
    if(!ceiling||!meetsCurrentDirectRecycleFloor(candidate)||day<candidate.firstDay||day>=candidate.endDay)
        return {Status::Conflict};
    const auto review=makeupEconomyApproval(candidate.world);
    if(review.status!=Status::Ok)return review;
    if(!review.approved||review.reviewId<=0||review.reviewedAt<=0||review.reviewedAt>at||
       review.firstDay!=candidate.firstDay||review.endDay!=candidate.endDay||
       review.expectedUpperNumerator!=*ceiling||review.systemSnapshot!=candidate.systemSnapshot||
       review.assessmentHash!=candidate.proofHash||review.digest!=detail::sha256(makeupEconomyCanonical(candidate)))
        return {Status::Conflict};
    return review;
}
Status Commerce::reviewMakeupEconomy(const MakeupEconomyPolicy* candidate,std::string_view world,
        std::string_view digest,bool approve,std::string_view reviewer,std::string_view requestId,
        std::string_view evidenceRef,std::int64_t at) {
    if(!makeupHex(world,32)||!makeupHex(digest,64)||!acquisitionProofId(reviewer)||
       !acquisitionProofId(requestId)||!saveEvidenceValid(evidenceRef)||at<=0||at>253402271999999LL)
        return Status::Invalid;
    const auto day=(at+14400000)/86400000;
    std::string canonical;
    std::int64_t upper=0;
    if(approve){
        if(!candidate||candidate->world!=world||candidate->endDay<=day)return Status::Conflict;
        const auto assessed=makeupExpectedUpperNumerator(*candidate);
        if(!assessed||!meetsCurrentDirectRecycleFloor(*candidate))return Status::Invalid;
        canonical=makeupEconomyCanonical(*candidate);
        if(detail::sha256(canonical)!=digest)return Status::Conflict;
        upper=*assessed;
    }
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;
        if(!sqlite3_get_autocommit(db))return Status::Busy;
        Transaction tx(db);
        const auto decision=approve?"approve":"revoke";
        Statement replay(db,"SELECT worldId,scopeDigest,decision,evidenceRef FROM makeup_economy_reviews "
                            "WHERE reviewer=? AND requestId=?");
        replay.text(1,reviewer);replay.text(2,requestId);
        if(replay.row())return replay.string(0)==world&&replay.string(1)==digest&&replay.string(2)==decision&&
                                replay.string(3)==evidenceRef?Status::Ok:Status::Conflict;
        if(approve){
            Statement latest(db,"SELECT reviewedAtMs FROM makeup_economy_reviews "
                                "WHERE worldId=? ORDER BY reviewId DESC LIMIT 1");
            latest.text(1,world);
            if(latest.row()&&latest.integer(0)>at)return Status::Conflict;
            Statement add(db,"INSERT INTO makeup_economy_reviews(worldId,firstDay,endDay,scopeDigest,systemSnapshot,"
                "assessmentHash,expectedUpperNumerator,canonicalPlan,decision,reviewer,requestId,evidenceRef,reviewedAtMs) "
                "VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?)");
            add.text(1,world);add.number(2,candidate->firstDay);add.number(3,candidate->endDay);add.text(4,digest);
            add.text(5,candidate->systemSnapshot);add.text(6,candidate->proofHash);add.number(7,upper);add.text(8,canonical);
            add.text(9,decision);add.text(10,reviewer);add.text(11,requestId);add.text(12,evidenceRef);add.number(13,at);
            add.done();
        }else{
            // Revocation remains available even when the private file is absent.
            Statement add(db,R"SQL(
INSERT INTO makeup_economy_reviews(worldId,firstDay,endDay,scopeDigest,systemSnapshot,assessmentHash,
 expectedUpperNumerator,canonicalPlan,decision,reviewer,requestId,evidenceRef,reviewedAtMs)
 SELECT worldId,firstDay,endDay,scopeDigest,systemSnapshot,assessmentHash,
        expectedUpperNumerator,canonicalPlan,'revoke',?1,?2,?3,?4
   FROM makeup_economy_reviews r
 WHERE r.reviewId=(SELECT max(reviewId) FROM makeup_economy_reviews WHERE worldId=?5)
       AND r.scopeDigest=?6 AND r.decision='approve' AND r.reviewedAtMs<=?4
)SQL");
            add.text(1,reviewer);add.text(2,requestId);add.text(3,evidenceRef);add.number(4,at);
            add.text(5,world);add.text(6,digest);add.done();
        }
        if(sqlite3_changes(db)!=1)return Status::Conflict;
        tx.commit();
        return Status::Ok;
    }catch(const SqlError& e){return sqlStatus(e);}
}

MarketApproval Commerce::systemMarketApproval() const {
    std::lock_guard lock(impl_->mutex);
    try {
        Statement q(impl_->db,"SELECT reviewId,snapshotHash,decision FROM system_market_reviews "
                               "ORDER BY reviewId DESC LIMIT 1");
        if (!q.row())return {};
        return {Status::Ok,q.integer(0),q.string(1),q.string(2)=="approve"};
    } catch (const SqlError& e) {return {sqlStatus(e),0,{},false};}
}
Status Commerce::reviewSystemMarket(std::string_view digest,bool approve,std::string_view reviewer,
                                    std::string_view requestId,std::string_view evidenceRef,std::int64_t at) {
    if(!marketDigest(digest)||!textValid(reviewer,64)||!textValid(requestId,64)||
       !saveEvidenceValid(evidenceRef)||at<0)return Status::Invalid;
    std::lock_guard lock(impl_->mutex);
    try {
        Transaction tx(impl_->db);
        const auto decision=approve?"approve":"revoke";
        Statement prior(impl_->db,"SELECT snapshotHash,decision,evidenceRef FROM system_market_reviews "
                                 "WHERE reviewer=? AND requestId=?");
        prior.text(1,reviewer);prior.text(2,requestId);
        if(prior.row())
            return prior.string(0)==digest&&prior.string(1)==decision&&prior.string(2)==evidenceRef
                ?Status::Ok:Status::Conflict;
        const auto latest=systemMarketApproval();
        if(latest.status!=Status::Ok&&latest.status!=Status::NotFound)return latest.status;
        if(!approve&&(latest.status!=Status::Ok||!latest.approved||latest.digest!=digest))return Status::Conflict;
        Statement insert(impl_->db,"INSERT INTO system_market_reviews(snapshotHash,decision,evidenceRef,"
                                  "reviewer,requestId,reviewedAtMs) VALUES(?,?,?,?,?,?)");
        insert.text(1,digest);insert.text(2,decision);insert.text(3,evidenceRef);insert.text(4,reviewer);
        insert.text(5,requestId);insert.number(6,at);insert.done();
        tx.commit();
        return Status::Ok;
    } catch (const SqlError& e) {return sqlStatus(e);}
}

SystemOrderResult Commerce::quoteSystemOrder(std::string_view buyer, std::string_view item,
                                             std::int64_t quantity, std::int64_t total, std::int64_t at,
                                             std::string_view candidateDigest) {
    std::lock_guard lock(impl_->mutex);
    constexpr int64_t expires=60'000;
    if (!textValid(buyer,64) || quantity<1 || quantity>64 || total<=0 || total>systemMarketOrderLimitMinor || total%quantity ||
        at<0 || at>std::numeric_limits<std::int64_t>::max()-expires ||
        std::none_of(marketItems.begin(),marketItems.end(),[&](const auto& row){return row.id==item;}))
        return {Status::Invalid,{}};
    try {
        Transaction tx(impl_->db);
        const auto approval=systemMarketApproval();
        if (approval.status!=Status::Ok)return {approval.status,{}};
        if (!approval.approved||approval.digest!=candidateDigest)return {Status::Conflict,{}};
        Statement q(impl_->db,"SELECT id,item,quantity,totalMinor,expiresAtMs FROM system_market_orders "
            "WHERE buyer=? AND deliveryId IS NULL AND expiresAtMs>? AND approvalId=? "
            "AND NOT EXISTS(SELECT 1 FROM system_market_recoveries r WHERE r.orderId=system_market_orders.id "
            "AND r.rejectedClosedAtMs IS NOT NULL) ORDER BY id LIMIT 5");
        q.text(1,buyer);q.number(2,at);q.number(3,approval.revision);
        int count=0;
        while (q.row()) {
            if (q.string(1)==item && q.integer(2)==quantity && q.integer(3)==total)
                return {Status::Ok,SystemOrder{q.integer(0),quantity,total,q.integer(4),0,std::string(item)}};
            ++count;
        }
        if (count>=5) return {Status::Busy,{}};
        // Prune bounded expired quotes which have never reached the money authority.
        // Do not recycle any ID: even a late retry must never refer to a different order.
        Statement prune(impl_->db,"DELETE FROM system_market_orders WHERE id IN (SELECT q.id "
            "FROM system_market_orders q WHERE q.deliveryId IS NULL AND q.expiresAtMs<=? "
            "AND NOT EXISTS(SELECT 1 FROM settlements s WHERE s.actor=q.buyer AND s.resource='market:'||q.id) "
            "ORDER BY q.id LIMIT 100)");
        prune.number(1,at); prune.done();
        Statement add(impl_->db,"INSERT INTO system_market_orders(buyer,item,quantity,totalMinor,"
                                  "createdAtMs,expiresAtMs,approvalId) VALUES(?,?,?,?,?,?,?)");
        add.text(1,buyer); add.text(2,item); add.number(3,quantity); add.number(4,total);
        add.number(5,at);add.number(6,at+expires);add.number(7,approval.revision);add.done();
        const auto id=sqlite3_last_insert_rowid(impl_->db);
        tx.commit();
        return {Status::Ok,SystemOrder{id,quantity,total,at+expires,0,std::string(item)}};
    } catch (const SqlError& e) { return {sqlStatus(e),{}}; }
}

SystemOrderResult Commerce::systemOrder(std::string_view buyer, std::int64_t id) const {
    std::lock_guard lock(impl_->mutex);
    if (!textValid(buyer,64) || id<=0) return {Status::Invalid,{}};
    try {
        Statement q(impl_->db,"SELECT o.id,o.quantity,o.totalMinor,o.expiresAtMs,coalesce(o.deliveryId,0),o.item,"
            "EXISTS(SELECT 1 FROM system_market_recoveries r WHERE r.orderId=o.id AND r.rejectedClosedAtMs IS NOT NULL) "
            "FROM system_market_orders o WHERE o.buyer=? AND o.id=?");
        q.text(1,buyer); q.number(2,id);
        if (!q.row()) return {Status::NotFound,{}};
        return {Status::Ok,SystemOrder{q.integer(0),q.integer(1),q.integer(2),q.integer(3),q.integer(4),q.string(5),q.integer(6)!=0}};
    } catch (const SqlError& e) { return {sqlStatus(e),{}}; }
}

namespace {
bool marketReceiptId(std::string_view value) {
    return value.size()==32&&value.find_first_not_of("0123456789abcdef")==value.npos&&
           value.find_first_not_of('0')!=value.npos;
}
std::string_view marketRejectionReason(MarketRejection reason) {
    switch(reason){
    case MarketRejection::Denied:return "denied";
    case MarketRejection::Limit:return "limit";
    case MarketRejection::NotFound:return "not-found";
    case MarketRejection::InsufficientFunds:return "insufficient-funds";
    }
    return {};
}
std::string marketSettlementKey(std::int64_t id){return "market:"+std::to_string(id);}
std::string marketSettlementHash(const SystemOrder& row) {
    return detail::sha256(row.item+" "+std::to_string(row.quantity)+" "+std::to_string(row.totalMinor));
}
std::int64_t originalPendingMarketApproval(sqlite3* db,std::string_view buyer,const SystemOrder& row,
                                           std::string_view key,std::string_view hash,std::int64_t at) {
    Statement pending(db,R"SQL(
SELECT o.approvalId FROM system_market_orders o
 JOIN system_market_reviews a ON a.reviewId=o.approvalId AND a.decision='approve'
 JOIN settlements s ON s.actor=o.buyer AND s.requestId=?1 AND s.resource=?1
 WHERE o.id=?2 AND o.buyer=?3 AND o.deliveryId IS NULL
 AND s.payloadHash=?4 AND s.committed=0 AND s.createdAtMs>=o.createdAtMs
 AND s.createdAtMs<o.expiresAtMs AND s.createdAtMs>=a.reviewedAtMs AND s.createdAtMs<=?5
)SQL");
    pending.text(1,key);pending.number(2,row.id);pending.text(3,buyer);pending.text(4,hash);pending.number(5,at);
    return pending.row()?pending.integer(0):0;
}
// Caller must already own the write transaction. Both normal checkout and
// recovery use the same unique source and exact private original quote.
Status queueOriginalMarketParcel(sqlite3* db,std::string_view buyer,std::int64_t id,std::int64_t at,
                                 std::int64_t approval,std::int64_t& parcel) {
    Statement add(db,"INSERT INTO delivery_requests(playerUuid,item,nbt,source,createdAtMs,updatedAtMs) "
        "SELECT buyer,item,'market-v1:'||quantity,'market:'||id,?,? FROM system_market_orders "
        "WHERE id=? AND buyer=? AND deliveryId IS NULL AND approvalId=?");
    add.number(1,at);add.number(2,at);add.number(3,id);add.text(4,buyer);
    add.number(5,approval);add.done();
    if(sqlite3_changes(db)!=1)return Status::Conflict;
    parcel=sqlite3_last_insert_rowid(db);
    Statement link(db,"UPDATE system_market_orders SET deliveryId=? "
                      "WHERE id=? AND buyer=? AND deliveryId IS NULL");
    link.number(1,parcel);link.number(2,id);link.text(3,buyer);link.done();
    return sqlite3_changes(db)==1?Status::Ok:Status::Conflict;
}
}
Status Commerce::stageSystemOrder(std::string_view buyer, std::int64_t id, std::int64_t at,
                                 std::string_view candidateDigest) {
    std::lock_guard lock(impl_->mutex);
    if (sqlite3_get_autocommit(impl_->db)) return Status::Invalid;
    try {
        const auto row=systemOrder(buyer,id);
        if (!row.order) return row.status;
        if (row.order->deliveryId||row.order->rejectedClosed) return Status::Conflict;
        if (at<0 || at>=row.order->expiresAtMs) return Status::Expired;
        const auto approval=systemMarketApproval();
        if (approval.status!=Status::Ok)return approval.status;
        if (!approval.approved||approval.digest!=candidateDigest)return Status::Conflict;
        std::int64_t parcel{};
        return queueOriginalMarketParcel(impl_->db,buyer,id,at,approval.revision,parcel);
    } catch (const SqlError& e) { return sqlStatus(e); }
}

SystemOrderRecovery Commerce::recoverPaidSystemOrder(std::string_view buyer,const SystemOrder& original,
                                                    std::string_view receiptId,std::int64_t at) {
    if(!textValid(buyer,64)||original.id<=0||!marketReceiptId(receiptId)||at<0||
       original.quantity<1||original.quantity>64||original.totalMinor<=0||
       original.totalMinor>systemMarketOrderLimitMinor||original.totalMinor%original.quantity||
       std::none_of(marketItems.begin(),marketItems.end(),[&](const auto& item){return item.id==original.item;}))
        return {Status::Invalid,0};
    std::lock_guard lock(impl_->mutex);
    auto* db=impl_->db;
    if(!sqlite3_get_autocommit(db))return {Status::Busy,0};
    try {
        Transaction tx(db);
        const auto current=systemOrder(buyer,original.id);
        if(!current.order)return {current.status,0};
        const auto& row=*current.order;
        if(row.item!=original.item||row.quantity!=original.quantity||row.totalMinor!=original.totalMinor||
           row.rejectedClosed)return {Status::Conflict,0};
        const auto key=marketSettlementKey(row.id);
        if(row.deliveryId){
            // A normal successful checkout or an earlier recovery already
            // owns this source. Never redeliver, including completed parcels.
            const auto existing=delivery(row.deliveryId);
            if(!existing.delivery)return {existing.status==Status::NotFound?Status::Conflict:existing.status,0};
            const auto& parcel=*existing.delivery;
            if(parcel.playerUuid!=buyer||parcel.item!=row.item||parcel.nbt!="market-v1:"+std::to_string(row.quantity)||
               parcel.source!=key)return {Status::Conflict,0};
            return {Status::Ok,row.deliveryId};
        }
        const auto hash=marketSettlementHash(row);
        const auto approval=originalPendingMarketApproval(db,buyer,row,key,hash,at);
        if(!approval)return {Status::Conflict,0};
        {
            Statement request(db,"SELECT receiptId,coalesce(approvedAtMs,-1),rejectedReason IS NOT NULL "
                                 "FROM system_market_recoveries WHERE orderId=?");
            request.number(1,row.id);
            if(!request.row()){
                Statement add(db,"INSERT INTO system_market_recoveries(orderId,receiptId,requestedAtMs) VALUES(?,?,?)");
                add.number(1,row.id);add.text(2,receiptId);add.number(3,at);add.done();
                tx.commit();
                return {Status::Ok,0};
            }
            if(request.string(0)!=receiptId||request.integer(2))return {Status::Conflict,0};
            if(request.integer(1)<0)return {Status::Ok,0};
            if(at<request.integer(1))return {Status::Conflict,0};
        }
        std::int64_t parcel{};
        const auto queued=queueOriginalMarketParcel(db,buyer,row.id,at,approval,parcel);
        if(queued!=Status::Ok)return {queued,0};
        Statement settlement(db,"UPDATE settlements SET committed=1 WHERE actor=? AND requestId=? "
                                "AND resource=? AND payloadHash=? AND committed=0");
        settlement.text(1,buyer);settlement.text(2,key);settlement.text(3,key);settlement.text(4,hash);
        settlement.done();
        if(sqlite3_changes(db)!=1)return {Status::Conflict,0};
        Statement finish(db,"UPDATE system_market_recoveries SET parcelId=?,recoveredAtMs=? "
                            "WHERE orderId=? AND receiptId=? AND approvedAtMs IS NOT NULL "
                            "AND rejectedReason IS NULL AND parcelId IS NULL");
        finish.number(1,parcel);finish.number(2,at);finish.number(3,row.id);finish.text(4,receiptId);finish.done();
        if(sqlite3_changes(db)!=1)return {Status::Conflict,0};
        tx.commit();
        return {Status::Ok,parcel};
    } catch(const SqlError& e){return {sqlStatus(e),0};}
}

SystemOrderClosure Commerce::closeRejectedSystemOrder(std::string_view buyer,const SystemOrder& original,
                                                      std::string_view receiptId,MarketRejection rejection,
                                                      std::int64_t at) {
    const auto reason=marketRejectionReason(rejection);
    if(!textValid(buyer,64)||original.id<=0||!marketReceiptId(receiptId)||reason.empty()||at<0||
       original.quantity<1||original.quantity>64||original.totalMinor<=0||
       original.totalMinor>systemMarketOrderLimitMinor||original.totalMinor%original.quantity)
        return {Status::Invalid,false};
    std::lock_guard lock(impl_->mutex);
    auto* db=impl_->db;
    if(!sqlite3_get_autocommit(db))return {Status::Busy,false};
    try {
        Transaction tx(db);
        const auto current=systemOrder(buyer,original.id);
        if(!current.order)return {current.status,false};
        const auto& row=*current.order;
        if(row.item!=original.item||row.quantity!=original.quantity||row.totalMinor!=original.totalMinor||
           row.deliveryId)return {Status::Conflict,false};
        const auto key=marketSettlementKey(row.id);
        if(!originalPendingMarketApproval(db,buyer,row,key,marketSettlementHash(row),at))
            return {Status::Conflict,false};
        {
            Statement parcel(db,"SELECT 1 FROM delivery_requests WHERE source=? AND source GLOB 'market:*'");
            parcel.text(1,key);
            if(parcel.row())return {Status::Conflict,false}; // Never hide a linked or orphaned parcel.
        }
        {
            Statement request(db,"SELECT receiptId,rejectedReason,coalesce(approvedAtMs,-1),"
                                 "rejectedClosedAtMs IS NOT NULL FROM system_market_recoveries WHERE orderId=?");
            request.number(1,row.id);
            if(!request.row()){
                Statement add(db,"INSERT INTO system_market_recoveries(orderId,receiptId,requestedAtMs,rejectedReason) "
                                 "VALUES(?,?,?,?)");
                add.number(1,row.id);add.text(2,receiptId);add.number(3,at);add.text(4,reason);add.done();
                tx.commit();
                return {Status::Ok,false};
            }
            if(request.string(0)!=receiptId||request.string(1)!=reason)return {Status::Conflict,false};
            if(request.integer(3))return {Status::Ok,true};
            if(request.integer(2)<0)return {Status::Ok,false};
            if(at<request.integer(2))return {Status::Conflict,false};
        }
        // Retain the uncommitted original settlement as a permanent lock and
        // preserve both parties' exact audit. Do not mark it paid or remove it.
        Statement close(db,"UPDATE system_market_recoveries SET rejectedClosedAtMs=? "
                           "WHERE orderId=? AND receiptId=? AND rejectedReason=? AND approvedAtMs IS NOT NULL "
                           "AND rejectedClosedAtMs IS NULL AND parcelId IS NULL");
        close.number(1,at);close.number(2,row.id);close.text(3,receiptId);close.text(4,reason);close.done();
        if(sqlite3_changes(db)!=1)return {Status::Conflict,false};
        tx.commit();
        return {Status::Ok,true};
    } catch(const SqlError& e){return {sqlStatus(e),false};}
}

Status Commerce::approveSystemOrderDisposition(std::int64_t orderId,std::string_view receiptId,
                                               MarketDisposition disposition,std::string_view reviewer,
                                               std::string_view requestId,std::int64_t at) {
    if(orderId<=0||!marketReceiptId(receiptId)||!textValid(reviewer,64)||!textValid(requestId,64)||at<0||
       (disposition!=MarketDisposition::PaidRecovery&&disposition!=MarketDisposition::RejectedClosure))
        return Status::Invalid;
    const bool rejecting=disposition==MarketDisposition::RejectedClosure;
    std::lock_guard lock(impl_->mutex);
    auto* db=impl_->db;
    if(!sqlite3_get_autocommit(db))return Status::Busy;
    try {
        Transaction tx(db);
        {
            Statement same(db,"SELECT orderId,receiptId,rejectedReason IS NOT NULL FROM system_market_recoveries "
                              "WHERE reviewer=? AND approvalRequestId=?");
            same.text(1,reviewer);same.text(2,requestId);
            if(same.row())return same.integer(0)==orderId&&same.string(1)==receiptId&&
                                 (same.integer(2)!=0)==rejecting?Status::Ok:Status::Conflict;
        }
        {
            Statement row(db,"SELECT r.receiptId,r.requestedAtMs,coalesce(r.approvedAtMs,-1),"
                             "coalesce(o.deliveryId,0),r.rejectedReason IS NOT NULL FROM system_market_recoveries r "
                             "JOIN system_market_orders o ON o.id=r.orderId WHERE r.orderId=?");
            row.number(1,orderId);
            if(!row.row())return Status::NotFound;
            if(row.string(0)!=receiptId||at<row.integer(1)||(row.integer(4)!=0)!=rejecting)return Status::Conflict;
            if(row.integer(2)>=0)return Status::Ok;
            if(row.integer(3))return Status::Conflict; // Checkout finished independently.
        }
        Statement confirm(db,"UPDATE system_market_recoveries SET reviewer=?,approvalRequestId=?,approvedAtMs=? "
                             "WHERE orderId=? AND receiptId=? AND approvedAtMs IS NULL AND parcelId IS NULL "
                             "AND (rejectedReason IS NOT NULL)=?");
        confirm.text(1,reviewer);confirm.text(2,requestId);confirm.number(3,at);
        confirm.number(4,orderId);confirm.text(5,receiptId);confirm.number(6,rejecting);confirm.done();
        if(sqlite3_changes(db)!=1)return Status::Conflict;
        tx.commit();
        return Status::Ok;
    } catch(const SqlError& e){return sqlStatus(e);}
}

DeliveryResult Commerce::createDelivery(std::string_view playerUuid, std::string_view item,
                                        std::string_view nbt, std::string_view source,
                                        std::int64_t nowMs) {
    std::lock_guard lock(impl_->mutex);
    try {
        if (!textValid(playerUuid, 64) || !textValid(item, 256) || !textValid(nbt, 1048576) ||
            !textValid(source, 64) || source == "consignment" || source.starts_with("consignment:") ||
            source.starts_with("custody-return:") || source.starts_with("market:") || source.starts_with(starterPrefix) || source.starts_with(checkinPrefix) || source.starts_with(encounterPrefix) || source.starts_with(makeupPrefix) || source.starts_with(streakPackagePrefix) ||
            source == "outbox" || source.starts_with("outbox:") || nowMs < 0)
            return {Status::Invalid, std::nullopt, "Invalid or reserved delivery source"};
        Transaction tx(impl_->db);
        Statement insert(impl_->db,
                         "INSERT INTO delivery_requests(playerUuid,item,nbt,source,status,"
                         "createdAtMs,updatedAtMs) VALUES(?,?,?,?,'pending',?,?)");
        insert.text(1, playerUuid);
        insert.text(2, item);
        insert.text(3, nbt);
        insert.text(4, source);
        insert.number(5, nowMs);
        insert.number(6, nowMs);
        insert.done();
        const auto id = sqlite3_last_insert_rowid(impl_->db);
        tx.commit();
        return {Status::Ok,
                Delivery{id, std::string(playerUuid), std::string(item), std::string(nbt),
                         std::string(source), "pending", 0, nowMs, nowMs, ""},
                ""};
    } catch (const SqlError &e) {
        return {sqlStatus(e), std::nullopt, e.what()};
    }
}

DeliveryResult Commerce::delivery(std::int64_t id) const {
    std::lock_guard lock(impl_->mutex);
    try {
        if (id <= 0)
            return {Status::Invalid, std::nullopt, "Invalid delivery id"};
        Statement q(impl_->db,
                    "SELECT id,playerUuid,item,nbt,source,status,attemptCount,createdAtMs,"
                    "updatedAtMs,lastError FROM delivery_requests WHERE id=?");
        q.number(1, id);
        if (!q.row())
            return {Status::NotFound, std::nullopt, "Delivery not found"};
        return {Status::Ok,
                Delivery{q.integer(0), q.string(1), q.string(2), q.string(3), q.string(4),
                         q.string(5), q.integer(6), q.integer(7), q.integer(8), q.string(9)},
                ""};
    } catch (const SqlError &e) {
        return {sqlStatus(e), std::nullopt, e.what()};
    }
}

DeliveryResult Commerce::deliveryBySource(std::string_view source) const {
    std::lock_guard lock(impl_->mutex);
    try {
        if (!textValid(source, 64))
            return {Status::Invalid, std::nullopt, "Invalid delivery source"};
        Statement q(impl_->db,
                    "SELECT id,playerUuid,item,nbt,source,status,attemptCount,createdAtMs,"
                    "updatedAtMs,lastError FROM delivery_requests WHERE source=? LIMIT 1");
        q.text(1, source);
        if (!q.row())
            return {Status::NotFound, std::nullopt, "Delivery not found"};
        return {Status::Ok,
                Delivery{q.integer(0), q.string(1), q.string(2), q.string(3), q.string(4),
                         q.string(5), q.integer(6), q.integer(7), q.integer(8), q.string(9)},
                ""};
    } catch (const SqlError &e) {
        return {sqlStatus(e), std::nullopt, e.what()};
    }
}

Status Commerce::beginDelivery(std::int64_t id, std::int64_t nowMs,
                               std::optional<std::int64_t> expectedAttempt,const ParcelSlotPlan* plan,
                               const StarterItemKey* starter,const CheckinMaterialKey* material,const EncounterItemKey* encounter,const MakeupMaterialKey* makeup) {
    std::lock_guard lock(impl_->mutex);
    try {
        if (id<=0||nowMs<0||(expectedAttempt&&*expectedAttempt<0)||
            (plan&&(plan->slot<0||plan->slot>=36||
                    plan->beforeHash!=detail::sha256(parcelEmptySlotCanonical)||
                    !attemptHashValid(plan->afterHash)||plan->beforeHash==plan->afterHash)))
            return Status::Invalid;
        if(plan&&!sqlite3_get_autocommit(impl_->db))return Status::Conflict;
        Transaction tx(impl_->db);
        const auto row=delivery(id);
        if (!row.delivery)return row.status;
        const bool native=isNativeParcel(row.delivery->source,row.delivery->nbt);
        if(plan&&!native)return Status::Invalid;
        if(starter&&(!expectedAttempt||!plan||!starterProof(impl_->db,*row.delivery,*starter)))
            return Status::Conflict;
        if(material&&(starter||!expectedAttempt||!plan||nowMs<259200000||nowMs>253402271999999LL||
                     (nowMs+14400000)/86400000!=material->day||!materialProof(impl_->db,*row.delivery,*material)))
            return Status::Conflict;
        if (row.delivery->source.starts_with(encounterPrefix)!=(encounter!=nullptr))return Status::Conflict;
        if(encounter){
            const auto k=encounterOrigin(impl_->db,*row.delivery);
            if(starter||material||!plan||!expectedAttempt||!encounterKeyValid(*encounter)||!k||
               encounter->originalId!=id||!sameEncounterItem(*encounter,*k)||
               (encounter->requiresWallet&&encounter->coreReceipt.empty())||
               (!k->coreReceipt.empty()&&k->coreReceipt!=encounter->coreReceipt))return Status::Conflict;
            if(k->requiresWallet&&k->coreReceipt.empty()){
                if(row.delivery->attemptCount!=0)return Status::Conflict;
                Statement pin(impl_->db,"INSERT INTO native_encounter_item_wallet VALUES(?,?)");
                pin.number(1,id);pin.text(2,encounter->coreReceipt);pin.done();
            }
        }
        if(row.delivery->source.starts_with(streakPackagePrefix))return Status::Conflict;
        if(row.delivery->source.starts_with(makeupPrefix)!=(makeup!=nullptr))return Status::Conflict;
        if(makeup) {
            const auto pinned=makeupMaterialOrigin(impl_->db,*row.delivery);
            if(starter||material||encounter||!plan||!expectedAttempt||*expectedAttempt!=0||
               row.delivery->attemptCount!=0||!pinned||!makeupMaterialMatches(*pinned,*makeup)||
               !pinned->admission.empty()||!acquisitionProofId(makeup->admission)||
               makeup->admittedAt<row.delivery->createdAtMs||nowMs<makeup->admittedAt||
               nowMs-makeup->admittedAt>15000)return Status::Conflict;
        }
        if (native) {
            if (!starter&&!material&&!encounter&&!makeup&&!parcelHasVerifiedSource(impl_->db,*row.delivery))return Status::Conflict;
            if (inventoryReviewPending(impl_->db,row.delivery->playerUuid))return Status::Busy;
        }
        Statement update(impl_->db,
                         "UPDATE delivery_requests SET status='delivering',"
                         "attemptCount=attemptCount+1,updatedAtMs=? WHERE id=? AND "
                         "status='pending' AND (?3<0 OR attemptCount=?3) AND attemptCount<?4");
        update.number(1, nowMs);
        update.number(2, id);
        update.number(3,expectedAttempt.value_or(-1));
        update.number(4,std::numeric_limits<std::int64_t>::max());
        update.done();
        if (sqlite3_changes(impl_->db) != 1)
            return Status::Conflict;
        if(plan){
            Statement add(impl_->db,"INSERT INTO native_parcel_slot_plans(deliveryId,attempt,slot,beforeHash,afterHash) "
                "SELECT id,attemptCount,?,?,? FROM delivery_requests WHERE id=? AND status='delivering'");
            add.number(1,plan->slot);add.text(2,plan->beforeHash);add.text(3,plan->afterHash);add.number(4,id);
            add.done();
            if(sqlite3_changes(impl_->db)!=1)return Status::Conflict;
        }
        if(makeup) {
            Statement enter(impl_->db,"INSERT INTO native_makeup_material_attempts VALUES(?,1,?,?)");
            enter.number(1,id);enter.text(2,makeup->admission);enter.number(3,makeup->admittedAt);enter.done();
        }
        tx.commit();
        return Status::Ok;
    } catch (const SqlError &e) {
        return sqlStatus(e);
    }
}

Status Commerce::completeDelivery(std::int64_t id, std::int64_t nowMs) {
    std::lock_guard lock(impl_->mutex);
    try {
        if (id <= 0 || nowMs < 0)
            return Status::Invalid;
        Transaction tx(impl_->db);
        const auto row=delivery(id);
        if (!row.delivery)return row.status;
        if (isNativeParcel(row.delivery->source,row.delivery->nbt))return Status::Conflict;
        Statement update(impl_->db,
                         "UPDATE delivery_requests SET status='delivered',updatedAtMs=? WHERE "
                         "id=? AND status='delivering'");
        update.number(1, nowMs);
        update.number(2, id);
        update.done();
        if (sqlite3_changes(impl_->db) != 1)
            return Status::Conflict;
        tx.commit();
        return Status::Ok;
    } catch (const SqlError &e) {
        return sqlStatus(e);
    }
}

Status Commerce::failDelivery(std::int64_t id, std::string_view error, std::int64_t nowMs) {
    std::lock_guard lock(impl_->mutex);
    try {
        if (id <= 0 || !textValid(error, 512) || nowMs < 0)
            return Status::Invalid;
        Transaction tx(impl_->db);
        Statement update(impl_->db,
                         "UPDATE delivery_requests SET status='reconciling',lastError=?,"
                         "updatedAtMs=? WHERE id=? AND status='delivering'");
        update.text(1, error);
        update.number(2, nowMs);
        update.number(3, id);
        update.done();
        if (sqlite3_changes(impl_->db) != 1)
            return Status::Conflict;
        tx.commit();
        return Status::Ok;
    } catch (const SqlError &e) {
        return sqlStatus(e);
    }
}

Status Commerce::recordCoreEvent(std::uint64_t eventId, std::string_view receiptId,
                                 std::int64_t nowMs) {
    std::lock_guard lock(impl_->mutex);
    if (!eventId || eventId > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()) ||
        receiptId.size() != 32 || receiptId.find_first_not_of("0123456789abcdef") != std::string_view::npos ||
        receiptId.find_first_not_of('0') == std::string_view::npos || nowMs < 0)
        return Status::Invalid;
    // Never acknowledge an event whose effect is still in an outer settlement transaction.
    if (!sqlite3_get_autocommit(impl_->db))
        return Status::Busy;
    try {
        Transaction tx(impl_->db);
        Statement add(impl_->db, "INSERT INTO commerce_events(eventId,receiptId,recordedAtMs) "
                                 "VALUES(?,?,?) ON CONFLICT(eventId) DO NOTHING");
        add.number(1, static_cast<std::int64_t>(eventId));
        add.text(2, receiptId);
        add.number(3, nowMs);
        add.done();
        if (sqlite3_changes(impl_->db) == 0) {
            Statement old(impl_->db, "SELECT receiptId FROM commerce_events WHERE eventId=?");
            old.number(1, static_cast<std::int64_t>(eventId));
            if (!old.row() || old.string(0) != receiptId)
                return Status::Conflict;
        }
        tx.commit();
        return Status::Ok;
    } catch (const SqlError &e) {
        return sqlStatus(e);
    }
}

namespace {
std::string streakPackageSource(std::string_view order,std::uint32_t line) {
    return std::string(streakPackagePrefix)+std::string(order)+":"+std::to_string(line);
}
std::string streakPackageInstruction(std::int64_t quantity) {
    return std::string(streakPackagePrefix)+std::to_string(quantity);
}
bool validStreakPackage(const EcStreakPackageRequest& q,std::int64_t now) {
    using namespace eternal::sdk;
    return q.struct_size==sizeof(q)&&q.struct_version==EC_STREAK_PACKAGE_VERSION&&
        streakMaterialOriginalValid(q.original,now)&&(q.original.tier==3||q.original.tier==7)&&
        streakMaterialId(q.order_id)&&streakMaterialHex({q.original_policy_digest,64},64);
}
}
Status Commerce::canStageStreakPackage(const ElStreakMaterialOriginal& o,std::int64_t now) const {
    using namespace eternal::sdk;
    if(!streakMaterialOriginalValid(o,now)||(o.tier!=3&&o.tier!=7))return Status::Invalid;
    const auto player=streakMaterialKey(o.player_id);
    std::lock_guard lock(impl_->mutex);
    try {
        Statement prior(impl_->db,"SELECT 1 FROM native_streak_packages WHERE player=? AND calendarMonth=? AND tier=?");
        prior.text(1,player);prior.number(2,o.calendar_month);prior.number(3,o.tier);
        if(prior.row())return Status::Conflict; // known original; never fresh, including one-sided restore
        return inventoryReviewPending(impl_->db,player)?Status::Busy:Status::Ok;
    }catch(const SqlError& e){return sqlStatus(e);}
}

Status Commerce::stageStreakPackage(const EcStreakPackageRequest& q,const EcStreakMaterialPolicyProof& policy,
    std::span<const EcStreakPackageLine> plans,std::int64_t now,EcStreakPackageResult& out) {
    using namespace eternal::sdk;
    const auto& o=q.original;
    const std::string_view digest(q.original_policy_digest,64);
    if(!validStreakPackage(q,now)||!sameStreakMaterialOriginal(o,policy.original)||
       digest!=std::string_view(policy.original_policy_digest,64)||plans.empty()||
       plans.size()>EC_STREAK_MATERIAL_MAX_STACKS||plans.size()!=policy.stack_count||policy.page_count||
       policy.approved_at_unix_ms>now)return Status::Invalid;
    std::array<std::string,EC_STREAK_MATERIAL_MAX_STACKS> afterHashes;
    const auto before=detail::sha256(parcelEmptySlotCanonical);
    std::uint64_t occupied{};
    for(std::size_t i=0;i<plans.size();++i) {
        const auto& p=plans[i];const auto& expected=p.expected_saved_stack;
        if(p.slot>=36||p.reserved||!expected.data||expected.reserved||!expected.length||expected.length>8192||
           !canonicalStack({expected.data,expected.length})||(occupied&(UINT64_C(1)<<p.slot)))return Status::Invalid;
        occupied|=UINT64_C(1)<<p.slot;
        afterHashes[i]=detail::sha256({expected.data,expected.length});
        if(afterHashes[i]==before)return Status::Invalid;
    }
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;
        if(!sqlite3_get_autocommit(db))return Status::Conflict;
        Transaction tx(db);
        const auto player=streakMaterialKey(o.player_id),world=streakMaterialKey(o.world_instance),
            original=streakMaterialKey(o.origin_id),order=streakMaterialKey(q.order_id);
        {
            Statement prior(db,"SELECT 1 FROM native_streak_packages WHERE player=? AND calendarMonth=? AND tier=?");
            prior.text(1,player);prior.number(2,o.calendar_month);prior.number(3,o.tier);
            if(prior.row())return Status::Conflict; // only a fresh stage can ever write
        }
        if(inventoryReviewPending(db,player))return Status::Busy;
        Statement group(db,"INSERT INTO native_streak_packages VALUES(?,?,?,?,?,?,?,?,?,?,?,?)");
        group.text(1,player);group.number(2,o.calendar_month);group.number(3,o.tier);group.text(4,world);
        group.text(5,original);group.number(6,o.origin_kind);group.number(7,o.trigger_day);group.number(8,o.earned_at_unix_ms);
        group.text(9,order);group.text(10,digest);group.number(11,now);group.number(12,static_cast<std::int64_t>(plans.size()));
        group.done();
        EcStreakPackageResult ready{sizeof(ready),EC_STREAK_PACKAGE_VERSION,
            static_cast<std::uint32_t>(plans.size()),0,q.order_id,now,{},{}};
        std::copy(digest.begin(),digest.end(),ready.original_policy_digest);
        std::string_view last;
        for(std::uint32_t i=0;i<plans.size();++i) {
            const auto& item=policy.stacks[i];
            const auto end=std::find(std::begin(item.item),std::end(item.item),'\0');
            const std::string_view name(item.item,static_cast<std::size_t>(end-std::begin(item.item)));
            if(end==std::end(item.item)||item.reserved||!item.quantity||item.quantity>64||name<=last||
               std::find(streakMaterialVanilla.begin(),streakMaterialVanilla.end(),name)==streakMaterialVanilla.end())
                return Status::Invalid;
            last=name;
            Statement create(db,R"SQL(INSERT INTO delivery_requests
(playerUuid,item,nbt,source,status,attemptCount,createdAtMs,updatedAtMs,lastError)
VALUES(?,?,?,?,'reconciling',1,?,?,'Original streak package slot reserved; saved player data not verified'))SQL");
            create.text(1,player);create.text(2,name);create.text(3,streakPackageInstruction(item.quantity));
            create.text(4,streakPackageSource(order,i));create.number(5,now);create.number(6,now);create.done();
            const auto id=sqlite3_last_insert_rowid(db);if(id<=0)return Status::StorageError;
            Statement plan(db,"INSERT INTO native_parcel_slot_plans VALUES(?,1,?,?,?)");
            plan.number(1,id);plan.number(2,plans[i].slot);plan.text(3,before);plan.text(4,afterHashes[i]);plan.done();
            Statement line(db,"INSERT INTO native_streak_package_lines VALUES(?,?,?,?,?,?)");
            line.text(1,order);line.number(2,i);line.number(3,id);line.number(4,item.quantity);
            line.number(5,plans[i].slot);line.text(6,afterHashes[i]);line.done();
            ready.delivery_ids[i]=id;
        }
        tx.commit();out=ready;return Status::Ok;
    }catch(const SqlError& e){return sqlStatus(e);}
}

Status Commerce::readStreakPackage(const EcStreakPackageRequest& q,std::int64_t now,EcStreakPackageResult& out) const {
    using namespace eternal::sdk;
    if(!validStreakPackage(q,now))return Status::Invalid;
    const auto& o=q.original;
    const auto player=streakMaterialKey(o.player_id),world=streakMaterialKey(o.world_instance),
        original=streakMaterialKey(o.origin_id),order=streakMaterialKey(q.order_id);
    const std::string_view digest(q.original_policy_digest,64);
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;
        Statement group(db,R"SQL(SELECT world,origin,originKind,triggerDay,earnedAt,orderId,policyDigest,preparedAt,lineCount
FROM native_streak_packages WHERE player=? AND calendarMonth=? AND tier=?)SQL");
        group.text(1,player);group.number(2,o.calendar_month);group.number(3,o.tier);
        if(!group.row())return Status::NotFound;
        const auto prepared=group.integer(7),count=group.integer(8);
        if(group.string(0)!=world||group.string(1)!=original||group.integer(2)!=o.origin_kind||
           group.integer(3)!=o.trigger_day||group.integer(4)!=o.earned_at_unix_ms||group.string(5)!=order||
           group.string(6)!=digest||prepared<o.earned_at_unix_ms||prepared>now||
           count<1||count>EC_STREAK_MATERIAL_MAX_STACKS)return Status::Conflict;
        EcStreakPackageResult receipt{sizeof(receipt),EC_STREAK_PACKAGE_VERSION,
            static_cast<std::uint32_t>(count),0,q.order_id,prepared,{},{}};
        std::copy(digest.begin(),digest.end(),receipt.original_policy_digest);
        Statement rows(db,R"SQL(
SELECT l.line,d.id,d.playerUuid,d.item,d.nbt,d.source,d.status,d.attemptCount,d.createdAtMs,d.updatedAtMs,
       l.quantity,l.slot,l.afterHash,p.slot,p.beforeHash,p.afterHash,v.decision,v.reviewedAtMs,
       v.reviewer,v.requestId,v.evidenceRef,b.attemptHash,b.evidenceRef,b.intakeReference IS NULL
 FROM native_streak_package_lines l JOIN delivery_requests d ON d.id=l.deliveryId
 JOIN native_parcel_slot_plans p ON p.deliveryId=d.id AND p.attempt=1
 LEFT JOIN native_parcel_save_reviews v ON v.deliveryId=d.id AND v.attempt=1
 LEFT JOIN native_save_proof_bindings b ON b.deliveryId=d.id AND b.attempt=1
 WHERE l.orderId=? ORDER BY l.line
)SQL");
        rows.text(1,order);
        const auto empty=detail::sha256(parcelEmptySlotCanonical);
        std::string last,proofInput="streak-package-saved-v1:"+order+":"+std::string(digest)+
            ":"+std::to_string(prepared)+":"+std::to_string(count);
        std::uint32_t i=0;
        while(rows.row()) {
            const auto id=rows.integer(1),quantity=rows.integer(10),slot=rows.integer(11),updated=rows.integer(9);
            const auto item=rows.string(3),payload=rows.string(4),source=rows.string(5),state=rows.string(6),
                after=rows.string(12),decision=rows.string(16);
            if(i>=receipt.stack_count||rows.integer(0)!=i||id<=0||rows.string(2)!=player||rows.integer(7)!=1||
               rows.integer(8)!=prepared||updated<prepared||updated>now||item<=last||
               std::find(streakMaterialVanilla.begin(),streakMaterialVanilla.end(),item)==streakMaterialVanilla.end()||
               quantity<1||quantity>64||payload!=streakPackageInstruction(quantity)||source!=streakPackageSource(order,i)||
               slot<0||slot>=36||slot!=rows.integer(13)||rows.string(14)!=empty||rows.string(15)!=after||
               !streakMaterialHex(after,64)||after==empty)return Status::Conflict;
            last=item;
            if(decision=="delivered"||decision=="not-delivered") {
                CustodyAuditDetail audit{Status::Ok,std::to_string(id),item,"uncertain",detail::sha256(payload),
                    1,slot,quantity,prepared};
                audit.beforeHash=empty;audit.afterHash=after;audit.sourceWorld=world;
                if(rows.integer(17)!=updated||!acquisitionProofId(rows.string(18))||!acquisitionProofId(rows.string(19))||
                   !saveEvidenceValid(rows.string(20))||rows.string(20)!=rows.string(22)||!rows.integer(23)||
                   rows.string(21)!=auditAttemptHash(CustodyAuditKind::Parcel,audit,player,source,prepared))
                    return Status::Conflict;
                if(decision=="delivered"){
                    if(state!="delivered")return Status::Conflict;
                    for(const auto field:{0,1,17,18,19,20,21}){
                        const auto value=rows.string(field);
                        proofInput+=":"+std::to_string(value.size())+":"+value;
                    }
                    ++receipt.saved_count;
                } else if(state!="reconciling")return Status::Conflict;
            } else if(!decision.empty()||state!="reconciling"||updated!=prepared)return Status::Conflict;
            receipt.delivery_ids[i++]=id;
        }
        if(i!=receipt.stack_count)return Status::Conflict;
        if(receipt.saved_count==receipt.stack_count){
            const auto digest=detail::sha256(proofInput);
            std::copy(digest.begin(),digest.end(),receipt.saved_proof_digest);
        }
        out=receipt;return Status::Ok;
    }catch(const SqlError& e){return sqlStatus(e);}
}

Status Commerce::recoverInterruptedDeliveries(std::int64_t nowMs) {
    std::lock_guard lock(impl_->mutex);
    if (nowMs < 0)
        return Status::Invalid;
    try {
        Statement update(impl_->db, "UPDATE delivery_requests SET status='reconciling',"
                                    "lastError='Interrupted inventory handoff; check before retry',"
                                    "updatedAtMs=? WHERE status='delivering'");
        update.number(1, nowMs);
        update.done();
        return Status::Ok;
    } catch (const SqlError &e) {
        return sqlStatus(e);
    }
}

Status Commerce::reviewDelivery(std::int64_t id, std::int64_t attempt, DeliveryReview decision,
                                std::string_view reviewer, std::string_view requestId,
                                std::int64_t nowMs,std::string_view evidenceRef,
                                std::string_view attemptHash) {
    std::lock_guard lock(impl_->mutex);
    if (id <= 0 || attempt <= 0 || nowMs < 0 || !textValid(reviewer, 64) ||
        !textValid(requestId, 64) ||
        (decision != DeliveryReview::Delivered && decision != DeliveryReview::NotDelivered))
        return Status::Invalid;
    const bool received = decision == DeliveryReview::Delivered;
    const auto *label = received ? "delivered" : "not-delivered";
    try {
        Transaction tx(impl_->db);
        const auto row=delivery(id);
        if (!row.delivery)return row.status;
        const bool native=isNativeParcel(row.delivery->source,row.delivery->nbt);
        if ((native&&!saveEvidenceValid(evidenceRef))||
            (!attemptHash.empty()&&(!native||!attemptHashValid(attemptHash))))return Status::Invalid;
        Statement prior(impl_->db,native
            ? "SELECT v.deliveryId,v.attempt,v.decision,v.evidenceRef,coalesce(b.attemptHash,'') "
              "FROM native_parcel_save_reviews v LEFT JOIN native_save_proof_bindings b "
              "ON b.deliveryId=v.deliveryId AND b.attempt=v.attempt WHERE v.reviewer=? AND v.requestId=?"
            : "SELECT deliveryId,attempt,decision,'','' FROM delivery_reviews WHERE reviewer=? AND requestId=?");
        prior.text(1,reviewer);prior.text(2,requestId);
        if (prior.row())
            return prior.integer(0)==id && prior.integer(1)==attempt && prior.string(2)==label &&
                   (!native||(prior.string(3)==evidenceRef&&prior.string(4)==attemptHash))?Status::Ok:Status::Conflict;
        std::optional<CustodyAuditDetail> materialSeal,encounterSeal,makeupSeal;
        std::string materialSealDigest,encounterSealDigest,makeupSealDigest;
        if(native){
            if(!attemptHashValid(attemptHash))return Status::Invalid;
            const auto current=parcelAuditDetail(id,attempt);
            if(current.status!=Status::Ok)return current.status;
            if(nowMs<current.loggedAtMs||current.attemptHash!=attemptHash)return Status::Conflict;
            if(received&&row.delivery->source.starts_with(checkinPrefix)){
                const auto origin=materialOrigin(impl_->db,*row.delivery);
                if(!origin||!materialAuditFits(*origin,*row.delivery,current)||
                   !acquisitionProofId(reviewer)||!acquisitionProofId(requestId))return Status::Conflict;
                materialSealDigest=materialSavedDigest(*origin,current,nowMs,reviewer,requestId,evidenceRef);
                materialSeal=current;
            }
            if(received&&row.delivery->source.starts_with(encounterPrefix)){
                const auto origin=encounterOrigin(impl_->db,*row.delivery);
                if(!origin||!encounterAuditFits(*origin,*row.delivery,current)||
                   !acquisitionProofId(reviewer)||!acquisitionProofId(requestId))return Status::Conflict;
                encounterSealDigest=encounterSavedDigest(*origin,current,nowMs,reviewer,requestId,evidenceRef);
                encounterSeal=current;
            }
            if(row.delivery->source.starts_with(makeupPrefix)){
                const auto origin=makeupMaterialOrigin(impl_->db,*row.delivery);
                if(!origin||!makeupMaterialAuditFits(*origin,*row.delivery,current)||
                   !acquisitionProofId(reviewer)||!acquisitionProofId(requestId))return Status::Conflict;
                if(received){
                    makeupSealDigest=makeupSavedDigest(*origin,current,nowMs,reviewer,requestId,evidenceRef);
                    makeupSeal=current;
                }
            }
            const auto binding=bindNativeSaveProof(impl_->db,evidenceRef,attemptHash,{},id,attempt);
            if(binding!=Status::Ok)return binding;
        }
        // Compare attempt as well as state. An old review must never requeue a later handoff.
        Statement update(impl_->db, "UPDATE delivery_requests SET status=?,updatedAtMs=? "
                                    "WHERE id=? AND attemptCount=? AND status='reconciling' "
                                    "AND source NOT IN ('consignment','outbox') "
                                    "AND source NOT GLOB 'outbox:*'");
        update.text(1,received?"delivered":(row.delivery->source.starts_with(makeupPrefix)||row.delivery->source.starts_with(streakPackagePrefix))?"reconciling":"pending");
        update.number(2, nowMs);
        update.number(3, id);
        update.number(4, attempt);
        update.done();
        if (sqlite3_changes(impl_->db) != 1)
            return Status::Conflict;
        Statement log(impl_->db,native
            ? "INSERT INTO native_parcel_save_reviews(deliveryId,attempt,reviewer,requestId,decision,reviewedAtMs,evidenceRef) "
              "VALUES(?,?,?,?,?,?,?)"
            : "INSERT INTO delivery_reviews(deliveryId,attempt,reviewer,requestId,decision,reviewedAtMs) VALUES(?,?,?,?,?,?)");
        log.number(1,id);log.number(2,attempt);log.text(3,reviewer);log.text(4,requestId);
        log.text(5,label);log.number(6,nowMs);
        if(native)log.text(7,evidenceRef);
        log.done();
        if(materialSeal){
            Statement seal(impl_->db,"INSERT INTO native_checkin_material_saved_proofs "
                "(deliveryId,attempt,observedAtMs,observation,reviewedAtMs,proofDigest) VALUES(?,?,?,?,?,?)");
            seal.number(1,id);seal.number(2,attempt);seal.number(3,materialSeal->loggedAtMs);
            seal.text(4,materialSeal->observation);seal.number(5,nowMs);seal.text(6,materialSealDigest);seal.done();
        }
        if(encounterSeal){
            Statement seal(impl_->db,"INSERT INTO native_encounter_item_saved_proofs "
                "(deliveryId,attempt,observedAtMs,observation,reviewedAtMs,proofDigest) VALUES(?,?,?,?,?,?)");
            seal.number(1,id);seal.number(2,attempt);seal.number(3,encounterSeal->loggedAtMs);
            seal.text(4,encounterSeal->observation);seal.number(5,nowMs);seal.text(6,encounterSealDigest);seal.done();
        }
        if(makeupSeal){
            Statement seal(impl_->db,"INSERT INTO native_makeup_material_saved VALUES(?,1,?,?,?,?)");
            seal.number(1,id);seal.number(2,makeupSeal->loggedAtMs);seal.text(3,makeupSeal->observation);
            seal.number(4,nowMs);seal.text(5,makeupSealDigest);seal.done();
        }
        tx.commit();
        return Status::Ok;
    } catch (const SqlError &e) {
        return sqlStatus(e);
    }
}

std::vector<Delivery> Commerce::pendingDeliveries(std::size_t limit) const {
    std::lock_guard lock(impl_->mutex);
    if (limit == 0 || limit > 1000)
        throw std::invalid_argument("Delivery limit must be 1..1000");
    std::vector<Delivery> result;
    Statement q(impl_->db,
                "SELECT id,playerUuid,item,nbt,source,status,attemptCount,createdAtMs,"
                "updatedAtMs,lastError FROM delivery_requests WHERE status='pending' ORDER BY "
                "id LIMIT ?");
    q.number(1, static_cast<std::int64_t>(limit));
    while (q.row())
        result.push_back(Delivery{q.integer(0), q.string(1), q.string(2), q.string(3), q.string(4),
                                  q.string(5), q.integer(6), q.integer(7), q.integer(8),
                                  q.string(9)});
    return result;
}

std::vector<Delivery> Commerce::reconcilingDeliveries(std::size_t limit,
                                                     bool includeQuarantine) const {
    std::lock_guard lock(impl_->mutex);
    if (limit == 0 || limit > 1000)
        throw std::invalid_argument("Delivery limit must be 1..1000");
    std::vector<Delivery> result;
    Statement q(impl_->db,
                "SELECT id,playerUuid,item,nbt,source,status,attemptCount,createdAtMs,"
                "updatedAtMs,lastError FROM delivery_requests WHERE status='reconciling' "
                "AND (? OR (attemptCount>0 AND source NOT IN ('consignment','outbox') "
                "AND source NOT GLOB 'outbox:*')) ORDER BY id LIMIT ?");
    q.number(1, includeQuarantine ? 1 : 0);
    q.number(2, static_cast<std::int64_t>(limit));
    while (q.row())
        result.push_back(Delivery{q.integer(0), q.string(1), q.string(2), q.string(3), q.string(4),
                                  q.string(5), q.integer(6), q.integer(7), q.integer(8),
                                  q.string(9)});
    return result;
}

} // namespace eternal::commerce
