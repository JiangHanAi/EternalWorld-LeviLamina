#include "Life.hpp"
#include "EternalSDK/Life/checkin_economy.hpp"
#include "EternalSDK/Life/native_streak15_close_abi.h"
#include "EternalSDK/Life/native_streak_package_xp_abi.h"
#include "EternalSDK/Life/checkin_material.hpp"
#include "EternalSDK/Life/paid_titles.hpp"
#include "EternalSDK/Content/commission_rewards_abi.h"
#include "EternalSDK/Content/commissions_abi.h"
#include "CommissionAllClearSchema.hpp"
#include "MakeupDrawV1.hpp"
#include "MakeupXpSchema.hpp"
#include "MakeupStartSchema.hpp"
#include "MakeupCloseSchema.hpp"
#include "Schema.hpp"
#include "HistoricalMakeupMaterialSchema.hpp"
#include "StreakMilestoneSchema.hpp"
#include "StreakPackageSchema.hpp"
#include "StreakBundleLifecycleSchema.hpp"
#include "Streak15XpSchema.hpp"
#include "Streak15CloseSchema.hpp"
#include "StreakPackageXpSchema.hpp"
#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <limits>
#include <mutex>
#include <random>
#include <sqlite3.h>
#include <stdexcept>
#include <utility>
#include <unordered_map>
#include <unordered_set>

namespace eternal::life {
namespace {
using I = std::int64_t;
constexpr I cutoffOffset = 4 * 3600000; // UTC+08:00 then subtract the local 04:00 reset.
constexpr I maxTime = 253402271999999LL;
constexpr I maxCounter = std::numeric_limits<I>::max();
constexpr I appId = 1163349068;
constexpr int busyTimeoutMs = 250;
bool validTime(I now) { return now >= 3 * msPerDay && now <= maxTime; }
bool hexKey(std::string_view key) {
    if (key.size() != 32 || key == "00000000000000000000000000000000") return false;
    for (auto c : key) if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    return true;
}
std::string randomHex(std::random_device& random) {
    std::uniform_int_distribution<unsigned> nibble(0,15);
    constexpr char hex[]="0123456789abcdef";
    std::string id(32,'0');
    for(char& c:id) c=hex[nibble(random)];
    return id;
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
    void bindNull(int pos) { check(db,sqlite3_bind_null(stmt,pos)); }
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
bool starterEligible(sqlite3* db,std::string_view player,std::string_view receipt,I now) {
    Statement eligible(db,R"SQL(
SELECT 1 FROM starterPlans s JOIN profiles p ON p.player=s.player
 JOIN starterClaims c ON c.player=s.player AND c.planVersion=s.planVersion
 WHERE s.player=? AND c.receipt=? AND s.planVersion=1 AND s.coinMinor=30000 AND s.handbook=1
 AND s.bread=8 AND s.torches=16 AND s.woodenSword=1 AND s.leatherBoots=1
 AND s.requestedAt>=259200000 AND s.requestedAt<=p.welcomeAt AND p.welcomeAt<=c.submittedAt
 AND c.submittedAt<=?
)SQL");
    eligible.bind(1,player);eligible.bind(2,receipt);eligible.bind(3,now);
    return eligible.row();
}
bool attachStarterHandbook(sqlite3* db,std::string_view player,std::string_view receipt,I now) {
    if(!starterEligible(db,player,receipt,now))return false;
    Statement bind(db,"INSERT INTO starterHandbooks(player,claimReceipt,edition,issuedAt) VALUES(?,?,1,?) "
                      "ON CONFLICT(player) DO NOTHING");
    bind.bind(1,player);bind.bind(2,receipt);bind.bind(3,now);bind.done();
    return true;
}
StarterClaim starterRecord(sqlite3* db,std::string_view player,I now) {
    Statement q(db,"SELECT s.requestedAt,COALESCE(p.welcomeAt,0),c.receipt,c.submittedAt,l.coreReceipt IS NOT NULL,"
                   "h.edition,h.issuedAt "
                   "FROM starterPlans s JOIN profiles p ON p.player=s.player "
                   "LEFT JOIN starterClaims c ON c.player=s.player AND c.planVersion=s.planVersion "
                   "LEFT JOIN starterSilverLinks l ON l.player=c.player "
                   "LEFT JOIN starterHandbooks h ON h.player=c.player AND h.claimReceipt=c.receipt WHERE s.player=?");
    q.bind(1,player);
    if (!q.row()) return {Status::Ok,StarterState::Unverified};
    auto receipt=q.string(2);
    if (!receipt.empty()) {
        if (!hexKey(receipt)) throw std::runtime_error("Invalid starter claim receipt");
        const bool issued=q.integer(5)==1 && q.integer(6)>=q.integer(3) && q.integer(6)<=now;
        return {Status::Ok,StarterState::AwaitingSettlement,std::move(receipt),q.integer(3),q.integer(4)!=0,issued};
    }
    const auto welcome=q.integer(1);
    if (q.integer(0)>now || welcome>now) return {Status::Conflict};
    return {Status::Ok,welcome?StarterState::Ready:StarterState::GuideRequired};
}
constexpr const auto& drops=eternal::sdk::checkinV1Drops;
static_assert(eternal::sdk::checkinV1Reputation==10); // v1 SQL reputation is fixed.
bool ordinaryCheckinEligible(sqlite3* db,std::string_view player,I day,I now) {
    Statement q(db,"SELECT requestedAt,coinMinor,xp,reputation,item,itemCount,extraCoinMinor FROM checkins "
                   "WHERE player=? AND day=? AND settledAt IS NULL");
    q.bind(1,player); q.bind(2,day);
    if (!q.row() || q.integer(0)>now || shanghaiCycle(q.integer(0)).day!=day) return false;
    const auto coin=q.integer(1);
    if (coin<8000 || coin>16000 || coin%100 || q.integer(2)<60 || q.integer(2)>120 || q.integer(3)!=10)
        return false;
    const auto item=q.string(4);
    const auto count=q.integer(5),extra=q.integer(6);
    const auto rule=std::find_if(drops.begin(),drops.end(),[&](const auto& drop){return drop.id==item;});
    if (rule==drops.end()) return false;
    if (item.empty()) return count==1 && extra%100==0 && extra>=100*rule->min && extra<=100*rule->max;
    return !extra && count>=rule->min && count<=rule->max;
}
std::string checkinReceipt(sqlite3* db,std::string_view player,I day) {
    Statement q(db,"SELECT receipt FROM checkinClaims WHERE player=? AND day=?");
    q.bind(1,player); q.bind(2,day);
    if (!q.row()) return {};
    auto receipt=q.string(0);
    if (!hexKey(receipt)) throw std::runtime_error("Invalid check-in claim receipt");
    return receipt;
}
struct LedgerRow {
    CheckinLedgerPlan plan{Status::Ok};
    std::string world,coreReceipt;
    I boundAt{}, completedAt{}, submittedAt{};
    bool settled{};
};
LedgerRow checkinLedgerRow(sqlite3* db,std::string_view player,std::string_view receipt) {
    Statement q(db,
        "SELECT c.day,c.coinMinor,c.extraCoinMinor,c.reputation,c.submittedAt,"
        "s.settledAt IS NOT NULL,a.world,a.boundAt,a.coreReceipt,a.completedAt "
        "FROM checkinClaims c JOIN checkins s ON s.player=c.player AND s.day=c.day "
        "JOIN checkinSettlementLegs l ON l.player=c.player AND l.day=c.day AND l.kind=1 "
        "LEFT JOIN checkinCoreLedger a ON a.player=c.player AND a.day=c.day "
        "WHERE c.player=? AND c.receipt=? AND c.planVersion=1 AND l.intentKey='life.checkin.v1/'||c.receipt||'/ledger' "
        "AND l.coinMinor=c.coinMinor+c.extraCoinMinor AND l.reputation=c.reputation "
        "AND c.requestedAt=s.requestedAt AND c.coinMinor=s.coinMinor AND c.extraCoinMinor=s.extraCoinMinor "
        "AND c.reputation=s.reputation AND c.xp=s.xp AND c.item=s.item AND c.itemCount=s.itemCount "
        "AND ((c.item='' AND c.itemCount=1 AND c.extraCoinMinor BETWEEN 5000 AND 10000) "
        "OR (c.item<>'' AND c.extraCoinMinor=0)) AND c.coinMinor%100=0 AND c.extraCoinMinor%100=0 "
        "AND (c.requestedAt+14400000)/86400000=c.day AND (c.submittedAt+14400000)/86400000=c.day");
    q.bind(1,player); q.bind(2,receipt);
    if (!q.row()) return {};
    return {{Status::Ok,true,q.integer(0),q.integer(1),q.integer(2),q.integer(3)},
             q.string(6),q.string(8),q.integer(7),q.integer(9),q.integer(4),q.integer(5)!=0};
}
I shanghaiCalendarMonth(I now);
I milestoneMonthStart(I now) {
    using namespace std::chrono;
    const year_month_day civil{sys_days{days{(now+8*3600000)/msPerDay}}};
    return duration_cast<milliseconds>(sys_days{civil.year()/civil.month()/day{1}}.time_since_epoch()).count()-8*3600000;
}
struct MilestoneTerms {I days,coinMinor,xp,reputation;StreakParcel parcel;};
constexpr std::array<MilestoneTerms,4> streakTerms{{
    {3,10000,100,0,StreakParcel::BasicSupplies},
    {7,30000,250,20,StreakParcel::BetterSupplies},
    {15,60000,500,50,StreakParcel::None},
    {30,120000,1000,100,StreakParcel::MonthlyInvitation}
}};
constexpr I milestoneMax=30;
constexpr unsigned allMilestones=(1u<<streakTerms.size())-1;
unsigned crossed(I left,I right) {
    unsigned result=0;
    for (std::size_t i=0;i<streakTerms.size();++i) {
        const auto t=streakTerms[i].days;
        if (left<t&&right<t&&left+right+1>=t) result|=1u<<i;
    }
    return result;
}
struct StreakDayProof {
    I day{},closedAt{};
    std::string ordinary,makeup;
};
bool exactMilestoneDay(const StreakDayProof& fact) {
    return validTime(fact.closedAt)&&fact.day>=0&&fact.day<=shanghaiCycle(fact.closedAt).day&&
        (fact.ordinary.empty()?hexKey(fact.makeup):hexKey(fact.ordinary)&&fact.makeup.empty());
}
// A deployment never materializes old entitlements. However, a prior crossing
// in this same civil month still excludes the matching threshold, even if that
// historical event was closed before this version was installed.
unsigned previouslyCrossedThisMonth(sqlite3* db,std::string_view player,
        const StreakDayProof& added,I monthStart) {
    Statement uncertain(db,R"SQL(
SELECT 1 FROM checkins c WHERE c.player=?1 AND c.settledAt>=?2
 AND NOT EXISTS(SELECT 1 FROM lifeMilestoneDayProofs p
                WHERE p.player=c.player AND p.serviceDay=c.day AND p.ordinaryReceipt IS NOT NULL)
 LIMIT 1
)SQL");
    uncertain.bind(1,player);uncertain.bind(2,monthStart);
    if (uncertain.row()) return allMilestones;
    Statement days(db,R"SQL(
SELECT serviceDay,closedAt,ordinaryReceipt,makeupReservation,world FROM lifeMilestoneDayProofs
 WHERE player=?1 AND NOT(serviceDay=?2 AND ordinaryReceipt IS NULLIF(?3,'')
                                         AND makeupReservation IS NULLIF(?4,''))
 ORDER BY closedAt,serviceDay,world LIMIT 16385
)SQL");
    days.bind(1,player);days.bind(2,added.day);days.bind(3,added.ordinary);days.bind(4,added.makeup);
    std::unordered_map<std::string,std::unordered_map<I,I>> spans;
    std::unordered_set<I> seenServiceDays;
    unsigned mask=0;
    I lastMonthTime=-1;
    while (days.row()) {
        const StreakDayProof previous{days.integer(0),days.integer(1),days.string(2),days.string(3)};
        const auto world=days.string(4);
        if (!exactMilestoneDay(previous)||!hexKey(world)||previous.closedAt>added.closedAt||previous.day==added.day||
            !seenServiceDays.insert(previous.day).second||seenServiceDays.size()>16384)
            return allMilestones;
        if (previous.closedAt>=monthStart) {
            // Old receipts in separate transactions can have identical wall
            // times. Without immutable ordering there is no safe back-claim.
            if (previous.closedAt==lastMonthTime) return allMilestones;
            lastMonthTime=previous.closedAt;
        }
        auto& byDay=spans[world];
        const auto leftAt=byDay.find(previous.day-1),rightAt=byDay.find(previous.day+1);
        const auto left=leftAt==byDay.end()?0:leftAt->second;
        const auto right=rightAt==byDay.end()?0:rightAt->second;
        const auto length=left+1+right;
        byDay[previous.day]=length;
        byDay[previous.day-left]=length;
        byDay[previous.day+right]=length;
        if (previous.closedAt>=monthStart) mask|=crossed(left,right);
    }
    return mask;
}
void recognizeStreakMilestones(sqlite3* db,std::string_view player,std::string_view world,
        I day,std::string_view receipt,bool makeup,I now) {
    if (!hexKey(world)||!hexKey(receipt)||!validTime(now)) return;
    std::array<std::optional<StreakDayProof>,2*milestoneMax+1> nearby{};
    Statement run(db,R"SQL(
SELECT serviceDay,closedAt,ordinaryReceipt,makeupReservation FROM lifeMilestoneDayProofs
 WHERE player=? AND world=? AND serviceDay BETWEEN ? AND ? ORDER BY serviceDay
)SQL");
    run.bind(1,player);run.bind(2,world);run.bind(3,day-milestoneMax);run.bind(4,day+milestoneMax);
    while (run.row()) {
        StreakDayProof proof{run.integer(0),run.integer(1),run.string(2),run.string(3)};
        const auto index=proof.day-day+milestoneMax;
        if (index<0||index>=static_cast<I>(nearby.size())||!exactMilestoneDay(proof)||
            proof.closedAt>now||nearby[index]) return;
        nearby[index]=std::move(proof);
    }
    const auto& trigger=nearby[milestoneMax];
    if (!trigger||trigger->closedAt!=now||
        (makeup?(trigger->makeup!=receipt||!trigger->ordinary.empty()):
                (trigger->ordinary!=receipt||!trigger->makeup.empty()))) return;
    I left=0,right=0;
    while (left<milestoneMax&&nearby[milestoneMax-left-1]) ++left;
    while (right<milestoneMax&&nearby[milestoneMax+right+1]) ++right;
    auto eligible=crossed(left,right);
    if (!eligible) return;
    {
        Statement ambiguous(db,R"SQL(
SELECT 1 FROM checkins c WHERE c.player=?1 AND c.day IN (?2,?3) AND c.settledAt IS NOT NULL
 AND NOT EXISTS(SELECT 1 FROM lifeMilestoneDayProofs d
                WHERE d.player=c.player AND d.serviceDay=c.day AND d.ordinaryReceipt IS NOT NULL)
 LIMIT 1
)SQL");
        ambiguous.bind(1,player);ambiguous.bind(2,day-left-1);ambiguous.bind(3,day+right+1);
        if (ambiguous.row()) return;
    }
    const auto month=shanghaiCalendarMonth(now);
    if (!month) return;
    eligible&=~previouslyCrossedThisMonth(db,player,*trigger,milestoneMonthStart(now));
    if (!eligible) return;
    const auto bindOriginal=[](Statement& q,int column,const StreakDayProof& p) {
        if (p.ordinary.empty()) q.bindNull(column);else q.bind(column,p.ordinary);
        if (p.makeup.empty()) q.bindNull(column+1);else q.bind(column+1,p.makeup);
    };
    for (std::size_t i=0;i<streakTerms.size();++i) {
        if (!(eligible&(1u<<i))) continue;
        const auto& t=streakTerms[i];
        Statement entitlement(db,R"SQL(
INSERT INTO lifeStreakMilestoneEntitlements(player,calendarMonth,threshold,world,triggerDay,
 ordinaryReceipt,makeupReservation,earnedAt,leftDays,rightDays,coinMinor,xp,reputation,parcel)
 VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?) ON CONFLICT(player,calendarMonth,threshold) DO NOTHING
)SQL");
        entitlement.bind(1,player);entitlement.bind(2,month);entitlement.bind(3,t.days);
        entitlement.bind(4,world);entitlement.bind(5,day);bindOriginal(entitlement,6,*trigger);
        entitlement.bind(8,now);entitlement.bind(9,left);entitlement.bind(10,right);
        entitlement.bind(11,makeup?0:t.coinMinor);entitlement.bind(12,t.xp);
        entitlement.bind(13,t.reputation);entitlement.bind(14,static_cast<I>(t.parcel));entitlement.done();
        if (!sqlite3_changes(db)) continue;
        for (I offset=-left;offset<=right;++offset) {
            const auto& evidence=*nearby[milestoneMax+offset];
            Statement seal(db,R"SQL(
INSERT INTO lifeStreakMilestoneEvidence(player,calendarMonth,threshold,serviceDay,closedAt,
 ordinaryReceipt,makeupReservation) VALUES(?,?,?,?,?,?,?)
)SQL");
            seal.bind(1,player);seal.bind(2,month);seal.bind(3,t.days);
            seal.bind(4,evidence.day);seal.bind(5,evidence.closedAt);bindOriginal(seal,6,evidence);seal.done();
        }
    }
}
honorary::Title readEquippedTitle(sqlite3* db,std::string_view player) {
    // The foreign key requires a matching permanent Life entitlement.
    Statement q(db,"SELECT e.title FROM lifeHonoraryTitleEquipment e "
                   "JOIN lifeHonoraryTitleEntitlements t ON t.player=e.player AND t.title=e.title "
                   "WHERE e.player=?");
    q.bind(1,player);
    if(!q.row())return honorary::Title::Default;
    const auto title=static_cast<honorary::Title>(q.integer(0));
    if(!honorary::bit(title))throw std::runtime_error("Invalid equipped Life honorary title");
    return title;
}
PaidTitleAppearance readPaidAppearance(sqlite3* db,std::string_view player) {
    Statement q(db,"SELECT rank,world,original FROM lifePaidTitleEquipment WHERE player=?");
    q.bind(1,player);
    if(!q.row())return {Status::Ok};
    auto world=q.string(1),original=q.string(2);
    const auto code=q.integer(0);
    if(code<1||code>6||!hexKey(world)||!hexKey(original))return {Status::StorageError};
    return {Status::Ok,static_cast<std::uint32_t>(code),std::move(world),std::move(original)};
}
std::uint32_t persistedTitleMask(sqlite3* db,std::string_view player) {
    Statement q(db,"SELECT title FROM lifeHonoraryTitleEntitlements WHERE player=?");
    q.bind(1,player);
    std::uint32_t mask{};
    while(q.row())mask|=honorary::bit(static_cast<honorary::Title>(q.integer(0)));
    return mask;
}
std::uint32_t provenCheckinTitleMask(sqlite3* db,std::string_view player,I now,std::uint32_t wanted) {
    if(!wanted)return 0;
    Statement rows(db,"SELECT f.day FROM checkinOrdinaryFinalizations f "
        "JOIN checkins c ON c.player=f.player AND c.day=f.day AND c.settledAt=f.finalizedAt "
        "WHERE f.player=?1 AND f.day<=?2 AND f.finalizedAt<=?3 UNION "
        "SELECT m.missedDay FROM historicalMakeupFinalizations m "
        "WHERE m.player=?1 AND m.missedDay<=?2 AND m.completedAt<=?3 ORDER BY 1 DESC");
    rows.bind(1,player);rows.bind(2,shanghaiCycle(now).day);rows.bind(3,now);
    std::uint32_t found{};
    const auto streak=honorary::bit(honorary::Title::Streak);
    const auto lifetime=honorary::bit(honorary::Title::Lifetime);
    I previous=-1,run=0,count=0;
    while(rows.row()) {
        const auto day=rows.integer(0);
        run=day+1==previous?run+1:1;
        previous=day;
        ++count;
        if(run>=honorary::streakTarget)found|=streak;
        if(count>=honorary::lifetimeTarget)found|=lifetime;
        if((found&wanted)==wanted)break;
    }
    return found&wanted;
}

std::uint32_t provenTitleMask(sqlite3* db,std::string_view player,I now,std::uint32_t wanted) {
    const auto commission=honorary::bit(honorary::Title::Commission);
    auto found=provenCheckinTitleMask(db,player,now,wanted&~commission);
    if(wanted&commission) {
        // A finalization is immutable and unique per original order; the
        // frozen claim pins the authenticated owner and the original run.
        // Neither progress, a permit, nor a payout leg counts on its own.
        Statement q(db,"SELECT count(*) FROM (SELECT 1 FROM commission_reward_claims c "
            "JOIN commission_reward_finalizations f ON f.claimId=c.claimId "
            "WHERE c.player=? AND f.finalizedAt BETWEEN c.preparedAt AND ? LIMIT ?)");
        q.bind(1,player);q.bind(2,now);q.bind(3,honorary::commissionTarget);
        if(q.row()&&q.integer(0)==honorary::commissionTarget)found|=commission;
    }
    return found;
}

constexpr auto titleTable=[] {
    std::array<Title,1+paid_titles::catalog.size()> table{};
    table[0]={honorary::name(honorary::Title::Default),0,0};
    for(const auto& rank:paid_titles::catalog)
        table[rank.id]={rank.name,rank.reputation,rank.coinMinor};
    return table;
}();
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
            check(db, sqlite3_busy_timeout(db, busyTimeoutMs));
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
            } else if ((version < 1 || version > 38) || owner != appId) {
                throw std::runtime_error("Unsupported Life database schema");
            }
            if (version < 2) execute(db,detail::friendsSchema.data());
            if (version < 3) execute(db,detail::commissionSchema.data());
            if (version < 4) execute(db,detail::presenceSchema.data());
            if (version < 5) execute(db,detail::starterClaimSchema.data());
            if (version < 6) execute(db,detail::checkinClaimSchema.data());
            if (version < 7) execute(db,detail::checkinSettlementSchema.data());
            if (version < 8) execute(db,detail::checkinCoreLedgerSchema.data());
            if (version < 9) execute(db,detail::starterItemRouteSchema.data());
            if (version < 10) execute(db,detail::starterSilverSchema.data());
            if (version < 11) execute(db,detail::starterHandbookSchema.data());
            if (version < 12) execute(db,detail::checkinNativeXpSchema.data());
            if (version < 13) execute(db,detail::checkinMaterialSchema.data());
            if (version < 14) execute(db,detail::ordinaryFinalizationSchema.data());
            if (version < 15) execute(db,detail::commissionRewardSchema.data());
            if (version < 16) execute(db,detail::commissionNativeXpSchema.data());
            if (version < 17) execute(db,detail::commissionXpAdmissionSchema.data());
            if (version < 18) {
                execute(db,detail::commissionFinalizationSchema.data());
                if (scalar("SELECT count(*) FROM pragma_foreign_key_check"))
                    throw std::runtime_error("Invalid proof relationships in migrated Life database");
            }
            if (version < 19) execute(db,detail::nativeOrbXpSchema.data());
            if (version < 20) {
                execute(db,detail::commissionMatureWheatSchema.data());
                if (scalar("SELECT count(*) FROM pragma_foreign_key_check"))
                    throw std::runtime_error("Invalid mature wheat evidence relationships");
            }
            if (version < 21) execute(db,detail::honoraryTitleEquipmentSchema.data());
            if (version < 22) execute(db,detail::historicalMakeupSchema.data());
            if (version < 23) {
                execute(db,detail::commissionWalkingSchema.data());
                if (scalar("SELECT count(*) FROM pragma_foreign_key_check"))
                    throw std::runtime_error("Invalid Overworld walking evidence relationships");
            }
            if (version < 24) {
                execute(db,detail::commissionHonoraryTitleSchema.data());
                if (scalar("SELECT count(*) FROM pragma_foreign_key_check"))
                    throw std::runtime_error("Invalid migrated honorary title relationships");
            }
            if (version < 25) execute(db,detail::historicalMakeupDrawSchema.data());
            if (version < 26) {
                execute(db,detail::commissionNaturalIronSchema.data());
                if (scalar("SELECT count(*) FROM pragma_foreign_key_check"))
                    throw std::runtime_error("Invalid natural iron evidence relationships");
            }
            if (version < 27) {
                execute(db,detail::paidTitleEquipmentSchema.data());
                if (scalar("SELECT count(*) FROM pragma_foreign_key_check"))
                    throw std::runtime_error("Invalid paid title appearance relationships");
            }
            if (version < 28) {
                execute(db,detail::historicalMakeupXpSchema.data());
                if (scalar("SELECT count(*) FROM pragma_foreign_key_check"))
                    throw std::runtime_error("Invalid historical makeup XP proof relationships");
            }
            if (version < 29) {
                execute(db,detail::historicalMakeupMaterialSchema.data());
                if(scalar("SELECT count(*) FROM pragma_foreign_key_check"))
                    throw std::runtime_error("Invalid historical makeup material links");
            }
            if (version < 30) {
                execute(db,detail::historicalMakeupCloseSchema.data());
                if (scalar("SELECT count(*) FROM pragma_foreign_key_check"))
                    throw std::runtime_error("Invalid historical makeup finalization relationships");
            }
            if (version < 31) {
                execute(db,detail::historicalMakeupStartSchema.data());
                if (scalar("SELECT count(*) FROM pragma_foreign_key_check"))
                    throw std::runtime_error("Invalid historical makeup confirmation relationships");
            }
            if (version < 32) {
                execute(db,detail::streakMilestoneSchema.data());
                if (scalar("SELECT count(*) FROM pragma_foreign_key_check"))
                    throw std::runtime_error("Invalid check-in streak milestone proof relationships");
            }
            if (version < 33) {
                execute(db,detail::commissionAllClearSchema.data());
                if (scalar("SELECT count(*) FROM pragma_foreign_key_check"))
                    throw std::runtime_error("Invalid current-period commission all-clear proof relationships");
            }
            if (version < 34) {
                execute(db,detail::streak15XpSchema.data());
                if (scalar("SELECT count(*) FROM pragma_foreign_key_check"))
                    throw std::runtime_error("Invalid streak15 XP original proof relationships");
            }
            if (version < 35) {
                execute(db,detail::streak15CloseSchema.data());
                if (scalar("SELECT count(*) FROM pragma_foreign_key_check"))
                    throw std::runtime_error("Invalid streak15 lifecycle proof relationships");
            }
            if (version < 36) {
                execute(db,detail::streakPackageSchema.data());
                if (scalar("SELECT count(*) FROM pragma_foreign_key_check"))
                    throw std::runtime_error("Invalid streak package admission relationships");
            }
            if (version < 37) {
                execute(db,detail::streakPackageXpSchema.data());
                if (scalar("SELECT count(*) FROM pragma_foreign_key_check"))
                    throw std::runtime_error("Invalid streak package XP relationships");
            }
            if (version < 38) {
                execute(db,detail::streakBundleLifecycleSchema.data());
                if (scalar("SELECT count(*) FROM pragma_foreign_key_check"))
                    throw std::runtime_error("Invalid streak package lifecycle relationships");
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
        // A host can replay trusted creation on every authenticated reconnect.
        // An existing plan is immutable here; the common case stays read-only.
        {
            Statement prior(db,"SELECT 1 FROM starterPlans WHERE player=?");
            prior.bind(1,player);
            if(prior.row())return Status::Ok;
        }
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
StarterItemRoute Life::bindStarterItem(std::string_view player,std::string_view receipt,
                                       std::string_view world,I line,I deliveryId,I now) {
    if (!hexKey(player)||!hexKey(receipt)||!hexKey(world)||line<1||line>4||deliveryId<0||!validTime(now))
        return {Status::Invalid};
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;
        Transaction tx(db);
        if (!starterEligible(db,player,receipt,now)) return {Status::Conflict};
        if (!deliveryId) {
            Statement add(db,"INSERT INTO starterItemRoutes(player,receipt,world,boundAt) VALUES(?,?,?,?) "
                             "ON CONFLICT(player) DO NOTHING");
            add.bind(1,player);add.bind(2,receipt);add.bind(3,world);add.bind(4,now);add.done();
        }
        Statement route(db,"SELECT 1 FROM starterItemRoutes WHERE player=? AND receipt=? AND world=? AND boundAt<=?");
        route.bind(1,player);route.bind(2,receipt);route.bind(3,world);route.bind(4,now);
        if (!route.row()) return {Status::Conflict};
        if (deliveryId) {
            Statement link(db,"INSERT INTO starterItemLinks(player,line,deliveryId) VALUES(?,?,?) "
                              "ON CONFLICT(player,line) DO NOTHING");
            link.bind(1,player);link.bind(2,line);link.bind(3,deliveryId);link.done();
        }
        Statement get(db,"SELECT deliveryId FROM starterItemLinks WHERE player=? AND line=?");
        get.bind(1,player);get.bind(2,line);
        const I original=get.row()?get.integer(0):0;
        if (deliveryId&&deliveryId!=original) return {Status::Conflict};
        tx.commit();
        return {Status::Ok,original};
    } catch (const std::runtime_error&) { return {Status::StorageError}; }
}
StarterSilverRoute Life::starterSilverRoute(std::string_view player,std::string_view receipt,
                                            std::string_view world,StarterSilverAccess access,I now,
                                            std::string_view coreReceipt,I committedAt) {
    const bool link=access==StarterSilverAccess::Link;
    if (!hexKey(player)||!hexKey(receipt)||!hexKey(world)||!validTime(now)||
        (link?(!hexKey(coreReceipt)||!validTime(committedAt)||committedAt>now):
              (!coreReceipt.empty()||committedAt)))return {Status::Invalid};
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;
        Transaction tx(db);
        if(!starterEligible(db,player,receipt,now))return {Status::Conflict};
        if(access==StarterSilverAccess::Bind) {
            Statement add(db,"INSERT INTO starterItemRoutes(player,receipt,world,boundAt) VALUES(?,?,?,?) "
                             "ON CONFLICT(player) DO NOTHING");
            add.bind(1,player);add.bind(2,receipt);add.bind(3,world);add.bind(4,now);add.done();
        }
        Statement route(db,"SELECT r.receipt,r.world,r.boundAt,c.submittedAt FROM starterItemRoutes r "
                           "JOIN starterClaims c ON c.player=r.player AND c.receipt=r.receipt WHERE r.player=?");
        route.bind(1,player);
        if(!route.row())return {Status::Ok,access==StarterSilverAccess::Inspect};
        if(route.string(0)!=receipt||route.string(1)!=world||route.integer(2)>now||
           route.integer(2)<route.integer(3))return {Status::Conflict};
        if(link){
            if(committedAt<route.integer(2))return {Status::Conflict};
            Statement save(db,"INSERT INTO starterSilverLinks(player,coreReceipt,committedAt) VALUES(?,?,?) "
                              "ON CONFLICT(player) DO NOTHING");
            save.bind(1,player);save.bind(2,coreReceipt);save.bind(3,committedAt);save.done();
        }
        Statement original(db,"SELECT coreReceipt,committedAt FROM starterSilverLinks WHERE player=?");
        original.bind(1,player);
        const bool linked=original.row();
        if(link&&(!linked||original.string(0)!=coreReceipt||original.integer(1)!=committedAt))
            return {Status::Conflict};
        tx.commit();
        return {Status::Ok,true,linked};
    }catch(const std::runtime_error&){return {Status::StorageError};}
}
StarterClaim Life::starterStatus(std::string_view player,I now) const {
    if (!hexKey(player) || !validTime(now)) return {Status::Invalid};
    std::lock_guard lock(impl_->mutex);
    try {return starterRecord(impl_->db,player,now);}
    catch (const std::runtime_error&) {return {Status::StorageError};}
}
StarterClaim Life::requestStarterClaim(std::string_view player,I now) {
    if (!hexKey(player) || !validTime(now)) return {Status::Invalid};
    std::lock_guard lock(impl_->mutex);
    try {
        auto db=impl_->db;
        Transaction tx(db);
        auto current=starterRecord(db,player,now);
        if(current.status!=Status::Ok)return current;
        if(current.state==StarterState::AwaitingSettlement) {
            // A pre-011 claimant may explicitly confirm to bind the digital entitlement.
            // Replays do not update issuance time or reissue a physical asset.
            if(!current.handbookLinked&&!attachStarterHandbook(db,player,current.receipt,now))
                return {Status::Conflict};
            current=starterRecord(db,player,now);
            if(!current.handbookLinked)return {Status::Conflict};
            tx.commit();
            return current;
        }
        if(current.state!=StarterState::Ready)return current;
        std::random_device random;
        for (unsigned attempt=0;attempt<8;++attempt) {
            const auto receipt=randomHex(random);
            if (!hexKey(receipt)) continue;
            Statement insert(db,"INSERT INTO starterClaims(player,planVersion,receipt,submittedAt) "
                                "SELECT player,planVersion,?,? FROM starterPlans WHERE player=? "
                                "ON CONFLICT(receipt) DO NOTHING");
            insert.bind(1,receipt); insert.bind(2,now); insert.bind(3,player); insert.done();
            if (sqlite3_changes(db)!=1) continue;
            if(!attachStarterHandbook(db,player,receipt,now))return {Status::Conflict};
            auto recorded=starterRecord(db,player,now);
            if(!recorded.handbookLinked)return {Status::Conflict};
            tx.commit();
            return recorded;
        }
        return {Status::StorageError};
    } catch (const std::runtime_error&) {return {Status::StorageError};}
}
StarterHandbook Life::starterHandbook(std::string_view player,I now) const {
    if(!hexKey(player)||!validTime(now))return {Status::Invalid};
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;
        const auto claim=starterRecord(db,player,now);
        if(claim.status!=Status::Ok)return {claim.status};
        if(claim.state!=StarterState::AwaitingSettlement)return {Status::Ok};
        // Revalidate exact, real frozen v1 provenance, not merely the presence of a receipt string.
        if(!starterEligible(db,player,claim.receipt,now))return {Status::Conflict};
        return {Status::Ok,claim.handbookLinked?1u:0u,!claim.handbookLinked};
    }catch(const std::runtime_error&){return {Status::StorageError};}
}
Status Life::attachExistingStarterHandbook(std::string_view player,I now) {
    if(!hexKey(player)||!validTime(now))return Status::Invalid;
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;
        Transaction tx(db);
        const auto current=starterRecord(db,player,now);
        if(current.status!=Status::Ok)return current.status;
        if(current.state!=StarterState::AwaitingSettlement||
           !attachStarterHandbook(db,player,current.receipt,now)||
           !starterRecord(db,player,now).handbookLinked)return Status::Conflict;
        tx.commit();
        return Status::Ok;
    }catch(const std::runtime_error&){return Status::StorageError;}
}
Status Life::todayCheckin(std::string_view player, I now, CheckinState& out) const {
    const auto day=shanghaiCycle(now).day;
    if (!hexKey(player) || day<0) return Status::Invalid;
    std::unique_lock lock(impl_->mutex,std::try_to_lock);
    if (!lock) return Status::Conflict;
    // A HUD refresh must never wait out the gameplay connection's busy timeout.
    // This connection is exclusively held until its normal policy is restored.
    auto* db=impl_->db;
    if (sqlite3_busy_timeout(db,0)!=SQLITE_OK) return Status::StorageError;
    struct Restore {
        sqlite3* db;
        ~Restore() { sqlite3_busy_timeout(db,busyTimeoutMs); }
    } restore{db};
    try {
        out=state(db,player,day);
        return Status::Ok;
    } catch (const std::runtime_error&) { return Status::StorageError; }
}

PlayerSummary Life::summary(std::string_view player, I now,bool includePendingReceipt) const {
    const auto cycle = shanghaiCycle(now);
    if (!hexKey(player) || cycle.day < 0) return {Status::Invalid};
    std::lock_guard lock(impl_->mutex);
    try {
        PlayerSummary out{Status::Ok};
        Statement profile(impl_->db,"SELECT welcomeAt IS NOT NULL,xpEarned FROM profiles WHERE player=?");
        profile.bind(1,player);
        if (profile.row()) {
            out.welcomeAcknowledged=profile.integer(0)!=0;
            out.xpEarned=profile.integer(1);
        }
        out.starter=starterRecord(impl_->db,player,now);
        if (out.starter.status!=Status::Ok) return {out.starter.status};
        out.checkin = state(impl_->db,player,cycle.day);
        if (includePendingReceipt && out.checkin==CheckinState::AwaitingSettlement)
            out.pendingTodayReceipt=checkinReceipt(impl_->db,player,cycle.day);
        constexpr auto completedDates=
            "SELECT day FROM checkins WHERE player=?1 AND day<=?2 AND settledAt IS NOT NULL "
            "UNION SELECT missedDay FROM historicalMakeupFinalizations "
            "WHERE player=?1 AND missedDay<=?2 AND completedAt<=?3";
        Statement count(impl_->db,(std::string("SELECT count(*) FROM (")+completedDates+")").c_str());
        count.bind(1,player);count.bind(2,cycle.day);count.bind(3,now);
        if (count.row()) out.lifetimeCheckins=count.integer(0);
        // A player may still sign in today without breaking yesterday's streak.
        auto expected=cycle.day-(out.checkin==CheckinState::Settled?0:1);
        Statement rows(impl_->db,(std::string(completedDates)+" ORDER BY 1 DESC").c_str());
        rows.bind(1,player);rows.bind(2,expected);rows.bind(3,now);
        while (rows.row() && rows.integer(0)==expected) { ++out.streak; --expected; }
        return out;
    } catch (const std::runtime_error&) { return {Status::StorageError}; }
}
namespace { bool xpEvidenceHash(std::string_view value); }
StreakBundleLifecycleProof Life::streakBundleLifecycle(const StreakBundleLifecycleInput& f,I now) {
    const auto month=eternal::sdk::streakMaterialMonth(now);
    const auto xp=f.tier==3?100:250;
    if(!hexKey(f.player)||!hexKey(f.world)||!hexKey(f.origin)||!validTime(now)||!validTime(f.earnedAt)||
       f.earnedAt>now||month!=f.month||f.triggerDay<0||f.action>2||
       (f.tier!=3&&f.tier!=7)||(f.originKind!=1&&f.originKind!=2))return {Status::Invalid};
    if(f.action==1&&(!hexKey(f.ticket)||f.epoch.size()!=16||
       f.epoch.find_first_not_of("0123456789abcdef")!=std::string_view::npos||
       f.epoch.find_first_not_of('0')==std::string_view::npos||f.generation<=0||
       f.beforeXp<0||f.beforeXp>1'000'000'000-xp||!xpEvidenceHash(f.policyDigest)))return {Status::Invalid};
    if(f.action==2&&(!hexKey(f.walletOrder)||!hexKey(f.walletReceipt)||f.walletOrder==f.walletReceipt||
       !hexKey(f.xpAttempt)||!hexKey(f.xpPermit)||!xpEvidenceHash(f.materialDigest)||
       !validTime(f.walletAt)||!validTime(f.xpReviewedAt)||f.walletAt>now||f.xpReviewedAt>now))
        return {Status::Invalid};
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;
        std::optional<Transaction> tx;
        if(f.action)tx.emplace(db);
        Statement original(db,"SELECT 1 FROM lifeStreakMilestoneEntitlements WHERE player=? AND calendarMonth=? AND threshold=? "
             "AND world=? AND triggerDay=? AND earnedAt=? AND ((?=1 AND ordinaryReceipt=? AND makeupReservation IS NULL) "
             "OR (?=2 AND makeupReservation=? AND ordinaryReceipt IS NULL))");
        original.bind(1,f.player);original.bind(2,f.month);original.bind(3,f.tier);original.bind(4,f.world);
        original.bind(5,f.triggerDay);original.bind(6,f.earnedAt);original.bind(7,f.originKind);original.bind(8,f.origin);
        original.bind(9,f.originKind);original.bind(10,f.origin);
        if(!original.row())return {Status::Conflict};
        Statement start(db,"SELECT ticket,startedAt,policyDigest,beforeXp,world,origin,originKind,triggerDay,earnedAt "
            "FROM lifeStreakBundleStarts WHERE player=? AND calendarMonth=? AND tier=?");
        start.bind(1,f.player);start.bind(2,f.month);start.bind(3,f.tier);
        const bool already=start.row();
        StreakBundleLifecycleProof result{Status::Ok};
        I before{};
        if(already) {
            result.ticket=start.string(0);result.startedAt=start.integer(1);
            result.policyDigest=start.string(2);before=start.integer(3);
            if(!hexKey(result.ticket)||!xpEvidenceHash(result.policyDigest)||result.startedAt>now||
               start.string(4)!=f.world||start.string(5)!=f.origin||start.integer(6)!=f.originKind||
               start.integer(7)!=f.triggerDay||start.integer(8)!=f.earnedAt)return {Status::Conflict};
        }
        if(f.action==1) {
            if(already)return result;
            Statement insert(db,"INSERT INTO lifeStreakBundleStarts VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?)");
            insert.bind(1,f.player);insert.bind(2,f.month);insert.bind(3,f.tier);insert.bind(4,f.world);
            insert.bind(5,f.origin);insert.bind(6,f.originKind);insert.bind(7,f.triggerDay);insert.bind(8,f.earnedAt);
            insert.bind(9,f.ticket);insert.bind(10,f.epoch);insert.bind(11,f.generation);insert.bind(12,f.policyDigest);
            insert.bind(13,f.beforeXp);
            // startedAt is bound separately below to keep all trust times server-supplied.
            insert.bind(14,now);insert.done();
            tx->commit();
            return {Status::Ok,std::string(f.ticket),{},std::string(f.policyDigest),now,0,true};
        }
        if(!already)return f.action?StreakBundleLifecycleProof{Status::Conflict}:result;
        Statement closed(db,"SELECT completion,closedAt,walletOrder,walletReceipt,xpAttempt,xpPermit,materialDigest "
                             "FROM lifeStreakBundleClosures WHERE player=? AND calendarMonth=? AND tier=?");
        closed.bind(1,f.player);closed.bind(2,f.month);closed.bind(3,f.tier);
        if(closed.row()) {
            result.completion=closed.string(0);result.closedAt=closed.integer(1);
            if(!hexKey(result.completion)||result.closedAt<result.startedAt||result.closedAt>now||
               (f.action==2&&(closed.string(2)!=f.walletOrder||closed.string(3)!=f.walletReceipt||
                closed.string(4)!=f.xpAttempt||closed.string(5)!=f.xpPermit||closed.string(6)!=f.materialDigest)))
                return {Status::Conflict};
            return result;
        }
        if(f.action==0)return result;
        if(f.ticket!=result.ticket||f.policyDigest!=result.policyDigest||f.walletAt<result.startedAt||
           f.xpReviewedAt<f.walletAt)return {Status::Conflict};
        Statement facts(db,R"SQL(
SELECT m.orderId,m.policyDigest,m.world,m.origin,x.attemptId,x.walletOrder,x.walletReceipt,
       x.beforeXp,x.walletAt,p.permitId,r.reviewedAt
FROM lifeStreakPackageAdmissions m
JOIN lifeStreakPackageXpAttempts x USING(player,calendarMonth,tier)
JOIN lifeStreakPackageXpHandoffs p USING(attemptId)
JOIN lifeStreakPackageXpReviews r USING(attemptId)
WHERE m.player=? AND m.calendarMonth=? AND m.tier=?
)SQL");
        facts.bind(1,f.player);facts.bind(2,f.month);facts.bind(3,f.tier);
        if(!facts.row()||facts.string(0)!=f.ticket||facts.string(1)!=f.policyDigest||facts.string(2)!=f.world||
           facts.string(3)!=f.origin||facts.string(4)!=f.xpAttempt||facts.string(5)!=f.walletOrder||
           facts.string(6)!=f.walletReceipt||facts.integer(7)!=before||facts.integer(8)!=f.walletAt||
           facts.string(9)!=f.xpPermit||facts.integer(10)!=f.xpReviewedAt)return {Status::Conflict};
        std::random_device rng;
        const auto done=randomHex(rng);
        if(!hexKey(done))return {Status::StorageError};
        Statement insert(db,"INSERT INTO lifeStreakBundleClosures VALUES(?,?,?,?,?,?,?,?,?,?,?)");
        insert.bind(1,f.player);insert.bind(2,f.month);insert.bind(3,f.tier);insert.bind(4,done);insert.bind(5,result.ticket);
        insert.bind(6,f.walletOrder);insert.bind(7,f.walletReceipt);insert.bind(8,f.xpAttempt);insert.bind(9,f.xpPermit);
        insert.bind(10,f.materialDigest);insert.bind(11,now);insert.done();
        tx->commit();
        result.completion=done;result.closedAt=now;result.created=true;return result;
    }catch(const std::runtime_error&){return {Status::StorageError};}
}
namespace {
StreakMaterialOriginal readStreakMaterialOriginal(sqlite3* db,std::string_view player,std::string_view world,
    I month,std::uint32_t tier,I now) {
    using namespace eternal::sdk;
    const auto kind=streakMaterialKind(tier);
    if(!hexKey(player)||!hexKey(world)||!kind||!validTime(now)||
       !streakMaterialValidMonth(month))
        return {Status::Invalid};
    const auto terms=std::find_if(streakTerms.begin(),streakTerms.end(),[&](const auto& x){return x.days==tier;});
    if(terms==streakTerms.end()||static_cast<std::uint32_t>(terms->parcel)!=kind)return {Status::Conflict};
    {
        Statement q(db,R"SQL(
SELECT t.world,t.triggerDay,t.earnedAt,t.ordinaryReceipt,t.makeupReservation,t.coinMinor,t.xp,t.reputation,t.parcel,
       t.leftDays,t.rightDays,
       (SELECT count(*) FROM lifeStreakMilestoneEvidence e JOIN lifeMilestoneDayProofs d
        ON d.player=e.player AND d.world=t.world AND d.serviceDay=e.serviceDay AND d.closedAt=e.closedAt
        AND d.ordinaryReceipt IS e.ordinaryReceipt AND d.makeupReservation IS e.makeupReservation
        WHERE e.player=t.player AND e.calendarMonth=t.calendarMonth AND e.threshold=t.threshold
        AND e.serviceDay BETWEEN t.triggerDay-t.leftDays AND t.triggerDay+t.rightDays
        AND e.closedAt<=t.earnedAt),
       (SELECT count(*) FROM lifeStreakMilestoneEvidence e WHERE e.player=t.player
        AND e.calendarMonth=t.calendarMonth AND e.threshold=t.threshold),
       EXISTS(SELECT 1 FROM lifeStreakMilestoneEvidence e WHERE e.player=t.player AND e.calendarMonth=t.calendarMonth
         AND e.threshold=t.threshold AND e.serviceDay=t.triggerDay AND e.closedAt=t.earnedAt
         AND e.ordinaryReceipt IS t.ordinaryReceipt AND e.makeupReservation IS t.makeupReservation)
 FROM lifeStreakMilestoneEntitlements t WHERE t.player=? AND t.calendarMonth=? AND t.threshold=?
)SQL");
        q.bind(1,player);q.bind(2,month);q.bind(3,tier);
        if(!q.row())return {Status::Ok};
        const auto ordinary=q.string(3),makeup=q.string(4);
        const bool repair=!makeup.empty();
        const auto earned=q.integer(2),left=q.integer(9),right=q.integer(10);
        const auto length=left+right+1,day=q.integer(1);
        if(q.string(0)!=world||!validTime(earned)||earned>now||shanghaiCalendarMonth(earned)!=month||
           day<0||day>shanghaiCycle(earned).day||q.integer(5)!=(repair?0:terms->coinMinor)||
           q.integer(6)!=terms->xp||q.integer(7)!=terms->reputation||q.integer(8)!=kind||
           (repair?!ordinary.empty()||!hexKey(makeup):!hexKey(ordinary))||
           left<0||left>=tier||right<0||right>=tier||length<tier||
           q.integer(11)!=length||q.integer(12)!=length||q.integer(13)!=1)return {Status::Conflict};
        return {Status::Ok,repair?makeup:ordinary,day,earned,repair};
    }
}
}
StreakMaterialOriginal Life::streakMaterialOriginal(std::string_view player,std::string_view world,
    I month,std::uint32_t tier,I now) const {
    if(!validTime(now)||shanghaiCalendarMonth(now)!=month)return {Status::Invalid};
    std::lock_guard lock(impl_->mutex);
    try{return readStreakMaterialOriginal(impl_->db,player,world,month,tier,now);}
    catch(const std::runtime_error&){return {Status::StorageError};}
}

Status Life::streakPackage(const ElStreakMaterialOriginal& o,std::string_view requestedOrder,
    std::string_view requestedDigest,I now,std::string& order,std::string& digest) {
    using namespace eternal::sdk;
    order.clear();digest.clear();
    const bool create=!requestedOrder.empty()||!requestedDigest.empty();
    if(!streakMaterialOriginalValid(o,now)||(o.tier!=3&&o.tier!=7)||
       (create&&(!hexKey(requestedOrder)||!streakMaterialHex(requestedDigest,64))))return Status::Invalid;
    const auto player=streakMaterialKey(o.player_id),world=streakMaterialKey(o.world_instance),
        original=streakMaterialKey(o.origin_id);
    const auto verified=streakMaterialOriginal(player,world,o.calendar_month,o.tier,now);
    if(verified.status!=Status::Ok)return verified.status;
    if(verified.origin!=original||verified.triggerDay!=o.trigger_day||verified.earnedAt!=o.earned_at_unix_ms||
       verified.makeup!=(o.origin_kind==EL_STREAK_MATERIAL_MAKEUP))return Status::Conflict;
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;
        {
            Statement prior(db,R"SQL(SELECT world,origin,originKind,triggerDay,earnedAt,orderId,policyDigest
FROM lifeStreakPackageAdmissions WHERE player=? AND calendarMonth=? AND tier=?)SQL");
            prior.bind(1,player);prior.bind(2,o.calendar_month);prior.bind(3,o.tier);
            if(prior.row()) {
                if(create||prior.string(0)!=world||prior.string(1)!=original||prior.integer(2)!=o.origin_kind||
                   prior.integer(3)!=o.trigger_day||prior.integer(4)!=o.earned_at_unix_ms||
                   !hexKey(prior.string(5))||!streakMaterialHex(prior.string(6),64))return Status::Conflict;
                order=prior.string(5);digest=prior.string(6);return Status::Ok;
            }
        }
        if(!create)return Status::Ok; // no record; no write
        Transaction tx(db);
        Statement add(db,"INSERT INTO lifeStreakPackageAdmissions VALUES(?,?,?,?,?,?,?,?,?,?)");
        add.bind(1,player);add.bind(2,o.calendar_month);add.bind(3,o.tier);add.bind(4,world);add.bind(5,original);
        add.bind(6,o.origin_kind);add.bind(7,o.trigger_day);add.bind(8,o.earned_at_unix_ms);
        add.bind(9,requestedOrder);add.bind(10,requestedDigest);add.done();
        tx.commit();return Status::Ok;
    }catch(const std::runtime_error&){return Status::StorageError;}
}

StreakMilestonePage Life::streakMilestones(std::string_view player,I now) const {
    if (!hexKey(player)||!validTime(now)) return {Status::Invalid};
    std::lock_guard lock(impl_->mutex);
    try {
        StreakMilestonePage page{Status::Ok,shanghaiCalendarMonth(now)};
        Statement q(impl_->db,R"SQL(
SELECT t.threshold,t.triggerDay,t.earnedAt,t.coinMinor,t.xp,t.reputation,t.parcel,t.makeupReservation IS NOT NULL,
       t.leftDays+t.rightDays+1,
       (SELECT count(*) FROM lifeStreakMilestoneEvidence e JOIN lifeMilestoneDayProofs d
        ON d.player=e.player AND d.world=t.world AND d.serviceDay=e.serviceDay AND d.closedAt=e.closedAt
        AND d.ordinaryReceipt IS e.ordinaryReceipt AND d.makeupReservation IS e.makeupReservation
        WHERE e.player=t.player AND e.calendarMonth=t.calendarMonth AND e.threshold=t.threshold)
 FROM lifeStreakMilestoneEntitlements t WHERE t.player=? AND t.calendarMonth=? ORDER BY t.threshold
)SQL");
        q.bind(1,player);q.bind(2,page.calendarMonth);
        while (q.row()) {
            if (q.integer(2)>now||q.integer(8)!=q.integer(9)) return {Status::Conflict};
            page.pending.push_back({q.integer(0),q.integer(1),q.integer(2),q.integer(3),q.integer(4),q.integer(5),
                static_cast<StreakParcel>(q.integer(6)),q.integer(7)!=0});
        }
        return page;
    } catch (const std::runtime_error&) {return {Status::StorageError};}
}
namespace {
Streak15Original readStreak15Original(sqlite3* db,std::string_view player,std::string_view world,I month,I now) {
    Statement q(db,R"SQL(
SELECT t.world,t.triggerDay,t.earnedAt,t.ordinaryReceipt,t.makeupReservation,t.coinMinor,t.xp,t.reputation,t.parcel,
   t.leftDays+t.rightDays+1,
   (SELECT count(*) FROM lifeStreakMilestoneEvidence e JOIN lifeMilestoneDayProofs d
    ON d.player=e.player AND d.world=t.world AND d.serviceDay=e.serviceDay AND d.closedAt=e.closedAt
    AND d.ordinaryReceipt IS e.ordinaryReceipt AND d.makeupReservation IS e.makeupReservation
    WHERE e.player=t.player AND e.calendarMonth=t.calendarMonth AND e.threshold=t.threshold),
   EXISTS(SELECT 1 FROM lifeStreakMilestoneEvidence e WHERE e.player=t.player
    AND e.calendarMonth=t.calendarMonth AND e.threshold=t.threshold AND e.serviceDay=t.triggerDay
    AND e.closedAt=t.earnedAt AND e.ordinaryReceipt IS t.ordinaryReceipt
    AND e.makeupReservation IS t.makeupReservation)
 FROM lifeStreakMilestoneEntitlements t WHERE t.player=? AND t.calendarMonth=? AND t.threshold=15
)SQL");
    q.bind(1,player);q.bind(2,month);
    if (!q.row()) return {Status::Ok};
    const auto earnedAt=q.integer(2);
    const auto ordinary=q.string(3),makeup=q.string(4);
    const bool madeByMakeup=!makeup.empty();
    if (q.string(0)!=world||!validTime(earnedAt)||earnedAt>now||shanghaiCalendarMonth(earnedAt)!=month||
        q.integer(1)>shanghaiCycle(earnedAt).day||!(madeByMakeup?hexKey(makeup)&&ordinary.empty():hexKey(ordinary))||
        q.integer(5)!=(madeByMakeup?0:EC_STREAK15_STANDARD_COIN)||q.integer(6)!=EC_STREAK15_XP||
        q.integer(7)!=EC_STREAK15_REPUTATION||q.integer(8)!=static_cast<I>(StreakParcel::None)||
        q.integer(9)<EC_STREAK15_TIER||q.integer(9)!=q.integer(10)||q.integer(11)!=1)
        return {Status::Conflict};
    return {Status::Ok,madeByMakeup?makeup:ordinary,month,q.integer(1),earnedAt,q.integer(5),
        q.integer(6),q.integer(7),madeByMakeup};
}
}
Streak15Original Life::streak15Original(std::string_view player,std::string_view world,I month,I now) const {
    if (!hexKey(player)||!hexKey(world)||!validTime(now)||month<197001||month>999912||
        month%100<1||month%100>12) return {Status::Invalid};
    std::lock_guard lock(impl_->mutex);
    try {return readStreak15Original(impl_->db,player,world,month,now);}
    catch (const std::runtime_error&) {return {Status::StorageError};}
}
Status Life::equippedTitle(std::string_view player,honorary::Title& out) const {
    if(!hexKey(player))return Status::Invalid;
    std::lock_guard lock(impl_->mutex);
    try {
        out=readEquippedTitle(impl_->db,player);
        return Status::Ok;
    }catch(const std::runtime_error&){return Status::StorageError;}
}
PaidTitleAppearance Life::equippedPaidTitle(std::string_view player) const {
    if(!hexKey(player))return {Status::Invalid};
    std::lock_guard lock(impl_->mutex);
    try {return readPaidAppearance(impl_->db,player);}
    catch(const std::runtime_error&){return {Status::StorageError};}
}
Status Life::equipPaidTitle(std::string_view player,std::uint32_t rank,std::string_view world,
                          std::string_view original) {
    if(!hexKey(player)||!hexKey(world)||!hexKey(original)||!paid_titles::find(rank))
        return Status::Invalid;
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;
        Transaction tx(db);
        ensurePlayer(db,player);
        Statement clear(db,"DELETE FROM lifeHonoraryTitleEquipment WHERE player=?");
        clear.bind(1,player);clear.done();
        Statement set(db,"INSERT INTO lifePaidTitleEquipment(player,rank,world,original) VALUES(?,?,?,?) "
                         "ON CONFLICT(player) DO UPDATE SET rank=excluded.rank,world=excluded.world,original=excluded.original "
                         "WHERE lifePaidTitleEquipment.rank<>excluded.rank OR lifePaidTitleEquipment.world<>excluded.world "
                         "OR lifePaidTitleEquipment.original<>excluded.original");
        set.bind(1,player);set.bind(2,rank);set.bind(3,world);set.bind(4,original);set.done();
        tx.commit();
        return Status::Ok;
    }catch(const std::runtime_error&){return Status::StorageError;}
}
TitleWardrobe Life::titleWardrobe(std::string_view player,I now) const {
    if(!hexKey(player)||!validTime(now))return {Status::Invalid};
    std::lock_guard lock(impl_->mutex);
    try {
        const auto active=readEquippedTitle(impl_->db,player);
        const auto recorded=persistedTitleMask(impl_->db,player);
        const auto paid=readPaidAppearance(impl_->db,player);
        if(paid.status!=Status::Ok||(paid.rank&&active!=honorary::Title::Default))return {Status::StorageError};
        return {Status::Ok,active,recorded|provenTitleMask(impl_->db,player,now,honorary::allBits&~recorded),paid.rank};
    }catch(const std::runtime_error&){return {Status::StorageError};}
}
Status Life::equipTitle(std::string_view player,honorary::Title title,I now) {
    if(!hexKey(player)||!validTime(now)||honorary::name(title).empty())return Status::Invalid;
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;
        Transaction tx(db);
        {
            Statement other(db,"DELETE FROM lifePaidTitleEquipment WHERE player=?");
            other.bind(1,player);other.done();
        }
        if(title==honorary::Title::Default) {
            Statement clear(db,"DELETE FROM lifeHonoraryTitleEquipment WHERE player=?");
            clear.bind(1,player);clear.done();
        } else {
            const auto flag=honorary::bit(title);
            if(!(persistedTitleMask(db,player)&flag)) {
                if(!(provenTitleMask(db,player,now,flag)&flag))return Status::Conflict;
                Statement grant(db,"INSERT INTO lifeHonoraryTitleEntitlements(player,title,unlockedAt) VALUES(?,?,?)");
                grant.bind(1,player);grant.bind(2,static_cast<I>(title));grant.bind(3,now);grant.done();
            }
            Statement set(db,"INSERT INTO lifeHonoraryTitleEquipment(player,title) VALUES(?,?) "
                             "ON CONFLICT(player) DO UPDATE SET title=excluded.title WHERE lifeHonoraryTitleEquipment.title<>excluded.title");
            set.bind(1,player);set.bind(2,static_cast<I>(title));set.done();
        }
        tx.commit();
        return Status::Ok;
    }catch(const std::runtime_error&){return Status::StorageError;}
}
Checkin Life::requestCheckin(std::string_view player, I now) {
    const auto cycle=shanghaiCycle(now);
    if (!hexKey(player) || cycle.day<0) return {Status::Invalid};
    std::lock_guard lock(impl_->mutex);
    try {
        auto db=impl_->db;
        Transaction tx(db);
        const auto existing=state(db,player,cycle.day);
        if (existing==CheckinState::Settled) return {Status::Ok,existing,true};
        if (auto receipt=checkinReceipt(db,player,cycle.day);!receipt.empty())
            return {Status::Ok,CheckinState::AwaitingSettlement,true,std::move(receipt)};
        std::random_device rng;
        if (existing==CheckinState::Unrequested) {
            ensurePlayer(db,player);
            const auto roll=[&](int lo,int hi){ return std::uniform_int_distribution<int>(lo,hi)(rng); };
            const auto& drop=drops[roll(0,static_cast<int>(drops.size())-1)];
            const auto count=roll(drop.min,drop.max);
            Statement q(db, "INSERT INTO checkins(player,day,requestedAt,coinMinor,xp,reputation,item,itemCount,extraCoinMinor) "
                            "VALUES(?,?,?,?,?,10,?,?,?)");
            q.bind(1,player); q.bind(2,cycle.day); q.bind(3,now); q.bind(4,100*roll(eternal::sdk::checkinV1BaseMin,eternal::sdk::checkinV1BaseMax));
            q.bind(5,roll(eternal::sdk::checkinV1XpMin,eternal::sdk::checkinV1XpMax)); q.bind(6,drop.id); q.bind(7,drop.id.empty()?1:count);
            q.bind(8,drop.id.empty()?100*count:0); q.done();
        }
        // The authoritative source is the validated, persisted ordinary check-in
        // row, never an externally supplied reward or a prior-cycle makeup.
        if (!ordinaryCheckinEligible(db,player,cycle.day,now)) return {Status::Conflict};
        for (unsigned attempt=0;attempt<8;++attempt) {
            auto receipt=randomHex(rng);
            if (!hexKey(receipt)) continue;
            Statement insert(db,"INSERT INTO checkinClaims(player,day,planVersion,receipt,requestedAt,submittedAt,"
                                "coinMinor,xp,reputation,item,itemCount,extraCoinMinor) "
                                "SELECT player,day,1,?,requestedAt,?,coinMinor,xp,reputation,item,itemCount,extraCoinMinor "
                                "FROM checkins WHERE player=? AND day=? AND settledAt IS NULL "
                                "ON CONFLICT(receipt) DO NOTHING");
            insert.bind(1,receipt); insert.bind(2,now); insert.bind(3,player); insert.bind(4,cycle.day); insert.done();
            if (sqlite3_changes(db)!=1) continue;
            tx.commit();
            return {Status::Ok,CheckinState::AwaitingSettlement,existing!=CheckinState::Unrequested,std::move(receipt)};
        }
        return {Status::StorageError};
    } catch (const std::runtime_error&) { return {Status::StorageError}; }
}
CheckinReceiptPage Life::recentCheckinReceipts(std::string_view player,I now) const {
    const auto cycle=shanghaiCycle(now);
    if (!hexKey(player)||cycle.day<0) return {Status::Invalid};
    std::lock_guard lock(impl_->mutex);
    try {
        CheckinReceiptPage out{Status::Ok,{}};
        Statement q(impl_->db,"SELECT c.day,c.receipt,s.settledAt IS NOT NULL FROM checkinClaims c "
                              "JOIN checkins s ON s.player=c.player AND s.day=c.day "
                              "WHERE c.player=? AND c.day<=? ORDER BY c.day DESC LIMIT 14");
        q.bind(1,player); q.bind(2,cycle.day);
        while (q.row()) {
            auto receipt=q.string(1);
            if (!hexKey(receipt)) return {Status::StorageError,{}};
            out.rows.push_back({q.integer(0),std::move(receipt),q.integer(2)!=0});
        }
        return out;
    } catch (const std::runtime_error&) {return {Status::StorageError,{}};}
}
CheckinProofPlan Life::checkinProofPlan(std::string_view player,std::string_view receipt) const {
    if (!hexKey(player)||!hexKey(receipt)) return {Status::Invalid};
    std::lock_guard lock(impl_->mutex);
    try {
        auto db=impl_->db;
        Statement q(db,
            "SELECT c.day,c.coinMinor+c.extraCoinMinor,c.reputation,c.xp,c.item,c.itemCount,s.settledAt IS NOT NULL,"
            "l.intentKey,l.coinMinor,l.reputation,x.intentKey,x.xp,i.intentKey,i.item,i.itemCount "
            "FROM checkinClaims c JOIN checkins s ON s.player=c.player AND s.day=c.day "
            "LEFT JOIN checkinSettlementLegs l ON l.player=c.player AND l.day=c.day AND l.kind=1 "
            "LEFT JOIN checkinSettlementLegs x ON x.player=c.player AND x.day=c.day AND x.kind=2 "
            "LEFT JOIN checkinSettlementLegs i ON i.player=c.player AND i.day=c.day AND i.kind=3 "
            "WHERE c.player=? AND c.receipt=? AND c.planVersion=1");
        q.bind(1,player); q.bind(2,receipt);
        if (!q.row()) return {Status::Ok};
        CheckinProofPlan plan{Status::Ok,true,false,q.integer(6)!=0,q.integer(0),q.integer(1),q.integer(2),
                              q.integer(3),0,q.string(4)};
        const auto rule=std::find_if(drops.begin(),drops.end(),[&](const auto& drop){return drop.id==plan.item;});
        if (rule==drops.end()) return {Status::Conflict};
        if (!plan.item.empty()) {
            plan.itemCount=q.integer(5);
            if (plan.itemCount<rule->min || plan.itemCount>rule->max) return {Status::Conflict};
        }
        const std::string key="life.checkin.v1/"+std::string(receipt);
        const auto itemKey=q.string(12);
        const bool itemExact=plan.item.empty()?itemKey.empty():
            itemKey==key+"/item"&&q.string(13)==plan.item&&q.integer(14)==plan.itemCount;
        plan.prepared=q.string(7)==key+"/ledger"&&q.integer(8)==plan.coinMinor&&q.integer(9)==plan.reputation&&
            q.string(10)==key+"/xp"&&q.integer(11)==plan.xp&&itemExact;
        return plan;
    } catch (const std::runtime_error&) {return {Status::StorageError};}
}
CheckinLedgerPlan Life::prepareCheckinLedger(std::string_view player,std::string_view receipt,std::string_view world,
                                             I now,CheckinLedgerAccess access) {
    if (!hexKey(player)||!hexKey(receipt)||!hexKey(world)||!validTime(now)) return {Status::Invalid};
    std::lock_guard lock(impl_->mutex);
    try {
        auto db=impl_->db;
        if (access!=CheckinLedgerAccess::BindToday) {
            const auto row=checkinLedgerRow(db,player,receipt);
            if (!row.plan.found) return {Status::Ok};
            if (access==CheckinLedgerAccess::FindBound&&row.world.empty()) return {Status::Ok};
            if ((!row.world.empty()&&row.world!=world)||(access==CheckinLedgerAccess::PreviewToday&&
                (row.settled||row.submittedAt>now||row.plan.day!=shanghaiCycle(now).day))) return {Status::Conflict};
            return row.plan;
        }
        Transaction tx(db);
        const auto row=checkinLedgerRow(db,player,receipt);
        if (!row.plan.found) return row.plan;
        if (row.settled || row.submittedAt>now || row.plan.day!=shanghaiCycle(now).day ||
            (!row.world.empty() && row.world!=world)) return {Status::Conflict};
        if (row.world.empty()) {
            Statement pin(db,"INSERT INTO checkinCoreLedger(player,day,world,boundAt) VALUES(?,?,?,?)");
            pin.bind(1,player); pin.bind(2,row.plan.day); pin.bind(3,world); pin.bind(4,now); pin.done();
            tx.commit();
        }
        return row.plan;
    } catch (const std::runtime_error&) {return {Status::StorageError};}
}
Status Life::recordCheckinLedger(std::string_view player,std::string_view receipt,std::string_view world,
                                 const CheckinLedgerPlan& plan,std::string_view coreReceipt,I completedAt) {
    if (!hexKey(player)||!hexKey(receipt)||!hexKey(world)||!hexKey(coreReceipt)||!validTime(completedAt)||
        shanghaiCycle(completedAt).day!=plan.day) return Status::Invalid;
    std::lock_guard lock(impl_->mutex);
    try {
        auto db=impl_->db;
        Transaction tx(db);
        const auto row=checkinLedgerRow(db,player,receipt);
        if (!row.plan.found||row.world!=world||row.plan.day!=plan.day||row.plan.baseCoinMinor!=plan.baseCoinMinor||
            row.plan.extraCoinMinor!=plan.extraCoinMinor||row.plan.reputation!=plan.reputation||completedAt<row.boundAt)
            return Status::Conflict;
        if (!row.coreReceipt.empty())
            return row.coreReceipt==coreReceipt&&row.completedAt==completedAt?Status::Ok:Status::Conflict;
        Statement link(db,"UPDATE checkinCoreLedger SET coreReceipt=?,completedAt=? WHERE player=? AND day=? "
                          "AND world=? AND coreReceipt IS NULL");
        link.bind(1,coreReceipt); link.bind(2,completedAt); link.bind(3,player); link.bind(4,plan.day); link.bind(5,world);
        link.done();
        if (sqlite3_changes(db)!=1) return Status::Conflict;
        tx.commit();
        return Status::Ok;
    } catch (const std::runtime_error&) {return Status::StorageError;}
}
namespace {
NativeCheckinXp xpAttempt(sqlite3* db,std::string_view attempt,std::string_view player={},std::string_view claim={}) {
    Statement q(db,R"SQL(
SELECT a.attemptId,a.world,a.day,a.xp,a.beforeXp,a.startedAt,a.exactLiveAt,r.attemptId IS NOT NULL
 FROM nativeCheckinXp a
 JOIN checkinCoreLedger l ON l.player=a.player AND l.day=a.day AND l.world=a.world AND l.coreReceipt=a.coreReceipt
 JOIN checkinClaims c ON c.player=a.player AND c.day=a.day AND c.receipt=a.claimReceipt AND c.xp=a.xp
 JOIN checkinSettlementLegs e ON e.player=a.player AND e.day=a.day AND e.kind=2
  AND e.xp=a.xp AND e.intentKey='life.checkin.v1/'||c.receipt||'/xp'
 LEFT JOIN nativeCheckinXpReviews r ON r.attemptId=a.attemptId
 WHERE (a.attemptId=? AND ?<>'') OR (a.player=? AND a.claimReceipt=?)
)SQL");
    q.bind(1,attempt);q.bind(2,attempt);q.bind(3,player);q.bind(4,claim);
    if(!q.row())return {Status::Ok};
    return {Status::Ok,q.string(0),q.string(1),q.integer(2),q.integer(3),q.integer(4),
            q.integer(5),q.integer(6),q.integer(7)!=0};
}
bool xpEvidenceHash(std::string_view value) {
    return value.size()==64&&value.find_first_not_of("0123456789abcdef")==value.npos&&
        value.find_first_not_of('0')!=value.npos;
}
}
namespace {
CommissionXpPlan frozenCommissionXp(sqlite3* db,std::string_view player,std::string_view claim,
                                     std::string_view world,I now) {
    Statement q(db,R"SQL(
SELECT c.version,c.coinMinor,c.reputation,c.xp,c.startsAt,c.endsAt,c.preparedAt,
       r.orderId,r.receiptId,r.committedAt,r.scopeId,c.key,c.period
 FROM commission_reward_claims c
 JOIN commission_runs p ON p.world=c.world AND p.player=c.player AND p.key=c.key AND p.period=c.period
  AND p.startsAt=c.startsAt AND p.endsAt=c.endsAt AND p.version=c.version AND p.target=c.target AND p.done=p.target
 LEFT JOIN commission_reward_core_receipts r ON r.claimId=c.claimId
 WHERE c.claimId=? AND c.player=? AND c.world=? AND c.version>0
  AND c.preparedAt>=c.startsAt AND c.preparedAt<c.endsAt AND c.preparedAt<=?
)SQL");
    q.bind(1,claim);q.bind(2,player);q.bind(3,world);q.bind(4,now);
    if(!q.row())return {Status::Ok};
    CommissionXpPlan plan{Status::Ok,true,q.string(7),q.string(8),q.string(11),q.integer(0),q.integer(1),q.integer(2),
                          q.integer(3),q.integer(4),q.integer(5),q.integer(6),q.integer(9),
                          static_cast<std::uint32_t>(q.integer(12))};
    if(plan.xp<0||plan.coinMinor<0||plan.reputation<0||!definition(plan.definitionKey)||
       !plan.definitionKey.starts_with("commission-")||plan.period<1||plan.period>3)return {Status::Conflict};
    const bool ledger=plan.coinMinor>0||plan.reputation>0;
    if(!ledger&&(!plan.orderId.empty()||!plan.coreReceipt.empty()||plan.committedAt))return {Status::Conflict};
    if(ledger&&(!plan.coreReceipt.empty()||!plan.orderId.empty()||plan.committedAt)&&
       (!hexKey(plan.orderId)||!hexKey(plan.coreReceipt)||!hexKey(q.string(10))||plan.committedAt<plan.preparedAt||plan.committedAt>now))
        return {Status::Conflict};
    return plan;
}
NativeCommissionXp commissionXpAttempt(sqlite3* db,std::string_view attempt,std::string_view claim={}) {
    Statement q(db,R"SQL(
SELECT a.attemptId,a.world,a.version,a.xp,a.beforeXp,a.startedAt,a.exactLiveAt,r.attemptId IS NOT NULL,
       a.permitId,a.protocol,a.permitIssuedAt,a.permitExpiresAt
 FROM nativeCommissionXp a
 JOIN commission_reward_claims c ON c.claimId=a.claimId AND c.world=a.world AND c.player=a.player
  AND c.version=a.version AND c.xp=a.xp
 LEFT JOIN commission_reward_core_receipts l ON l.claimId=c.claimId
 LEFT JOIN nativeCommissionXpReviews r ON r.attemptId=a.attemptId
 WHERE ((a.attemptId=? AND ?<>'') OR (a.claimId=? AND ?<>'')) AND
       ((c.coinMinor=0 AND c.reputation=0 AND a.protocol=2 AND l.claimId IS NULL
         AND a.coreOrder IS NULL AND a.coreReceipt IS NULL) OR
        ((c.coinMinor>0 OR c.reputation>0) AND l.orderId=a.coreOrder AND l.receiptId=a.coreReceipt))
)SQL");
    q.bind(1,attempt);q.bind(2,attempt);q.bind(3,claim);q.bind(4,claim);
    if(!q.row())return {Status::Ok};
    return {Status::Ok,q.string(0),q.string(1),q.integer(2),q.integer(3),q.integer(4),
            q.integer(5),q.integer(6),q.integer(7)!=0,false,q.string(8),q.integer(9),q.integer(10),q.integer(11)};
}
bool consumedXpEvidence(sqlite3* db,std::string_view trace,std::string_view reload) {
    Statement seen(db,R"SQL(
SELECT 1 FROM nativeCheckinXpReviews WHERE traceHash IN (?1,?2) OR reloadHash IN (?1,?2)
 UNION ALL
SELECT 1 FROM nativeCommissionXpReviews WHERE traceHash IN (?1,?2) OR reloadHash IN (?1,?2)
 UNION ALL
SELECT 1 FROM historicalMakeupXpReviews WHERE traceHash IN (?1,?2) OR reloadHash IN (?1,?2)
 UNION ALL
SELECT 1 FROM lifeStreak15XpReviews WHERE traceHash IN (?1,?2) OR reloadHash IN (?1,?2)
 UNION ALL
SELECT 1 FROM lifeStreakPackageXpReviews WHERE traceHash IN (?1,?2) OR reloadHash IN (?1,?2)
 LIMIT 1
)SQL");
    seen.bind(1,trace);seen.bind(2,reload);
    return seen.row();
}
}
CommissionXpPlan Life::commissionXpPlan(std::string_view player,std::string_view claim,
                                        std::string_view world,I now) const {
    if(!hexKey(player)||!hexKey(claim)||!hexKey(world)||!validTime(now))return {Status::Invalid};
    std::lock_guard lock(impl_->mutex);
    try {return frozenCommissionXp(impl_->db,player,claim,world,now);}
    catch(const std::runtime_error&){return {Status::StorageError};}
}
NativeCommissionXp Life::beginCommissionXp(std::string_view player,std::string_view claim,std::string_view world,
    std::string_view orderId,std::string_view coreReceipt,I version,I amount,I before,I now) {
    if(!hexKey(player)||!hexKey(claim)||!hexKey(world)||!validTime(now)||version<=0||amount<1||amount>1000000||
       before<0||before>1000000000||
       (orderId.empty()!=coreReceipt.empty())||(!orderId.empty()&&(!hexKey(orderId)||!hexKey(coreReceipt))))
        return {Status::Invalid};
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;
        Transaction tx(db);
        const auto plan=frozenCommissionXp(db,player,claim,world,now);
        if(plan.status!=Status::Ok)return {plan.status};
        if(!plan.found||plan.version!=version||plan.xp!=amount||plan.orderId!=orderId||
           plan.coreReceipt!=coreReceipt||((plan.coinMinor>0||plan.reputation>0)!=!coreReceipt.empty()))
            return {Status::Conflict};
        const auto prior=commissionXpAttempt(db,{},claim);
        if(!prior.attempt.empty())return prior;
        Statement fence(db,"SELECT activatedAt FROM commissionXpPermitActivation WHERE singleton=1");
        if(!fence.row()||plan.startsAt<=fence.integer(0)||now>=plan.endsAt)
            return {Status::Conflict}; // No first handoff for old natural cycles or expired contracts.
        std::random_device rng;
        const auto attempt=randomHex(rng);
        if(!hexKey(attempt))return {Status::StorageError};
        Statement add(db,"INSERT INTO nativeCommissionXp(attemptId,claimId,world,player,version,coreOrder,coreReceipt,"
                         "xp,beforeXp,startedAt,protocol) VALUES(?,?,?,?,?,NULLIF(?,''),NULLIF(?,''),?,?,?,2)");
        add.bind(1,attempt);add.bind(2,claim);add.bind(3,world);add.bind(4,player);add.bind(5,version);
        add.bind(6,orderId);add.bind(7,coreReceipt);add.bind(8,amount);add.bind(9,before);add.bind(10,now);add.done();
        tx.commit();
        return {Status::Ok,attempt,std::string(world),version,amount,before,now,0,false,true,{},2};
    }catch(const std::runtime_error&){return {Status::StorageError};}
}
Status Life::pinCommissionXpPermit(std::string_view attempt,std::string_view claim,std::string_view player,
    std::string_view world,std::string_view order,std::string_view coreReceipt,std::string_view permit,
    I version,I before,I amount,I issued,I expires,I now) {
    if(!hexKey(attempt)||!hexKey(claim)||!hexKey(player)||!hexKey(world)||!hexKey(permit)||
       !validTime(issued)||!validTime(expires)||!validTime(now)||issued>now||now>=expires||
       version<=0||before<0||amount<1)return Status::Invalid;
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;
        Transaction tx(db);
        const auto plan=frozenCommissionXp(db,player,claim,world,now);
        const auto row=commissionXpAttempt(db,{},claim);
        if(!plan.found||plan.status!=Status::Ok||plan.version!=version||plan.xp!=amount||
           now>=plan.endsAt||expires>plan.endsAt||plan.orderId!=order||plan.coreReceipt!=coreReceipt||
           row.attempt!=attempt||row.world!=world||row.version!=version||row.before!=before||
           issued<row.startedAt||row.protocol!=2||!row.permitId.empty()||row.exactLiveAt)
            return Status::Conflict;
        Statement pin(db,"UPDATE nativeCommissionXp SET permitId=?,permitIssuedAt=?,permitExpiresAt=? "
                         "WHERE attemptId=? AND protocol=2 AND permitId IS NULL AND exactLiveAt IS NULL");
        pin.bind(1,permit);pin.bind(2,issued);pin.bind(3,expires);pin.bind(4,attempt);pin.done();
        if(sqlite3_changes(db)!=1)return Status::Conflict;
        tx.commit();
        return Status::Ok;
    }catch(const std::runtime_error&){return Status::StorageError;}
}
Status Life::observeCommissionXp(std::string_view attempt,I exactAfter,I now) {
    if(!hexKey(attempt)||!validTime(now))return Status::Invalid;
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;
        Transaction tx(db);
        const auto original=commissionXpAttempt(db,attempt);
        if(original.attempt.empty()||original.protocol!=2||original.permitId.empty()||
           now<original.permitIssuedAt||now>original.permitExpiresAt||original.exactLiveAt||
           exactAfter!=original.before+original.amount)return Status::Conflict;
        Statement live(db,"UPDATE nativeCommissionXp SET exactLiveAt=? WHERE attemptId=? AND exactLiveAt IS NULL");
        live.bind(1,now);live.bind(2,attempt);live.done();
        if(sqlite3_changes(db)!=1)return Status::Conflict;
        tx.commit();
        return Status::Ok;
    }catch(const std::runtime_error&){return Status::StorageError;}
}
NativeCommissionXp Life::commissionXpReviewTarget(std::string_view attempt) const {
    if(!hexKey(attempt))return {Status::Invalid};
    std::lock_guard lock(impl_->mutex);
    try {return commissionXpAttempt(impl_->db,attempt);}
    catch(const std::runtime_error&){return {Status::StorageError};}
}
Status Life::reviewCommissionXp(std::string_view attempt,std::string_view reviewer,std::string_view traceHash,
    std::string_view reloadHash,I now) {
    if(!hexKey(attempt)||!hexKey(reviewer)||!xpEvidenceHash(traceHash)||!xpEvidenceHash(reloadHash)||
       traceHash==reloadHash||!validTime(now))return Status::Invalid;
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;
        Transaction tx(db);
        const auto target=commissionXpAttempt(db,attempt);
        if(target.attempt.empty()||!target.exactLiveAt||now<=target.exactLiveAt)return Status::Conflict;
        Statement prior(db,"SELECT reviewer,traceHash,reloadHash FROM nativeCommissionXpReviews WHERE attemptId=?");
        prior.bind(1,attempt);
        if(prior.row())return prior.string(0)==reviewer&&prior.string(1)==traceHash&&prior.string(2)==reloadHash?
            Status::Ok:Status::Conflict;
        if(consumedXpEvidence(db,traceHash,reloadHash))return Status::Conflict;
        Statement review(db,"INSERT INTO nativeCommissionXpReviews VALUES(?,?,?,?,?)");
        review.bind(1,attempt);review.bind(2,reviewer);review.bind(3,traceHash);review.bind(4,reloadHash);
        review.bind(5,now);review.done();
        Statement progress(db,"UPDATE profiles SET xpEarned=xpEarned+? "
                              "WHERE player=(SELECT player FROM nativeCommissionXp WHERE attemptId=?) AND xpEarned<=?");
        progress.bind(1,target.amount);progress.bind(2,attempt);progress.bind(3,maxCounter-target.amount);progress.done();
        if(sqlite3_changes(db)!=1)return Status::Conflict;
        tx.commit();
        return Status::Ok;
    }catch(const std::runtime_error&){return Status::StorageError;}
}
CheckinMaterialRoute Life::checkinMaterialRoute(std::string_view player,std::string_view claim,
    std::string_view world,I now,I originalId,I day,std::string_view coreReceipt,
    std::uint32_t itemCode,std::uint32_t count) {
    if(!hexKey(player)||!hexKey(claim)||!hexKey(world)||!validTime(now)||originalId<0)
        return {Status::Invalid};
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;
        Transaction tx(db);
        const auto ledger=checkinLedgerRow(db,player,claim);
        if(!ledger.plan.found||ledger.world!=world||!hexKey(ledger.coreReceipt)||
           ledger.completedAt<ledger.boundAt||ledger.completedAt>now||ledger.settled||
           ledger.plan.day!=shanghaiCycle(ledger.completedAt).day||
           ledger.plan.day!=shanghaiCycle(now).day)
            return {Status::Conflict};
        Statement source(db,R"SQL(
SELECT c.item,c.itemCount FROM checkinClaims c
 JOIN checkinSettlementLegs l ON l.player=c.player AND l.day=c.day AND l.kind=3
 AND l.item=c.item AND l.itemCount=c.itemCount AND l.intentKey='life.checkin.v1/'||c.receipt||'/item'
 WHERE c.player=? AND c.day=? AND c.receipt=? AND c.planVersion=1
)SQL");
        source.bind(1,player);source.bind(2,ledger.plan.day);source.bind(3,claim);
        if(!source.row())return {Status::Ok}; // No material leg (coin already handled), never invent one.
        const auto item=source.string(0);
        const auto units=source.integer(1);
        if(units<1||units>16)return {Status::Conflict};
        std::uint32_t code{};
        for(std::uint32_t i=1;i<=eternal::sdk::checkinMaterials.size();++i)
            if(const auto* spec=eternal::sdk::checkinMaterial(i,static_cast<std::uint32_t>(units));
               spec&&spec->item==item){code=i;break;}
        if(!code)return {Status::Ok}; // No approved native stack mapping. Keep the original freeze intact.
        if(originalId) {
            if(day!=ledger.plan.day||coreReceipt!=ledger.coreReceipt||itemCode!=code||count!=units)
                return {Status::Conflict};
            Statement link(db,"INSERT INTO checkinMaterialRoutes(player,day,originalId) VALUES(?,?,?) "
                              "ON CONFLICT(player,day) DO NOTHING");
            link.bind(1,player);link.bind(2,day);link.bind(3,originalId);link.done();
        }
        Statement old(db,"SELECT originalId FROM checkinMaterialRoutes WHERE player=? AND day=?");
        old.bind(1,player);old.bind(2,ledger.plan.day);
        const auto original=old.row()?old.integer(0):0;
        if(originalId&&originalId!=original)return {Status::Conflict};
        tx.commit();
        return {Status::Ok,ledger.plan.day,original,ledger.coreReceipt,code,static_cast<std::uint32_t>(units)};
    }catch(const std::runtime_error&){return {Status::StorageError};}
}
namespace {
OrdinaryClosurePlan closurePlan(sqlite3* db,std::string_view player,std::string_view claim,std::string_view world,I now) {
    const auto ledger=checkinLedgerRow(db,player,claim);
    if(!ledger.plan.found||ledger.world!=world||!hexKey(ledger.coreReceipt)||
       ledger.completedAt<ledger.boundAt||ledger.boundAt<ledger.submittedAt||ledger.completedAt>now||
       shanghaiCycle(ledger.completedAt).day!=ledger.plan.day)return {Status::Conflict};
    OrdinaryClosurePlan out{Status::Ok};
    out.day=ledger.plan.day;out.coreReceipt=ledger.coreReceipt;out.coreCommittedAt=ledger.completedAt;
    Statement legs(db,R"SQL(
SELECT c.item,c.itemCount,c.extraCoinMinor,x.xp,m.intentKey,m.item,m.itemCount,
       k.originalId,s.settledAt,f.finalizedAt
 FROM checkinClaims c
 JOIN checkins s ON s.player=c.player AND s.day=c.day
 JOIN checkinSettlementLegs x ON x.player=c.player AND x.day=c.day AND x.kind=2
  AND x.intentKey='life.checkin.v1/'||c.receipt||'/xp' AND x.xp=c.xp AND x.xp BETWEEN 60 AND 120
 LEFT JOIN checkinSettlementLegs m ON m.player=c.player AND m.day=c.day AND m.kind=3
 LEFT JOIN checkinMaterialRoutes k ON k.player=c.player AND k.day=c.day
 LEFT JOIN checkinOrdinaryFinalizations f ON f.player=c.player AND f.day=c.day
 WHERE c.player=? AND c.day=? AND c.receipt=? AND c.planVersion=1
)SQL");
    legs.bind(1,player);legs.bind(2,out.day);legs.bind(3,claim);
    if(!legs.row())return {Status::Conflict};
    const auto item=legs.string(0);
    const auto count=legs.integer(1);
    const auto extraCoin=legs.integer(2);
    const auto itemLeg=legs.string(4);
    const auto recorded=legs.integer(9);
    if((ledger.settled&&(!recorded||legs.integer(8)!=recorded||recorded>now))||
       (!ledger.settled&&recorded))return {Status::Conflict};
    out.recordedAt=recorded;
    if(item.empty()){
        // Explicit extra purse instead of item; an accidental missing material record never qualifies.
        if(count!=1||extraCoin<5000||extraCoin>10000||!itemLeg.empty()||legs.integer(7))return {Status::Conflict};
    }else{
        if(extraCoin||count<1||count>16||itemLeg!="life.checkin.v1/"+std::string(claim)+"/item"||
           item!=legs.string(5)||count!=legs.integer(6))return {Status::Conflict};
        for(std::uint32_t code=1;code<=eternal::sdk::checkinMaterials.size();++code)
            if(const auto* spec=eternal::sdk::checkinMaterial(code,static_cast<std::uint32_t>(count));
               spec&&spec->item==item){out.itemCode=code;break;}
        if(!out.itemCode){out.unsupported=true;return out;}
        out.count=static_cast<std::uint32_t>(count);
        out.materialId=legs.integer(7);
        if(out.materialId<=0)return out;
    }
    const auto xp=xpAttempt(db,{},player,claim);
    if(xp.attempt.empty()||!xp.verified)return out;
    if(xp.world!=world||xp.day!=out.day||xp.amount!=legs.integer(3)||xp.startedAt<ledger.completedAt||
       xp.exactLiveAt<xp.startedAt||xp.exactLiveAt>now)return {Status::Conflict};
    Statement audit(db,"SELECT reviewer,traceHash,reloadHash,reviewedAt FROM nativeCheckinXpReviews WHERE attemptId=?");
    audit.bind(1,xp.attempt);
    if(!audit.row()||!hexKey(audit.string(0))||!xpEvidenceHash(audit.string(1))||
       !xpEvidenceHash(audit.string(2))||audit.string(1)==audit.string(2)||
       audit.integer(3)<=xp.exactLiveAt||audit.integer(3)>now||(recorded&&audit.integer(3)>recorded))
        return {Status::Conflict};
    out.xpAttempt=xp.attempt;out.ready=true;
    return out;
}
}
OrdinaryClosurePlan Life::ordinaryClosurePlan(std::string_view player,std::string_view claim,
                                               std::string_view world,I now) const {
    if(!hexKey(player)||!hexKey(claim)||!hexKey(world)||!validTime(now))return {Status::Invalid};
    std::lock_guard lock(impl_->mutex);
    try {return closurePlan(impl_->db,player,claim,world,now);}
    catch(const std::runtime_error&){return {Status::StorageError};}
}
OrdinaryClosurePlan Life::finalizeOrdinaryCheckin(std::string_view player,std::string_view claim,std::string_view world,
    std::string_view provenCoreReceipt,const CheckinSavedMaterial* material,I now) {
    if(!hexKey(player)||!hexKey(claim)||!hexKey(world)||!hexKey(provenCoreReceipt)||!validTime(now))
        return {Status::Invalid};
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;
        Transaction tx(db);
        auto plan=closurePlan(db,player,claim,world,now);
        if(plan.status!=Status::Ok||!plan.ready)return plan;
        if(plan.coreReceipt!=provenCoreReceipt||bool(material)!=(plan.materialId>0))return {Status::Conflict};
        const CheckinSavedMaterial none{};
        const auto& proof=material?*material:none;
        if(material&&(proof.id!=plan.materialId||proof.code!=plan.itemCode||proof.count!=plan.count||proof.attempt<=0||
           proof.slot>=36||proof.reviewedAt<plan.coreCommittedAt||proof.reviewedAt>now||
           !xpEvidenceHash(proof.beforeHash)||!xpEvidenceHash(proof.afterHash)||proof.beforeHash==proof.afterHash||
           !xpEvidenceHash(proof.proofHash)))return {Status::Conflict};
        if(plan.recordedAt) {
            Statement prior(db,"SELECT claimReceipt,coreReceipt,xpAttempt,materialId,materialAttempt,materialSlot,"
                               "materialBeforeHash,materialAfterHash,materialProofHash,materialReviewedAt "
                               "FROM checkinOrdinaryFinalizations WHERE player=? AND day=?");
            prior.bind(1,player);prior.bind(2,plan.day);
            if(!prior.row()||prior.string(0)!=claim||prior.string(1)!=provenCoreReceipt||prior.string(2)!=plan.xpAttempt||
               prior.integer(3)!=proof.id||prior.integer(4)!=proof.attempt||prior.integer(5)!=proof.slot||
               prior.string(6)!=proof.beforeHash||prior.string(7)!=proof.afterHash||prior.string(8)!=proof.proofHash||
               prior.integer(9)!=proof.reviewedAt||proof.reviewedAt>plan.recordedAt)return {Status::Conflict};
            return plan; // Exact read-only replay.
        }
        Statement add(db,R"SQL(
INSERT INTO checkinOrdinaryFinalizations(player,day,claimReceipt,coreReceipt,xpAttempt,
 materialId,materialAttempt,materialSlot,materialBeforeHash,materialAfterHash,materialProofHash,materialReviewedAt,finalizedAt)
 VALUES(?,?,?,?,?,NULLIF(?,0),NULLIF(?,0),CASE WHEN ?=0 THEN NULL ELSE ? END,NULLIF(?,''),NULLIF(?,''),NULLIF(?,''),NULLIF(?,0),?)
)SQL");
        add.bind(1,player);add.bind(2,plan.day);add.bind(3,claim);add.bind(4,provenCoreReceipt);add.bind(5,plan.xpAttempt);
        add.bind(6,proof.id);add.bind(7,proof.attempt);add.bind(8,proof.id);add.bind(9,proof.slot);
        add.bind(10,proof.beforeHash);add.bind(11,proof.afterHash);add.bind(12,proof.proofHash);
        add.bind(13,proof.reviewedAt);add.bind(14,now);add.done();
        Statement settled(db,"UPDATE checkins SET settledAt=? WHERE player=? AND day=? AND settledAt IS NULL");
        settled.bind(1,now);settled.bind(2,player);settled.bind(3,plan.day);settled.done();
        if(sqlite3_changes(db)!=1)return {Status::Conflict};
        recognizeStreakMilestones(db,player,world,plan.day,claim,false,now);
        tx.commit();
        plan.recordedAt=now;
        return plan;
    }catch(const std::runtime_error&){return {Status::StorageError};}
}
NativeCheckinXp Life::beginCheckinXp(std::string_view player,std::string_view claim,std::string_view world,
                                     I before,I now) {
    if(!hexKey(player)||!hexKey(claim)||!hexKey(world)||!validTime(now)||before<0||before>1000000000)
        return {Status::Invalid};
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;
        Transaction tx(db);
        const auto ledger=checkinLedgerRow(db,player,claim);
        if(!ledger.plan.found||ledger.world!=world||!hexKey(ledger.coreReceipt)||
           ledger.completedAt<ledger.boundAt||ledger.completedAt>now||
           ledger.plan.day!=shanghaiCycle(ledger.completedAt).day)
            return {Status::Conflict};
        const auto prior=xpAttempt(db,{},player,claim);
        if(!prior.attempt.empty())return prior; // Never authorize a second native write.
        if(ledger.settled||ledger.plan.day!=shanghaiCycle(now).day)return {Status::Conflict};
        Statement source(db,"SELECT x.xp FROM checkinClaims c JOIN checkinSettlementLegs x "
                            "ON x.player=c.player AND x.day=c.day AND x.kind=2 AND x.xp=c.xp "
                            "AND x.intentKey='life.checkin.v1/'||c.receipt||'/xp' "
                            "WHERE c.player=? AND c.receipt=? AND c.day=? AND x.xp BETWEEN 60 AND 120");
        source.bind(1,player);source.bind(2,claim);source.bind(3,ledger.plan.day);
        if(!source.row())return {Status::Conflict};
        const auto amount=source.integer(0);
        std::random_device rng;
        const auto id=randomHex(rng);
        if(!hexKey(id))return {Status::StorageError};
        Statement add(db,"INSERT INTO nativeCheckinXp(attemptId,player,day,world,claimReceipt,coreReceipt,xp,beforeXp,startedAt) "
                         "VALUES(?,?,?,?,?,?,?,?,?)");
        add.bind(1,id);add.bind(2,player);add.bind(3,ledger.plan.day);add.bind(4,world);add.bind(5,claim);
        add.bind(6,ledger.coreReceipt);add.bind(7,amount);add.bind(8,before);add.bind(9,now);add.done();
        tx.commit();
        return {Status::Ok,id,std::string(world),ledger.plan.day,amount,before,now,0,false,true};
    }catch(const std::runtime_error&){return {Status::StorageError};}
}
Status Life::observeCheckinXp(std::string_view attempt,I exactAfter,I now) {
    if(!hexKey(attempt)||!validTime(now))return Status::Invalid;
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;
        Transaction tx(db);
        const auto original=xpAttempt(db,attempt);
        if(original.attempt.empty()||now<original.startedAt||now-original.startedAt>10000||
           original.exactLiveAt||exactAfter!=original.before+original.amount)return Status::Conflict;
        Statement live(db,"UPDATE nativeCheckinXp SET exactLiveAt=? WHERE attemptId=? AND exactLiveAt IS NULL");
        live.bind(1,now);live.bind(2,attempt);live.done();
        if(sqlite3_changes(db)!=1)return Status::Conflict;
        tx.commit();
        return Status::Ok;
    }catch(const std::runtime_error&){return Status::StorageError;}
}
NativeCheckinXp Life::checkinXpStatus(std::string_view player,std::string_view claim) const {
    if(!hexKey(player)||!hexKey(claim))return {Status::Invalid};
    std::lock_guard lock(impl_->mutex);
    try {return xpAttempt(impl_->db,{},player,claim);}
    catch(const std::runtime_error&){return {Status::StorageError};}
}
NativeCheckinXp Life::checkinXpReviewTarget(std::string_view attempt) const {
    if(!hexKey(attempt))return {Status::Invalid};
    std::lock_guard lock(impl_->mutex);
    try {return xpAttempt(impl_->db,attempt);}
    catch(const std::runtime_error&){return {Status::StorageError};}
}
Status Life::reviewCheckinXp(std::string_view attempt,std::string_view reviewer,std::string_view traceHash,
                            std::string_view reloadHash,I now) {
    if(!hexKey(attempt)||!hexKey(reviewer)||!xpEvidenceHash(traceHash)||!xpEvidenceHash(reloadHash)||
       traceHash==reloadHash||!validTime(now))return Status::Invalid;
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;
        Transaction tx(db);
        const auto target=xpAttempt(db,attempt);
        if(target.attempt.empty()||!target.exactLiveAt||now<=target.exactLiveAt)return Status::Conflict;
        Statement prior(db,"SELECT reviewer,traceHash,reloadHash FROM nativeCheckinXpReviews WHERE attemptId=?");
        prior.bind(1,attempt);
        if(prior.row())return prior.string(0)==reviewer&&prior.string(1)==traceHash&&prior.string(2)==reloadHash?
            Status::Ok:Status::Conflict;
        // Evidence may not be reused in either role. Matching endpoint totals alone are not evidence.
        if(consumedXpEvidence(db,traceHash,reloadHash))return Status::Conflict;
        Statement review(db,"INSERT INTO nativeCheckinXpReviews VALUES(?,?,?,?,?)");
        review.bind(1,attempt);review.bind(2,reviewer);review.bind(3,traceHash);review.bind(4,reloadHash);
        review.bind(5,now);review.done();
        Statement progress(db,"UPDATE profiles SET xpEarned=xpEarned+? "
                              "WHERE player=(SELECT player FROM nativeCheckinXp WHERE attemptId=?) AND xpEarned<=?");
        progress.bind(1,target.amount);progress.bind(2,attempt);progress.bind(3,maxCounter-target.amount);progress.done();
        if(sqlite3_changes(db)!=1)return Status::Conflict;
        tx.commit();
        return Status::Ok;
    }catch(const std::runtime_error&){return Status::StorageError;}
}
namespace {
HistoricalMakeup makeupFromRow(const Statement& q,I missed) {
    return {Status::Ok,q.string(0),missed,q.integer(1),q.integer(2),q.integer(3),q.integer(4)};
}
I shanghaiCalendarMonth(I now) {
    using namespace std::chrono;
    const year_month_day civil{sys_days{days{(now+8*3600000)/msPerDay}}};
    return civil.ok()?static_cast<int>(civil.year())*100+static_cast<unsigned>(civil.month()):0;
}
}
HistoricalMakeup Life::reserveHistoricalMakeup(std::string_view player,std::string_view world,
    I missed,I execution,const MakeupReservationAuthority& authority,I now) {
    if(!hexKey(player)||!hexKey(world)||!validTime(now)||missed<0||execution<1||missed>=execution||
       execution-missed>7||execution!=shanghaiCycle(now).day||authority.reviewId<=0||
       !validTime(authority.approvedAt)||authority.approvedAt>now||authority.feeMinor!=15000||
       authority.firstDay<0||authority.firstDay>execution||authority.endDay<=execution||
       authority.endDay-authority.firstDay>31||authority.expectedUpperNumerator<127500||
       authority.expectedUpperNumerator>=150000||!xpEvidenceHash(authority.scopeDigest)||
       !xpEvidenceHash(authority.systemSnapshot)||!xpEvidenceHash(authority.assessmentHash))
        return {Status::Invalid};
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;
        Transaction tx(db);
        if(state(db,player,missed)!=CheckinState::Unrequested)return {Status::Conflict}; // Preserve ordinary records.
        Statement existing(db,"SELECT reservationId,executionDay,calendarMonth,reservedAt,feeMinor,world,commerceReviewId,"
                              "commerceApprovedAt,approvalFirstDay,approvalEndDay,expectedUpperNumerator,scopeDigest,"
                              "systemSnapshot,assessmentHash FROM historicalMakeupRequests WHERE player=? AND missedDay=?");
        existing.bind(1,player);existing.bind(2,missed);
        if(existing.row()) {
            if(existing.string(5)!=world||existing.integer(6)!=authority.reviewId||
               existing.integer(7)!=authority.approvedAt||existing.integer(8)!=authority.firstDay||
               existing.integer(9)!=authority.endDay||existing.integer(10)!=authority.expectedUpperNumerator||
               existing.string(11)!=authority.scopeDigest||existing.string(12)!=authority.systemSnapshot||
               existing.string(13)!=authority.assessmentHash)return {Status::Conflict};
            return makeupFromRow(existing,missed);
        }
        const auto month=shanghaiCalendarMonth(now);
        std::random_device rng;
        const auto id=randomHex(rng);
        if(!hexKey(id)||month<197001||month>999912)return {Status::StorageError};
        ensurePlayer(db,player);
        Statement insert(db,R"SQL(
INSERT INTO historicalMakeupRequests(player,missedDay,reservationId,world,reservedAt,executionDay,calendarMonth,
 feeMinor,planVersion,commerceReviewId,commerceApprovedAt,approvalFirstDay,approvalEndDay,scopeDigest,
 systemSnapshot,assessmentHash,expectedUpperNumerator)
 VALUES(?,?,?,?,?,?,?,15000,1,?,?,?,?,?,?,?,?)
)SQL");
        insert.bind(1,player);insert.bind(2,missed);insert.bind(3,id);insert.bind(4,world);
        insert.bind(5,now);insert.bind(6,execution);insert.bind(7,month);
        insert.bind(8,authority.reviewId);insert.bind(9,authority.approvedAt);insert.bind(10,authority.firstDay);
        insert.bind(11,authority.endDay);insert.bind(12,authority.scopeDigest);insert.bind(13,authority.systemSnapshot);
        insert.bind(14,authority.assessmentHash);insert.bind(15,authority.expectedUpperNumerator);insert.done();
        tx.commit();
        return {Status::Ok,id,missed,execution,month,now,authority.feeMinor,true};
    }catch(const std::runtime_error&){return {Status::StorageError};}
}
HistoricalMakeup Life::historicalMakeup(std::string_view player,I missed) const {
    if(!hexKey(player)||missed<0||missed>2932896)return {Status::Invalid};
    std::lock_guard lock(impl_->mutex);
    try {
        Statement q(impl_->db,"SELECT reservationId,executionDay,calendarMonth,reservedAt,feeMinor "
                              "FROM historicalMakeupRequests WHERE player=? AND missedDay=?");
        q.bind(1,player);q.bind(2,missed);
        return q.row()?makeupFromRow(q,missed):HistoricalMakeup{Status::Ok};
    }catch(const std::runtime_error&){return {Status::StorageError};}
}
HistoricalMakeupOriginal Life::historicalMakeupOriginal(std::string_view player,std::string_view world,I missed) const {
    if(!hexKey(player)||!hexKey(world)||missed<0||missed>2932896)return {{Status::Invalid}};
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;
        Statement q(db,"SELECT reservationId,executionDay,calendarMonth,reservedAt,feeMinor,world,commerceReviewId,"
                       "commerceApprovedAt,approvalFirstDay,approvalEndDay,expectedUpperNumerator,scopeDigest,"
                       "systemSnapshot,assessmentHash,planVersion FROM historicalMakeupRequests WHERE player=? AND missedDay=?");
        q.bind(1,player);q.bind(2,missed);
        if(!q.row())return {{Status::Ok}};
        if(q.string(5)!=world||q.integer(14)!=1)return {{Status::Conflict}};
        return {makeupFromRow(q,missed),std::string(world),
            {q.integer(6),q.integer(7),q.integer(8),q.integer(9),q.integer(4),q.integer(10),
             q.string(11),q.string(12),q.string(13)},state(db,player,missed)!=CheckinState::Unrequested};
    }catch(const std::runtime_error&){return {{Status::StorageError}};}
}
HistoricalMakeupStart Life::historicalMakeupStart(std::string_view player,std::string_view world,
    std::string_view reservation,I missed,I charged,I now,bool stage) {
    if(!hexKey(player)||!hexKey(world)||!hexKey(reservation)||!validTime(now)||missed<0||missed>2932896||
       (stage&&(charged!=shanghaiCycle(now).day||charged<=missed||charged-missed>7))||(!stage&&charged))
        return {Status::Invalid};
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;
        std::optional<Transaction> tx;
        if(stage)tx.emplace(db);
        Statement original(db,"SELECT world,reservationId,reservedAt,executionDay,approvalEndDay,feeMinor,planVersion"
                              " FROM historicalMakeupRequests WHERE player=? AND missedDay=?");
        original.bind(1,player);original.bind(2,missed);
        if(!original.row()||original.string(0)!=world||original.string(1)!=reservation||
           original.integer(2)>now||original.integer(5)!=15000||original.integer(6)!=1)return {Status::Conflict};
        Statement old(db,"SELECT startId,world,reservationId,chargedDay,stagedAt,feeMinor "
                         "FROM historicalMakeupStarts WHERE player=? AND missedDay=?");
        old.bind(1,player);old.bind(2,missed);
        if(old.row()) {
            if(!hexKey(old.string(0))||old.string(1)!=world||old.string(2)!=reservation||old.integer(5)!=15000||
               old.integer(4)<original.integer(2)||old.integer(4)>now||shanghaiCycle(old.integer(4)).day!=old.integer(3))
                return {Status::StorageError};
            return {Status::Ok,old.string(0),old.integer(3),old.integer(4)};
        }
        // A surviving post-fee draw with a missing Core original must never
        // trigger a replacement fee, including after independent rollback.
        Statement paid(db,"SELECT 1 FROM historicalMakeupDraws WHERE player=? AND missedDay=?");
        paid.bind(1,player);paid.bind(2,missed);
        if(paid.row())return stage?HistoricalMakeupStart{Status::Conflict}:
            HistoricalMakeupStart{Status::Ok,{},0,0,false,true};
        if(!stage)return {Status::Ok};
        if(charged<original.integer(3)||charged>=original.integer(4)||
           state(db,player,missed)!=CheckinState::Unrequested)return {Status::Conflict};
        std::random_device rng;
        const auto id=randomHex(rng);
        if(!hexKey(id))return {Status::StorageError};
        Statement pin(db,"INSERT INTO historicalMakeupStarts(player,missedDay,world,reservationId,startId,"
                         "stagedAt,chargedDay,feeMinor) VALUES(?,?,?,?,?,?,?,15000)");
        pin.bind(1,player);pin.bind(2,missed);pin.bind(3,world);pin.bind(4,reservation);
        pin.bind(5,id);pin.bind(6,now);pin.bind(7,charged);pin.done();
        tx->commit();
        return {Status::Ok,id,charged,now,true};
    }catch(const std::runtime_error&){return {Status::StorageError};}
}
HistoricalMakeupDraw Life::historicalMakeupDraw(std::string_view player,const HistoricalMakeupFeeProof& fee,
                                              I now,bool freeze) {
    if(!hexKey(player)||!hexKey(fee.world)||!hexKey(fee.reservation)||!hexKey(fee.order)||!hexKey(fee.receipt)||
       fee.order==fee.receipt||!validTime(now)||!validTime(fee.committedAt)||fee.committedAt>now||fee.missedDay<0||
       fee.chargedDay!=shanghaiCycle(fee.committedAt).day||fee.chargedDay<=fee.missedDay||
       fee.chargedDay-fee.missedDay>7||fee.feeMinor!=15000)return {Status::Invalid};
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;
        std::optional<Transaction> transaction;
        if(freeze)transaction.emplace(db);
        Statement original(db,R"SQL(
SELECT world,reservationId,reservedAt,executionDay,approvalFirstDay,approvalEndDay,feeMinor,planVersion
  FROM historicalMakeupRequests WHERE player=? AND missedDay=?
)SQL");
        original.bind(1,player);original.bind(2,fee.missedDay);
        if(!original.row()||original.string(0)!=fee.world||original.string(1)!=fee.reservation||
           original.integer(2)>fee.committedAt||original.integer(3)>fee.chargedDay||
           original.integer(4)>fee.chargedDay||original.integer(5)<=fee.chargedDay||
           original.integer(6)!=fee.feeMinor||original.integer(7)!=1||
           state(db,player,fee.missedDay)!=CheckinState::Unrequested)return {Status::Conflict};
        Statement existing(db,R"SQL(
SELECT world,reservationId,feeOrder,feeReceipt,chargedDay,feeCommittedAt,frozenAt,planVersion,
       baseCoinMinor,xp,reputation,itemCount,extraCoinMinor,item
 FROM historicalMakeupDraws WHERE player=? AND missedDay=?
)SQL");
        existing.bind(1,player);existing.bind(2,fee.missedDay);
        const auto found=existing.row();
        if(!found&&!freeze)return {Status::Ok};
        if(found&&(existing.string(0)!=fee.world||existing.string(1)!=fee.reservation||
                   existing.string(2)!=fee.order||existing.string(3)!=fee.receipt||
                   existing.integer(4)!=fee.chargedDay||existing.integer(5)!=fee.committedAt||
                   existing.integer(6)<fee.committedAt||existing.integer(6)>now||existing.integer(7)!=1))
            return {Status::Conflict};
        const auto pool=detail::decodeOriginalMakeupV1(fee.receipt);
        if(!pool)return {Status::StorageError};
        if(found) {
            if(existing.integer(8)!=pool->baseCoinMinor||existing.integer(9)!=pool->xp||
               existing.integer(10)!=pool->reputation||existing.integer(11)!=pool->itemCount||
               existing.integer(12)!=pool->extraCoinMinor||existing.string(13)!=pool->item)
                return {Status::StorageError};
            return {Status::Ok,true,false,existing.integer(6),pool->baseCoinMinor,pool->xp,
                pool->reputation,pool->itemCount,pool->extraCoinMinor,std::string(pool->item)};
        }
        Statement insert(db,R"SQL(
INSERT INTO historicalMakeupDraws(player,missedDay,world,reservationId,feeOrder,feeReceipt,chargedDay,feeCommittedAt,
    frozenAt,planVersion,baseCoinMinor,xp,reputation,itemCount,extraCoinMinor,item)
 VALUES(?,?,?,?,?,?,?,?,?,1,?,?,?,?,?,?)
)SQL");
        insert.bind(1,player);insert.bind(2,fee.missedDay);insert.bind(3,fee.world);insert.bind(4,fee.reservation);
        insert.bind(5,fee.order);insert.bind(6,fee.receipt);insert.bind(7,fee.chargedDay);
        insert.bind(8,fee.committedAt);insert.bind(9,now);insert.bind(10,pool->baseCoinMinor);insert.bind(11,pool->xp);
        insert.bind(12,pool->reputation);insert.bind(13,pool->itemCount);insert.bind(14,pool->extraCoinMinor);
        insert.bind(15,pool->item);insert.done();
        transaction->commit();
        return {Status::Ok,true,true,now,pool->baseCoinMinor,pool->xp,pool->reputation,
            pool->itemCount,pool->extraCoinMinor,std::string(pool->item)};
    }catch(const std::runtime_error&){return {Status::StorageError};}
}
namespace {
constexpr I makeupXpLimit=1'000'000'000;
constexpr I makeupXpLease=15'000;
bool makeupXpScope(const HistoricalMakeupXpScope& s,I now) {
    return hexKey(s.player)&&hexKey(s.world)&&hexKey(s.reservation)&&hexKey(s.feeOrder)&&hexKey(s.feeReceipt)&&
        s.feeOrder!=s.feeReceipt&&s.missedDay>=0&&s.missedDay<=2932896&&validTime(now)&&
        validTime(s.frozenAt)&&s.frozenAt<=now&&s.xp>=60&&s.xp<=120;
}
bool matchesHistoricalMakeupXp(sqlite3* db,const HistoricalMakeupXpScope& s) {
    Statement q(db,R"SQL(
SELECT 1 FROM historicalMakeupDraws d WHERE player=? AND missedDay=? AND world=? AND reservationId=?
  AND feeOrder=? AND feeReceipt=? AND planVersion=1 AND frozenAt=? AND xp=?
  AND NOT EXISTS (SELECT 1 FROM checkins c WHERE c.player=d.player AND c.day=d.missedDay)
)SQL");
    q.bind(1,s.player);q.bind(2,s.missedDay);q.bind(3,s.world);q.bind(4,s.reservation);
    q.bind(5,s.feeOrder);q.bind(6,s.feeReceipt);q.bind(7,s.frozenAt);q.bind(8,s.xp);
    return q.row();
}
HistoricalMakeupXpAttempt originalMakeupXp(sqlite3* db,std::string_view attempt,
                                          std::string_view player={},I missed=-1) {
    Statement q(db,R"SQL(
SELECT a.attemptId,a.world,a.missedDay,a.amount,a.beforeXp,a.stagedAt,l.observedAt,r.reviewedAt
 FROM historicalMakeupXpAttempts a JOIN historicalMakeupDraws d ON d.player=a.player AND d.missedDay=a.missedDay
   AND d.world=a.world AND d.reservationId=a.reservation AND d.feeOrder=a.feeOrder AND d.feeReceipt=a.feeReceipt
   AND d.planVersion=1 AND d.xp=a.amount AND d.frozenAt<=a.stagedAt
 LEFT JOIN historicalMakeupXpLive l USING(attemptId)
 LEFT JOIN historicalMakeupXpReviews r USING(attemptId)
 WHERE ((?1<>'' AND a.attemptId=?1) OR (?2<>'' AND a.player=?2 AND a.missedDay=?3))
 AND NOT EXISTS(SELECT 1 FROM checkins c WHERE c.player=a.player AND c.day=a.missedDay)
)SQL");
    q.bind(1,attempt);q.bind(2,player);q.bind(3,missed);
    if(!q.row())return {Status::Ok};
    return {Status::Ok,q.string(0),q.string(1),q.integer(2),q.integer(3),q.integer(4),
        q.integer(5),q.integer(6),q.integer(7)};
}
}
HistoricalMakeupXpAttempt Life::historicalMakeupXp(const HistoricalMakeupXpScope& scope,I before,I now,bool stage) {
    if(!makeupXpScope(scope,now)||(stage&&(before<0||before>makeupXpLimit-scope.xp))||(!stage&&before))
        return {Status::Invalid};
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;
        std::optional<Transaction> tx;
        if(stage)tx.emplace(db);
        if(!matchesHistoricalMakeupXp(db,scope))return {Status::Conflict};
        const auto old=originalMakeupXp(db,{},scope.player,scope.missedDay);
        if(!old.attempt.empty()||!stage)return old;
        std::random_device rng;
        const auto attempt=randomHex(rng);
        if(!hexKey(attempt))return {Status::StorageError};
        Statement add(db,"INSERT INTO historicalMakeupXpAttempts(player,missedDay,world,reservation,feeOrder,feeReceipt,"
                         "attemptId,amount,beforeXp,stagedAt) VALUES(?,?,?,?,?,?,?,?,?,?)");
        add.bind(1,scope.player);add.bind(2,scope.missedDay);add.bind(3,scope.world);add.bind(4,scope.reservation);
        add.bind(5,scope.feeOrder);add.bind(6,scope.feeReceipt);add.bind(7,attempt);add.bind(8,scope.xp);
        add.bind(9,before);add.bind(10,now);add.done();
        tx->commit();
        return {Status::Ok,attempt,std::string(scope.world),scope.missedDay,scope.xp,before,now,0,0,true};
    }catch(const std::runtime_error&){return {Status::StorageError};}
}
Status Life::pinHistoricalMakeupXp(const HistoricalMakeupXpScope& scope,std::string_view attempt,std::string_view permit,
    I before,I staged,I issued,I expires,I now) {
    if(!makeupXpScope(scope,now)||!hexKey(attempt)||!hexKey(permit)||before<0||before>makeupXpLimit-scope.xp||
       !validTime(staged)||!validTime(issued)||!validTime(expires)||issued<staged||issued-staged>makeupXpLease||
       issued>now||now>=expires||expires-issued!=makeupXpLease)return Status::Invalid;
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;
        Transaction tx(db);
        if(!matchesHistoricalMakeupXp(db,scope))return Status::Conflict;
        const auto row=originalMakeupXp(db,{},scope.player,scope.missedDay);
        if(row.attempt!=attempt||row.world!=scope.world||row.stagedAt!=staged||row.before!=before||row.xp!=scope.xp)
            return Status::Conflict;
        Statement pin(db,"INSERT INTO historicalMakeupXpHandoffs(attemptId,permitId,issuedAt,pinnedAt,expiresAt)"
                         " VALUES(?,?,?,?,?) ON CONFLICT(attemptId) DO NOTHING");
        pin.bind(1,attempt);pin.bind(2,permit);pin.bind(3,issued);pin.bind(4,now);pin.bind(5,expires);pin.done();
        if(sqlite3_changes(db)!=1)return Status::Conflict;
        tx.commit();
        return Status::Ok;
    }catch(const std::runtime_error&){return Status::StorageError;}
}
Status Life::observeHistoricalMakeupXp(std::string_view attempt,I after,I now) {
    if(!hexKey(attempt)||!validTime(now))return Status::Invalid;
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;
        Transaction tx(db);
        const auto row=originalMakeupXp(db,attempt);
        if(row.attempt.empty()||row.liveAt||after!=row.before+row.xp)return Status::Conflict;
        Statement insert(db,"INSERT INTO historicalMakeupXpLive VALUES(?,?,?)");
        insert.bind(1,attempt);insert.bind(2,after);insert.bind(3,now);insert.done();
        tx.commit();
        return Status::Ok;
    }catch(const std::runtime_error&){return Status::StorageError;}
}
HistoricalMakeupXpAttempt Life::historicalMakeupXpReviewTarget(std::string_view attempt) const {
    if(!hexKey(attempt))return {Status::Invalid};
    std::lock_guard lock(impl_->mutex);
    try{return originalMakeupXp(impl_->db,attempt);}
    catch(const std::runtime_error&){return {Status::StorageError};}
}
Status Life::reviewHistoricalMakeupXp(std::string_view attempt,std::string_view reviewer,
    std::string_view trace,std::string_view reload,I saved,I now) {
    if(!hexKey(attempt)||!hexKey(reviewer)||!xpEvidenceHash(trace)||!xpEvidenceHash(reload)||trace==reload||
       !validTime(now))return Status::Invalid;
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;
        Transaction tx(db);
        const auto row=originalMakeupXp(db,attempt);
        if(row.attempt.empty()||!row.liveAt||now<=row.liveAt||saved!=row.before+row.xp)return Status::Conflict;
        Statement prior(db,"SELECT reviewer,traceHash,reloadHash,savedXp FROM historicalMakeupXpReviews WHERE attemptId=?");
        prior.bind(1,attempt);
        if(prior.row())return prior.string(0)==reviewer&&prior.string(1)==trace&&prior.string(2)==reload&&
            prior.integer(3)==saved?Status::Ok:Status::Conflict;
        if(consumedXpEvidence(db,trace,reload))return Status::Conflict;
        Statement mark(db,"INSERT INTO historicalMakeupXpReviews VALUES(?,?,?,?,?,?)");
        mark.bind(1,attempt);mark.bind(2,reviewer);mark.bind(3,trace);mark.bind(4,reload);
        mark.bind(5,saved);mark.bind(6,now);mark.done();
        Statement progress(db,"UPDATE profiles SET xpEarned=xpEarned+? WHERE player="
                              "(SELECT player FROM historicalMakeupXpAttempts WHERE attemptId=?) AND xpEarned<=?");
        progress.bind(1,row.xp);progress.bind(2,attempt);progress.bind(3,maxCounter-row.xp);progress.done();
        if(sqlite3_changes(db)!=1)return Status::Conflict;
        tx.commit();
        return Status::Ok;
    }catch(const std::runtime_error&){return Status::StorageError;}
}
namespace {
bool streakEpoch(std::string_view epoch) {
    return epoch.size()==16&&epoch!="0000000000000000"&&epoch.find_first_not_of("0123456789abcdef")==epoch.npos;
}
bool validStreak15XpSource(const Streak15XpSource& s,I now) {
    return hexKey(s.player)&&hexKey(s.world)&&hexKey(s.origin)&&hexKey(s.walletOrder)&&hexKey(s.walletReceipt)&&
        s.walletOrder!=s.walletReceipt&&validTime(s.earnedAt)&&validTime(s.walletAt)&&s.earnedAt<=s.walletAt&&
        s.walletAt<=now&&shanghaiCalendarMonth(s.earnedAt)==s.month&&shanghaiCalendarMonth(s.walletAt)==s.month&&
        s.day>=0&&s.day<=shanghaiCycle(s.earnedAt).day;
}
bool matchesStreak15XpSource(sqlite3* db,const Streak15XpSource& s,I now) {
    if (!validStreak15XpSource(s,now)) return false;
    const auto row=readStreak15Original(db,s.player,s.world,s.month,now);
    return row.status==Status::Ok&&row.origin==s.origin&&row.triggerDay==s.day&&row.earnedAt==s.earnedAt&&
        row.madeByMakeup==s.makeup&&row.coinMinor==(s.makeup?0:EC_STREAK15_STANDARD_COIN)&&
        row.xp==EC_STREAK15_XP&&row.reputation==EC_STREAK15_REPUTATION;
}
Streak15XpAttempt originalStreak15Xp(sqlite3* db,std::string_view attempt,
                                     std::string_view player={},I month=0) {
    Statement q(db,R"SQL(
SELECT a.player,a.world,a.originId,a.walletOrder,a.walletReceipt,a.calendarMonth,a.triggerDay,a.earnedAt,a.walletAt,
       a.madeByMakeup,h.permitId,a.attemptId,a.coreEpoch,a.sessionGeneration,a.beforeXp,a.stagedAt,h.issuedAt,h.expiresAt,
       h.pinnedAt,l.observedAt,r.reviewedAt
 FROM lifeStreak15XpAttempts a LEFT JOIN lifeStreak15XpHandoffs h USING(attemptId)
 LEFT JOIN lifeStreak15XpLive l USING(attemptId) LEFT JOIN lifeStreak15XpReviews r USING(attemptId)
 WHERE ((?1<>'' AND a.attemptId=?1) OR (?2<>'' AND a.player=?2 AND a.calendarMonth=?3 AND a.tier=15))
)SQL");
    q.bind(1,attempt);q.bind(2,player);q.bind(3,month);
    if(!q.row())return {Status::Ok};
    return {Status::Ok,{q.string(0),q.string(1),q.string(2),q.string(3),q.string(4),
                       q.integer(5),q.integer(6),q.integer(7),q.integer(8),q.integer(9)!=0},
        {q.string(10),q.string(11),q.string(12),q.integer(13),q.integer(14),q.integer(15),q.integer(16),q.integer(17)},
        q.integer(18),q.integer(19),q.integer(20)};
}
bool validStreak15Lease(const Streak15XpLease& lease,I now) {
    return hexKey(lease.permit)&&hexKey(lease.attempt)&&streakEpoch(lease.epoch)&&lease.generation>0&&
        lease.before>=0&&lease.before<=makeupXpLimit-EC_STREAK15_XP&&validTime(lease.stagedAt)&&
        validTime(lease.issuedAt)&&validTime(lease.expiresAt)&&lease.issuedAt>=lease.stagedAt&&
        lease.issuedAt-lease.stagedAt<=EC_STREAK15_XP_LEASE_MS&&lease.issuedAt<=now&&
        lease.expiresAt-lease.issuedAt==EC_STREAK15_XP_LEASE_MS;
}
bool sameStreak15Stage(const Streak15XpLease& a,const Streak15XpLease& b) {
    return a.attempt==b.attempt&&a.epoch==b.epoch&&a.generation==b.generation&&
        a.before==b.before&&a.stagedAt==b.stagedAt;
}
} // namespace
Streak15XpAttempt Life::streak15Xp(const Streak15XpSource& s,std::string_view epoch,I generation,
                                   I before,I now,bool stage) {
    if (!validTime(now)||!validStreak15XpSource(s,now)||!streakEpoch(epoch)||generation<=0||
        before<0||before>makeupXpLimit-EC_STREAK15_XP||(!stage&&before))
        return {Status::Invalid};
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;
        std::optional<Transaction> tx;
        if(stage)tx.emplace(db);
        if(!matchesStreak15XpSource(db,s,now))return {Status::Conflict};
        const auto found=originalStreak15Xp(db,{},s.player,s.month);
        if (!found.lease.attempt.empty()) return found.source==s&&found.lease.stagedAt<=now&&
            found.observedAt<=now&&found.reviewedAt<=now?found:Streak15XpAttempt{Status::Conflict};
        if(!stage)return {Status::Ok};
        if(shanghaiCalendarMonth(now)!=s.month)return {Status::Conflict};
        std::random_device random;
        const auto attempt=randomHex(random);
        if(!hexKey(attempt))return {Status::StorageError};
        Statement add(db,R"SQL(
INSERT INTO lifeStreak15XpAttempts(attemptId,player,calendarMonth,tier,world,originId,madeByMakeup,triggerDay,earnedAt,
 walletOrder,walletReceipt,walletAt,coreEpoch,sessionGeneration,beforeXp,stagedAt) VALUES(?,?,?,15,?,?,?,?,?,?,?,?,?,?,?,?)
)SQL");
        add.bind(1,attempt);add.bind(2,s.player);add.bind(3,s.month);add.bind(4,s.world);add.bind(5,s.origin);
        add.bind(6,s.makeup?1:0);add.bind(7,s.day);add.bind(8,s.earnedAt);add.bind(9,s.walletOrder);
        add.bind(10,s.walletReceipt);add.bind(11,s.walletAt);add.bind(12,epoch);add.bind(13,generation);
        add.bind(14,before);add.bind(15,now);add.done();
        tx->commit();
        return {Status::Ok,s,{{},attempt,std::string(epoch),generation,before,now},0,0,0,true};
    }catch(const std::runtime_error&){return {Status::StorageError};}
}
Status Life::pinStreak15Xp(const Streak15XpSource& s,const Streak15XpLease& lease,I now) {
    if(!validTime(now)||!validStreak15Lease(lease,now)||now>=lease.expiresAt)return Status::Invalid;
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;Transaction tx(db);
        const auto row=originalStreak15Xp(db,lease.attempt);
        if(row.source!=s||!sameStreak15Stage(row.lease,lease)||!row.lease.permit.empty()||
           !matchesStreak15XpSource(db,s,now))return Status::Conflict;
        Statement store(db,"INSERT INTO lifeStreak15XpHandoffs VALUES(?,?,?,?,?)");
        store.bind(1,lease.attempt);store.bind(2,lease.permit);store.bind(3,lease.issuedAt);store.bind(4,lease.expiresAt);
        store.bind(5,now);store.done();tx.commit();return Status::Ok;
    }catch(const std::runtime_error&){return Status::StorageError;}
}
Status Life::observeStreak15Xp(const Streak15XpSource& s,const Streak15XpLease& lease,I after,I now) {
    if(!validTime(now)||!validStreak15Lease(lease,now)||now>=lease.expiresAt||after!=lease.before+EC_STREAK15_XP)
        return Status::Invalid;
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;Transaction tx(db);
        const auto row=originalStreak15Xp(db,lease.attempt);
        if(row.source!=s||!sameStreak15Stage(row.lease,lease)||row.lease.permit!=lease.permit||
           row.lease.issuedAt!=lease.issuedAt||row.lease.expiresAt!=lease.expiresAt||
           row.pinnedAt<lease.issuedAt||row.pinnedAt>now||row.observedAt||!matchesStreak15XpSource(db,s,now))
            return Status::Conflict;
        Statement event(db,"INSERT INTO lifeStreak15XpLive VALUES(?,?,?)");
        event.bind(1,lease.attempt);event.bind(2,after);event.bind(3,now);event.done();tx.commit();return Status::Ok;
    }catch(const std::runtime_error&){return {Status::StorageError};}
}
Streak15XpAttempt Life::streak15XpReviewTarget(std::string_view attempt,I now) const {
    if(!hexKey(attempt)||!validTime(now))return {Status::Invalid};
    std::lock_guard lock(impl_->mutex);
    try {
        auto row=originalStreak15Xp(impl_->db,attempt);
        if(!row.lease.attempt.empty()&&(row.lease.stagedAt>now||row.observedAt>now||row.reviewedAt>now||
           !matchesStreak15XpSource(impl_->db,row.source,now)))return {Status::Conflict};
        return row;
    }catch(const std::runtime_error&){return {Status::StorageError};}
}
Status Life::reviewStreak15Xp(std::string_view attempt,std::string_view reviewer,std::string_view trace,
                             std::string_view reload,I saved,I now) {
    if(!hexKey(attempt)||!hexKey(reviewer)||!xpEvidenceHash(trace)||!xpEvidenceHash(reload)||trace==reload||
       !validTime(now))return Status::Invalid;
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;Transaction tx(db);
        const auto row=originalStreak15Xp(db,attempt);
        if(row.lease.attempt.empty()||!validStreak15Lease(row.lease,now)||!row.observedAt||
           row.pinnedAt<row.lease.issuedAt||row.observedAt<row.pinnedAt||row.observedAt>=row.lease.expiresAt||
           now<=row.observedAt||row.reviewedAt>now||saved!=row.lease.before+EC_STREAK15_XP||
           !matchesStreak15XpSource(db,row.source,now))return Status::Conflict;
        Statement prior(db,"SELECT reviewer,traceHash,reloadHash,savedXp FROM lifeStreak15XpReviews WHERE attemptId=?");
        prior.bind(1,attempt);
        if(prior.row())return prior.string(0)==reviewer&&prior.string(1)==trace&&prior.string(2)==reload&&
            prior.integer(3)==saved?Status::Ok:Status::Conflict;
        if(consumedXpEvidence(db,trace,reload))return Status::Conflict;
        Statement review(db,"INSERT INTO lifeStreak15XpReviews VALUES(?,?,?,?,?,?)");
        review.bind(1,attempt);review.bind(2,reviewer);review.bind(3,trace);review.bind(4,reload);
        review.bind(5,saved);review.bind(6,now);review.done();
        Statement tally(db,"UPDATE profiles SET xpEarned=xpEarned+? WHERE player=? AND xpEarned<=?");
        tally.bind(1,EC_STREAK15_XP);tally.bind(2,row.source.player);tally.bind(3,maxCounter-EC_STREAK15_XP);tally.done();
        if(sqlite3_changes(db)!=1)return Status::Conflict;
        tx.commit();return Status::Ok;
    }catch(const std::runtime_error&){return Status::StorageError;}
}

namespace {
bool validStreakPackageXpSource(const StreakPackageXpSource& s,I now) {
    return ec_streak_package_xp(s.tier)&&hexKey(s.player)&&hexKey(s.world)&&hexKey(s.origin)&&
        hexKey(s.walletOrder)&&hexKey(s.walletReceipt)&&s.walletOrder!=s.walletReceipt&&validTime(s.earnedAt)&&
        validTime(s.walletAt)&&s.earnedAt<=s.walletAt&&s.walletAt<=now&&shanghaiCalendarMonth(s.earnedAt)==s.month&&
        shanghaiCalendarMonth(s.walletAt)==s.month&&s.day>=0&&s.day<=shanghaiCycle(s.earnedAt).day;
}
bool matchesStreakPackageXpSource(sqlite3* db,const StreakPackageXpSource& s,I now) {
    if(!validStreakPackageXpSource(s,now))return false;
    const auto row=readStreakMaterialOriginal(db,s.player,s.world,s.month,s.tier,now);
    return row.status==Status::Ok&&row.origin==s.origin&&row.triggerDay==s.day&&row.earnedAt==s.earnedAt&&row.makeup==s.makeup;
}
bool validStreakPackageLease(const Streak15XpLease& lease,std::uint32_t tier,I now) {
    return ec_streak_package_xp(tier)&&hexKey(lease.permit)&&hexKey(lease.attempt)&&streakEpoch(lease.epoch)&&
        lease.generation>0&&lease.before>=0&&lease.before<=makeupXpLimit-ec_streak_package_xp(tier)&&
        validTime(lease.stagedAt)&&validTime(lease.issuedAt)&&validTime(lease.expiresAt)&&lease.issuedAt>=lease.stagedAt&&
        lease.issuedAt-lease.stagedAt<=EC_STREAK_PACKAGE_XP_LEASE_MS&&lease.issuedAt<=now&&
        lease.expiresAt-lease.issuedAt==EC_STREAK_PACKAGE_XP_LEASE_MS;
}
StreakPackageXpAttempt originalStreakPackageXp(sqlite3* db,std::string_view attempt,
                                     std::string_view player={},I month=0,std::uint32_t tier=0) {
    Statement q(db,R"SQL(
SELECT a.player,a.world,a.originId,a.walletOrder,a.walletReceipt,a.calendarMonth,a.triggerDay,a.earnedAt,a.walletAt,
       a.madeByMakeup,a.tier,h.permitId,a.attemptId,a.coreEpoch,a.sessionGeneration,a.beforeXp,a.stagedAt,h.issuedAt,h.expiresAt,
       h.pinnedAt,l.observedAt,r.reviewedAt
 FROM lifeStreakPackageXpAttempts a LEFT JOIN lifeStreakPackageXpHandoffs h USING(attemptId)
 LEFT JOIN lifeStreakPackageXpLive l USING(attemptId) LEFT JOIN lifeStreakPackageXpReviews r USING(attemptId)
 WHERE ((?1<>'' AND a.attemptId=?1) OR (?2<>'' AND a.player=?2 AND a.calendarMonth=?3 AND a.tier=?4))
)SQL");
    q.bind(1,attempt);q.bind(2,player);q.bind(3,month);q.bind(4,tier);
    if(!q.row())return {Status::Ok};
    return {Status::Ok,{q.string(0),q.string(1),q.string(2),q.string(3),q.string(4),
                       q.integer(5),q.integer(6),q.integer(7),q.integer(8),static_cast<std::uint32_t>(q.integer(10)),q.integer(9)!=0},
        {q.string(11),q.string(12),q.string(13),q.integer(14),q.integer(15),q.integer(16),q.integer(17),q.integer(18)},
        q.integer(19),q.integer(20),q.integer(21)};
}
} // namespace
Status Life::streakPackageXpReady(std::string_view player,std::string_view world,std::string_view origin,
        I month,I day,I earnedAt,std::uint32_t tier,bool makeup,I before,I now) const {
    const auto xp=ec_streak_package_xp(tier);
    if(!xp||!hexKey(origin)||!validTime(now)||shanghaiCalendarMonth(now)!=month||before<0||before>makeupXpLimit-xp)
        return Status::Invalid;
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;
        const auto o=readStreakMaterialOriginal(db,player,world,month,tier,now);
        if(o.status!=Status::Ok)return o.status;
        if(o.origin!=origin||o.triggerDay!=day||o.earnedAt!=earnedAt||o.makeup!=makeup)return Status::Conflict;
        if(!originalStreakPackageXp(db,{},player,month,tier).lease.attempt.empty())return Status::Conflict;
        Statement tally(db,"SELECT xpEarned FROM profiles WHERE player=?");
        tally.bind(1,player);
        if(!tally.row()||tally.integer(0)<0||tally.integer(0)>maxCounter-xp)return Status::Conflict;
        return Status::Ok;
    }catch(const std::runtime_error&){return Status::StorageError;}
}
StreakPackageXpAttempt Life::streakPackageXp(const StreakPackageXpSource& s,std::string_view epoch,I generation,
                                   I before,I now,bool stage) {
    if (!validTime(now)||!validStreakPackageXpSource(s,now)||!streakEpoch(epoch)||generation<=0||
        before<0||before>makeupXpLimit-ec_streak_package_xp(s.tier)||(!stage&&before))
        return {Status::Invalid};
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;
        std::optional<Transaction> tx;
        if(stage)tx.emplace(db);
        if(!matchesStreakPackageXpSource(db,s,now))return {Status::Conflict};
        const auto found=originalStreakPackageXp(db,{},s.player,s.month,s.tier);
        if (!found.lease.attempt.empty()) return found.source==s&&found.lease.stagedAt<=now&&
            found.observedAt<=now&&found.reviewedAt<=now?found:StreakPackageXpAttempt{Status::Conflict};
        if(!stage)return {Status::Ok};
        if(shanghaiCalendarMonth(now)!=s.month)return {Status::Conflict};
        Statement tally(db,"SELECT xpEarned FROM profiles WHERE player=?");
        tally.bind(1,s.player);
        if(!tally.row()||tally.integer(0)<0||tally.integer(0)>maxCounter-ec_streak_package_xp(s.tier))
            return {Status::Conflict};
        std::random_device random;
        const auto attempt=randomHex(random);
        if(!hexKey(attempt))return {Status::StorageError};
        Statement add(db,R"SQL(
INSERT INTO lifeStreakPackageXpAttempts(attemptId,player,calendarMonth,tier,world,originId,madeByMakeup,triggerDay,earnedAt,
 walletOrder,walletReceipt,walletAt,coreEpoch,sessionGeneration,beforeXp,stagedAt) VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?)
)SQL");
        add.bind(1,attempt);add.bind(2,s.player);add.bind(3,s.month);add.bind(4,s.tier);add.bind(5,s.world);
        add.bind(6,s.origin);add.bind(7,s.makeup?1:0);add.bind(8,s.day);add.bind(9,s.earnedAt);add.bind(10,s.walletOrder);
        add.bind(11,s.walletReceipt);add.bind(12,s.walletAt);add.bind(13,epoch);add.bind(14,generation);
        add.bind(15,before);add.bind(16,now);add.done();
        tx->commit();
        return {Status::Ok,s,{{},attempt,std::string(epoch),generation,before,now},0,0,0,true};
    }catch(const std::runtime_error&){return {Status::StorageError};}
}
Status Life::pinStreakPackageXp(const StreakPackageXpSource& s,const Streak15XpLease& lease,I now) {
    if(!validTime(now)||!validStreakPackageLease(lease,s.tier,now)||now>=lease.expiresAt)return Status::Invalid;
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;Transaction tx(db);
        const auto row=originalStreakPackageXp(db,lease.attempt);
        if(row.source!=s||!sameStreak15Stage(row.lease,lease)||!row.lease.permit.empty()||
           !matchesStreakPackageXpSource(db,s,now))return Status::Conflict;
        Statement store(db,"INSERT INTO lifeStreakPackageXpHandoffs VALUES(?,?,?,?,?)");
        store.bind(1,lease.attempt);store.bind(2,lease.permit);store.bind(3,lease.issuedAt);store.bind(4,lease.expiresAt);
        store.bind(5,now);store.done();tx.commit();return Status::Ok;
    }catch(const std::runtime_error&){return Status::StorageError;}
}
Status Life::observeStreakPackageXp(const StreakPackageXpSource& s,const Streak15XpLease& lease,I after,I now) {
    if(!validTime(now)||!validStreakPackageLease(lease,s.tier,now)||now>=lease.expiresAt||after!=lease.before+ec_streak_package_xp(s.tier))
        return Status::Invalid;
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;Transaction tx(db);
        const auto row=originalStreakPackageXp(db,lease.attempt);
        if(row.source!=s||!sameStreak15Stage(row.lease,lease)||row.lease.permit!=lease.permit||
           row.lease.issuedAt!=lease.issuedAt||row.lease.expiresAt!=lease.expiresAt||
           row.pinnedAt<lease.issuedAt||row.pinnedAt>now||row.observedAt||!matchesStreakPackageXpSource(db,s,now))
            return Status::Conflict;
        Statement event(db,"INSERT INTO lifeStreakPackageXpLive VALUES(?,?,?)");
        event.bind(1,lease.attempt);event.bind(2,after);event.bind(3,now);event.done();tx.commit();return Status::Ok;
    }catch(const std::runtime_error&){return {Status::StorageError};}
}
StreakPackageXpAttempt Life::streakPackageXpReviewTarget(std::string_view attempt,I now) const {
    if(!hexKey(attempt)||!validTime(now))return {Status::Invalid};
    std::lock_guard lock(impl_->mutex);
    try {
        auto row=originalStreakPackageXp(impl_->db,attempt);
        if(!row.lease.attempt.empty()&&(row.lease.stagedAt>now||row.observedAt>now||row.reviewedAt>now||
           !matchesStreakPackageXpSource(impl_->db,row.source,now)))return {Status::Conflict};
        return row;
    }catch(const std::runtime_error&){return {Status::StorageError};}
}
Status Life::reviewStreakPackageXp(std::string_view attempt,std::string_view reviewer,std::string_view trace,
                             std::string_view reload,I saved,I now) {
    if(!hexKey(attempt)||!hexKey(reviewer)||!xpEvidenceHash(trace)||!xpEvidenceHash(reload)||trace==reload||
       !validTime(now))return Status::Invalid;
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;Transaction tx(db);
        const auto row=originalStreakPackageXp(db,attempt);
        if(row.lease.attempt.empty()||!validStreakPackageLease(row.lease,row.source.tier,now)||!row.observedAt||
           row.pinnedAt<row.lease.issuedAt||row.observedAt<row.pinnedAt||row.observedAt>=row.lease.expiresAt||
           now<=row.observedAt||row.reviewedAt>now||saved!=row.lease.before+ec_streak_package_xp(row.source.tier)||
           !matchesStreakPackageXpSource(db,row.source,now))return Status::Conflict;
        Statement prior(db,"SELECT reviewer,traceHash,reloadHash,savedXp FROM lifeStreakPackageXpReviews WHERE attemptId=?");
        prior.bind(1,attempt);
        if(prior.row())return prior.string(0)==reviewer&&prior.string(1)==trace&&prior.string(2)==reload&&
            prior.integer(3)==saved?Status::Ok:Status::Conflict;
        if(consumedXpEvidence(db,trace,reload))return Status::Conflict;
        Statement review(db,"INSERT INTO lifeStreakPackageXpReviews VALUES(?,?,?,?,?,?)");
        review.bind(1,attempt);review.bind(2,reviewer);review.bind(3,trace);review.bind(4,reload);
        review.bind(5,saved);review.bind(6,now);review.done();
        Statement tally(db,"UPDATE profiles SET xpEarned=xpEarned+? WHERE player=? AND xpEarned<=?");
        tally.bind(1,ec_streak_package_xp(row.source.tier));tally.bind(2,row.source.player);tally.bind(3,maxCounter-ec_streak_package_xp(row.source.tier));tally.done();
        if(sqlite3_changes(db)!=1)return Status::Conflict;
        tx.commit();return Status::Ok;
    }catch(const std::runtime_error&){return Status::StorageError;}
}

Streak15Lifecycle Life::streak15Lifecycle(const Streak15LifecycleInput& input,I now,Streak15LifecycleAction action) {
    const auto& s=input.source;
    const bool start=action==Streak15LifecycleAction::Start,close=action==Streak15LifecycleAction::Close;
    const bool verify=close||action==Streak15LifecycleAction::Verify;
    if(!validTime(now)||!hexKey(s.player)||!hexKey(s.world)||!hexKey(s.origin)||!validTime(s.earnedAt)||
       s.earnedAt>now||shanghaiCalendarMonth(s.earnedAt)!=s.month||s.day<0||s.day>shanghaiCycle(s.earnedAt).day||
       (start&&(!hexKey(input.ticket)||!streakEpoch(input.epoch)||input.generation<=0||
                input.before<0||input.before>makeupXpLimit-EC_STREAK15_XP))||
       (verify&&(!validStreak15XpSource(s,now)||!hexKey(input.lease.attempt)||!hexKey(input.lease.permit))))
        return {Status::Invalid};
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;
        std::optional<Transaction> tx;if(start||close)tx.emplace(db);
        const auto base=readStreak15Original(db,s.player,s.world,s.month,now);
        if(base.status!=Status::Ok||base.origin!=s.origin||base.triggerDay!=s.day||base.earnedAt!=s.earnedAt||
           base.madeByMakeup!=s.makeup||base.xp!=EC_STREAK15_XP||base.reputation!=EC_STREAK15_REPUTATION||
           base.coinMinor!=(s.makeup?0:EC_STREAK15_STANDARD_COIN))return {Status::Conflict};
        const I kind=s.makeup?EL_STREAK15_MAKEUP:EL_STREAK15_ORDINARY;
        Streak15Lifecycle result{Status::Ok};
        I fencedBefore{};
        {
            Statement pinned(db,R"SQL(
SELECT world,originId,originKind,triggerDay,earnedAt,ticket,startedAt,beforeXp FROM lifeStreak15Starts
 WHERE player=? AND calendarMonth=? AND tier=15
)SQL");
            pinned.bind(1,s.player);pinned.bind(2,s.month);
            if(pinned.row()) {
                result.ticket=pinned.string(5);result.startedAt=pinned.integer(6);fencedBefore=pinned.integer(7);
                if(pinned.string(0)!=s.world||pinned.string(1)!=s.origin||pinned.integer(2)!=kind||
                   pinned.integer(3)!=s.day||pinned.integer(4)!=s.earnedAt||!hexKey(result.ticket)||
                   result.startedAt<s.earnedAt||result.startedAt>now||fencedBefore<0||
                   fencedBefore>makeupXpLimit-EC_STREAK15_XP)return {Status::Conflict};
            }
        }
        const auto prior=[&](std::string_view trace,std::string_view reload) {
            Statement q(db,R"SQL(
SELECT completionId,world,originId,walletOrder,walletReceipt,xpAttempt,xpPermit,traceHash,reloadHash,closedAt
 FROM lifeStreak15Closures WHERE player=? AND calendarMonth=? AND tier=15
)SQL");
            q.bind(1,s.player);q.bind(2,s.month);
            if(!q.row())return true;
            result.completion=q.string(0);result.closedAt=q.integer(9);
            return hexKey(result.completion)&&q.string(1)==s.world&&q.string(2)==s.origin&&
                result.closedAt>=s.earnedAt&&result.closedAt<=now&&
                (!verify||(result.closedAt>=input.reviewedAt&&q.string(3)==s.walletOrder&&q.string(4)==s.walletReceipt&&
                           q.string(5)==input.lease.attempt&&q.string(6)==input.lease.permit&&q.string(7)==trace&&q.string(8)==reload));
        };
        if(!verify&&!prior({},{}))return {Status::Conflict};
        if(action==Streak15LifecycleAction::State)return result;
        if(start) {
            if(result.startedAt||result.closedAt)return result; // Never renew the one native attempt.
            if(shanghaiCalendarMonth(now)!=s.month||!originalStreak15Xp(db,{},s.player,s.month).lease.attempt.empty())
                return {Status::Conflict};
            Statement burn(db,R"SQL(
INSERT INTO lifeStreak15Starts(player,calendarMonth,tier,world,originId,originKind,triggerDay,earnedAt,
 ticket,coreEpoch,sessionGeneration,beforeXp,startedAt) VALUES(?,?,15,?,?,?,?,?,?,?,?,?,?)
)SQL");
            burn.bind(1,s.player);burn.bind(2,s.month);burn.bind(3,s.world);burn.bind(4,s.origin);
            burn.bind(5,kind);burn.bind(6,s.day);burn.bind(7,s.earnedAt);burn.bind(8,input.ticket);
            burn.bind(9,input.epoch);burn.bind(10,input.generation);burn.bind(11,input.before);burn.bind(12,now);burn.done();
            tx->commit();result.ticket=input.ticket;result.startedAt=now;result.startCreated=true;return result;
        }
        const auto exact=originalStreak15Xp(db,input.lease.attempt);
        if(exact.source!=s||!sameStreak15Stage(exact.lease,input.lease)||exact.lease.permit!=input.lease.permit||
           !validStreak15Lease(exact.lease,now)||exact.pinnedAt<exact.lease.issuedAt||
           exact.observedAt!=input.observedAt||exact.observedAt<exact.pinnedAt||exact.observedAt>=exact.lease.expiresAt||
           exact.reviewedAt!=input.reviewedAt||exact.reviewedAt<=exact.observedAt||exact.reviewedAt>now||
           (result.startedAt&&(result.startedAt>s.walletAt||fencedBefore!=exact.lease.before)))
            return {Status::Conflict};
        if(result.startedAt) {
            Statement session(db,"SELECT coreEpoch,sessionGeneration FROM lifeStreak15Starts WHERE player=? AND calendarMonth=? AND tier=15");
            session.bind(1,s.player);session.bind(2,s.month);
            if(!session.row()||session.string(0)!=exact.lease.epoch||session.integer(1)!=exact.lease.generation)
                return {Status::Conflict};
        }
        Statement review(db,"SELECT traceHash,reloadHash,savedXp,reviewedAt FROM lifeStreak15XpReviews WHERE attemptId=?");
        review.bind(1,input.lease.attempt);
        if(!review.row()||review.integer(2)!=exact.lease.before+EC_STREAK15_XP||
           review.integer(3)!=exact.reviewedAt)return {Status::Conflict};
        const auto trace=review.string(0),reload=review.string(1);
        if(!xpEvidenceHash(trace)||!xpEvidenceHash(reload)||trace==reload||!prior(trace,reload))return {Status::Conflict};
        if(result.closedAt||!close)return result;
        std::random_device rng;
        const auto completion=randomHex(rng);
        if(!hexKey(completion))return {Status::StorageError};
        Statement seal(db,R"SQL(
INSERT INTO lifeStreak15Closures(completionId,player,calendarMonth,tier,world,originId,walletOrder,walletReceipt,
 xpAttempt,xpPermit,traceHash,reloadHash,closedAt) VALUES(?,?,?,15,?,?,?,?,?,?,?,?,?)
)SQL");
        seal.bind(1,completion);seal.bind(2,s.player);seal.bind(3,s.month);seal.bind(4,s.world);seal.bind(5,s.origin);
        seal.bind(6,s.walletOrder);seal.bind(7,s.walletReceipt);seal.bind(8,input.lease.attempt);seal.bind(9,input.lease.permit);
        seal.bind(10,trace);seal.bind(11,reload);seal.bind(12,now);seal.done();
        tx->commit();result.completion=completion;result.closedAt=now;result.closeCreated=true;return result;
    }catch(const std::runtime_error&){return {Status::StorageError};}
}

HistoricalMakeupClose Life::historicalMakeupClose(std::string_view player,const HistoricalMakeupCloseInput& f,
                                                 I now,bool apply) {
    if(!hexKey(player)||!hexKey(f.world)||!hexKey(f.reservation)||!hexKey(f.feeReceipt)||
       !hexKey(f.walletReceipt)||f.walletReceipt==f.feeReceipt||!hexKey(f.xpAttempt)||
       !xpEvidenceHash(f.materialDigest)||!validTime(now)||!validTime(f.walletAt)||!validTime(f.xpAt)||
       f.walletAt>now||f.xpAt>now||f.missedDay<0||f.missedDay>=shanghaiCycle(now).day||
       f.coinMinor<8000||f.coinMinor>26000||f.reputation!=10||f.xp<60||f.xp>120||f.materialId<0||
       (!f.materialId&&(!f.materialAdmission.empty()||f.materialAt))||
       (f.materialId&&(!hexKey(f.materialAdmission)||!validTime(f.materialAt)||f.materialAt>now)))
        return {Status::Invalid};
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;
        std::optional<Transaction> tx;
        if(apply)tx.emplace(db);
        if(state(db,player,f.missedDay)!=CheckinState::Unrequested)return {Status::Conflict};
        Statement original(db,R"SQL(
SELECT d.world,d.reservationId,d.feeReceipt,d.frozenAt,d.baseCoinMinor+d.extraCoinMinor,d.reputation,d.xp,d.item,
       x.attemptId,x.amount,r.reviewedAt,m.originalId,a.admission,a.admittedAt
 FROM historicalMakeupDraws d JOIN historicalMakeupXpAttempts x USING(player,missedDay)
 JOIN historicalMakeupXpReviews r ON r.attemptId=x.attemptId
 JOIN historicalMakeupMaterialLinks m USING(player,missedDay)
 LEFT JOIN historicalMakeupMaterialAdmissions a USING(player,missedDay)
 WHERE d.player=? AND d.missedDay=? AND d.planVersion=1
)SQL");
        original.bind(1,player);original.bind(2,f.missedDay);
        if(!original.row()||original.string(0)!=f.world||original.string(1)!=f.reservation||
           original.string(2)!=f.feeReceipt||original.integer(3)>f.walletAt||
           original.integer(4)!=f.coinMinor||original.integer(5)!=f.reputation||original.integer(6)!=f.xp||
           (original.string(7).empty()!=(f.materialId==0))||original.string(8)!=f.xpAttempt||
           original.integer(9)!=f.xp||original.integer(10)!=f.xpAt||original.integer(11)!=f.materialId||
           original.string(12)!=f.materialAdmission||(f.materialId&&
           (original.integer(13)<=0||original.integer(13)>=f.materialAt)))return {Status::Conflict};
        Statement found(db,R"SQL(
SELECT world,reservation,feeReceipt,walletReceipt,walletAt,coinMinor,reputation,xpAttempt,
       xpAt,xp,materialId,materialAdmission,materialAt,materialDigest,completedAt
 FROM historicalMakeupFinalizations WHERE player=? AND missedDay=?
)SQL");
        found.bind(1,player);found.bind(2,f.missedDay);
        if(found.row()) {
            if(found.string(0)!=f.world||found.string(1)!=f.reservation||found.string(2)!=f.feeReceipt||
               found.string(3)!=f.walletReceipt||found.integer(4)!=f.walletAt||found.integer(5)!=f.coinMinor||
               found.integer(6)!=f.reputation||found.string(7)!=f.xpAttempt||found.integer(8)!=f.xpAt||
               found.integer(9)!=f.xp||found.integer(10)!=f.materialId||found.string(11)!=f.materialAdmission||
               found.integer(12)!=f.materialAt||found.string(13)!=f.materialDigest||
               found.integer(14)>now)return {Status::Conflict};
            return {Status::Ok,true,false,found.integer(14)};
        }
        if(!apply)return {Status::Ok};
        Statement insert(db,R"SQL(
INSERT INTO historicalMakeupFinalizations(player,missedDay,world,reservation,feeReceipt,walletReceipt,walletAt,
 coinMinor,reputation,xpAttempt,xpAt,xp,materialId,materialAdmission,materialAt,materialDigest,completedAt)
 VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?,?, ?,?)
)SQL");
        insert.bind(1,player);insert.bind(2,f.missedDay);insert.bind(3,f.world);
        insert.bind(4,f.reservation);insert.bind(5,f.feeReceipt);insert.bind(6,f.walletReceipt);
        insert.bind(7,f.walletAt);insert.bind(8,f.coinMinor);insert.bind(9,f.reputation);insert.bind(10,f.xpAttempt);
        insert.bind(11,f.xpAt);insert.bind(12,f.xp);
        if(f.materialId) {
            insert.bind(13,f.materialId);insert.bind(14,f.materialAdmission);insert.bind(15,f.materialAt);
        } else {
            insert.bindNull(13);insert.bindNull(14);insert.bindNull(15);
        }
        insert.bind(16,f.materialDigest);insert.bind(17,now);insert.done();
        recognizeStreakMilestones(db,player,f.world,f.missedDay,f.reservation,true,now);
        tx->commit();
        return {Status::Ok,true,true,now};
    }catch(const std::runtime_error&){return {Status::StorageError};}
}
HistoricalMakeupMaterialLink Life::historicalMakeupMaterial(const eternal::sdk::MakeupMaterialOriginal& o,
    std::int64_t id,std::string_view admission,std::int64_t now,std::uint32_t action) {
    using namespace eternal::sdk;
    if(!hexKey(o.player)||!hexKey(o.world)||!hexKey(o.reservation)||!hexKey(o.feeOrder)||!hexKey(o.feeReceipt)||
       !makeupValidTime(now)||now<o.frozenAt||id<0||o.missed<0||
       action>EL_MAKEUP_MATERIAL_ADMIT||(!o.code&&(id||o.count))||
       (o.code&&!checkinMaterial(o.code,o.count))||
       (action==EL_MAKEUP_MATERIAL_BIND&&o.code&&!id)||
       (action==EL_MAKEUP_MATERIAL_ADMIT?(!o.code||!id||!hexKey(admission)):!admission.empty()))
        return {Status::Invalid};
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;
        std::optional<Transaction> tx;
        if(action!=EL_MAKEUP_MATERIAL_LOOKUP)tx.emplace(db);
        Statement source(db,R"SQL(
SELECT world,reservationId,feeOrder,feeReceipt,chargedDay,feeCommittedAt,frozenAt,planVersion,
       baseCoinMinor,xp,reputation,itemCount,extraCoinMinor,item
 FROM historicalMakeupDraws WHERE player=? AND missedDay=?
)SQL");
        source.bind(1,o.player);source.bind(2,o.missed);
        const auto* spec=checkinMaterial(o.code,o.count);
        if(!source.row()||source.string(0)!=o.world||source.string(1)!=o.reservation||
           source.string(2)!=o.feeOrder||source.string(3)!=o.feeReceipt||source.integer(4)!=o.charged||
           source.integer(5)!=o.feeAt||source.integer(6)!=o.frozenAt||source.integer(7)!=1||
           source.integer(8)!=o.baseCoin||source.integer(9)!=o.xp||source.integer(10)!=o.reputation||
           source.integer(11)!=o.count||source.integer(12)!=o.extraCoin||
           source.string(13)!=(spec?spec->item:std::string_view{}))return {Status::Conflict};
        const auto terms=makeupMaterialSealInput(o);
        Statement current(db,R"SQL(
SELECT coalesce(l.originalId,0),l.frozenTerms,l.boundAt,coalesce(a.admission,''),coalesce(a.admittedAt,0)
 FROM historicalMakeupMaterialLinks l LEFT JOIN historicalMakeupMaterialAdmissions a
   ON a.player=l.player AND a.missedDay=l.missedDay
 WHERE l.player=? AND l.missedDay=?
)SQL");
        current.bind(1,o.player);current.bind(2,o.missed);
        if(!current.row()) {
            if(action!=EL_MAKEUP_MATERIAL_BIND)return {Status::Ok,0,0,{},false,true};
            if(state(db,o.player,o.missed)!=CheckinState::Unrequested)return {Status::Conflict};
            Statement pin(db,"INSERT INTO historicalMakeupMaterialLinks VALUES(?,?,NULLIF(?,0),?,?)");
            pin.bind(1,o.player);pin.bind(2,o.missed);pin.bind(3,id);pin.bind(4,terms);pin.bind(5,now);pin.done();
            tx->commit();return {Status::Ok,id};
        }
        const auto original=current.integer(0),bound=current.integer(2),entered=current.integer(4);
        const auto prior=current.string(3);
        if((id&&id!=original)||current.string(1)!=terms||bound<o.frozenAt||bound>now||
           (prior.empty()?entered!=0:(!original||!hexKey(prior)||entered<bound||entered>now)))
            return {Status::Conflict};
        if(action!=EL_MAKEUP_MATERIAL_ADMIT)return {Status::Ok,original,entered,prior,false};
        // Once an admission exists, even a positively observed failure cannot
        // execute another native write through this path. Keep original evidence.
        if(!prior.empty())return {Status::Ok,original,entered,prior,false};
        if(state(db,o.player,o.missed)!=CheckinState::Unrequested)return {Status::Conflict};
        Statement enter(db,"INSERT INTO historicalMakeupMaterialAdmissions VALUES(?,?,?,?)");
        enter.bind(1,o.player);enter.bind(2,o.missed);enter.bind(3,admission);enter.bind(4,now);enter.done();
        tx->commit();
        return {Status::Ok,original,now,std::string(admission),true};
    }catch(const std::runtime_error&){return {Status::StorageError};}
}
Status Life::canRequestMakeup(std::string_view player, unsigned daysAgo, I now) const {
    const auto cycle=shanghaiCycle(now);
    if (!hexKey(player) || daysAgo<1 || daysAgo>7 || cycle.day<static_cast<I>(daysAgo)) return Status::Invalid;
    std::lock_guard lock(impl_->mutex);
    try {
        const auto target=cycle.day-daysAgo;
        if(state(impl_->db,player,target)!=CheckinState::Unrequested)return Status::Conflict;
        Statement pending(impl_->db,"SELECT 1 FROM historicalMakeupRequests WHERE player=? AND missedDay=?");
        pending.bind(1,player);pending.bind(2,target);
        return pending.row()?Status::Conflict:Status::Ok;
    } catch (const std::runtime_error&) { return Status::StorageError; }
}
ProgressPage Life::currentTasks(std::string_view world,std::string_view player,I now) const {
    if (!hexKey(world) || !hexKey(player) || !validTime(now)) return {Status::Invalid,{}};
    std::lock_guard lock(impl_->mutex);
    try {
        ProgressPage result{Status::Ok,{}};
        Statement q(impl_->db,"SELECT key,version,target,done,period,startsAt,endsAt FROM commission_runs "
                              "WHERE world=? AND player=? AND startsAt<=? AND endsAt>? ORDER BY period,key LIMIT 32");
        q.bind(1,world); q.bind(2,player); q.bind(3,now); q.bind(4,now);
        while (q.row()) result.tasks.push_back({q.string(0),q.integer(1),q.integer(2),q.integer(3),
            static_cast<Period>(q.integer(4)),q.integer(5),q.integer(6)});
        return result;
    } catch (const std::runtime_error&) { return {Status::StorageError,{}}; }
}
Status Life::applyVerifiedBatch(std::string_view key, std::span<const VerifiedProgress> progress) {
    if (!hexKey(key) || progress.empty() || progress.size()>256) return Status::Invalid;
    std::string payload;
    for (const auto& d:progress) {
        const auto span=static_cast<int>(d.period);
        if (!hexKey(d.player) || d.xpGained<0 || span<1 || span>3) return Status::Invalid;
        if (!d.definitionKey.empty() || d.xpGained<=0 || d.units || d.target ||
            d.definitionRevision || d.cycle) return Status::Invalid;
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
        }
        Statement id(db,"INSERT INTO progressBatches(batchKey,payload) VALUES(?,?)");
        id.bind(1,key); id.bind(2,payload); id.done(); tx.commit();
        return Status::Ok;
    } catch (const std::runtime_error&) { return Status::StorageError; }
}
OrbXpBatch Life::applyOrbXp(std::string_view world,std::span<const VerifiedOrbXp> facts,I now) {
    if(!hexKey(world)||facts.empty()||facts.size()>256||!validTime(now))return {Status::Invalid};
    for(const auto& f:facts)
        if(!hexKey(f.player)||f.orb.size()!=16||f.orb=="0000000000000000"||f.orb=="ffffffffffffffff"||
           f.orb.find_first_not_of("0123456789abcdef")!=f.orb.npos||
           f.points<1||f.points>1000000||!validTime(f.observedAt)||f.observedAt>now)
            return {Status::Invalid};
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;
        Transaction tx(db);
        OrbXpBatch result{Status::Ok,0};
        std::unordered_map<std::string,I> increments;
        for(const auto& f:facts) {
            Statement prior(db,"SELECT player,points FROM nativeOrbXpFacts WHERE world=? AND orb=?");
            prior.bind(1,world);prior.bind(2,f.orb);
            if(prior.row()) {
                if(prior.string(0)!=f.player||prior.integer(1)!=f.points)++result.conflicting;
                continue; // Time of retransmission never credits or moves an original fact.
            }
            auto& aggregate=increments[f.player];
            if(!aggregate)ensurePlayer(db,f.player);
            Statement record(db,"INSERT INTO nativeOrbXpFacts(world,orb,player,points,observedAt) VALUES(?,?,?,?,?)");
            record.bind(1,world);record.bind(2,f.orb);record.bind(3,f.player);record.bind(4,f.points);
            record.bind(5,f.observedAt);record.done();
            aggregate+=f.points;
        }
        for(const auto& [player,points]:increments){
            Statement xp(db,"UPDATE profiles SET xpEarned=xpEarned+? WHERE player=? AND xpEarned<=?");
            xp.bind(1,points);xp.bind(2,player);xp.bind(3,maxCounter-points);xp.done();
            if(sqlite3_changes(db)!=1)return {Status::Conflict};
        }
        tx.commit();
        return result;
    }catch(const std::runtime_error&){return {Status::StorageError};}
}
bool validCommissionPin(const CommissionPin& def,I observed) {
    const auto period=static_cast<int>(def.period);
    if (!validTime(observed)||!definition(def.key)||def.key.size()<=11||
        !std::string_view(def.key).starts_with("commission-")||def.version<=0||def.target<=0||
        def.target>1000000||period<1||period>3||!validTime(def.startsAt)||!validTime(def.endsAt)||
        observed<def.startsAt||observed>=def.endsAt) return false;
    constexpr I hour=3600000;
    return def.period==Period::Event || (def.startsAt%msPerDay==20*hour &&
        def.endsAt-def.startsAt==(def.period==Period::Daily?msPerDay:7*msPerDay) &&
        (def.period!=Period::Weekly || (def.startsAt/msPerDay)%7==3));
}
namespace {
bool sameCommissionPin(const CommissionPin& a,const CommissionPin& b) {
    return a.key==b.key && a.version==b.version && a.period==b.period &&
        a.startsAt==b.startsAt && a.endsAt==b.endsAt && a.target==b.target;
}
void bindWalkScope(Statement& q,std::string_view world,std::string_view player,const CommissionPin& pin) {
    q.bind(1,world);q.bind(2,player);q.bind(3,pin.key);q.bind(4,static_cast<I>(pin.period));
    q.bind(5,pin.startsAt);q.bind(6,pin.endsAt);q.bind(7,pin.target);
}
I walkMilliblocks(sqlite3* db,std::string_view world,std::string_view player,const CommissionPin& pin,
                  I* lastAt=nullptr) {
    Statement q(db,"SELECT coalesce(sum(creditedMm),0),coalesce(max(lastAt),0) FROM commission_walk_batches "
                   "WHERE world=? AND player=? AND key=? AND period=? AND startsAt=? AND endsAt=? AND target=?");
    bindWalkScope(q,world,player,pin);
    if (!q.row()) throw std::runtime_error("Missing walking total");
    if (lastAt) *lastAt=q.integer(1);
    return q.integer(0);
}
WalkRemaining walkRemaining(sqlite3* db,std::string_view world,std::string_view player,const CommissionPin& pin,I mm) {
    Statement run(db,"SELECT endsAt,target,done FROM commission_runs WHERE world=? AND player=? "
                     "AND key=? AND period=? AND startsAt=?");
    run.bind(1,world);run.bind(2,player);run.bind(3,pin.key);run.bind(4,static_cast<I>(pin.period));run.bind(5,pin.startsAt);
    if (mm<0||mm>pin.target*1000) return {Status::StorageError};
    if (run.row()) {
        if (run.integer(0)!=pin.endsAt||run.integer(1)!=pin.target||run.integer(2)!=mm/1000)
            return {Status::Conflict};
    } else if (mm) return {Status::StorageError};
    return {Status::Ok,pin.target*1000-mm};
}
bool validAward(const CommissionAward& a) {
    return a.coinMinor>=0 && a.coinMinor<=static_cast<I>(ETERNAL_COMMISSION_REWARD_MAX_COIN_MINOR) &&
        a.reputation>=0 && a.reputation<=static_cast<I>(ETERNAL_COMMISSION_REWARD_MAX_REPUTATION) &&
        a.xp>=0 && a.xp<=static_cast<I>(ETERNAL_COMMISSION_REWARD_MAX_XP) &&
        (a.coinMinor || a.reputation || a.xp);
}
CommissionRewardClaim readCommissionClaim(sqlite3* db,std::string_view world,std::string_view player,
        std::string_view claim,const CommissionPin* pin=nullptr) {
    // Reconfirm this is still the same completed durable run. No user
    // completion token, preview state, or unsigned client value qualifies.
    Statement q(db,R"SQL(
SELECT c.claimId,c.key,c.version,c.target,c.startsAt,c.endsAt,c.period,c.coinMinor,c.reputation,c.xp,c.preparedAt
 FROM commission_reward_claims c JOIN commission_runs r USING(world,player,key,period,startsAt)
 WHERE c.world=?1 AND c.player=?2 AND c.version=r.version AND c.endsAt=r.endsAt AND c.target=r.target
  AND r.done=r.target
  AND ((?3<>'' AND c.claimId=?3) OR (?3='' AND c.key=?4 AND c.period=?5 AND c.startsAt=?6))
)SQL");
    q.bind(1,world);q.bind(2,player);q.bind(3,claim);
    q.bind(4,pin?std::string_view(pin->key):std::string_view{});
    q.bind(5,pin?static_cast<I>(pin->period):0);q.bind(6,pin?pin->startsAt:0);
    if (!q.row()) return {Status::Ok};
    CommissionRewardClaim result{Status::Ok,q.string(0),
        {q.string(1),q.integer(2),q.integer(3),q.integer(4),q.integer(5),static_cast<Period>(q.integer(6))},
        {q.integer(7),q.integer(8),q.integer(9)},q.integer(10)};
    if (!hexKey(result.claimId) || !validCommissionPin(result.pin,result.preparedAt) || !validAward(result.award))
        return {Status::StorageError};
    return result;
}
}
CommissionRewardClaim Life::prepareCommissionReward(std::string_view world,std::string_view player,
        const CommissionPin& pin,const CommissionAward& award,I now,CommissionProof proof) {
    if (!hexKey(world)||!hexKey(player)||!validCommissionPin(pin,now)||!validAward(award))
        return {Status::Invalid};
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;
        Transaction tx(db);
        if (proof==CommissionProof::MatureWheat) {
            // A count inherited from another source is not wheat evidence.
            Statement evidence(db,"SELECT count(*) FROM commission_wheat_facts WHERE world=? AND player=? "
                                  "AND key=? AND period=? AND startsAt=? AND observedAt<?");
            evidence.bind(1,world);evidence.bind(2,player);evidence.bind(3,pin.key);
            evidence.bind(4,static_cast<I>(pin.period));evidence.bind(5,pin.startsAt);evidence.bind(6,pin.endsAt);
            if (!evidence.row()||evidence.integer(0)!=pin.target) return {Status::Ok};
        }
        if (proof==CommissionProof::NaturalIron) {
            Statement evidence(db,"SELECT count(*) FROM commission_iron_proofs AS p "
                                  "JOIN commission_iron_originals AS o USING(world,x,y,z,player) "
                                  "WHERE p.world=? AND p.player=? AND p.key=? AND p.period=? AND p.startsAt=? "
                                  "AND o.observedAt>=p.startsAt AND o.observedAt<?");
            evidence.bind(1,world);evidence.bind(2,player);evidence.bind(3,pin.key);
            evidence.bind(4,static_cast<I>(pin.period));evidence.bind(5,pin.startsAt);evidence.bind(6,pin.endsAt);
            if (!evidence.row()||evidence.integer(0)!=pin.target) return {Status::Ok};
        }
        if (proof==CommissionProof::OverworldWalking) {
            const auto observed=walkMilliblocks(db,world,player,pin);
            if (observed!=pin.target*1000) return {Status::Ok};
        }
        const auto prior=readCommissionClaim(db,world,player,{},&pin);
        if (prior.status!=Status::Ok) return prior;
        if (!prior.claimId.empty())
            return sameCommissionPin(prior.pin,pin)&&prior.award==award&&prior.preparedAt<=now?
                prior:CommissionRewardClaim{Status::Conflict};
        {
            Statement run(db,"SELECT 1 FROM commission_runs WHERE world=? AND player=? AND key=? AND period=? "
                             "AND startsAt=? AND endsAt=? AND version=? AND target=? AND done=target");
            run.bind(1,world);run.bind(2,player);run.bind(3,pin.key);run.bind(4,static_cast<I>(pin.period));
            run.bind(5,pin.startsAt);run.bind(6,pin.endsAt);run.bind(7,pin.version);run.bind(8,pin.target);
            if (!run.row()) return {Status::Ok};
        }
        std::random_device rng;
        for (unsigned i=0;i<4;++i) {
            auto id=randomHex(rng);
            if (!hexKey(id)) continue;
            Statement add(db,"INSERT INTO commission_reward_claims(claimId,world,player,key,period,startsAt,endsAt,"
                             "version,target,coinMinor,reputation,xp,preparedAt) VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?) "
                             "ON CONFLICT(claimId) DO NOTHING");
            add.bind(1,id);add.bind(2,world);add.bind(3,player);add.bind(4,pin.key);add.bind(5,static_cast<I>(pin.period));
            add.bind(6,pin.startsAt);add.bind(7,pin.endsAt);add.bind(8,pin.version);add.bind(9,pin.target);
            add.bind(10,award.coinMinor);add.bind(11,award.reputation);add.bind(12,award.xp);add.bind(13,now);add.done();
            if (!sqlite3_changes(db)) continue;
            tx.commit();
            return {Status::Ok,std::move(id),pin,award,now};
        }
        return {Status::Conflict};
    } catch (const std::runtime_error&) {return {Status::StorageError};}
}
CommissionRewardClaim Life::commissionRewardClaim(std::string_view world,std::string_view player,
        std::string_view claim) const {
    if (!hexKey(world)||!hexKey(player)||!hexKey(claim)) return {Status::Invalid};
    std::lock_guard lock(impl_->mutex);
    try {return readCommissionClaim(impl_->db,world,player,claim);}
    catch (const std::runtime_error&) {return {Status::StorageError};}
}
CommissionRewardHistory Life::recentCommissionRewards(std::string_view world,std::string_view player,I now) const {
    if (!hexKey(world)||!hexKey(player)||!validTime(now)) return {Status::Invalid,{}};
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;
        // Scope every row to the same frozen completed run. This projection never prepares an
        // order, checks another account, mints/reads live assets or tries to repair missing proof.
        Statement rows(db,R"SQL(
SELECT c.claimId
 FROM commission_reward_claims c JOIN commission_runs r USING(world,player,key,period,startsAt)
 WHERE c.world=? AND c.player=? AND c.preparedAt<=? AND c.version=r.version AND c.endsAt=r.endsAt
   AND c.target=r.target AND r.done=r.target
 ORDER BY c.preparedAt DESC,c.claimId DESC LIMIT 8
)SQL");
        rows.bind(1,world);rows.bind(2,player);rows.bind(3,now);
        CommissionRewardHistory result{Status::Ok,{}};
        while(rows.row()) {
            const auto claim=rows.string(0);
            const auto original=readCommissionClaim(db,world,player,claim);
            const auto plan=frozenCommissionXp(db,player,claim,world,now);
            if (original.status!=Status::Ok||original.claimId!=claim||!plan.found||plan.status!=Status::Ok)
                return {Status::Conflict,{}};
            const bool hasWallet=original.award.coinMinor||original.award.reputation;
            const auto xp=commissionXpAttempt(db,{},claim);
            if (xp.status!=Status::Ok || (!original.award.xp&&!xp.attempt.empty())) return {Status::Conflict,{}};
            Statement closed(db,"SELECT closeId,finalizedAt,coalesce(walletReceipt,''),coalesce(xpAttempt,'') "
                                "FROM commission_reward_finalizations WHERE claimId=?");
            closed.bind(1,claim);
            const bool finalized=closed.row();
            if (finalized && (!hexKey(closed.string(0))||closed.integer(1)<original.preparedAt||closed.integer(1)>now||
                closed.string(2)!=plan.coreReceipt||closed.string(3)!=xp.attempt||
                (hasWallet&&plan.coreReceipt.empty())||(original.award.xp&&!xp.verified))) return {Status::Conflict,{}};
            const auto leg=[](bool required,bool proof) {
                return !required?RewardProofState::NotRequired:proof?RewardProofState::Verified:RewardProofState::Pending;
            };
            result.rows.push_back({original.pin.key,original.pin.version,original.pin.startsAt,original.award,
                                  leg(hasWallet,!plan.coreReceipt.empty()),leg(original.award.xp>0,xp.verified),finalized,claim});
        }
        return result;
    } catch (const std::runtime_error&) {return {Status::StorageError,{}};}
}
Status Life::linkCommissionReward(std::string_view world,std::string_view player,
        const CommissionCoreOriginal& proof,I now) {
    if (!hexKey(world)||!hexKey(player)||!hexKey(proof.claimId)||!hexKey(proof.scopeId)||
        !hexKey(proof.orderId)||!hexKey(proof.receiptId)||!validTime(now)) return Status::Invalid;
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;
        Transaction tx(db);
        const auto kept=readCommissionClaim(db,world,player,proof.claimId);
        if (kept.status!=Status::Ok) return kept.status;
        if (kept.claimId.empty() || kept.pin.version!=proof.version || kept.pin.startsAt!=proof.startsAt ||
            kept.pin.endsAt!=proof.endsAt || kept.award.coinMinor!=proof.coinMinor ||
            kept.award.reputation!=proof.reputation || (!proof.coinMinor&&!proof.reputation) ||
            proof.committedAt<kept.preparedAt || proof.committedAt>=kept.pin.endsAt || proof.committedAt>now)
            return Status::Conflict;
        Statement add(db,"INSERT INTO commission_reward_core_receipts(claimId,scopeId,orderId,receiptId,committedAt) "
                         "VALUES(?,?,?,?,?) ON CONFLICT(claimId) DO NOTHING");
        add.bind(1,proof.claimId);add.bind(2,proof.scopeId);add.bind(3,proof.orderId);
        add.bind(4,proof.receiptId);add.bind(5,proof.committedAt);add.done();
        Statement checkOriginal(db,"SELECT 1 FROM commission_reward_core_receipts WHERE "
                                    "claimId=? AND scopeId=? AND orderId=? AND receiptId=? AND committedAt=?");
        checkOriginal.bind(1,proof.claimId);checkOriginal.bind(2,proof.scopeId);checkOriginal.bind(3,proof.orderId);
        checkOriginal.bind(4,proof.receiptId);checkOriginal.bind(5,proof.committedAt);
        if (!checkOriginal.row()) return Status::Conflict;
        tx.commit();
        return Status::Ok;
    } catch (const std::runtime_error&) {return Status::StorageError;}
}
CommissionClosure Life::finalizeCommissionReward(std::string_view world,std::string_view player,
        std::string_view claim,const CommissionCoreOriginal* proof,I now) {
    if (!hexKey(world)||!hexKey(player)||!hexKey(claim)||!validTime(now)) return {Status::Invalid};
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;
        Transaction tx(db);
        const auto original=readCommissionClaim(db,world,player,claim);
        if (original.status!=Status::Ok) return {original.status};
        if (original.claimId.empty()) return {Status::Ok};
        if (original.preparedAt>now) return {Status::Conflict};
        const bool wallet=original.award.coinMinor||original.award.reputation;
        const bool xp=original.award.xp>0;
        std::string scope,order,receipt,attempt,permit,trace,reload;
        I walletAt{},xpProtocol{},reviewAt{};
        {
            Statement saved(db,"SELECT scopeId,orderId,receiptId,committedAt FROM commission_reward_core_receipts "
                               "WHERE claimId=?");
            saved.bind(1,claim);
            const bool found=saved.row();
            if (!wallet && (found||proof)) return {Status::Conflict};
            if (wallet) {
                if (!found || !proof) return {Status::Ok,true};
                scope=saved.string(0);order=saved.string(1);receipt=saved.string(2);walletAt=saved.integer(3);
                if (!hexKey(scope)||!hexKey(order)||!hexKey(receipt)||walletAt<original.preparedAt||
                    walletAt>=original.pin.endsAt||walletAt>now||proof->claimId!=claim||
                    proof->scopeId!=scope||proof->orderId!=order||proof->receiptId!=receipt||proof->committedAt!=walletAt||
                    proof->version!=original.pin.version||proof->startsAt!=original.pin.startsAt||
                    proof->endsAt!=original.pin.endsAt||proof->coinMinor!=original.award.coinMinor||
                    proof->reputation!=original.award.reputation) return {Status::Conflict};
            }
        }
        {
            // One review of the actual save and reload, never just a live
            // observation. Link to the exact immutable claim and XP origin.
            Statement evidence(db,R"SQL(
SELECT a.attemptId,a.world,a.player,a.version,a.xp,a.startedAt,a.exactLiveAt,
       a.protocol,a.permitId,a.permitIssuedAt,a.permitExpiresAt,a.coreOrder,a.coreReceipt,
       r.reviewer,r.traceHash,r.reloadHash,r.reviewedAt
 FROM nativeCommissionXp a LEFT JOIN nativeCommissionXpReviews r ON r.attemptId=a.attemptId
 WHERE a.claimId=?
)SQL");
            evidence.bind(1,claim);
            const bool found=evidence.row();
            if (!xp && found) return {Status::Conflict};
            if (xp) {
                if (!found) return {Status::Ok,true};
                attempt=evidence.string(0);
                const auto start=evidence.integer(5),live=evidence.integer(6);
                xpProtocol=evidence.integer(7);permit=evidence.string(8);
                const auto admitted=evidence.integer(9),expires=evidence.integer(10);
                const auto xpOrder=evidence.string(11),xpReceipt=evidence.string(12),reviewer=evidence.string(13);
                trace=evidence.string(14);reload=evidence.string(15);reviewAt=evidence.integer(16);
                if (!hexKey(attempt)||evidence.string(1)!=world||evidence.string(2)!=player||
                    evidence.integer(3)!=original.pin.version||evidence.integer(4)!=original.award.xp||
                    start<original.preparedAt||start>=original.pin.endsAt||start>now||
                    (wallet?(xpOrder!=order||xpReceipt!=receipt):(!xpOrder.empty()||!xpReceipt.empty()))||
                    (wallet && start<walletAt)) return {Status::Conflict};
                if (reviewer.empty()) return {Status::Ok,true};
                if (xpProtocol==1) {
                    if (!wallet||!permit.empty()||admitted||expires) return {Status::Conflict};
                } else if (xpProtocol==2) {
                    if (!hexKey(permit)||admitted<start||expires<=admitted||expires>original.pin.endsAt||
                        live<admitted||live>expires) return {Status::Conflict};
                } else return {Status::Conflict};
                if (!hexKey(reviewer)||!xpEvidenceHash(trace)||!xpEvidenceHash(reload)||trace==reload||
                    live<start||(xpProtocol==1&&live-start>10000)||reviewAt<=live||reviewAt>now)
                    return {Status::Conflict};
            }
        }
        {
            Statement previous(db,"SELECT closeId,finalizedAt,walletScope,walletOrder,walletReceipt,walletAt,"
                                  "xpAttempt,xpProtocol,xpPermit,xpTraceHash,xpReloadHash,xpReviewedAt "
                                  "FROM commission_reward_finalizations WHERE claimId=?");
            previous.bind(1,claim);
            if (previous.row()) {
                const auto id=previous.string(0);
                const auto at=previous.integer(1);
                if (!hexKey(id)||at<original.preparedAt||at<walletAt||at<reviewAt||at>now||
                    previous.string(2)!=scope||previous.string(3)!=order||previous.string(4)!=receipt||
                    previous.integer(5)!=walletAt||previous.string(6)!=attempt||previous.integer(7)!=xpProtocol||
                    previous.string(8)!=permit||previous.string(9)!=trace||previous.string(10)!=reload||
                    previous.integer(11)!=reviewAt) return {Status::Conflict};
                return {Status::Ok,true,true,id,at,original.award};
            }
        }
        std::random_device rng;
        for (unsigned n=0;n<4;++n) {
            auto id=randomHex(rng);
            if (!hexKey(id)) continue;
            Statement add(db,"INSERT INTO commission_reward_finalizations(claimId,closeId,walletScope,walletOrder,"
                             "walletReceipt,walletAt,xpAttempt,xpProtocol,xpPermit,xpTraceHash,xpReloadHash,xpReviewedAt,"
                             "finalizedAt) VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?) ON CONFLICT(closeId) DO NOTHING");
            const auto textOrNull=[&](int column,std::string_view value) {
                if (value.empty()) add.bindNull(column);else add.bind(column,value);
            };
            const auto numberOrNull=[&](int column,I value) {
                if (!value) add.bindNull(column);else add.bind(column,value);
            };
            add.bind(1,claim);add.bind(2,id);textOrNull(3,scope);textOrNull(4,order);textOrNull(5,receipt);
            numberOrNull(6,walletAt);textOrNull(7,attempt);numberOrNull(8,xpProtocol);textOrNull(9,permit);
            textOrNull(10,trace);textOrNull(11,reload);numberOrNull(12,reviewAt);add.bind(13,now);add.done();
            if (!sqlite3_changes(db)) continue;
            tx.commit();
            return {Status::Ok,true,true,std::move(id),now,original.award};
        }
        return {Status::Conflict};
    } catch (const std::runtime_error&) {return {Status::StorageError};}
}
namespace {
struct AllClearLeg {Status status{Status::StorageError};std::string close;I time{};};
// The original closure has already validated the wallet against Core and the
// real XP save review. Read the same exact persisted correlations again;
// never infer "paid/final" from r.done or c.claimId alone.
AllClearLeg verifiedAllClearLeg(sqlite3* db,std::string_view world,std::string_view player,
    const ActiveCommissionAuthority& a,I observed) {
    const auto prior=readCommissionClaim(db,world,player,{},&a.pin);
    if(prior.status!=Status::Ok)return {prior.status};
    if(prior.claimId.empty())return {Status::Ok};
    if(!sameCommissionPin(prior.pin,a.pin)||prior.award!=a.individualAward||
       prior.preparedAt<a.publishedAt||prior.preparedAt>observed)return {Status::Conflict};
    Statement q(db,R"SQL(
SELECT f.closeId,f.finalizedAt,coalesce(f.walletScope,''),coalesce(f.walletOrder,''),coalesce(f.walletReceipt,''),
       coalesce(f.walletAt,0),coalesce(f.xpAttempt,''),coalesce(f.xpProtocol,0),coalesce(f.xpPermit,''),
       coalesce(f.xpTraceHash,''),coalesce(f.xpReloadHash,''),coalesce(f.xpReviewedAt,0),
       coalesce(w.scopeId,''),coalesce(w.orderId,''),coalesce(w.receiptId,''),coalesce(w.committedAt,0),
       coalesce(x.attemptId,''),coalesce(x.world,''),coalesce(x.player,''),coalesce(x.version,0),
       coalesce(x.xp,0),coalesce(x.startedAt,0),coalesce(x.exactLiveAt,0),coalesce(x.protocol,0),
       coalesce(x.permitId,''),coalesce(x.permitIssuedAt,0),coalesce(x.permitExpiresAt,0),
       coalesce(x.coreOrder,''),coalesce(x.coreReceipt,''),coalesce(r.reviewer,''),
       coalesce(r.traceHash,''),coalesce(r.reloadHash,''),coalesce(r.reviewedAt,0)
 FROM commission_reward_finalizations f
 LEFT JOIN commission_reward_core_receipts w ON w.claimId=f.claimId
 LEFT JOIN nativeCommissionXp x ON x.claimId=f.claimId
 LEFT JOIN nativeCommissionXpReviews r ON r.attemptId=x.attemptId
 WHERE f.claimId=?
)SQL");
    q.bind(1,prior.claimId);
    if(!q.row())return {Status::Ok};
    const auto close=q.string(0);const auto finalizedAt=q.integer(1);
    if(!hexKey(close)||finalizedAt<prior.preparedAt||finalizedAt>=a.pin.endsAt||finalizedAt>observed)
        return {Status::Conflict};
    const bool wallet=prior.award.coinMinor>0||prior.award.reputation>0;
    if(wallet){
        if(!hexKey(q.string(2))||!hexKey(q.string(3))||!hexKey(q.string(4))||
           q.integer(5)<prior.preparedAt||q.integer(5)>finalizedAt||
           q.string(2)!=q.string(12)||q.string(3)!=q.string(13)||q.string(4)!=q.string(14)||
           q.integer(5)!=q.integer(15))return {Status::Conflict};
    }else if(!q.string(2).empty()||!q.string(3).empty()||!q.string(4).empty()||
             q.integer(5)||!q.string(12).empty()||!q.string(13).empty()||!q.string(14).empty()||q.integer(15))
        return {Status::Conflict};
    if(prior.award.xp){
        const auto protocol=q.integer(7);
        const auto started=q.integer(21),live=q.integer(22),admitted=q.integer(25),expires=q.integer(26);
        if(!hexKey(q.string(6))||q.string(6)!=q.string(16)||q.string(17)!=world||q.string(18)!=player||
           q.integer(19)!=a.pin.version||q.integer(20)!=prior.award.xp||
           started<prior.preparedAt||(wallet&&started<q.integer(5))||live<started||q.integer(11)<=live||
           q.integer(11)>finalizedAt||protocol!=q.integer(23)||q.string(8)!=q.string(24)||
           q.string(27)!=q.string(3)||q.string(28)!=q.string(4)||!hexKey(q.string(29))||
           !xpEvidenceHash(q.string(9))||!xpEvidenceHash(q.string(10))||q.string(9)==q.string(10)||
           q.string(9)!=q.string(30)||q.string(10)!=q.string(31)||q.integer(11)!=q.integer(32))
            return {Status::Conflict};
        if(protocol==2){
            if(!hexKey(q.string(8))||admitted<started||expires<=admitted||expires>a.pin.endsAt||
               live<admitted||live>expires)return {Status::Conflict};
        }else if(protocol!=1||!wallet||!q.string(8).empty()||admitted||expires||live-started>10000)
            return {Status::Conflict};
    }else if(!q.string(6).empty()||q.integer(7)||!q.string(8).empty()||!q.string(9).empty()||
             !q.string(10).empty()||q.integer(11)||!q.string(16).empty())
        return {Status::Conflict};
    return {Status::Ok,close,finalizedAt};
}
std::string allClearTerms(const std::array<ActiveCommissionAuthority,3>& authorities) {
    std::string out="life-commission-all-clear-v1";
    for(const auto& a:authorities) {
        for(const auto& field:{a.pin.key,std::to_string(a.pin.version),std::to_string(a.pin.target),
            std::to_string(a.pin.startsAt),std::to_string(a.pin.endsAt),std::to_string(a.eventKind),
            std::to_string(a.publishedAt),std::to_string(a.individualAward.coinMinor),
            std::to_string(a.individualAward.reputation),std::to_string(a.individualAward.xp)}) {
            out+=':';out+=std::to_string(field.size());out+=':';out+=field;
        }
    }
    return out;
}
}
CommissionAllClear Life::recordCommissionAllClear(std::string_view world,std::string_view player,Period period,
    const std::array<ActiveCommissionAuthority,3>& authorities,I observed,I (*clock)()) {
    if(!hexKey(world)||!hexKey(player)||!validTime(observed)||!clock||
       (period!=Period::Daily&&period!=Period::Weekly))return {Status::Invalid};
    const auto cycle=shanghaiCycle(observed);
    const I start=(period==Period::Daily?cycle.day:cycle.week)*msPerDay-cutoffOffset;
    const I end=start+(period==Period::Daily?1:7)*msPerDay;
    if(start<=0||end>maxTime)return {Status::Invalid};
    for(std::size_t i=0;i<authorities.size();++i) {
        const auto& a=authorities[i];
        if(a.pin.period!=period||a.pin.startsAt!=start||a.pin.endsAt!=end||
           !validCommissionPin(a.pin,observed)||!validAward(a.individualAward)||
           a.publishedAt<=0||a.publishedAt>observed||
           (a.eventKind!=ETERNAL_COMMISSION_HOSTILE_MOB_DEFEATED&&
            a.eventKind!=ETERNAL_COMMISSION_MATURE_CROP_HARVESTED&&
            a.eventKind!=ETERNAL_COMMISSION_OVERWORLD_DISTANCE_TRAVELLED&&
            a.eventKind!=ETERNAL_COMMISSION_NATURAL_IRON_ORE_MINED)||
           (i&&authorities[i-1].pin.key>=a.pin.key))return {Status::Invalid};
    }
    const auto terms=allClearTerms(authorities);
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;
        Transaction tx(db);
        const auto time=clock();
        if(time<observed||time>=end)return {Status::Conflict};
        CommissionAllClear out{Status::Ok};
        std::array<AllClearLeg,3> verified{};
        for(std::size_t i=0;i<authorities.size();++i) {
            auto leg=verifiedAllClearLeg(db,world,player,authorities[i],time);
            if(leg.status!=Status::Ok)return {leg.status};
            if(!leg.close.empty())++out.proven;
            verified[i]=std::move(leg);
        }
        Statement saved(db,"SELECT world,endsAt,entitlementId,terms,firstClose,secondClose,thirdClose,recordedAt "
                           "FROM commissionAllClearEntitlements WHERE player=? AND period=? AND startsAt=?");
        saved.bind(1,player);saved.bind(2,static_cast<I>(period));saved.bind(3,start);
        if(saved.row()) {
            const auto original=saved.string(2);
            const auto at=saved.integer(7);
            if(saved.string(0)!=world||saved.integer(1)!=end||!hexKey(original)||saved.string(3)!=terms||
               out.proven!=3||at<start||at>=end||at>time)return {Status::Conflict};
            for(std::size_t i=0;i<verified.size();++i)
                if(saved.string(4+static_cast<int>(i))!=verified[i].close||verified[i].time>at)
                    return {Status::Conflict};
            out.entitlementId=original;out.recordedAt=at;
            return out;
        }
        if(out.proven!=3)return out;
        std::random_device rng;
        for(unsigned i=0;i<4;++i) {
            auto id=randomHex(rng);
            if(!hexKey(id))continue;
            const auto at=clock();
            if(at<time||at>=end)return {Status::Conflict};
            Statement pin(db,"INSERT INTO commissionAllClearEntitlements VALUES(?,?,?,?,?,?,?,?,?,?,?) "
                             "ON CONFLICT(entitlementId) DO NOTHING");
            pin.bind(1,player);pin.bind(2,world);pin.bind(3,static_cast<I>(period));pin.bind(4,start);
            pin.bind(5,end);pin.bind(6,id);pin.bind(7,terms);
            pin.bind(8,verified[0].close);pin.bind(9,verified[1].close);pin.bind(10,verified[2].close);
            pin.bind(11,at);pin.done();
            if(!sqlite3_changes(db))continue;
            tx.commit();
            out.entitlementId=std::move(id);out.created=true;out.recordedAt=at;
            return out;
        }
        return {Status::StorageError};
    }catch(const std::runtime_error&){return {Status::StorageError};}
}

WalkRemaining Life::commissionWalkRemaining(std::string_view world,std::string_view player,const CommissionPin& pin) {
    if (!hexKey(world)||!hexKey(player)||!validCommissionPin(pin,pin.startsAt)) return {Status::Invalid};
    std::lock_guard lock(impl_->mutex);
    try {
        const auto mm=walkMilliblocks(impl_->db,world,player,pin);
        return walkRemaining(impl_->db,world,player,pin,mm);
    } catch (const std::runtime_error&) {return {Status::StorageError};}
}
Status Life::applyWalking(std::span<const VerifiedWalkBatch> facts) {
    if (facts.empty()||facts.size()>256) return Status::Invalid;
    for (const auto& fact:facts) {
        if (!hexKey(fact.id)||!hexKey(fact.world)||!hexKey(fact.player)||
            !validCommissionPin(fact.pin,fact.firstAt)||!validCommissionPin(fact.pin,fact.lastAt)||
            fact.lastAt<fact.firstAt||fact.lastAt-fact.firstAt>90000||
            fact.milliblocks<1||fact.milliblocks>900000) return Status::Invalid;
    }
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;
        Transaction tx(db);
        for (const auto& fact:facts) {
            const auto& p=fact.pin;
            {
                Statement prior(db,"SELECT world,player,key,period,startsAt,endsAt,target,version,firstAt,lastAt,"
                                   "observedMm FROM commission_walk_batches WHERE batchId=?");
                prior.bind(1,fact.id);
                if (prior.row()) {
                    if (prior.string(0)!=fact.world||prior.string(1)!=fact.player||prior.string(2)!=p.key||
                        prior.integer(3)!=static_cast<I>(p.period)||prior.integer(4)!=p.startsAt||
                        prior.integer(5)!=p.endsAt||prior.integer(6)!=p.target||prior.integer(7)!=p.version||
                        prior.integer(8)!=fact.firstAt||prior.integer(9)!=fact.lastAt||prior.integer(10)!=fact.milliblocks)
                        return Status::Conflict;
                    continue;
                }
            }
            I lastApplied{};
            const auto before=walkMilliblocks(db,fact.world,fact.player,p,&lastApplied);
            // An old slice cannot be made new by changing the batch ID or
            // publishing a cosmetic new version of the same natural window.
            if (fact.firstAt<=lastApplied) continue;
            const auto remaining=walkRemaining(db,fact.world,fact.player,p,before);
            if (remaining.status==Status::Conflict) continue;
            if (remaining.status!=Status::Ok) return remaining.status;
            if (!remaining.milliblocks) continue;
            ensurePlayer(db,fact.player);
            {
                Statement create(db,"INSERT INTO commission_runs(world,player,key,period,startsAt,endsAt,target,version,done) "
                                    "VALUES(?,?,?,?,?,?,?,?,0) ON CONFLICT(world,player,key,period,startsAt) DO NOTHING");
                bindWalkScope(create,fact.world,fact.player,p);create.bind(8,p.version);create.done();
            }
            const auto credited=std::min(remaining.milliblocks,fact.milliblocks);
            {
                Statement witness(db,"INSERT INTO commission_walk_batches(world,player,key,period,startsAt,endsAt,target,"
                                     "version,batchId,firstAt,lastAt,observedMm,creditedMm) VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?)");
                bindWalkScope(witness,fact.world,fact.player,p);witness.bind(8,p.version);witness.bind(9,fact.id);
                witness.bind(10,fact.firstAt);witness.bind(11,fact.lastAt);witness.bind(12,fact.milliblocks);
                witness.bind(13,credited);witness.done();
            }
            Statement advance(db,"UPDATE commission_runs SET done=?8 WHERE world=?1 AND player=?2 AND key=?3 "
                                  "AND period=?4 AND startsAt=?5 AND endsAt=?6 AND target=?7 AND done=?9");
            bindWalkScope(advance,fact.world,fact.player,p);advance.bind(8,(before+credited)/1000);
            advance.bind(9,before/1000);advance.done();
            if (sqlite3_changes(db)!=1) return Status::Conflict;
        }
        tx.commit();
        return Status::Ok;
    } catch (const std::runtime_error&) {return Status::StorageError;}
}
Status Life::applyNaturalIron(std::span<const VerifiedNaturalIron> facts) {
    constexpr int border=30000000;
    if (facts.empty()||facts.size()>128) return Status::Invalid;
    for (const auto& f:facts) {
        if (!hexKey(f.world)||!hexKey(f.player)||!validTime(f.observedAt)||f.kind<1||f.kind>2||
            f.x < -border||f.x>border||f.z < -border||f.z>border||f.y < -2048||f.y>2047||
            f.definitions.empty()||f.definitions.size()>26) return Status::Invalid;
        for (const auto& pin:f.definitions) if (!validCommissionPin(pin,f.observedAt)) return Status::Invalid;
    }
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;
        Transaction tx(db);
        for (const auto& f:facts) {
            ensurePlayer(db,f.player);
            Statement original(db,"INSERT INTO commission_iron_originals(world,x,y,z,player,observedAt,oreKind) "
                                  "VALUES(?,?,?,?,?,?,?) ON CONFLICT(world,x,y,z) DO NOTHING");
            original.bind(1,f.world);original.bind(2,f.x);original.bind(3,f.y);original.bind(4,f.z);
            original.bind(5,f.player);original.bind(6,f.observedAt);original.bind(7,static_cast<I>(f.kind));original.done();
            if (!sqlite3_changes(db)) continue;
            for (std::size_t i=0;i<f.definitions.size();++i) {
                const auto& pin=f.definitions[i];
                if (std::any_of(f.definitions.begin(),f.definitions.begin()+i,
                    [&](const auto& earlier){return earlier.key==pin.key;})) continue;
                Statement progress(db,"INSERT INTO commission_runs(world,player,key,period,startsAt,endsAt,target,version,done)"
                                      " VALUES(?,?,?,?,?,?,?,?,1) ON CONFLICT(world,player,key,period,startsAt) DO UPDATE SET "
                                      "done=commission_runs.done+1 WHERE commission_runs.done<commission_runs.target "
                                      "AND commission_runs.target=excluded.target AND commission_runs.endsAt=excluded.endsAt "
                                      "AND commission_runs.done=(SELECT count(*) FROM commission_iron_proofs p WHERE "
                                      "p.world=excluded.world AND p.player=excluded.player AND p.key=excluded.key "
                                      "AND p.period=excluded.period AND p.startsAt=excluded.startsAt)");
                bindWalkScope(progress,f.world,f.player,pin);progress.bind(8,pin.version);progress.done();
                if (!sqlite3_changes(db)) continue;
                Statement evidence(db,"INSERT INTO commission_iron_proofs(world,player,key,period,startsAt,x,y,z)"
                                      " VALUES(?,?,?,?,?,?,?,?)");
                evidence.bind(1,f.world);evidence.bind(2,f.player);evidence.bind(3,pin.key);
                evidence.bind(4,static_cast<I>(pin.period));evidence.bind(5,pin.startsAt);
                evidence.bind(6,f.x);evidence.bind(7,f.y);evidence.bind(8,f.z);evidence.done();
            }
        }
        tx.commit();
        return Status::Ok;
    } catch (const std::runtime_error&) {return Status::StorageError;}
}
Status Life::applyMatureWheat(std::span<const VerifiedMatureWheat> facts) {
    constexpr std::int32_t border=30000000;
    if (facts.empty()||facts.size()>128) return Status::Invalid;
    for (const auto& fact:facts) {
        if (!hexKey(fact.world)||!hexKey(fact.player)||!validTime(fact.observedAt)||
            fact.x < -border||fact.x>border||fact.z < -border||fact.z>border||fact.y < -2048||fact.y>2047||
            fact.definitions.empty()||fact.definitions.size()>26) return Status::Invalid;
        for (const auto& pin:fact.definitions) if (!validCommissionPin(pin,fact.observedAt)) return Status::Invalid;
    }
    std::lock_guard lock(impl_->mutex);
    try {
        auto* db=impl_->db;
        Transaction tx(db);
        for (const auto& fact:facts) {
            ensurePlayer(db,fact.player);
            for (std::size_t i=0;i<fact.definitions.size();++i) {
                const auto& pin=fact.definitions[i];
                if (std::any_of(fact.definitions.begin(),fact.definitions.begin()+i,
                    [&](const auto& earlier){return earlier.key==pin.key;})) continue;
                {
                    Statement current(db,"SELECT endsAt,target,done FROM commission_runs WHERE world=? AND player=? "
                                         "AND key=? AND period=? AND startsAt=?");
                    current.bind(1,fact.world);current.bind(2,fact.player);current.bind(3,pin.key);
                    current.bind(4,static_cast<I>(pin.period));current.bind(5,pin.startsAt);
                    if (current.row()&&(current.integer(0)!=pin.endsAt||current.integer(1)!=pin.target||
                        current.integer(2)>=pin.target)) continue;
                }
                Statement unique(db,"INSERT INTO commission_wheat_facts(world,key,period,startsAt,x,y,z,player,observedAt) "
                                    "VALUES(?,?,?,?,?,?,?,?,?) ON CONFLICT(world,key,period,startsAt,x,y,z) DO NOTHING");
                unique.bind(1,fact.world);unique.bind(2,pin.key);unique.bind(3,static_cast<I>(pin.period));
                unique.bind(4,pin.startsAt);unique.bind(5,fact.x);unique.bind(6,fact.y);unique.bind(7,fact.z);
                unique.bind(8,fact.player);unique.bind(9,fact.observedAt);unique.done();
                if (!sqlite3_changes(db)) continue;
                Statement progress(db,"INSERT INTO commission_runs(world,player,key,period,startsAt,endsAt,version,target,done) "
                                      "VALUES(?,?,?,?,?,?,?,?,1) ON CONFLICT(world,player,key,period,startsAt) "
                                      "DO UPDATE SET done=commission_runs.done+1 WHERE commission_runs.done<commission_runs.target "
                                      "AND commission_runs.target=excluded.target AND commission_runs.endsAt=excluded.endsAt");
                progress.bind(1,fact.world);progress.bind(2,fact.player);progress.bind(3,pin.key);
                progress.bind(4,static_cast<I>(pin.period));progress.bind(5,pin.startsAt);progress.bind(6,pin.endsAt);
                progress.bind(7,pin.version);progress.bind(8,pin.target);progress.done();
                if (sqlite3_changes(db)!=1) return Status::Conflict;
            }
        }
        tx.commit();
        return Status::Ok;
    } catch (const std::runtime_error&) {return Status::StorageError;}
}
Status Life::applyCommissionKills(std::span<const VerifiedCommissionKill> facts) {
    if (facts.empty() || facts.size()>256) return Status::Invalid;
    for (const auto& fact:facts) {
        if (fact.factKey.size()!=48||!hexKey(std::string_view(fact.factKey).substr(0,32))||
            std::string_view(fact.factKey).substr(32).find_first_not_of("0123456789abcdef")!=std::string_view::npos||
            std::string_view(fact.factKey).substr(32)=="0000000000000000"||
            !hexKey(fact.player)||!validTime(fact.observedAt)||
            fact.definitions.empty()||fact.definitions.size()>26) return Status::Invalid;
        for (const auto& def:fact.definitions) {
            if (!validCommissionPin(def,fact.observedAt)) return Status::Invalid;
        }
    }
    std::lock_guard lock(impl_->mutex);
    try {
        auto db=impl_->db;
        Transaction tx(db);
        for (const auto& fact:facts) {
            ensurePlayer(db,fact.player);
            Statement accepted(db,"INSERT INTO commission_facts(factKey,player,observedAt) VALUES(?,?,?) "
                                  "ON CONFLICT(factKey) DO NOTHING");
            accepted.bind(1,fact.factKey); accepted.bind(2,fact.player);
            accepted.bind(3,fact.observedAt); accepted.done();
            if (!sqlite3_changes(db)) continue; // One victim; retries never add progress.
            for (std::size_t i=0;i<fact.definitions.size();++i) {
                const auto& def=fact.definitions[i];
                // Even a malformed provider page cannot double-credit a definition.
                if (std::any_of(fact.definitions.begin(),fact.definitions.begin()+i,[&](const auto& earlier){
                    return earlier.key==def.key;
                })) continue;
                Statement q(db,"INSERT INTO commission_runs(world,player,key,period,startsAt,endsAt,version,target,done) "
                               "VALUES(?,?,?,?,?,?,?,?,1) ON CONFLICT(world,player,key,period,startsAt) DO UPDATE SET "
                               "done=min(commission_runs.target,commission_runs.done+1) "
                               "WHERE commission_runs.target=excluded.target "
                               "AND commission_runs.endsAt=excluded.endsAt");
                q.bind(1,std::string_view(fact.factKey).substr(0,32));q.bind(2,fact.player);
                q.bind(3,def.key); q.bind(4,static_cast<I>(def.period)); q.bind(5,def.startsAt);
                q.bind(6,def.endsAt); q.bind(7,def.version); q.bind(8,def.target);
                // First verified event owns the revision. A replacement with new
                // goal/window never rewrites or advances that pinned run.
                q.done();
            }
        }
        tx.commit();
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
    for(unsigned i=0;i<8;++i) {
        auto code=randomHex(random);
        if(hexKey(code)&&peerCode(db,code).empty())return code;
    }
    throw std::runtime_error("Cannot issue a unique friend code");
}
bool blockedPair(sqlite3* db,std::string_view first,std::string_view second) {
    Statement q(db,"SELECT 1 FROM friendBlocks WHERE (blocker=? AND blocked=?) OR (blocker=? AND blocked=?) LIMIT 1");
    q.bind(1,first);q.bind(2,second);q.bind(3,second);q.bind(4,first);
    return q.row();
}
bool discoverable(sqlite3* db,std::string_view player,std::string_view target) {
    if(player==target||blockedPair(db,player,target))return false;
    Statement q(db,"SELECT EXISTS(SELECT 1 FROM profiles WHERE player=?) "
                   "AND EXISTS(SELECT 1 FROM profiles WHERE player=?) "
                   "AND NOT EXISTS(SELECT 1 FROM friendPrivacy WHERE player=? AND hidden=1)");
    q.bind(1,player);q.bind(2,target);q.bind(3,target);
    return q.row()&&q.integer(0)==1;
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
    if(action==FriendAction::Presence) {
        // Never seed from existing contacts or from the old default of not hidden.
        Statement q(db,"INSERT INTO friendPresence VALUES(?,?) "
                       "ON CONFLICT(player) DO UPDATE SET enabled=excluded.enabled");
        q.bind(1,player);q.bind(2,operand=="on"?1:0);q.done();return {ok,0,{}};
    }
    if(action==FriendAction::Unblock) {
        Statement q(db,"DELETE FROM friendBlocks WHERE id=? AND blocker=?");
        q.bind(1,caseNumber(operand));q.bind(2,player);q.done();
        return sqlite3_changes(db)==1?FriendResult{ok,0,{}}:FriendResult{unavailable,0,{}};
    }
    if(action==FriendAction::Request) {
        const bool selected=operand.starts_with("player:");
        const auto target=selected?std::string(operand.substr(7)):peerCode(db,operand);
        if(target.empty()||target==player||blockedPair(db,player,target)||
           (selected&&!discoverable(db,player,target)))return {unavailable,0,{}};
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
    case FriendAction::Request: return hexKey(operand)||(operand.starts_with("player:")&&hexKey(operand.substr(7)));
    case FriendAction::Hide: case FriendAction::Presence: return operand=="on"||operand=="off";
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
        Statement consent(db,"SELECT enabled FROM friendPresence WHERE player=?");
        consent.bind(1,player);
        if (consent.row()) out.presenceEnabled=consent.integer(0)!=0;
        return out;
    } catch(const std::runtime_error&) {return {};}
}

FriendStatus Life::friendDiscoveryAllowed(std::string_view requester,std::string_view target) const {
    if(!hexKey(requester)||!hexKey(target)||requester==target)return FriendStatus::Invalid;
    std::lock_guard lock(impl_->mutex);
    try{return discoverable(impl_->db,requester,target)?FriendStatus::Ok:FriendStatus::Unavailable;}
    catch(...){return FriendStatus::StorageError;}
}
FriendStatus Life::travelInvitationPolicy(std::string_view first,std::string_view second) const {
    if (!hexKey(first) || !hexKey(second) || first==second) return FriendStatus::Invalid;
    std::lock_guard lock(impl_->mutex);
    try {
        // One SQLite snapshot, with the paired checks using the blocker/blocked
        // unique index. Unknown profiles are not treated as an empty block list.
        Statement q(impl_->db,"SELECT EXISTS(SELECT 1 FROM profiles WHERE player=?) "
            "AND EXISTS(SELECT 1 FROM profiles WHERE player=?) "
            "AND NOT EXISTS(SELECT 1 FROM friendBlocks WHERE blocker=? AND blocked=?) "
            "AND NOT EXISTS(SELECT 1 FROM friendBlocks WHERE blocker=? AND blocked=?)");
        q.bind(1,first); q.bind(2,second); q.bind(3,first); q.bind(4,second);
        q.bind(5,second); q.bind(6,first);
        if (!q.row()) return FriendStatus::StorageError;
        return q.integer(0)==1 ? FriendStatus::Ok : FriendStatus::Unavailable;
    } catch (...) { return FriendStatus::StorageError; }
}

FriendStatus Life::presenceReady(std::string_view actor) const {
    if (!hexKey(actor)) return FriendStatus::Invalid;
    std::lock_guard lock(impl_->mutex);
    try {
        Statement q(impl_->db,"SELECT 1 FROM friendPresence p WHERE p.player=? AND p.enabled=1 "
                              "AND NOT EXISTS(SELECT 1 FROM friendPrivacy h WHERE h.player=p.player AND h.hidden=1)");
        q.bind(1,actor);
        return q.row()?FriendStatus::Ok:FriendStatus::Unavailable;
    } catch (...) {return FriendStatus::StorageError;}
}
FriendResult Life::presenceMatch(std::string_view subject,std::string_view receiver) const {
    if (!hexKey(subject) || !hexKey(receiver) || subject==receiver) return {FriendStatus::Invalid,0,{}};
    std::lock_guard lock(impl_->mutex);
    try {
        // One SQLite snapshot checks both independent consents, mutual confirmed
        // friendship, hidden state of either actor, and either direction of block.
        const auto [low,high]=ordered(subject,receiver);
        Statement q(impl_->db,
            "SELECT c.id FROM friendCases c "
            "JOIN friendPresence pl ON pl.player=c.low AND pl.enabled=1 "
            "JOIN friendPresence ph ON ph.player=c.high AND ph.enabled=1 "
            "WHERE c.low=? AND c.high=? AND c.state=2 "
            "AND NOT EXISTS(SELECT 1 FROM friendPrivacy h WHERE (h.player=c.low OR h.player=c.high) AND h.hidden=1) "
            "AND NOT EXISTS(SELECT 1 FROM friendBlocks b WHERE b.blocker=c.low AND b.blocked=c.high) "
            "AND NOT EXISTS(SELECT 1 FROM friendBlocks b WHERE b.blocker=c.high AND b.blocked=c.low)");
        q.bind(1,low);q.bind(2,high);
        if (!q.row()) return {FriendStatus::Unavailable,0,{}};
        return {FriendStatus::Ok,q.integer(0),{}};
    } catch (...) {return {};}
}
} // namespace eternal::life
