#include "Core.hpp"
#include "Schema.hpp"
#include "Sha256.hpp"
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <optional>
#include <sqlite3.h>
#include <stdexcept>
#include <thread>
#include <utility>

using namespace eternal::core;
namespace fs = std::filesystem;
namespace {
const VerifiedIdentity ownerIdentity{"aaaaaaaa-aaaa-aaaa-aaaa-aaaaaaaaaaaa", "1000", "Owner"};
const VerifiedIdentity aliceIdentity{"bbbbbbbb-bbbb-bbbb-bbbb-bbbbbbbbbbbb", "1001", "Traveler"};
const VerifiedIdentity bobIdentity{"cccccccc-cccc-cccc-cccc-cccccccccccc", "1002", "Traveler"};
int groups{};
void require(bool value, const std::string &message) {
    if (!value)
        throw std::runtime_error(message);
}
void equal(Status actual, Status expected) {
    require(actual == expected,
            std::string("Expected ") + name(expected) + ", got " + name(actual));
}
template <class F> void test(const std::string &label, F fn) {
    fn();
    ++groups;
    std::cout << "PASS " << label << '\n';
}
Actor actor(Core &core, const VerifiedIdentity &identity) {
    auto result = core.ensurePlayer(identity);
    equal(result.status, Status::Ok);
    require(result.actor.has_value(), "Missing actor");
    return *result.actor;
}
struct Db {
    sqlite3 *db{};
    explicit Db(const fs::path &path, bool write = false) {
        if (sqlite3_open_v2(path.string().c_str(), &db,
                            write ? SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE
                                  : SQLITE_OPEN_READONLY,
                            nullptr) != SQLITE_OK)
            throw std::runtime_error("Test DB open failed");
    }
    ~Db() { sqlite3_close(db); }
    void exec(const std::string &sql) {
        if (sqlite3_exec(db, sql.c_str(), nullptr, nullptr, nullptr) != SQLITE_OK)
            throw std::runtime_error(sqlite3_errmsg(db));
    }
    std::string query(const std::string &sql) {
        sqlite3_stmt *q{};
        if (sqlite3_prepare_v2(db, sql.c_str(), -1, &q, nullptr) != SQLITE_OK)
            throw std::runtime_error(sqlite3_errmsg(db));
        const auto rc = sqlite3_step(q);
        if (rc != SQLITE_ROW && rc != SQLITE_DONE) {
            sqlite3_finalize(q);
            throw std::runtime_error(sqlite3_errmsg(db));
        }
        const auto *value = sqlite3_column_text(q, 0);
        std::string result = value ? reinterpret_cast<const char *>(value) : "";
        sqlite3_finalize(q);
        return result;
    }
};
std::string read(const fs::path &path) {
    std::ifstream stream(path, std::ios::binary);
    require(bool(stream), "Test file missing");
    return {std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
}
std::string sqlQuote(std::string_view value) {
    std::string out = "'";
    for (char c : value) {
        out += c;
        if (c == '\'')
            out += '\'';
    }
    return out + '\'';
}
std::string canonical(std::initializer_list<std::string_view> values) {
    std::string out = "eternal-core-request-v1|";
    for (auto v : values)
        out += std::to_string(v.size()) + ":" + std::string(v) + "|";
    return out;
}
std::int64_t testWallMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
}
std::pair<AuthorizedRewardIntent,AuthorizedRewardPolicy> isolatedRewardFixture(
        std::uint32_t purpose,std::int64_t time) {
    const bool commission=purpose==1;
    AuthorizedRewardSpec spec{purpose,std::string(32,'a'),commission?"test.commission":"test.boss",
        1,commission?125:42,commission?9:7,commission?time-60000:0,commission?time+3600000:0};
    AuthorizedRewardIntent intent{spec,std::string(32,commission?'b':'c'),
        std::string(32,commission?'d':'e'),commission?std::string{}:std::string(32,'f')};
    return {intent,{spec,time-60000,time+3600000,8}};
}
std::int64_t balance(Core &core, const Actor &who, Asset asset = Asset::Coin) {
    auto result = core.balance(who.uuid(), asset);
    equal(result.status, Status::Ok);
    return result.amount;
}
std::vector<fs::path> backups(const fs::path &db) {
    std::vector<fs::path> result;
    for (auto &entry : fs::directory_iterator(db.parent_path())) {
        auto n = entry.path().filename().string();
        if (n.starts_with(db.filename().string() + ".pre-migration-") &&
            entry.path().extension() == ".sqlite")
            result.push_back(entry.path());
    }
    return result;
}
void makeV1(const fs::path &path) {
    Db db(path, true);
    db.exec(std::string(detail::schemaV1));
    db.exec(
        "INSERT INTO metadata VALUES('ownerXuid','1000');INSERT INTO schema_migration VALUES(1," +
        sqlQuote(detail::sha256(detail::schemaV1)) + ",1)");
    for (const auto &identity : {ownerIdentity, aliceIdentity, bobIdentity}) {
        db.exec("INSERT INTO players VALUES(" + sqlQuote(identity.uuid) + "," +
                sqlQuote(identity.xuid) + ");INSERT INTO accounts VALUES(" +
                sqlQuote(identity.uuid) + ",'coin',0),(" + sqlQuote(identity.uuid) +
                ",'reputation',0)");
    }
    const auto payload = canonical({"grant", "core.domain.v1", ownerIdentity.uuid, "1000",
                                    aliceIdentity.uuid, "coin", "100", "old grant"});
    const auto hash = detail::sha256(payload);
    db.exec("UPDATE accounts SET balance=100 WHERE uuid=" + sqlQuote(aliceIdentity.uuid) +
            " AND asset='coin'");
    db.exec("INSERT INTO transactions VALUES('tx_old','core.domain.v1','old-key','committed',1,1," +
            sqlQuote(payload) + "," + sqlQuote(hash) + ",'grant'," + sqlQuote(ownerIdentity.uuid) +
            ",0)");
    db.exec("INSERT INTO entries(transactionId,uuid,asset,delta,balanceAfter) VALUES('tx_old'," +
            sqlQuote(aliceIdentity.uuid) + ",'coin',100,100)");
    db.exec(
        "INSERT INTO receipts VALUES('tx_old'," + sqlQuote(hash) +
        ",'{\"transactionId\":\"tx_old\",\"status\":\"committed\"}');INSERT INTO "
        "audit(transactionId,actorUuid,operation,reason,requestHash,createdAt) VALUES('tx_old'," +
        sqlQuote(ownerIdentity.uuid) + ",'grant','old grant'," + sqlQuote(hash) + ",1)");
    db.exec("INSERT INTO roles VALUES(" + sqlQuote(aliceIdentity.uuid) +
            ",'build');INSERT INTO outbox(transactionId,targetUuid,eventType,payload,createdAt) "
            "VALUES('tx_old'," +
            sqlQuote(aliceIdentity.uuid) + ",'balance_changed','{}',1)");
}
struct InjectedFault : std::runtime_error {
    InjectedFault() : runtime_error("Injected exception, not process crash") {}
};
std::string commandQuote(const std::string &text) {
    require(text.find_first_of("\"\r\n&|<>") == std::string::npos, "Unsafe test child path");
    return '"' + text + '"';
}
} // namespace
int main(int argc, char **argv) {
    if (argc == 4 && std::string(argv[1]) == "--crash") {
        const int point = std::stoi(argv[3]);
        Core core(argv[2], "1000", [point](FaultPoint p) {
            if (static_cast<int>(p) == point)
                std::_Exit(87);
        });
        const auto owner = core.restoreActor(ownerIdentity.uuid);
        if (!owner.actor)
            return 3;
        core.adjustAsset(*owner.actor, aliceIdentity.uuid, Asset::Coin, -25, "crash adjustment",
                         "crash-adjust");
        return 2;
    }
    try {
        const auto suffix =
            std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
        const fs::path root = fs::temp_directory_path() / ("EternalCorePhase2Tests-" + suffix);
        fs::create_directories(root);
        std::cout << "TEST_DIRECTORY " << root.string() << '\n';
        test("002, 003 and 004 migration sources exactly equal embedded SQL", [&] {
            const auto sql = fs::path(__FILE__).parent_path().parent_path().parent_path() /
                             "migrations/JiangHuWorldCore/002_identity_permissions_delivery.sql";
            require(read(sql) == detail::schemaV2, "002 SQL differs from embedded schema");
            require(read(sql.parent_path()/"003_coin_gift_escrow.sql")==detail::schemaV3,
                    "003 SQL differs from embedded schema");
            require(read(sql.parent_path()/"004_life_checkin_ledger.sql")==detail::schemaV4,
                    "004 SQL differs from embedded schema");
        });
        test("coin gift escrow conserves principal and excludes fee from restart refund", [&] {
            const auto path=root/"gift-escrow.sqlite";
            std::string giftId;
            {
                Core core(path.string(),"1000");
                const auto owner=actor(core,ownerIdentity), sender=actor(core,aliceIdentity),
                           recipient=actor(core,bobIdentity);
                equal(core.ownerGrant(owner,sender.uuid(),Asset::Coin,20000,"Synthetic seed","seed").status,
                      Status::Ok);
                require(!core.hasPermission(sender,Permission::MoneyAdjust),"Unexpected adjust privilege");
                const auto gift=core.fundGift(sender,1000,3,"gift",1);
                equal(gift.status,Status::Ok);
                const auto replay=core.fundGift(sender,1000,3,"gift",1);
                require(replay.replayed && replay.receipt==gift.receipt,"Gift fund replay mismatch");
                equal(core.fundGift(sender,1001,3,"gift",1).status,Status::Conflict);
                {
                    Db db(path);
                    giftId=db.query("SELECT giftId FROM coin_gift_escrow");
                }
                const auto claim=core.claimGift(recipient,giftId,"claim",1);
                equal(claim.status,Status::Ok);
                require(core.claimGift(recipient,giftId,"claim",1).receipt==claim.receipt,
                        "Gift claim replay mismatch");
                equal(core.claimGift(recipient,giftId,"duplicate",1).status,Status::Conflict);
                equal(core.expireGifts(8),Status::Ok);
                require(core.balance(sender.uuid()).amount==16940 &&
                        core.balance(recipient.uuid()).amount==1000,"Incorrect gift debit or claim");
            }
            {
                Db fixture(path,true);
                // Backdate the synthetic original funding and claim together
                // with their matched receipt expiry. Only changing the escrow
                // row would now correctly fail the ledger provenance check.
                fixture.exec("UPDATE transactions SET createdAt=1000 WHERE operation='gift_fund';"
                             "UPDATE transactions SET createdAt=1001 WHERE operation='gift_claim';"
                             "UPDATE receipts SET payload=json_set(payload,'$.expiresAt',301000) "
                             "WHERE transactionId IN(SELECT transactionId FROM transactions "
                             "WHERE operation IN('gift_fund','gift_claim'));"
                             "UPDATE coin_gift_escrow SET expiresAt=301000");
            }
            Core core(path.string(),"1000");
            equal(core.expireGifts(8),Status::Ok);
            equal(core.expireGifts(8),Status::Ok);
            require(core.balance(aliceIdentity.uuid).amount==18940 &&
                    core.balance(bobIdentity.uuid).amount==1000,
                    "Refund altered reserved share/fee or repeated");
            const auto restored=core.restoreActor(bobIdentity.uuid);
            require(restored.actor.has_value(),"Synthetic recipient vanished");
            equal(core.claimGift(*restored.actor,giftId,"after-expiry",1).status,Status::Conflict);
            require(core.selfcheck().value.ledgerConsistent,"Escrow reconciliation failed");
            Db db(path);
            require(db.query("SELECT count(*) FROM transactions WHERE operation='gift_refund' "
                             "AND actorUuid IS NULL")=="1","Refund not attributed to trusted system");
        });
        test("015 gift funding scope matches the embedded migration", [&] {
            const auto sql=fs::path(__FILE__).parent_path().parent_path().parent_path()/
                           "migrations/JiangHuWorldCore/015_transfer_frequency_gift_scope.sql";
            require(read(sql)==detail::schemaV15,"015 SQL differs from embedded schema");
        });
        test("gift hold opt-in does not broaden a preexisting outbound-only incident", [&] {
            const auto path=root/"transfer-gift-old-scope.sqlite";
            {
                Core core(path.string(),"1000",{},true,600000);
                const auto owner=actor(core,ownerIdentity),sender=actor(core,aliceIdentity),
                           recipient=actor(core,bobIdentity);
                equal(core.ownerGrant(owner,sender.uuid(),Asset::Coin,20000,"Synthetic seed","seed").status,
                      Status::Ok);
                for(unsigned i=0;i<11;++i)
                    equal(core.transfer(sender,recipient.uuid(),1,"Synthetic send","send-"+std::to_string(i)).status,
                          Status::Ok);
            }
            Core core(path.string(),"1000",{},true,600000,true);
            const auto owner=actor(core,ownerIdentity),sender=actor(core,aliceIdentity),
                       recipient=actor(core,bobIdentity);
            const auto page=core.transferFrequencyHistory(&owner,INT64_MAX);
            equal(page.status,Status::Ok);
            require(page.incidents.size()==1&&page.incidents[0].holdActive&&
                    !page.incidents[0].giftFundingScoped&&!page.incidents[0].giftFundingHoldActive,
                    "Previous hold gained gift authority retroactively");
            equal(core.transfer(sender,recipient.uuid(),1,"Synthetic send","extra").status,
                  Status::PermissionDenied);
            equal(core.fundGift(sender,1000,3,"fund-after-policy",1).status,Status::Ok);
        });
        test("gift-scoped incident blocks only new funding across reopen until exact release", [&] {
            const auto path=root/"transfer-gift-exact-scope.sqlite";
            std::string originalReceipt;
            {
                Core core(path.string(),"1000",{},true,600000,true);
                const auto owner=actor(core,ownerIdentity),sender=actor(core,aliceIdentity),
                           recipient=actor(core,bobIdentity);
                equal(core.ownerGrant(owner,sender.uuid(),Asset::Coin,20000,"Synthetic seed","seed").status,
                      Status::Ok);
                const auto original=core.fundGift(sender,1000,3,"fund-before-incident",1);
                equal(original.status,Status::Ok);
                originalReceipt=original.receipt;
                for(unsigned i=0;i<11;++i)
                    equal(core.transfer(sender,recipient.uuid(),1,"Synthetic send","send-"+std::to_string(i)).status,
                          Status::Ok);
            }
            Core core(path.string(),"1000",{},true,600000,true);
            const auto owner=actor(core,ownerIdentity),sender=actor(core,aliceIdentity),
                       recipient=actor(core,bobIdentity);
            const auto before=balance(core,sender);
            const auto page=core.transferFrequencyHistory(&owner,INT64_MAX);
            equal(page.status,Status::Ok);
            require(page.incidents.size()==1&&page.incidents[0].holdActive&&
                    page.incidents[0].giftFundingScoped&&page.incidents[0].giftFundingHoldActive,
                    "Original gift authority did not persist");
            const auto incident=page.incidents[0].id;
            const auto original=core.fundGift(sender,1000,3,"fund-before-incident",1);
            require(original.status==Status::Ok&&original.replayed&&original.receipt==originalReceipt,
                    "An already funded gift stopped replaying");
            equal(core.fundGift(sender,1000,3,"fund-blocked-until-release",1).status,Status::PermissionDenied);
            require(balance(core,sender)==before,"Blocked funding debited or changed sender");
            {
                Db db(path);
                require(db.query("SELECT count(*) FROM coin_gift_escrow")=="1"&&
                        db.query("SELECT count(*) FROM transactions WHERE idempotencyKey='fund-blocked-until-release'")=="0",
                        "Blocked funding created escrow or consumed its key");
                const auto oldGift=db.query("SELECT giftId FROM coin_gift_escrow");
                equal(core.claimGift(recipient,oldGift,"claim-old-funded-gift",1).status,Status::Ok);
            }
            equal(core.releaseTransferHold(sender,incident,std::string(32,'b'),"Synthetic review").status,
                  Status::PermissionDenied);
            const auto released=core.releaseTransferHold(owner,incident,std::string(32,'a'),"Synthetic review");
            require(released.status==Status::Ok&&released.giftFundingScoped&&!released.expired,
                    "Release did not report the original gift scope");
            equal(core.fundGift(sender,1000,3,"fund-blocked-until-release",1).status,Status::Ok);
            const auto closed=core.transferFrequencyHistory(&owner,INT64_MAX);
            equal(closed.status,Status::Ok);
            require(closed.incidents.size()==1&&closed.incidents[0].giftFundingScoped&&
                    !closed.incidents[0].giftFundingHoldActive&&closed.incidents[0].holdEndedAt>0,
                    "Review erased scope history or failed to close the guard");
        });
        test("008 embedded reward migration equals its checked-in bytes", [&] {
            const auto sql=fs::path(__FILE__).parent_path().parent_path().parent_path()/
                           "migrations/JiangHuWorldCore/008_authorized_isolated_reward_ledger.sql";
            require(read(sql)==detail::schemaV8,"008 SQL differs from embedded schema");
        });
        test("approved Boss and commission payouts conserve exact atomic legs and original receipts", [&] {
            const auto path=root/"authorized-rewards.sqlite";
            std::optional<FaultPoint> fault;
            const auto time=testWallMs();
            const auto [boss,bossRule]=isolatedRewardFixture(2,time);
            const auto [commission,commissionRule]=isolatedRewardFixture(1,time);
            std::string bossTx,commissionTx;
            {
                Core core(path.string(),"1000",[&](FaultPoint point) {
                    if(fault&&point==*fault)throw InjectedFault();
                });
                const auto participant=actor(core,aliceIdentity),other=actor(core,bobIdentity);
                std::int64_t expectedCoin=0,expectedRep=0;
                for(const auto& [intent,rule]:{std::pair{boss,bossRule},std::pair{commission,commissionRule}}) {
                    require(Core::validAuthorizedRewardPolicy(rule),"Fixture rule is not valid");
                    equal(core.authorizedReward(participant,intent,&rule,false).status,Status::NotFound);
                    fault=FaultPoint::AfterDebit;
                    bool rolledBack=false;
                    try{(void)core.authorizedReward(participant,intent,&rule,true);}
                    catch(const InjectedFault&){rolledBack=true;}
                    fault.reset();
                    require(rolledBack,"Between-assets fault was not exercised");
                    require(balance(core,participant)==expectedCoin&&balance(core,participant,Asset::Reputation)==expectedRep,
                            "Reward leaked coin/reputation across rollback");
                    equal(core.authorizedReward(participant,intent,&rule,false).status,Status::NotFound);

                    // Lose the response after SQLite commits; the original must
                    // be recoverable with no rule and may never pay a second time.
                    fault=FaultPoint::AfterCommit;
                    bool lostReply=false;
                    try{(void)core.authorizedReward(participant,intent,&rule,true);}
                    catch(const InjectedFault&){lostReply=true;}
                    fault.reset();
                    require(lostReply,"After-commit recovery was not exercised");
                    const auto proof=core.authorizedReward(participant,intent,nullptr,false);
                    equal(proof.status,Status::Ok);
                    require(proof.replayed,"Read was not marked as an original receipt");
                    const auto exactRetry=core.authorizedReward(participant,intent,&rule,true);
                    equal(exactRetry.status,Status::Ok);
                    require(exactRetry.replayed&&exactRetry.transactionId==proof.transactionId&&
                            exactRetry.order==proof.order&&exactRetry.completedAt==proof.completedAt,
                            "Recovery replaced the original payout");
                    equal(core.authorizedReward(other,intent,&rule,false).status,Status::NotFound);

                    const auto& spec=intent.spec;
                    const auto scope=spec.purpose==1?detail::sha256(canonical({"commission-cycle-v1",
                        spec.definition,std::to_string(spec.scopeStart)})).substr(0,32):intent.scope;
                    const auto order=detail::sha256(canonical({"core-reward-order-v1",std::to_string(spec.purpose),
                        participant.playerId(),scope})).substr(0,32);
                    require(proof.scope==scope&&proof.order==order,"Core did not derive the stable original key");
                    const auto hash=detail::sha256(canonical({"isolated_reward_pay",participant.uuid(),
                        participant.playerId(),std::to_string(spec.purpose),scope,intent.origin,intent.authorization,
                        spec.world,spec.definition,std::to_string(spec.revision),std::to_string(spec.coinMinor),
                        std::to_string(spec.reputation),std::to_string(spec.scopeStart),std::to_string(spec.scopeEnd)}));
                    const auto bytes="{\"transactionId\":\""+proof.transactionId+"\",\"idempotencyKey\":\""+order+
                        "\",\"requestHash\":\""+hash+"\",\"operation\":\"isolated_reward_pay\",\"status\":\"committed\",\"targetUuid\":\""+
                        participant.uuid()+"\",\"completedAt\":"+std::to_string(proof.completedAt)+
                        ",\"moduleId\":\"core.isolated-reward-ledger\",\"requestId\":\""+order+"\"}";
                    const auto receipt=core.receipt(participant,order,{"core.isolated-reward-ledger"});
                    equal(receipt.status,Status::Ok);
                    require(receipt.receipt==bytes,"Canonical payout receipt changed or lost durable attribution");
                    Db db(path);
                    const auto tx=sqlQuote(proof.transactionId);
                    require(db.query("SELECT count(*) FROM entries WHERE transactionId="+tx)=="2"&&
                            db.query("SELECT delta FROM entries WHERE asset='coin' AND transactionId="+tx)==
                                std::to_string(spec.coinMinor)&&
                            db.query("SELECT delta FROM entries WHERE asset='reputation' AND transactionId="+tx)==
                                std::to_string(spec.reputation),"Receipt not backed by exact two ledger legs");
                    expectedCoin+=spec.coinMinor;expectedRep+=spec.reputation;
                    require(balance(core,participant)==expectedCoin&&balance(core,participant,Asset::Reputation)==expectedRep,
                            "Balances diverged or a retry paid twice");
                    (spec.purpose==1?commissionTx:bossTx)=proof.transactionId;

                    // Restored private module DBs may produce a different
                    // random plan/preparation. Do not adopt or pay it.
                    auto replacement=intent;
                    replacement.origin=std::string(32,'1');
                    replacement.authorization=std::string(32,'2');
                    replacement.spec.world=std::string(32,'3');
                    if(spec.purpose==1){++replacement.spec.revision;replacement.spec.scopeEnd+=60000;}
                    auto replacementRule=rule;
                    replacementRule.spec=replacement.spec;
                    require(Core::validAuthorizedRewardPolicy(replacementRule),"Replacement was not a valid policy");
                    equal(core.authorizedReward(participant,replacement,&replacementRule,false).status,Status::Conflict);
                    equal(core.authorizedReward(participant,replacement,&replacementRule,true).status,Status::Conflict);
                }
                require(balance(core,other)==0&&balance(core,other,Asset::Reputation)==0,"Cross-player read credited a wallet");
            }
            Core reopened(path.string(),"1000");
            const auto participant=reopened.restoreActor(aliceIdentity.uuid);
            require(participant.actor.has_value(),"Exact claimant did not survive restart");
            const auto bossProof=reopened.authorizedReward(*participant.actor,boss,nullptr,false);
            const auto commissionProof=reopened.authorizedReward(*participant.actor,commission,nullptr,false);
            equal(bossProof.status,Status::Ok);equal(commissionProof.status,Status::Ok);
            require(bossProof.transactionId==bossTx&&commissionProof.transactionId==commissionTx,
                    "Restart did not recover the same two original receipts");
            Db db(path);
            require(db.query("SELECT count(*) FROM isolated_authorized_rewards")=="2"&&
                    db.query("SELECT count(*) FROM entries")=="4","Unexpected extra payout or ledger entry");
        });
        test("isolated reward rejects unapproved, zero, malformed, paused and exhausted scopes", [&] {
            const auto path=root/"authorized-reward-rules.sqlite";
            Core core(path.string(),"1000");
            const auto participant=actor(core,aliceIdentity),other=actor(core,bobIdentity);
            const auto time=testWallMs();
            auto [intent,rule]=isolatedRewardFixture(2,time);
            equal(core.authorizedReward(participant,intent,nullptr,false).status,Status::PermissionDenied);
            equal(core.authorizedReward(participant,intent,nullptr,true).status,Status::PermissionDenied);
            equal(core.authorizedReward(participant,intent,&rule,false).status,Status::NotFound);
            auto mismatch=rule;
            ++mismatch.spec.coinMinor;
            equal(core.authorizedReward(participant,intent,&mismatch,true).status,Status::PermissionDenied);
            auto expired=rule;
            expired.validUntil=time-1;
            require(Core::validAuthorizedRewardPolicy(expired),"Expired rule shape is invalid rather than expired");
            equal(core.authorizedReward(participant,intent,&expired,false).status,Status::PermissionDenied);
            equal(core.authorizedReward(participant,intent,&expired,true).status,Status::PermissionDenied);
            auto malformed=intent;
            malformed.scope=std::string(32,'0');
            equal(core.authorizedReward(participant,malformed,&rule,false).status,Status::Invalid);
            malformed=intent;
            malformed.authorization="not-a-bound-original";
            equal(core.authorizedReward(participant,malformed,&rule,true).status,Status::Invalid);
            malformed=intent;
            malformed.spec.coinMinor=malformed.spec.reputation=0;
            equal(core.authorizedReward(participant,malformed,&rule,true).status,Status::Invalid);
            require(balance(core,participant)==0&&balance(core,participant,Asset::Reputation)==0,
                    "Denied or read-only reward wrote funds");
            rule.maxAwards=1;
            equal(core.authorizedReward(participant,intent,&rule,true).status,Status::Ok);
            equal(core.authorizedReward(other,intent,&rule,false).status,Status::Overflow);
            equal(core.authorizedReward(other,intent,&rule,true).status,Status::Overflow);
            equal(core.authorizedReward(participant,intent,nullptr,false).status,Status::Ok);
            require(balance(core,other)==0&&balance(core,other,Asset::Reputation)==0,
                    "Exhausted policy credited another claimant");
            auto [single,singleRule]=isolatedRewardFixture(2,time);
            single.spec.definition="test.boss.reputation-only";
            single.spec.coinMinor=0;
            singleRule.spec=single.spec;
            const auto oneLeg=core.authorizedReward(other,single,&singleRule,true);
            equal(oneLeg.status,Status::Ok);
            equal(core.authorizedReward(other,single,nullptr,false).status,Status::Ok);
            Db db(path);
            require(db.query("SELECT asset FROM entries WHERE transactionId="+sqlQuote(oneLeg.transactionId))=="reputation"&&
                    db.query("SELECT count(*) FROM entries WHERE transactionId="+sqlQuote(oneLeg.transactionId))=="1"&&
                    db.query("SELECT coinEntryId IS NULL FROM isolated_authorized_rewards WHERE transactionId="+
                             sqlQuote(oneLeg.transactionId))=="1","Zero coin leg was synthesized");
        });
        test("new commission stops at its UTC boundaries even under a live private rule", [&] {
            const auto path=root/"authorized-commission-window.sqlite";
            Core core(path.string(),"1000");
            const auto participant=actor(core,aliceIdentity);
            const auto at=testWallMs();
            auto [intent,rule]=isolatedRewardFixture(1,at);
            // The operator's rule remains valid, but the commission ended
            // exactly at the sampled wall time. At the end is already too late.
            intent.spec.scopeEnd=at;
            rule.spec=intent.spec;
            require(Core::validAuthorizedRewardPolicy(rule),"Ending-period fixture has invalid policy");
            equal(core.authorizedReward(participant,intent,&rule,false).status,Status::PermissionDenied);
            equal(core.authorizedReward(participant,intent,&rule,true).status,Status::PermissionDenied);
            intent.spec.scopeStart=at+60000;
            intent.spec.scopeEnd=at+120000;
            rule.spec=intent.spec;
            equal(core.authorizedReward(participant,intent,&rule,false).status,Status::PermissionDenied);
            equal(core.authorizedReward(participant,intent,&rule,true).status,Status::PermissionDenied);
            require(balance(core,participant)==0&&balance(core,participant,Asset::Reputation)==0,
                    "Out-of-window commission changed an asset");
            Db db(path);
            require(db.query("SELECT count(*) FROM isolated_authorized_rewards")=="0",
                    "Out-of-window commission created a payout");
        });
        test("isolated reward receipt or binding inconsistency is never zero or reusable", [&] {
            const auto path=root/"authorized-reward-proof-mismatch.sqlite";
            Core core(path.string(),"1000");
            const auto participant=actor(core,aliceIdentity);
            const auto [intent,rule]=isolatedRewardFixture(2,testWallMs());
            const auto posted=core.authorizedReward(participant,intent,&rule,true);
            equal(posted.status,Status::Ok);
            {
                Db fixture(path,true);
                fixture.exec("UPDATE receipts SET payload=json_set(payload,'$.requestId','wrong-original') "
                             "WHERE transactionId="+sqlQuote(posted.transactionId));
            }
            equal(core.authorizedReward(participant,intent,nullptr,false).status,Status::StorageError);
            equal(core.authorizedReward(participant,intent,&rule,true).status,Status::StorageError);
            {
                Db fixture(path,true);
                fixture.exec("DROP TRIGGER isolated_authorized_rewards_retained;"
                             "DELETE FROM isolated_authorized_rewards");
            }
            equal(core.authorizedReward(participant,intent,&rule,false).status,Status::StorageError);
            equal(core.authorizedReward(participant,intent,&rule,true).status,Status::StorageError);
            require(balance(core,participant)==intent.spec.coinMinor&&
                    balance(core,participant,Asset::Reputation)==intent.spec.reputation,
                    "Corrupt or orphan original receipt caused reissue");
        });
        test("stable private identity and display metadata survive restart", [&] {
            const auto path = root / "identity.sqlite";
            std::string playerId;
            {
                Core core(path.string(), "1000");
                const auto alice = actor(core, aliceIdentity);
                playerId = alice.playerId();
                const auto p = *core.player(playerId).player;
                require(p.displayName == "Traveler" && p.firstSeen > 0 &&
                            p.lastSeen >= p.firstSeen && p.identityVersion == 1,
                        "Identity metadata invalid");
                require(core.restoreActor(playerId).actor->playerId() == playerId,
                        "Player ID restore failed");
            }
            Core core(path.string(), "1000");
            const auto restored = core.restoreActor(playerId);
            equal(restored.status, Status::Ok);
            require(restored.actor->uuid() == aliceIdentity.uuid, "Restore changed identity");
            require(core.player(playerId).player->displayName == "Traveler", "Restore erased name");
        });
        test("same display names coexist, rename never rebinds or authorizes", [&] {
            Core core((root / "names.sqlite").string(), "1000");
            const auto a = actor(core, aliceIdentity), b = actor(core, bobIdentity);
            equal(core.findPlayerByDisplayName("Traveler").status, Status::Conflict);
            const auto first = core.player(a.uuid()).player->firstSeen;
            equal(core.ensurePlayer({a.uuid(), a.xuid(), "Renamed"}).status, Status::Ok);
            const auto p = *core.player(a.uuid()).player;
            require(p.playerId == a.playerId() && p.firstSeen == first && p.identityVersion == 1,
                    "Rename changed binding");
            equal(core.findPlayerByDisplayName("Renamed").status, Status::Ok);
            equal(core.ensurePlayer({a.uuid(), b.xuid(), "Owner"}).status, Status::Conflict);
            require(!core.hasRole(a, Role::Owner), "Display name granted ownership");
        });
        test("identity rejects malformed UTF8 and noncanonical XUID", [&] {
            Core core((root / "invalid-identity.sqlite").string(), "1000");
            for (const auto &name : {std::string("bad\nname"), std::string("\xc0\xaf", 2),
                                     std::string("\xed\xa0\x80", 3), std::string(129, 'x')})
                equal(core.ensurePlayer({aliceIdentity.uuid, "1001", name}).status,
                      Status::Invalid);
            equal(core.ensurePlayer({aliceIdentity.uuid, "01001", "Traveler"}).status,
                  Status::Invalid);
            equal(
                core.ensurePlayer({aliceIdentity.uuid, "18446744073709551616", "Traveler"}).status,
                Status::Invalid);
            equal(
                core.ensurePlayer({"BBBBBBBB-BBBB-BBBB-BBBB-BBBBBBBBBBBB", "1001", "旅人"}).status,
                Status::Ok);
        });
        test("role permission matrix is explicit and OP-free", [&] {
            Core core((root / "permissions.sqlite").string(), "1000");
            const auto owner = actor(core, ownerIdentity), a = actor(core, aliceIdentity);
            require(core.hasRole(a, Role::Player) &&
                        !core.hasPermission(a, Permission::MoneyAdjust),
                    "Default player rights wrong");
            require(core.hasPermission(a, Permission::MoneyTransfer) &&
                        core.hasPermission(a, Permission::MoneyRead),
                    "Player self actions missing");
            for (const auto &[role, permission] : std::vector<std::pair<Role, Permission>>{
                     {Role::ContentManager, Permission::ContentManage},
                     {Role::EconomyManager, Permission::MoneyAdjust},
                     {Role::Builder, Permission::WorldBuild},
                     {Role::Moderator, Permission::Moderation},
                     {Role::Admin, Permission::AuditRead}}) {
                const auto key = std::string(name(role));
                equal(core.setRole(owner, a.uuid(), role, true, "role test", key).status,
                      Status::Ok);
                require(core.hasPermission(a, permission), "Assigned permission missing");
                equal(
                    core.setRole(owner, a.uuid(), role, false, "role revoke", key + "-off").status,
                    Status::Ok);
                require(!core.hasPermission(a, permission), "Revoked permission remained");
            }
            require(!core.hasPermission(a, Permission::ReputationAdjust) &&
                        !core.hasPermission(a, Permission::RoleManage),
                    "Player gained elevated rights");
        });
        test("owner cannot be granted or revoked, attempts have durable audit", [&] {
            const auto path = root / "owner.sqlite";
            Core core(path.string(), "1000");
            const auto owner = actor(core, ownerIdentity), a = actor(core, aliceIdentity);
            for (bool enabled : {true, false}) {
                const auto r =
                    core.setRole(owner, a.uuid(), Role::Owner, enabled, "forbidden owner change",
                                 enabled ? "grant-owner" : "remove-owner");
                equal(r.status, Status::PermissionDenied);
                require(!r.receipt.empty(), "Owner denial has no receipt");
            }
            require(core.hasRole(owner, Role::Owner) && !core.hasRole(a, Role::Owner),
                    "Owner changed");
            Db db(path);
            require(db.query("SELECT count(*) FROM audit WHERE resultCode!=0") == "2",
                    "Owner attempts unaudited");
        });
        test("grant and revoke increment target revision; cached actors see live revocation", [&] {
            Core core((root / "revision.sqlite").string(), "1000");
            const auto owner = actor(core, ownerIdentity), a = actor(core, aliceIdentity);
            const auto revision = *core.permissionRevision(a.uuid());
            equal(core.setRole(owner, a.uuid(), Role::EconomyManager, true, "appoint", "on").status,
                  Status::Ok);
            require(*core.permissionRevision(a.uuid()) == revision + 1,
                    "Grant revision did not increment");
            require(core.hasPermission(a, Permission::MoneyAdjust) &&
                        !core.hasPermission(a, Permission::ReputationAdjust),
                    "Economy scope too broad");
            equal(
                core.setRole(owner, a.uuid(), Role::EconomyManager, false, "revoke", "off").status,
                Status::Ok);
            require(*core.permissionRevision(a.uuid()) == revision + 2 &&
                        !core.hasPermission(a, Permission::MoneyAdjust),
                    "Revoke not live");
        });
        test("integer signed coin and reputation changes obey least privilege", [&] {
            Core core((root / "assets.sqlite").string(), "1000");
            const auto owner = actor(core, ownerIdentity), a = actor(core, aliceIdentity),
                       b = actor(core, bobIdentity);
            equal(
                core.setRole(owner, a.uuid(), Role::EconomyManager, true, "economy", "role").status,
                Status::Ok);
            equal(core.adjustAsset(a, b.uuid(), Asset::Coin, 150, "event", "coin-on").status,
                  Status::Ok);
            equal(core.adjustAsset(a, b.uuid(), Asset::Coin, -50, "correction", "coin-off").status,
                  Status::Ok);
            equal(core.adjustAsset(a, b.uuid(), Asset::Reputation, 1, "event", "rep-denied").status,
                  Status::PermissionDenied);
            equal(core.adjustAsset(owner, b.uuid(), Asset::Reputation, 10, "competition", "rep-on")
                      .status,
                  Status::Ok);
            equal(core.adjustAsset(owner, b.uuid(), Asset::Reputation, -3, "correction", "rep-off")
                      .status,
                  Status::Ok);
            require(balance(core, b) == 100 && balance(core, b, Asset::Reputation) == 7,
                    "Asset values wrong");
            equal(core.adjustAsset(owner, b.uuid(), Asset::Coin,
                                   std::numeric_limits<std::int64_t>::min(), "invalid debit", "min")
                      .status,
                  Status::InsufficientFunds);
            equal(core.adjustAsset(owner, b.uuid(), Asset::Coin,
                                   std::numeric_limits<std::int64_t>::max(), "overflow", "max")
                      .status,
                  Status::Overflow);
            require(core.selfcheck().value.ledgerConsistent, "Asset ledger inconsistent");
        });
        test("valid denied request persists exact receipt and stays denied after funding", [&] {
            const auto path = root / "denials.sqlite";
            std::string receipt;
            {
                Core core(path.string(), "1000");
                const auto owner = actor(core, ownerIdentity), a = actor(core, aliceIdentity),
                           b = actor(core, bobIdentity);
                const auto r = core.transfer(a, b.uuid(), 25, "payment", "denied-key");
                equal(r.status, Status::InsufficientFunds);
                receipt = r.receipt;
                require(!receipt.empty(), "Missing denial receipt");
                equal(core.ownerGrant(owner, a.uuid(), Asset::Coin, 100, "fund", "fund").status,
                      Status::Ok);
            }
            Core core(path.string(), "1000");
            const auto a = *core.restoreActor(aliceIdentity.uuid).actor;
            const auto replay = core.transfer(a, bobIdentity.uuid, 25, "payment", "denied-key");
            equal(replay.status, Status::InsufficientFunds);
            require(replay.replayed && replay.receipt == receipt, "Denied replay mutated");
            require(balance(core, a) == 100, "Denied replay debited money");
            equal(core.transfer(a, bobIdentity.uuid, 26, "payment", "denied-key").status,
                  Status::Conflict);
        });
        test("module and actor scopes isolate keys; changed business payload conflicts", [&] {
            Core core((root / "scopes.sqlite").string(), "1000");
            const auto owner = actor(core, ownerIdentity), a = actor(core, aliceIdentity),
                       b = actor(core, bobIdentity);
            const DomainRequestMetadata market{"market", "reward", "request-A", 1},
                quest{"quest", "reward", "request-B", 1};
            equal(
                core.ownerGrant(owner, a.uuid(), Asset::Coin, 10, "reward", "same", market).status,
                Status::Ok);
            equal(core.ownerGrant(owner, a.uuid(), Asset::Coin, 20, "reward", "same", quest).status,
                  Status::Ok);
            equal(core.transfer(a, b.uuid(), 1, "payment", "same", market).status, Status::Ok);
            equal(
                core.ownerGrant(owner, a.uuid(), Asset::Coin, 11, "reward", "same", market).status,
                Status::Conflict);
            auto renewed = market;
            renewed.permissionRevision = 2;
            require(core.ownerGrant(owner, a.uuid(), Asset::Coin, 10, "reward", "same", renewed)
                        .replayed,
                    "New session revision prevented replay");
            require(core.receipt(owner, "same", market).receipt !=
                        core.receipt(owner, "same", quest).receipt,
                    "Cross-module receipt leaked");
            require(balance(core, a) == 29, "Isolated scopes wrong balance");
        });
        test("request audit carries trusted module action request and permission snapshot", [&] {
            const auto path = root / "attribution.sqlite";
            Core core(path.string(), "1000");
            const auto owner = actor(core, ownerIdentity), a = actor(core, aliceIdentity);
            const DomainRequestMetadata metadata{"events", "event.reward", "req-123", 9};
            equal(
                core.ownerGrant(owner, a.uuid(), Asset::Coin, 10, "reward", "attribution", metadata)
                    .status,
                Status::Ok);
            Db db(path);
            require(
                db.query("SELECT moduleId||':'||operation||':'||requestId||':'||permissionRevision "
                         "FROM audit") == "events:event.reward:req-123:9",
                "Attribution lost");
            require(db.query("SELECT targetUuid FROM audit") == a.uuid(), "Audit target lost");
        });
        test("unidentified runtime denial audit is bounded with durable total aggregation", [&] {
            const auto path = root / "bounded-audit.sqlite";
            Core core(path.string(), "1000");
            DenialRecord denied;
            denied.moduleId = "market";
            denied.action = "money.transfer";
            denied.reason = "Expired context";
            denied.permissionRevision = 4;
            for (int i = 0; i < 100; ++i) {
                denied.requestId = "request-" + std::to_string(i);
                equal(core.auditDenied(denied), Status::Ok);
            }
            Db db(path);
            require(db.query("SELECT count(*) FROM audit") == "64", "Audit detail limit bypassed");
            require(db.query("SELECT totalCount||':'||detailedCount FROM denial_audit_budget") ==
                        "100:64",
                    "Denied aggregate missing");
            require(db.query("SELECT count(*) FROM audit WHERE actorUuid IS NULL") == "64",
                    "Unidentified actor forged");
            require(db.query("SELECT count(*) FROM transactions") == "0",
                    "Runtime denial created assets transaction");
        });
        test("detail audit limit does not discard durable high-value denial receipts", [&] {
            const auto path = root / "bounded-receipts.sqlite";
            Core core(path.string(), "1000");
            const auto a = actor(core, aliceIdentity), b = actor(core, bobIdentity);
            for (int i = 0; i < 70; ++i) {
                const auto key = "denial-" + std::to_string(i);
                const auto result = core.transfer(a, b.uuid(), 1, "unfunded transfer", key);
                equal(result.status, Status::InsufficientFunds);
                require(!result.receipt.empty() && core.receipt(a, key).receipt == result.receipt,
                        "Audit cap discarded receipt");
            }
            Db db(path);
            require(db.query("SELECT count(*) FROM audit") == "64" &&
                        db.query("SELECT count(*) FROM receipts") == "70" &&
                        db.query("SELECT totalCount FROM denial_audit_budget") == "70",
                    "Detailed audit and durable receipt limits were confused");
            require(db.query("SELECT count(*) FROM entries") == "0" &&
                        db.query("SELECT count(*) FROM outbox") == "0",
                    "Denied requests produced asset effects");
        });
        test("runtime context rejection has a durable module-scoped receipt and audited conflict",
             [&] {
                 const auto path = root / "runtime-rejection.sqlite";
                 Core core(path.string(), "1000");
                 const auto a = actor(core, aliceIdentity);
                 const DomainRequestMetadata metadata{"market", "money.transfer", "request-9", 1};
                 const std::string payload = "{\"amount\":25,\"target\":\"offline-player\"}";
                 const auto denied = core.recordRejectedRequest(
                     a, "offline-player", "transfer", payload, "Expired context", "runtime-key",
                     Status::PermissionDenied, metadata);
                 equal(denied.status, Status::PermissionDenied);
                 require(!denied.receipt.empty(), "Runtime denial has no receipt");
                 const auto retry = core.recordRejectedRequest(
                     a, "offline-player", "transfer", payload, "Expired context", "runtime-key",
                     Status::PermissionDenied, metadata);
                 require(retry.replayed && retry.receipt == denied.receipt,
                         "Runtime denied receipt changed");
                 const auto changed = core.recordRejectedRequest(
                     a, "offline-player", "transfer", "{\"amount\":26}", "Changed request",
                     "runtime-key", Status::PermissionDenied, metadata);
                 equal(changed.status, Status::Conflict);
                 require(changed.receipt == denied.receipt, "Conflict replaced original receipt");
                 Db db(path);
                 require(db.query("SELECT count(*) FROM transactions") == "1" &&
                             db.query("SELECT count(*) FROM audit") == "2",
                         "Runtime conflict not audited or tx duplicated");
                 require(db.query("SELECT count(*) FROM entries") == "0" &&
                             db.query("SELECT count(*) FROM outbox") == "0",
                         "Runtime rejection produced side effects");
             });
        test("runtime rejection never overwrites a committed transaction receipt", [&] {
            const auto path = root / "runtime-committed.sqlite";
            Core core(path.string(), "1000");
            const auto owner = actor(core, ownerIdentity), a = actor(core, aliceIdentity);
            const auto original =
                core.ownerGrant(owner, a.uuid(), Asset::Coin, 10, "grant", "committed-key");
            equal(original.status, Status::Ok);
            Db db(path);
            const auto payload = db.query("SELECT payload FROM transactions");
            const auto existing =
                core.recordRejectedRequest(owner, a.uuid(), "grant", payload, "Expired context",
                                           "committed-key", Status::PermissionDenied);
            require(existing.status == Status::Ok && existing.replayed &&
                        existing.receipt == original.receipt,
                    "Committed receipt changed");
            const auto changed = core.recordRejectedRequest(
                owner, a.uuid(), "grant", "different canonical payload", "Changed request",
                "committed-key", Status::PermissionDenied);
            equal(changed.status, Status::Conflict);
            require(changed.receipt == original.receipt && balance(core, a) == 10,
                    "Conflict overwrote committed state");
            require(db.query("SELECT count(*) FROM receipts") == "1" &&
                        db.query("SELECT count(*) FROM audit WHERE resultCode!=0") == "1",
                    "Committed conflict attempt missing");
        });
        test("one runtime canonical encoding covers both successful and rejected paths", [&] {
            Core core((root / "runtime-canonical.sqlite").string(), "1000");
            const auto owner = actor(core, ownerIdentity), a = actor(core, aliceIdentity),
                       b = actor(core, bobIdentity);
            DomainRequestMetadata grantMetadata{"events", "reward", "original-request", 1};
            grantMetadata.canonicalRequestPayload = "{\"action\":\"reward\",\"amount\":10}";
            const auto granted = core.ownerGrant(owner, a.uuid(), Asset::Coin, 10, "reward",
                                                 "reward", grantMetadata);
            equal(granted.status, Status::Ok);
            require(granted.receipt.find("\"moduleId\":\"events\"") != std::string::npos &&
                        granted.receipt.find("\"requestId\":\"original-request\"") !=
                            std::string::npos,
                    "Receipt attribution missing");
            auto stale = grantMetadata;
            stale.requestId = "retry-request";
            const auto already = core.recordRejectedRequest(
                owner, a.uuid(), "grant", stale.canonicalRequestPayload, "Expired context",
                "reward", Status::PermissionDenied, stale);
            require(already.status == Status::Ok && already.replayed &&
                        already.receipt == granted.receipt,
                    "Canonical success replay changed attribution");
            DomainRequestMetadata transferMetadata{"market", "money.transfer", "denied-request", 1};
            transferMetadata.canonicalRequestPayload =
                "{\"action\":\"money.transfer\",\"amount\":1}";
            const auto denied = core.recordRejectedRequest(
                a, b.uuid(), "transfer", transferMetadata.canonicalRequestPayload,
                "Revoked context", "transfer", Status::PermissionDenied, transferMetadata);
            equal(denied.status, Status::PermissionDenied);
            const auto retry =
                core.transfer(a, b.uuid(), 1, "payment", "transfer", transferMetadata);
            require(retry.replayed && retry.status == Status::PermissionDenied &&
                        retry.receipt == denied.receipt && balance(core, a) == 10,
                    "Rejected and successful routes used different hashes");
        });
        test("canonical receipt request and authoritative snapshots survive restart", [&] {
            const auto path = root / "receipt-metadata.sqlite";
            struct Stored {
                std::string actorUuid, key, receipt, request;
                Status status;
            };
            std::vector<Stored> stored;
            {
                Core core(path.string(), "1000");
                const auto owner = actor(core, ownerIdentity), a = actor(core, aliceIdentity),
                           b = actor(core, bobIdentity);
                const auto legacy = core.ownerGrant(owner, a.uuid(), Asset::Coin, 100,
                                                    "legacy seed", "legacy-seed");
                require(legacy.receipt.find("\"request\":") == std::string::npos &&
                            legacy.receipt.find("\"createdAt\":") == std::string::npos,
                        "Legacy receipt format changed");
                const auto metadata = [&](std::string key, int operation, int asset,
                                          std::int64_t amount, std::string target,
                                          std::string recipient = "", unsigned role = 0) {
                    DomainRequestMetadata value{"market", "test", key, 1};
                    value.canonicalRequestPayload =
                        "{\"asset\":" + std::to_string(asset) +
                        ",\"expectedRevision\":1,\"minorUnits\":" + std::to_string(amount) +
                        ",\"operation\":" + std::to_string(operation) +
                        ",\"reason\":\"metadata test\",\"recipient\":\"" + recipient +
                        "\",\"roleMask\":" + std::to_string(role) +
                        ",\"target\":\"" + target + "\"}";
                    return value;
                };
                const auto save = [&](const Actor &actor, const DomainRequestMetadata &meta,
                                      Result result, Status expected) {
                    equal(result.status, expected);
                    require(result.receipt.find("\"request\":" + meta.canonicalRequestPayload) !=
                                std::string::npos,
                            "Canonical request changed in receipt");
                    stored.push_back({actor.uuid(), meta.requestId, result.receipt,
                                      meta.canonicalRequestPayload, result.status});
                };
                auto grant = metadata("metadata-grant", 1, 1, 5, a.playerId());
                save(owner, grant, core.ownerGrant(owner, a.uuid(), Asset::Coin, 5,
                                                  "metadata test", grant.requestId, grant),
                     Status::Ok);
                auto adjust = metadata("metadata-adjust", 2, 2, 3, a.playerId());
                save(owner, adjust, core.adjustAsset(owner, a.uuid(), Asset::Reputation, 3,
                                                     "metadata test", adjust.requestId, adjust),
                     Status::Ok);
                auto transfer = metadata("metadata-transfer", 3, 1, 10, a.playerId(), b.playerId());
                save(a, transfer, core.transfer(a, b.uuid(), 10, "metadata test",
                                                transfer.requestId, transfer), Status::Ok);
                auto role = metadata("metadata-role", 4, 0, 0, a.playerId(), "", 1);
                save(owner, role, core.setRole(owner, a.uuid(), Role::Build, true,
                                               "metadata test", role.requestId, role), Status::Ok);
                auto denied = metadata("metadata-denied", 3, 1, 999, b.playerId(), a.playerId());
                save(b, denied, core.transfer(b, a.uuid(), 999, "metadata test",
                                              denied.requestId, denied), Status::InsufficientFunds);
                auto rejected = metadata("metadata-runtime-denied", 1, 1, 1, a.playerId());
                save(owner, rejected,
                     core.recordRejectedRequest(owner, a.uuid(), "grant",
                                                rejected.canonicalRequestPayload, "metadata test",
                                                rejected.requestId, Status::PermissionDenied,
                                                rejected), Status::PermissionDenied);
                Db db(path);
                for (const auto &item : stored) {
                    const auto receipt = sqlQuote(item.receipt);
                    require(db.query("SELECT json_type(" + receipt + ",'$.request')") == "object" &&
                                db.query("SELECT json_array_length(" + receipt + ",'$.accounts')") == "4" &&
                                db.query("SELECT json_array_length(" + receipt + ",'$.players')") == "2",
                            "Receipt snapshots missing");
                    require(db.query("SELECT json_extract(" + receipt + ",'$.createdAt')>0 AND "
                                     "json_extract(" + receipt + ",'$.completedAt')>=json_extract(" +
                                     receipt + ",'$.createdAt')") == "1",
                            "Receipt completion time missing");
                    require(db.query("SELECT json_extract(" + receipt + ",'$.auditRevision')>0 AND "
                                     "json_extract(" + receipt + ",'$.ledgerRevision')>0") == "1",
                            "Receipt durable revisions missing");
                }
                require(db.query("SELECT json_extract(" + sqlQuote(stored[0].receipt) +
                                 ",'$.accounts[2].revision')") == "2" &&
                            db.query("SELECT json_extract(" + sqlQuote(stored[2].receipt) +
                                     ",'$.accounts[0].balance')") == "95" &&
                            db.query("SELECT json_extract(" + sqlQuote(stored[3].receipt) +
                                     ",'$.players[1].permissionRevision')") == "2",
                        "Snapshots do not contain transaction-time values");
                equal(core.ownerGrant(owner, a.uuid(), Asset::Coin, 20, "later reward", "later")
                          .status, Status::Ok);
            }
            Core core(path.string(), "1000");
            for (const auto &item : stored) {
                const auto restored = *core.restoreActor(item.actorUuid).actor;
                DomainRequestMetadata meta{"market", "test", item.key, 1};
                meta.canonicalRequestPayload = item.request;
                const auto polled = core.receipt(restored, item.key, meta);
                equal(polled.status, item.status);
                require(polled.replayed && polled.receipt == item.receipt,
                        "Restart poll changed request, timestamps or snapshots");
            }
        });
        test("receipt polling by transaction ID is durable and actor-module scoped", [&] {
            const auto path = root / "poll.sqlite";
            std::string txId, receipt;
            const DomainRequestMetadata metadata{"market", "money.transfer",
                                                 "original-poll-request", 1};
            {
                Core core(path.string(), "1000");
                const auto a = actor(core, aliceIdentity), b = actor(core, bobIdentity);
                const auto result =
                    core.transfer(a, b.uuid(), 1, "unfunded payment", "poll-key", metadata);
                equal(result.status, Status::InsufficientFunds);
                receipt = result.receipt;
                const std::string marker = "\"transactionId\":\"";
                const auto begin = receipt.find(marker) + marker.size();
                txId = receipt.substr(begin, receipt.find('"', begin) - begin);
            }
            Core core(path.string(), "1000");
            const auto a = *core.restoreActor(aliceIdentity.uuid).actor,
                       b = *core.restoreActor(bobIdentity.uuid).actor;
            const auto result = core.receiptById(a, txId, metadata);
            equal(result.status, Status::InsufficientFunds);
            require(result.receipt == receipt && result.replayed,
                    "Durable poll lost denied receipt");
            equal(core.receiptById(b, txId, metadata).status, Status::NotFound);
            auto other = metadata;
            other.moduleId = "quests";
            equal(core.receiptById(a, txId, other).status, Status::NotFound);
        });
        test("per-consumer outbox dedup survives restart and does not cross-ack", [&] {
            const auto path = root / "outbox.sqlite";
            std::int64_t id{};
            {
                Core core(path.string(), "1000");
                const auto owner = actor(core, ownerIdentity), a = actor(core, aliceIdentity);
                equal(core.registerConsumer("hud"), Status::Ok);
                equal(core.registerConsumer("announcements"), Status::Ok);
                equal(core.ownerGrant(owner, a.uuid(), Asset::Coin, 10, "reward", "reward").status,
                      Status::Ok);
                const auto events = core.outboxFor("hud");
                require(events.size() == 1, "New event not scheduled");
                id = events[0].id;
                equal(core.acknowledgeOutbox("hud", id), Status::Ok);
                equal(core.acknowledgeOutbox("hud", id), Status::Ok);
                require(core.outboxFor("hud").empty() &&
                            core.outboxFor("announcements").size() == 1,
                        "Consumer ack crossed scope");
            }
            Core core(path.string(), "1000");
            equal(core.registerConsumer("hud"), Status::Ok);
            require(core.outboxFor("hud").empty(), "Acknowledged event replayed after restart");
            equal(core.acknowledgeOutbox("announcements", id), Status::Ok);
            const auto owner = *core.restoreActor(ownerIdentity.uuid).actor;
            require(core.ownerGrant(owner, aliceIdentity.uuid, Asset::Coin, 10, "reward", "reward")
                        .replayed,
                    "Transaction replay failed");
            require(core.outboxFor("announcements").empty(),
                    "Transaction replay recreated delivery");
        });
        test("offline outbox retry retains attempts and retries only when due", [&] {
            const auto path = root / "offline.sqlite";
            std::int64_t id{};
            {
                Core core(path.string(), "1000");
                const auto owner = actor(core, ownerIdentity), a = actor(core, aliceIdentity);
                equal(core.ownerGrant(owner, a.uuid(), Asset::Coin, 10, "reward", "reward").status,
                      Status::Ok);
                equal(core.registerConsumer("hud"), Status::Ok);
                id = core.outboxFor("hud")[0].id;
                equal(core.recordOutboxAttempt("hud", id, "Player offline", 60000, true),
                      Status::Ok);
                require(core.outboxFor("hud").empty(), "Offline retry ignored delay");
            }
            Core core(path.string(), "1000");
            require(core.outboxFor("hud").empty(), "Retry delay lost at restart");
            equal(core.recordOutboxAttempt("hud", id, "Player offline", 0, true), Status::Ok);
            const auto events = core.outboxFor("hud");
            require(events.size() == 1 && events[0].retryCount == 2 &&
                        events[0].deliveryStatus == "offline",
                    "Offline metadata lost");
            equal(core.acknowledgeOutbox("hud", id), Status::Ok);
            equal(core.recordOutboxAttempt("hud", id, "Late callback", 0), Status::Ok);
            require(core.outboxFor("hud").empty(), "Late retry resurrected acknowledged delivery");
        });
        test("legacy acknowledgement does not erase another consumer's pending receipt", [&] {
            const auto path = root / "mixed-outbox.sqlite";
            Core core(path.string(), "1000");
            const auto owner = actor(core, ownerIdentity), a = actor(core, aliceIdentity);
            equal(core.registerConsumer("hud"), Status::Ok);
            equal(core.ownerGrant(owner, a.uuid(), Asset::Coin, 10, "grant", "grant").status,
                  Status::Ok);
            const auto id = core.outboxFor("hud")[0].id;
            equal(core.acknowledgeOutbox(id), Status::Ok);
            Db db(path);
            require(db.query("SELECT count(*) FROM pending_receipt") == "1",
                    "Legacy ack prematurely cleared consumer projection");
            equal(core.acknowledgeOutbox("hud", id), Status::Ok);
            require(db.query("SELECT count(*) FROM pending_receipt") == "0" &&
                        core.pendingOutbox().empty(),
                    "Completed projection remained pending");
        });
        test("history cursor orders retained events including acknowledged rows and validates "
             "bounds",
             [&] {
                 Core core((root / "outbox-history.sqlite").string(), "1000");
                 const auto owner = actor(core, ownerIdentity), a = actor(core, aliceIdentity);
                 equal(core.registerConsumer("hud"), Status::Ok);
                 for (int i = 0; i < 3; ++i)
                     equal(core.ownerGrant(owner, a.uuid(), Asset::Coin, 1, "grant",
                                           "grant-" + std::to_string(i))
                               .status,
                           Status::Ok);
                 const auto events = core.eventsAfter(0);
                 require(events.size() == 3 && events[0].id < events[1].id &&
                             events[1].id < events[2].id,
                         "History order wrong");
                 equal(core.acknowledgeOutbox("hud", events[0].id), Status::Ok);
                 const auto retained = core.eventsAfter(0, 1);
                 require(retained.size() == 1 && retained[0].id == events[0].id &&
                             retained[0].deliveryStatus == "acknowledged",
                         "Ack removed cursor history");
                 const auto after = core.eventsAfter(events[0].id);
                 require(after.size() == 2 && after[0].id == events[1].id &&
                             after[1].id == events[2].id,
                         "Exclusive cursor filtering wrong");
                 require(core.eventsAfter(std::numeric_limits<std::int64_t>::max()).empty(),
                         "End cursor not empty");
                 for (const auto &[cursor, limit] :
                      std::vector<std::pair<std::int64_t, std::size_t>>{
                          {-1, 100}, {0, 0}, {0, 1001}}) {
                     bool rejected = false;
                     try {
                         core.eventsAfter(cursor, limit);
                     } catch (const std::invalid_argument &) {
                         rejected = true;
                     }
                     require(rejected, "Invalid history cursor or limit accepted");
                 }
             });
        test("history event time and request attribution remain exact after restart", [&] {
            const auto path = root / "outbox-history-attribution.sqlite";
            std::vector<OutboxEvent> original;
            {
                Core core(path.string(), "1000");
                const auto owner = actor(core, ownerIdentity), a = actor(core, aliceIdentity);
                equal(core.registerConsumer("hud"), Status::Ok);
                const DomainRequestMetadata grant{"market", "reward", "history-grant", 1},
                    role{"staff", "role.manage", "history-role", 1};
                equal(core.ownerGrant(owner, a.uuid(), Asset::Coin, 1, "grant", "grant", grant)
                          .status, Status::Ok);
                equal(core.setRole(owner, a.uuid(), Role::Build, true, "role", "role", role)
                          .status, Status::Ok);
                original = core.eventsAfter(0);
                require(original.size() == 2 && original[0].requestId == grant.requestId &&
                            original[1].requestId == role.requestId,
                        "History event request attribution missing");
                Db db(path);
                for (const auto &event : original) {
                    require(event.createdAt > 0 &&
                                db.query("SELECT createdAt FROM outbox WHERE id=" +
                                         std::to_string(event.id)) == std::to_string(event.createdAt),
                            "History event time is not the persisted value");
                }
                const auto pending = core.pendingOutbox(), deliveries = core.outboxFor("hud");
                require(pending.size() == 2 && deliveries.size() == 2 &&
                            pending[0].createdAt == 0 && pending[0].requestId.empty() &&
                            deliveries[0].createdAt == 0 && deliveries[0].requestId.empty(),
                        "Legacy delivery queries changed metadata semantics");
                equal(core.acknowledgeOutbox(original[0].id), Status::Ok);
            }
            Core core(path.string(), "1000");
            const auto history = core.eventsAfter(0);
            require(history.size() == original.size() &&
                        history[0].deliveryStatus == "acknowledged",
                    "Acknowledged history disappeared after restart");
            for (std::size_t i = 0; i < history.size(); ++i)
                require(history[i].createdAt == original[i].createdAt &&
                            history[i].requestId == original[i].requestId,
                        "Restart changed original event metadata");
        });
        test("account and ledger revisions increase only with committed wallet entries", [&] {
            Core core((root / "wallet-revision.sqlite").string(), "1000");
            const auto owner = actor(core, ownerIdentity), a = actor(core, aliceIdentity);
            const auto before = core.balance(a.uuid());
            const auto r = core.ownerGrant(owner, a.uuid(), Asset::Coin, 5, "reward", "reward");
            equal(r.status, Status::Ok);
            const auto after = core.balance(a.uuid());
            require(after.revision == before.revision + 1 &&
                        after.ledgerRevision > before.ledgerRevision,
                    "Wallet revisions missing");
            require(core.ownerGrant(owner, a.uuid(), Asset::Coin, 5, "reward", "reward").replayed,
                    "Replay failed");
            equal(core.adjustAsset(owner, a.uuid(), Asset::Coin, -6, "overdraft", "denied").status,
                  Status::InsufficientFunds);
            const auto final = core.balance(a.uuid());
            require(final.revision == after.revision &&
                        final.ledgerRevision == after.ledgerRevision,
                    "Replay or denial changed revisions");
        });
        test("ordinary home fare only captures an original observed arrival", [&] {
            Core core((root / "world-home-fare.sqlite").string(), "1000");
            const auto owner=actor(core,ownerIdentity), a=actor(core,aliceIdentity), b=actor(core,bobIdentity);
            equal(core.ownerGrant(owner,a.uuid(),Asset::Coin,1000,"home-fare-seed","fixture").status,Status::Ok);
            WorldHomeIntent trip{std::string(32,'1'),std::string(32,'2'),std::string(32,'3'),
                std::string(32,'4'),{},{},1,2,10,68,12};
            const auto hold=core.worldHomeHold(a,WorldHomeAction::Hold,trip);
            equal(hold.status,Status::Ok);
            require(hold.state==WorldHomeState::Held&&!hold.fresh&&balance(core,a)==500,"Original fare not reserved");
            equal(core.worldHomeHold(b,WorldHomeAction::Read,trip).status,Status::NotFound);
            auto wrong=trip;wrong.x+=1;
            equal(core.worldHomeHold(a,WorldHomeAction::Begin,wrong).status,Status::Conflict);
            const auto began=core.worldHomeHold(a,WorldHomeAction::Begin,trip);
            equal(began.status,Status::Ok);
            require(began.fresh && began.state==WorldHomeState::Begun && !began.attempt.empty(),"Missing one-shot attempt");
            require(!core.worldHomeHold(a,WorldHomeAction::Begin,trip).fresh,"Original attempt replay reauthorized a move");
            equal(core.worldHomeHold(a,WorldHomeAction::Release,trip).status,Status::Conflict);
            auto proof=trip;proof.attempt=began.attempt;proof.arrival=std::string(32,'5');
            const auto result=core.worldHomeHold(a,WorldHomeAction::Capture,proof);
            equal(result.status,Status::Ok);
            require(result.state==WorldHomeState::Captured&&balance(core,a)==500,"Capture must not debit again");
            equal(core.worldHomeHold(a,WorldHomeAction::Capture,proof).status,Status::Ok);
            proof.arrival=std::string(32,'6');
            equal(core.worldHomeHold(a,WorldHomeAction::Capture,proof).status,Status::Conflict);
            trip.order=std::string(32,'7');
            equal(core.worldHomeHold(a,WorldHomeAction::Hold,trip).status,Status::Ok);
            const auto released=core.worldHomeHold(a,WorldHomeAction::Release,trip);
            equal(released.status,Status::Ok);
            require(released.state==WorldHomeState::Released&&balance(core,a)==500,"No exact held-funds return");
            require(core.worldHomeHold(a,WorldHomeAction::Release,trip).releaseTx==released.releaseTx&&balance(core,a)==500,
                    "Release replay must identify the same original credit");
        });
        test("historical makeup fee must match trusted original and cannot debit twice", [&] {
            Core core((root / "historical-makeup-fee.sqlite").string(), "1000");
            const auto owner=actor(core,ownerIdentity), a=actor(core,aliceIdentity), b=actor(core,bobIdentity);
            equal(core.ownerGrant(owner,a.uuid(),Asset::Coin,40000,"makeup-fee-seed","fixture").status,Status::Ok);
            const auto at=testWallMs();
            const auto day=(at+14400000)/86400000;
            const MakeupFeeIntent exact{std::string(32,'1'),std::string(32,'2'),std::string(64,'a'),
                std::string(64,'b'),std::string(64,'c'),day-1,at,day,1,at,day,day+2,127500,1};
            const MakeupFeeAdmission approved{day,at};
            equal(core.makeupFee(a,exact,std::nullopt).status,Status::NotFound);
            equal(core.makeupFee(a,exact,MakeupFeeAdmission{day-1,at}).status,Status::PermissionDenied);
            require(balance(core,a)==40000,"Non-authoritative makeup read/debit consumed funds");
            const auto original=core.makeupFee(a,exact,approved);
            equal(original.status,Status::Ok);
            require(balance(core,a)==25000&&!original.replayed&&!original.transaction.empty(),"Missing single 150 liang fee");
            const auto replay=core.makeupFee(a,exact,approved);
            const auto readback=core.makeupFee(a,exact,std::nullopt);
            require(replay.status==Status::Ok&&replay.replayed&&replay.transaction==original.transaction&&
                    readback.status==Status::Ok&&readback.transaction==original.transaction&&balance(core,a)==25000,
                    "Original fee replay or independent read changed funds");
            auto changed=exact;changed.world=std::string(32,'3');
            equal(core.makeupFee(a,changed,approved).status,Status::Conflict);
            equal(core.makeupFee(b,exact,std::nullopt).status,Status::Conflict);
            auto other=exact;other.reservation=std::string(32,'4');
            equal(core.makeupFee(b,other,std::nullopt).status,Status::NotFound);
        });
        test("reputation board is authoritative, tied stably and only reports the viewer's own rank", [&] {
            Core core((root / "reputation-board.sqlite").string(), "1000");
            const auto owner = actor(core, ownerIdentity);
            const auto a = actor(core, {aliceIdentity.uuid, aliceIdentity.xuid, "行者"});
            const auto b = actor(core, {bobIdentity.uuid, bobIdentity.xuid, "客商"});
            const auto hidden = actor(core, {"dddddddd-dddd-dddd-dddd-dddddddddddd", "1003", ""});
            const auto rich = actor(core, {"eeeeeeee-eeee-eeee-eeee-eeeeeeeeeeee", "1004", "富商"});
            equal(core.ownerGrant(owner, hidden.uuid(), Asset::Reputation, 9999, "rank", "rank-hidden").status, Status::Ok);
            equal(core.ownerGrant(owner, a.uuid(), Asset::Reputation, 10, "rank", "rank-a").status, Status::Ok);
            equal(core.ownerGrant(owner, b.uuid(), Asset::Reputation, 10, "rank", "rank-b").status, Status::Ok);
            equal(core.ownerGrant(owner, rich.uuid(), Asset::Coin, 900, "rank", "rank-rich").status, Status::Ok);
            const auto aView=core.reputationLeaders(a), bView=core.reputationLeaders(b);
            equal(aView.status, Status::Ok);
            equal(bView.status, Status::Ok);
            require(aView.names==std::vector<std::string>{"行者","客商","Owner"} &&
                    aView.names==bView.names && aView.ownRank==1 && bView.ownRank==2,
                    "Top three or stable own positions are wrong");
            require(!core.reputationLeaders(hidden).ownRank && core.reputationLeaders(rich).ownRank==4,
                    "Anonymous player or rank beyond podium is wrong");
        });
        test("bank names and private ledger use authoritative committed coin only", [&] {
            const auto path = (root / "bank.sqlite").string();
            {
                Core core(path, "1000");
                const auto owner = actor(core, ownerIdentity);
                const auto a = actor(core, {aliceIdentity.uuid, aliceIdentity.xuid, "行者"});
                const auto b = actor(core, {bobIdentity.uuid, bobIdentity.xuid, "Merchant"});
                const auto hidden = actor(core, {"dddddddd-dddd-dddd-dddd-dddddddddddd", "1003", ""});
                require(core.coinLedger(a).rows.empty(), "New account ledger must be empty");
                equal(core.ownerGrant(owner, hidden.uuid(), Asset::Coin, 9999, "hidden", "hidden").status, Status::Ok);
                equal(core.ownerGrant(owner, b.uuid(), Asset::Reputation, 9999, "rep", "rep").status, Status::Ok);
                equal(core.ownerGrant(owner, a.uuid(), Asset::Coin, 110, "grant", "grant").status, Status::Ok);
                require(core.ownerGrant(owner, a.uuid(), Asset::Coin, 110, "grant", "grant").replayed, "Replay");
                equal(core.adjustAsset(owner, a.uuid(), Asset::Coin, -200, "denied", "denied").status, Status::InsufficientFunds);
                equal(core.adjustAsset(owner, a.uuid(), Asset::Coin, -5, "debit", "debit").status, Status::Ok);
                equal(core.ownerGrant(owner, b.uuid(), Asset::Coin, 105, "other", "other").status, Status::Ok);
                auto before = core.balance(a.uuid());
                auto list = core.coinLeaders();
                equal(list.status, Status::Ok);
                require(list.names == std::vector<std::string>{"行者", "Merchant", "Owner"}, "Coin rank or tie order");
                auto mine = core.coinLedger(a);
                equal(mine.status, Status::Ok);
                require(mine.rows.size() == 2 && mine.rows[0].delta == -5 && mine.rows[0].balanceAfter == 105 &&
                        mine.rows[1].delta == 110 && mine.rows[1].timeMs > 0, "Newest-first personal entries");
                require(core.coinLedger(b).rows.size() == 1 && core.coinLedger(owner).rows.empty(), "No cross-account entries");
                require(core.balance(a.uuid()).ledgerRevision == before.ledgerRevision, "Read cannot mutate ledger");
                for (unsigned i = 0; i < bankPageSize + 2; ++i)
                    equal(core.ownerGrant(owner, b.uuid(), Asset::Coin, 1, "increment", "inc" + std::to_string(i)).status, Status::Ok);
            }
            Core reopened(path, "1000");
            const auto b = actor(reopened, {bobIdentity.uuid, bobIdentity.xuid, "商人"});
            auto latest = reopened.coinLedger(b);
            require(latest.rows.size() == bankPageSize && latest.rows.back().balanceAfter == 108,
                    "Bounded chronological slice after restart");
            require(reopened.coinLeaders().names.front() == "商人", "Current name and coin order after restart");
        });
        test("001 upgrade preserves identities roles ledger receipts and idempotent replay", [&] {
            const auto path = root / "upgrade.sqlite";
            makeV1(path);
            Core core(path.string(), "1000");
            const auto owner = *core.restoreActor(ownerIdentity.uuid).actor,
                       a = *core.restoreActor(aliceIdentity.uuid).actor;
            require(balance(core, a) == 100 && core.hasRole(a, Role::Build),
                    "Upgrade lost old data");
            const auto replay =
                core.ownerGrant(owner, a.uuid(), Asset::Coin, 100, "old grant", "old-key");
            require(replay.replayed && replay.receipt.find("tx_old") != std::string::npos,
                    "Old request cannot replay");
            require(core.balance(a.uuid()).revision == 1 && core.selfcheck().value.ledgerConsistent,
                    "Upgrade ledger or revision lost");
            const auto copy = backups(path);
            require(copy.size() == 1 && fs::exists(copy[0].string() + ".sha256"),
                    "Upgrade backup missing");
            Db db(copy[0]);
            require(db.query("PRAGMA user_version") == "1", "Backup is not pre-upgrade snapshot");
        });
        test("failed 002 migration rolls back schema and data; retry succeeds", [&] {
            const auto path = root / "upgrade-failure.sqlite";
            makeV1(path);
            bool failed = false;
            try {
                Core core(path.string(), "1000", [](FaultPoint p) {
                    if (p == FaultPoint::DuringMigration)
                        throw InjectedFault();
                });
            } catch (const InjectedFault &) {
                failed = true;
            }
            require(failed, "Migration injection did not execute");
            {
                Db db(path);
                require(db.query("PRAGMA user_version") == "1" &&
                            db.query("SELECT count(*) FROM pragma_table_info('players')") == "2",
                        "Failed migration committed schema");
                require(db.query("SELECT balance FROM accounts WHERE "
                                 "uuid='bbbbbbbb-bbbb-bbbb-bbbb-bbbbbbbbbbbb' AND asset='coin'") ==
                            "100",
                        "Failed migration lost balance");
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
            Core core(path.string(), "1000");
            require(core.selfcheck().value.ledgerConsistent, "Migration retry broken");
        });
        test("fresh migration failure leaves no partial tables and fresh success has no backup",
             [&] {
                 const auto path = root / "fresh-failure.sqlite";
                 bool failed = false;
                 try {
                     Core core(path.string(), "1000", [](FaultPoint p) {
                         if (p == FaultPoint::DuringMigration)
                             throw InjectedFault();
                     });
                 } catch (const InjectedFault &) {
                     failed = true;
                 }
                 require(failed && backups(path).empty(), "Fresh DB made an empty backup");
                 {
                     Db db(path);
                     require(
                         db.query("PRAGMA user_version") == "0" &&
                             db.query("SELECT count(*) FROM sqlite_master WHERE type='table'") ==
                                 "0",
                         "Partial fresh schema committed");
                 }
                 Core core((root / "fresh-success.sqlite").string(), "1000");
                 require(backups(root / "fresh-success.sqlite").empty(),
                         "Fresh success backed up empty DB");
             });
        test("newer schema and mismatched migration checksum are safely refused", [&] {
            const auto path = root / "newer.sqlite";
            {
                Db db(path, true);
                db.exec("PRAGMA user_version=999");
            }
            const auto before = read(path);
            bool rejected = false;
            try {
                Core core(path.string(), "1000");
            } catch (const std::runtime_error &) {
                rejected = true;
            }
            require(rejected && read(path) == before, "Newer DB changed or accepted");
            const auto bad = root / "checksum.sqlite";
            {
                Core core(bad.string(), "1000");
            }
            {
                Db db(bad, true);
                db.exec("UPDATE schema_migration SET checksum='bad' WHERE version=2");
            }
            rejected = false;
            try {
                Core core(bad.string(), "1000");
            } catch (const std::runtime_error &) {
                rejected = true;
            }
            require(rejected, "Changed migration checksum accepted");
        });
        test("real child process loss during signed asset update gives exactly-once recovery", [&] {
            for (const auto point :
                 {FaultPoint::AfterDebit, FaultPoint::BeforeCommit, FaultPoint::AfterCommit}) {
                const auto path =
                    root / ("asset-crash-" + std::to_string(static_cast<int>(point)) + ".sqlite");
                {
                    Core core(path.string(), "1000");
                    const auto owner = actor(core, ownerIdentity), a = actor(core, aliceIdentity);
                    equal(core.ownerGrant(owner, a.uuid(), Asset::Coin, 100, "seed", "seed").status,
                          Status::Ok);
                }
                auto command = commandQuote(fs::absolute(argv[0]).string()) + " --crash " +
                               commandQuote(path.string()) + " " +
                               std::to_string(static_cast<int>(point));
#ifdef _WIN32
                command = '"' + command + '"';
                require(std::system(command.c_str()) == 87,
                        "Child did not reach injected process loss");
#else
                require(std::system(command.c_str()) == (87 << 8), "Child did not reach injected process loss");
#endif
                Core core(path.string(), "1000");
                const auto owner = *core.restoreActor(ownerIdentity.uuid).actor,
                           a = *core.restoreActor(aliceIdentity.uuid).actor;
                require(balance(core, a) == (point == FaultPoint::AfterCommit ? 75 : 100),
                        "Partial asset change visible");
                require(core.balance(a.uuid()).revision ==
                            (point == FaultPoint::AfterCommit ? 2U : 1U),
                        "Partial wallet revision committed");
                const auto result = core.adjustAsset(owner, a.uuid(), Asset::Coin, -25,
                                                     "crash adjustment", "crash-adjust");
                equal(result.status, Status::Ok);
                require(result.replayed == (point == FaultPoint::AfterCommit) &&
                            balance(core, a) == 75,
                        "Crash recovery was not exactly once");
                require(core.balance(a.uuid()).revision == 2, "Crash recovery duplicated revision");
                require(core.selfcheck().value.ledgerConsistent, "Crash damaged ledger");
            }
        });
        test("selfcheck identifies authoritative wallet divergence without a DB handle", [&] {
            const auto path = root / "diagnostic.sqlite";
            Core core(path.string(), "1000");
            const auto owner = actor(core, ownerIdentity), a = actor(core, aliceIdentity);
            equal(core.ownerGrant(owner, a.uuid(), Asset::Coin, 1, "seed", "seed").status,
                  Status::Ok);
            auto good = core.selfcheck();
            equal(good.status, Status::Ok);
            require(good.value.players == 2 && good.value.transactions == 1 &&
                        good.value.ledgerEntries == 1 && good.value.ledgerConsistent &&
                        good.value.receiptsConsistent,
                    "Diagnostic counters wrong");
            {
                Db db(path, true);
                db.exec("UPDATE accounts SET balance=2 WHERE "
                        "uuid='bbbbbbbb-bbbb-bbbb-bbbb-bbbbbbbbbbbb' AND asset='coin'");
            }
            require(!core.selfcheck().value.ledgerConsistent,
                    "Corrupt wallet escaped reconciliation");
        });
        std::cout << "PASS " << groups
                  << " Phase 2 domain groups; live players NOT RUN in domain suite\n";
        return 0;
    } catch (const std::exception &error) {
        std::cerr << "FAIL " << error.what() << '\n';
        return 1;
    }
}
