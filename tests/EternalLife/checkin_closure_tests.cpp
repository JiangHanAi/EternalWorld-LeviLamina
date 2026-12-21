#include "Core.hpp"
#include "Life.hpp"
#include "../../host/EternalHost/native/HarvestPolicy.hpp"
#include "../../host/EternalHost/native/CheckinReceiptHistory.hpp"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <memory>
#include <sqlite3.h>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {
namespace core = eternal::core;
namespace life = eternal::life;
namespace fs = std::filesystem;
using I = std::int64_t;
constexpr I dayMs=86400000, serviceShift=14400000;
const std::string world(32,'e'), otherWorld(32,'d'), reviewer(32,'c');

void require(bool condition,const char* reason) {
    if(!condition) throw std::runtime_error(reason);
}
I wall() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
}
struct DayRolled {};
struct Scratch {
    const fs::path root=fs::temp_directory_path()/("EternalLifeClosure-"+
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    Scratch() { require(fs::create_directory(root),"Could not create fresh test scratch directory"); }
    ~Scratch() { std::error_code ignored; fs::remove_all(root,ignored); }
    std::string file(const char* name) const {
        const auto raw=(root/name).u8string();
        return {reinterpret_cast<const char*>(raw.data()),raw.size()};
    }
};

// Seed only deterministic source plans and unrelated settled neighbours in
// private scratch data. The subject day's claim, Core posts, XP proof and
// settledAt are all exercised via the actual domain APIs below.
void seedDay(const std::string& path,std::string_view player,I day,bool material,bool settled) {
    sqlite3* raw{};
    const auto opened=sqlite3_open_v2(path.c_str(),&raw,SQLITE_OPEN_READWRITE,nullptr);
    std::unique_ptr<sqlite3,decltype(&sqlite3_close)> db(raw,sqlite3_close);
    require(opened==SQLITE_OK,"Open fixture database");
    require(sqlite3_exec(db.get(),"PRAGMA foreign_keys=ON",nullptr,nullptr,nullptr)==SQLITE_OK,"Enable fixture FK");
    const auto prepare=[&](const char* sql) {
        sqlite3_stmt* statement{};
        const auto result=sqlite3_prepare_v2(db.get(),sql,-1,&statement,nullptr);
        std::unique_ptr<sqlite3_stmt,decltype(&sqlite3_finalize)> out(statement,sqlite3_finalize);
        require(result==SQLITE_OK,"Prepare fixture SQL");
        return out;
    };
    {
        const auto profile=prepare("INSERT INTO profiles(player) VALUES(?) ON CONFLICT(player) DO NOTHING");
        require(sqlite3_bind_text(profile.get(),1,player.data(),static_cast<int>(player.size()),SQLITE_TRANSIENT)==SQLITE_OK &&
                sqlite3_step(profile.get())==SQLITE_DONE,"Seed fixture profile");
    }
    const auto row=prepare(
        "INSERT INTO checkins(player,day,requestedAt,coinMinor,xp,reputation,item,itemCount,extraCoinMinor,settledAt)"
        " VALUES(?,?,?,10000,90,10,?,?,?,?)");
    const auto start=day*dayMs-serviceShift;
    require(sqlite3_bind_text(row.get(),1,player.data(),static_cast<int>(player.size()),SQLITE_TRANSIENT)==SQLITE_OK &&
            sqlite3_bind_int64(row.get(),2,day)==SQLITE_OK &&
            sqlite3_bind_int64(row.get(),3,start)==SQLITE_OK &&
            sqlite3_bind_text(row.get(),4,material?"minecraft:bread":"",-1,SQLITE_STATIC)==SQLITE_OK &&
            sqlite3_bind_int64(row.get(),5,material?3:1)==SQLITE_OK &&
            sqlite3_bind_int64(row.get(),6,material?0:5000)==SQLITE_OK &&
            (settled?sqlite3_bind_int64(row.get(),7,start+1):sqlite3_bind_null(row.get(),7))==SQLITE_OK &&
            sqlite3_step(row.get())==SQLITE_DONE,"Seed fixture check-in");
}

struct Fixture {
    Scratch scratch;
    const std::string lifeFile=scratch.file("life.sqlite3");
    core::Core bank{scratch.file("core.sqlite3"),"1000"};
    std::unique_ptr<life::Life> journal=std::make_unique<life::Life>(lifeFile);
    core::IdentityResult identity=bank.ensurePlayer({"b1b00000-0000-4000-8000-000000000001","12345","Closure test"});
    I day=life::shanghaiCycle(wall()).day;
    I start=day*dayMs-serviceShift;
    I next=start+dayMs;
    std::string player,claim,xpAttempt;
    core::LifeCheckinLedgerIntent intent;
    core::LifeCheckinLedgerProof original;

    explicit Fixture(bool item) {
        require(identity.status==core::Status::Ok && identity.actor.has_value(),"Create synthetic Core actor");
        const auto& key=identity.actor->playerId();
        require(key.starts_with("player_")&&key.size()==39,"Invalid synthetic Core PlayerId");
        player=key.substr(7);
        seedDay(lifeFile,player,day,item,false);
        const auto checked=journal->requestCheckin(player,start);
        require(checked.status==life::Status::Ok && checked.state==life::CheckinState::AwaitingSettlement &&
                checked.receipt.size()==32,"Freeze original deterministic plan through Life");
        claim=checked.receipt;
        const auto plan=journal->prepareCheckinLedger(player,claim,world,start,life::CheckinLedgerAccess::BindToday);
        require(plan.status==life::Status::Ok && plan.found && plan.day==day &&
                plan.baseCoinMinor==10000 && plan.extraCoinMinor==(item?0:5000) &&
                plan.reputation==10,"Bind combined Core plan to the exact day");
        intent={world,claim,day,plan.baseCoinMinor,plan.extraCoinMinor,plan.reputation,1};
        require(bank.readLifeCheckinLedger(*identity.actor,intent).status==core::Status::NotFound,"Synthetic original must not preexist");
        original=bank.settleLifeCheckinLedger(*identity.actor,intent);
        // Core uses real UTC; tolerate the narrow 04:00 boundary without
        // changing the system clock or weakening any correctness assertion.
        if(original.status==core::Status::Conflict && life::shanghaiCycle(wall()).day!=day) throw DayRolled{};
        require(original.status==core::Status::Ok && !original.replayed,"Post exactly one authoritative Core original");
        const auto proof=originalProof();
        require(journal->recordCheckinLedger(player,claim,world,plan,proof,original.committedAt)==life::Status::Ok,
                "Link exact verified Core receipt");
        const auto xp=journal->beginCheckinXp(player,claim,world,12,original.committedAt);
        require(xp.status==life::Status::Ok && xp.created && xp.day==day && xp.amount==90,"Begin one original XP attempt");
        xpAttempt=xp.attempt;
        require(journal->observeCheckinXp(xpAttempt,xp.before+xp.amount,original.committedAt)==life::Status::Ok,
                "Record synthetic exact live XP observation through domain path");
    }
    std::string originalProof() {
        const auto read=bank.readLifeCheckinLedger(*identity.actor,intent);
        require(read.status==core::Status::Ok && read.replayed && read.transactionId==original.transactionId &&
                read.transactionId.starts_with("tx_") && read.transactionId.size()==35 &&
                read.committedAt==original.committedAt,"Re-read exact original without minting");
        return read.transactionId.substr(3);
    }
    void recordSavedXp(I when) {
        require(journal->reviewCheckinXp(xpAttempt,reviewer,std::string(64,'a'),std::string(64,'b'),when)==life::Status::Ok,
                "Record synthetic independent saved-XP review");
    }
    void checkCoreUnchanged(I expectedCoin) {
        const auto id=identity.actor->uuid();
        const auto coin=bank.balance(id,core::Asset::Coin);
        const auto rep=bank.balance(id,core::Asset::Reputation);
        const auto diagnostics=bank.selfcheck();
        require(coin.status==core::Status::Ok && coin.amount==expectedCoin && rep.status==core::Status::Ok &&
                rep.amount==10 && diagnostics.status==core::Status::Ok &&
                diagnostics.value.transactions==1 && diagnostics.value.ledgerEntries==2 &&
                diagnostics.value.ledgerConsistent && diagnostics.value.receiptsConsistent,
                "Finalization must not add money, reputation, transactions or ledger entries");
    }
    void reopen() { journal.reset(); journal=std::make_unique<life::Life>(lifeFile); }
};

void extraPurseAndLateStreak() {
    Fixture f(false);
    const auto receipt=f.originalProof();
    // Prior visible streak stopped at day-1; retain day-3 as a deliberately
    // disconnected old success. Today's new cycle remains unfinalized.
    seedDay(f.lifeFile,f.player,f.day-3,false,true);
    seedDay(f.lifeFile,f.player,f.day-1,false,true);
    seedDay(f.lifeFile,f.player,f.day+1,false,false);
    const auto prior=f.journal->summary(f.player,f.original.committedAt);
    require(prior.status==life::Status::Ok && prior.streak==1 && prior.lifetimeCheckins==2 &&
            prior.checkin==life::CheckinState::AwaitingSettlement,"Before late proof, count only previously settled neighbours");
    const auto before=f.journal->ordinaryClosurePlan(f.player,f.claim,world,f.next+1);
    require(before.status==life::Status::Ok && !before.ready && before.materialId==0,
            "Live XP alone must not be accepted as saved XP");
    require(!f.journal->finalizeOrdinaryCheckin(f.player,f.claim,world,receipt,nullptr,f.next+1).ready,
            "Missing saved XP must not close an itemless original");
    f.recordSavedXp(f.next+2);
    require(f.journal->finalizeOrdinaryCheckin(f.player,f.claim,otherWorld,receipt,nullptr,f.next+3).status==
            life::Status::Conflict,"Wrong save must not close");
    auto wrongReceipt=receipt;
    wrongReceipt[0]=wrongReceipt[0]=='1'?'2':'1';
    require(f.journal->finalizeOrdinaryCheckin(f.player,f.claim,world,wrongReceipt,nullptr,f.next+3).status==
            life::Status::Conflict,"Wrong Core receipt must not close");
    const auto freshCycle=f.journal->summary(f.player,f.next+3);
    require(freshCycle.status==life::Status::Ok && freshCycle.streak==0 && freshCycle.lifetimeCheckins==2,
            "After cutoff, yesterday's pending day breaks current contiguous streak");
    const auto history=f.journal->recentCheckinReceipts(f.player,f.next+3);
    require(history.status==life::Status::Ok&&history.rows.size()==1&&history.rows[0].day==f.day&&
            history.rows[0].receipt==f.claim&&!history.rows[0].settled,"Old pending receipt remains selectable after cutoff");
    require(f.journal->recentCheckinReceipts(std::string(32,'b'),f.next+3).rows.empty(),
            "History is scoped to original player");
    f.checkCoreUnchanged(15000);
    const auto closed=f.journal->finalizeOrdinaryCheckin(f.player,f.claim,world,f.originalProof(),nullptr,f.next+3);
    require(closed.status==life::Status::Ok && closed.ready && closed.day==f.day && closed.recordedAt==f.next+3,
            "Late proof must settle the original day, not today's date");
    f.reopen();
    const auto repeated=f.journal->finalizeOrdinaryCheckin(f.player,f.claim,world,f.originalProof(),nullptr,f.next+100);
    require(repeated.status==life::Status::Ok && repeated.ready && repeated.day==f.day &&
            repeated.recordedAt==closed.recordedAt,"Repeat after reopen must return immutable completion");
    const auto refreshed=f.journal->recentCheckinReceipts(f.player,f.next+100);
    require(refreshed.status==life::Status::Ok&&refreshed.rows.size()==1&&refreshed.rows[0].settled&&
            refreshed.rows[0].day==f.day&&refreshed.rows[0].receipt==f.claim,"Reopened history marks the exact old receipt settled");
    const auto summary=f.journal->summary(f.player,f.next+100);
    require(summary.status==life::Status::Ok && summary.streak==2 && summary.lifetimeCheckins==3 &&
            summary.xpEarned==90 && summary.checkin==life::CheckinState::AwaitingSettlement,
            "Only contiguous original days count; do not settle today's row or add XP again");
    f.checkCoreUnchanged(15000);
}

void sameDayAndMissingOriginal() {
    Fixture f(false);
    const auto when=f.original.committedAt;
    if(when+4>=f.next)throw DayRolled{};
    auto absent=f.claim; absent[0]=absent[0]=='1'?'2':'1';
    const auto before=f.journal->finalizeOrdinaryCheckin(f.player,absent,world,f.originalProof(),nullptr,when+1);
    require(!before.ready&&!before.recordedAt,"Unknown receipt cannot close the authenticated player's day");
    f.recordSavedXp(when+1);
    const auto first=f.journal->finalizeOrdinaryCheckin(f.player,f.claim,world,f.originalProof(),nullptr,when+2);
    const auto again=f.journal->finalizeOrdinaryCheckin(f.player,f.claim,world,f.originalProof(),nullptr,when+3);
    const auto view=f.journal->summary(f.player,when+4);
    require(first.status==life::Status::Ok&&first.recordedAt==when+2&&again.status==life::Status::Ok&&
            again.recordedAt==first.recordedAt&&view.lifetimeCheckins==1&&view.streak==1&&view.xpEarned==90,
            "Same-day repeated close counts the original only once");
    f.checkCoreUnchanged(15000);
}
void requiredMaterialWithoutSavedProof() {
    Fixture f(true);
    const auto receipt=f.originalProof();
    // Use the original day to bind a known synthetic Commerce parcel key,
    // but withhold all Commerce saved-inventory proof; no item is simulated.
    const auto at=f.original.committedAt;
    const auto route=f.journal->checkinMaterialRoute(f.player,f.claim,world,at);
    require(route.status==life::Status::Ok && route.code==1 && route.count==3 && route.originalId==0,
            "Frozen bread remains a required material leg");
    const auto pinned=f.journal->checkinMaterialRoute(f.player,f.claim,world,at,73,f.day,receipt,route.code,route.count);
    require(pinned.status==life::Status::Ok && pinned.originalId==73,"Bind exact synthetic parcel ID");
    f.recordSavedXp(f.next+1);
    const auto preview=f.journal->ordinaryClosurePlan(f.player,f.claim,world,f.next+2);
    require(preview.status==life::Status::Ok && preview.ready && preview.materialId==73 && preview.count==3 &&
            !preview.recordedAt,"Local prerequisites are ready, but a saved-inventory proof is still required");
    require(f.journal->finalizeOrdinaryCheckin(f.player,f.claim,world,f.originalProof(),nullptr,f.next+2).status==
            life::Status::Conflict,"Missing required inventory proof cannot be treated as extra purse");
    f.reopen();
    const auto result=f.journal->recentCheckinReceipts(f.player,f.next+3);
    require(result.status==life::Status::Ok && result.rows.size()==1 && result.rows[0].day==f.day &&
            result.rows[0].receipt==f.claim && !result.rows[0].settled,
            "Required-material original must remain pending after reopen");
    f.checkCoreUnchanged(10000);
}

void friendPrivacyAndReopen() {
    Scratch tmp;
    const std::string a(32,'a'),b(32,'b'),outsider(32,'c');
    const auto now=wall();
    std::int64_t relation{};
    {
        life::Life store(tmp.file("friends.sqlite3"));
        auto action=[&](const std::string& who,char id,life::FriendAction verb,std::string_view operand={}){
            return store.friendsAct(who,std::string(32,id),verb,operand,30,now);
        };
        auto code=action(b,'1',life::FriendAction::Code);
        require(code.status==life::FriendStatus::Ok&&!code.code.empty(),"Issue private friend code");
        auto request=action(a,'2',life::FriendAction::Request,code.code);
        require(request.status==life::FriendStatus::Ok&&request.id>0,"Request relationship");
        relation=request.id;
        require(action(outsider,'3',life::FriendAction::Accept,std::to_string(relation)).status!=life::FriendStatus::Ok,
                "Unrelated actor accepted another person's request");
        require(action(b,'4',life::FriendAction::Accept,std::to_string(relation)).status==life::FriendStatus::Ok,"Accept");
        require(store.presenceMatch(a,b).status!=life::FriendStatus::Ok,"Default presence leaked");
        require(action(a,'5',life::FriendAction::Presence,"on").status==life::FriendStatus::Ok,"First consent");
        require(action(b,'6',life::FriendAction::Presence,"on").status==life::FriendStatus::Ok,"Second consent");
        require(store.presenceMatch(a,b).status==life::FriendStatus::Ok,"Mutual consent");
        require(store.friendDiscoveryAllowed(a,b)==life::FriendStatus::Ok,"Visible identity cannot be selected");
        require(action(b,'7',life::FriendAction::Hide,"on").status==life::FriendStatus::Ok,"Hide");
        require(store.presenceMatch(a,b).status!=life::FriendStatus::Ok,"Hidden member leaked presence");
        require(store.friendDiscoveryAllowed(a,b)!=life::FriendStatus::Ok,"Hidden identity discoverable");
        require(action(outsider,'9',life::FriendAction::Request,"player:"+b).status==life::FriendStatus::Unavailable,
                "Hidden target accepted direct identity invitation");
        require(action(b,'a',life::FriendAction::Hide,"off").status==life::FriendStatus::Ok,"Reveal");
        const auto discovered=action(outsider,'b',life::FriendAction::Request,"player:"+b);
        require(discovered.status==life::FriendStatus::Ok&&discovered.id>0&&discovered.code.empty(),"Discovery failed or leaked code");
        require(action(outsider,'b',life::FriendAction::Request,"player:"+b).id==discovered.id,"Invitation replay");
        require(action(outsider,'b',life::FriendAction::Request,"player:"+a).status==life::FriendStatus::Conflict,"Replayed request retargeted");
        require(action(b,'8',life::FriendAction::Block,std::to_string(relation)).status==life::FriendStatus::Ok,"Block");
    }
    life::Life reopened(tmp.file("friends.sqlite3"));
    require(reopened.presenceMatch(a,b).status!=life::FriendStatus::Ok &&
            reopened.travelInvitationPolicy(a,b)!=life::FriendStatus::Ok,"Block lost after restart");
    require(reopened.friends(a).connected.empty(),"Blocked relationship survived");
}
void checkinHistoryView() {
    using namespace eternal::adapter::checkin_history;
    const std::string a(32,'a'),b(32,'b');
    const auto empty=parse("v1");
    require(empty&&empty->empty(),"Empty authenticated view");
    const auto page=parse("v1|2026-12-21:0:"+a+"|2026-12-20:1:"+b);
    const auto d=eternal::sdk::makeupDate("2026-12-21").value();
    require(page&&page->size()==2&&find(*page,d,a)&&!find(*page,d,a)->settled&&
            find(*page,d-1,b)&&find(*page,d-1,b)->settled,"Select exact row, distinguish pending and settled");
    require(!find(*page,d,b)&&!find(*page,d-1,a),"Never retarget by day or receipt alone");
    require(!parse("v1|2026-02-30:0:"+a)&&!parse("v1|2026-12-21:2:"+a)&&!parse("v1|2026-12-21:0:"+std::string(32,'0'))&&
            !parse("v1|2026-12-21:0:"+a+"|2026-12-20:0:"+a)&&!parse("v1|2026-12-21:0:"+a+"|2026-12-21:1:"+b),
            "Reject malformed or ambiguous rows");
    std::string many="v1";
    for(int i=0;i<15;++i)many+="|2026-12-"+std::to_string(29-i)+":0:"+std::string(32,"123456789abcdef"[i]);
    require(!parse(many),"Never accept more than 14 rows");
}
void harvestReplay() {
    using eternal::adapter::harvest::eligible;
    require(eligible("minecraft:wheat",7,false),"Wheat default");
    for(auto id:{"minecraft:carrots","minecraft:potatoes","minecraft:beetroot"}) {
        require(!eligible(id,7,false)&&eligible(id,7,true),"Crop opt-in");
        require(!eligible(id,6,true)&&!eligible(id,8,true),"Maturity check");
    }
    require(!eligible("minecraft:potato",7,true)&&!eligible("minecraft:pumpkin_stem",7,true),"Invalid crop");
    Scratch tmp;
    const std::string player(32,'1'),other(32,'2');
    const auto now=wall(),start=(now+serviceShift)/dayMs*dayMs-serviceShift;
    const life::CommissionPin pin{"commission-harvest",1,2,start,start+dayMs,life::Period::Daily};
    life::VerifiedMatureWheat fact{world,player,now,20,64,31,{pin}};
    const auto award=[&](life::Life& store,const std::string& who) {
        auto claim=store.prepareCommissionReward(world,who,pin,{100,0,0},now,life::CommissionProof::MatureWheat);
        require(claim.status==life::Status::Ok,"Crop award lookup");return claim.claimId;
    };
    {
        life::Life store(tmp.file("crops.sqlite3"));
        require(store.applyMatureWheat({&fact,1})==life::Status::Ok,"First harvest");
        require(store.applyMatureWheat({&fact,1})==life::Status::Ok&&award(store,player).empty(),"Same cell replay");
    }
    life::Life store(tmp.file("crops.sqlite3"));
    fact.player=other;
    require(store.applyMatureWheat({&fact,1})==life::Status::Ok,"Replanted cell lookup");
    ++fact.x;
    require(store.applyMatureWheat({&fact,1})==life::Status::Ok&&award(store,other).empty(),"Another player reused a cell");
    ++fact.x;fact.player=player;fact.observedAt=pin.endsAt;
    require(store.applyMatureWheat({&fact,1})==life::Status::Invalid,"Expired harvest");
    fact.observedAt=now;
    require(store.applyMatureWheat({&fact,1})==life::Status::Ok,"Second cell");
    const auto claim=award(store,player);
    require(!claim.empty() && award(store,player)==claim,"Harvest claim was not unique");
}
void commissionRewardHistory() {
    Scratch tmp;
    const std::string player(32,'1'),peer(32,'2');
    const auto now=wall(),start=(now+serviceShift)/dayMs*dayMs-serviceShift;
    if (now+4>=start+dayMs) throw DayRolled{};
    const life::CommissionPin coin{"commission-test-coin",1,1,start,start+dayMs,life::Period::Daily};
    const life::CommissionPin mixed{"commission-test-mixed",1,1,start,start+dayMs,life::Period::Daily};
    const life::VerifiedMatureWheat fact{world,player,now,20,64,31,{coin,mixed}};
    life::Life store(tmp.file("commission.sqlite3"));
    require(store.applyMatureWheat({&fact,1})==life::Status::Ok,"Record synthetic progress");
    require(store.recentCommissionRewards(world,player,now).rows.empty(),"Progress alone is not a reward order");
    const auto c=store.prepareCommissionReward(world,player,coin,{100,0,0},now,life::CommissionProof::MatureWheat);
    const auto m=store.prepareCommissionReward(world,player,mixed,{100,0,40},now,life::CommissionProof::MatureWheat);
    using Proof=life::RewardProofState;
    const auto pick=[](const life::CommissionRewardHistory& h,std::string_view key) {
        const auto it=std::find_if(h.rows.begin(),h.rows.end(),[&](const auto& p){return p.key==key;});
        require(it!=h.rows.end(),"Expected an exact reward projection row"); return *it;
    };
    const auto pending=store.recentCommissionRewards(world,player,now);
    require(pending.status==life::Status::Ok&&pending.rows.size()==2&&!c.claimId.empty()&&!m.claimId.empty(),
            "Show the exact two frozen claims");
    require(pick(pending,coin.key).wallet==Proof::Pending&&pick(pending,coin.key).experience==Proof::NotRequired&&
            pick(pending,mixed.key).experience==Proof::Pending&&!pick(pending,mixed.key).finalized,"Pending and absent differ");
    require(store.recentCommissionRewards(world,peer,now).rows.empty()&&
            store.recentCommissionRewards(otherWorld,player,now).rows.empty(),"No other account or save");
    // Evidence injection is through the same Life domain contracts, not a real Core post or BDS save.
    const auto wallet=[&](const auto& claim,const auto& pin,char unique) {
        return life::CommissionCoreOriginal{claim.claimId,std::string(32,'a'),std::string(32,unique),
            std::string(32,unique+1),pin.version,pin.startsAt,pin.endsAt,100,0,now+1};
    };
    const auto cProof=wallet(c,coin,'3'),mProof=wallet(m,mixed,'5');
    require(store.linkCommissionReward(world,player,cProof,now+1)==life::Status::Ok&&
            store.linkCommissionReward(world,player,mProof,now+1)==life::Status::Ok,"Link synthetic exact wallet originals");
    const auto first=store.finalizeCommissionReward(world,player,c.claimId,&cProof,now+2);
    require(first.finalized&&!store.finalizeCommissionReward(world,player,m.claimId,&mProof,now+2).finalized,
            "Only wallet-only order can close without XP");
    life::Life reopened(tmp.file("commission.sqlite3"));
    const auto next=reopened.recentCommissionRewards(world,player,now+3);
    require(next.status==life::Status::Ok&&pick(next,coin.key).finalized&&pick(next,coin.key).wallet==Proof::Verified&&
            !pick(next,mixed.key).finalized&&pick(next,mixed.key).wallet==Proof::Verified&&pick(next,mixed.key).experience==Proof::Pending,
            "Reopen retains evidence, not inferred XP or closure");
}
void test(const char* label,void (*run)()) {
    for(unsigned retries=0;retries<3;++retries) {
        try { run(); std::cout<<"PASS "<<label<<'\n';return; }
        catch(const DayRolled&) {} // Retry with a new private scratch fixture and fresh service day.
    }
    throw std::runtime_error("Core service day changed during all fixture attempts");
}
} // namespace

int main() {
    try {
        test("extra purse closes exact original after late saved XP and restores contiguous streak only",extraPurseAndLateStreak);
        test("an original required item lacking saved proof remains pending",requiredMaterialWithoutSavedProof);
        test("friend consent, hidden presence and blocks survive reopen",friendPrivacyAndReopen);
        test("mature crop opt-in and cross-player cell replay after restart",harvestReplay);
        test("private receipt selection and bounded history format",checkinHistoryView);
        test("same-day replay and missing originals never issue",sameDayAndMissingOriginal);
        test("original commission reward status is private and never infers XP or closure",commissionRewardHistory);
        std::cout<<"Life Check-in Domain: 7 groups passed\n";
        return 0;
    } catch(const std::exception& error) {
        std::cerr<<"FAIL "<<error.what()<<'\n';
        return 1;
    }
}
