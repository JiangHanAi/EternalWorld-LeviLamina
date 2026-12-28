#include "Commerce.hpp"
#include "Schema.hpp"
#include "Sha256.hpp"
#include "SystemMarket.hpp"
#include <array>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <memory>
#include <sqlite3.h>
#include <sstream>
#include <stdexcept>
#include <thread>

using namespace eternal::commerce;
namespace fs = std::filesystem;
namespace {
int groups{};
void require(bool value, const std::string &message) {
    if (!value)
        throw std::runtime_error(message);
}
const char *name(Status status) {
    switch (status) {
    case Status::Ok: return "Ok";
    case Status::Busy: return "Busy";
    case Status::Invalid: return "Invalid";
    case Status::Overflow: return "Overflow";
    case Status::Conflict: return "Conflict";
    case Status::NotFound: return "NotFound";
    case Status::Expired: return "Expired";
    case Status::StorageError: return "StorageError";
    }
    return "Unknown";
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
ConsignmentResult listFixture(Commerce &commerce, std::string_view seller, std::string_view item,
                              std::string_view nbt, std::string_view displayName,
                              std::int64_t price, std::int64_t time) {
    static unsigned serial{};
    const auto reference = "custody-" + std::to_string(++serial);
    const auto status = commerce.recordCustody(reference, seller, item, nbt, displayName, time);
    if (status != Status::Ok)
        return {status, std::nullopt, "Invalid test custody"};
    return commerce.listCustody(seller, reference, price, "list-" + reference, time);
}

// Build actual legacy layouts; reverse-dropping a modern database retains
// later changes to columns, constraints and checksums.
void seedLegacyDatabase(const std::string& path, int version, const char* seed) {
    sqlite3* raw{};
    const int opened=sqlite3_open_v2(path.c_str(),&raw,SQLITE_OPEN_READWRITE|SQLITE_OPEN_CREATE,nullptr);
    std::unique_ptr<sqlite3,decltype(&sqlite3_close)> db(raw,sqlite3_close);
    require(opened==SQLITE_OK,"Open legacy Commerce fixture");
    const auto exec=[&](const std::string& sql) {
        const int result=sqlite3_exec(db.get(),sql.c_str(),nullptr,nullptr,nullptr);
        require(result==SQLITE_OK,sqlite3_errmsg(db.get()));
    };
    constexpr std::array schema{detail::schemaV1,detail::schemaV2,detail::schemaV3,detail::schemaV4,
                                detail::schemaV5,detail::schemaV6,detail::schemaV7,detail::schemaV8};
    require(version>0&&version<=static_cast<int>(schema.size()),"Unsupported fixture version");
    exec("BEGIN");
    for(int i=0;i<version;++i) {
        exec(std::string(schema[i]));
        exec("INSERT INTO schema_migration(version,checksum,appliedAt) VALUES("+
             std::to_string(i+1)+",'"+detail::sha256(schema[i])+"',1)");
    }
    exec(seed);
    exec("COMMIT");
}
std::string read(const fs::path &path) {
    std::ifstream stream(path, std::ios::binary);
    require(bool(stream), "Test file missing");
    return {std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
}
} // namespace

int main() {
    const auto suffix =
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    const fs::path root = fs::temp_directory_path() / ("EternalCommerceTests-" + suffix);
    fs::create_directories(root);
    std::cout << "TEST_DIRECTORY " << root.string() << '\n';

    test("SHA256 vectors and numbered migration SQL equals embedded schema", [&] {
        require(detail::sha256("") ==
                    "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
                "Empty SHA256 mismatch");
        require(detail::sha256("abc") ==
                    "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
                "SHA256 abc mismatch");
        const auto sql = fs::path(__FILE__).parent_path().parent_path().parent_path() /
                         "migrations/EternalCommerce/001_initial.sql";
        require(read(sql) == detail::schemaV1, "SQL and compiled schema differ");
        const auto sql2 = fs::path(__FILE__).parent_path().parent_path().parent_path() /
                          "migrations/EternalCommerce/002_transfer_tax.sql";
        require(read(sql2) == detail::schemaV2, "SQL and compiled schema v2 differ");
        const auto sql3 = fs::path(__FILE__).parent_path().parent_path().parent_path() /
                          "migrations/EternalCommerce/003_consignment.sql";
        require(read(sql3) == detail::schemaV3, "SQL and compiled schema v3 differ");
        const auto sql4 = fs::path(__FILE__).parent_path().parent_path().parent_path() /
                          "migrations/EternalCommerce/004_acquisition.sql";
        require(read(sql4) == detail::schemaV4, "SQL and compiled schema v4 differ");
        const auto sql5 = fs::path(__FILE__).parent_path().parent_path().parent_path() /
                          "migrations/EternalCommerce/005_delivery.sql";
        require(read(sql5) == detail::schemaV5, "SQL and compiled schema v5 differ");
        require(read(sql5.parent_path() / "006_settlements.sql") == detail::schemaV6,
                "SQL and compiled schema v6 differ");
        require(read(sql5.parent_path() / "007_acquisition_details.sql") == detail::schemaV7,
                "SQL and compiled schema v7 differ");
        require(read(sql5.parent_path() / "008_gift_receipts.sql") == detail::schemaV8,
                "SQL and compiled schema v8 differ");
        require(read(sql5.parent_path() / "009_delivery_receipts.sql") == detail::schemaV9,
                "SQL and compiled schema v9 differ");
        require(read(sql5.parent_path() / "010_native_custody.sql") == detail::schemaV10,
                "SQL and compiled schema v10 differ");
        require(read(sql5.parent_path() / "011_system_market_orders.sql") == detail::schemaV11,
                "SQL and compiled schema v11 differ");
        require(read(sql5.parent_path() / "012_acquisition_custody.sql") == detail::schemaV12,
                "SQL and compiled schema v12 differ");
        require(read(sql5.parent_path() / "013_inventory_save_evidence.sql") == detail::schemaV13,
                "SQL and compiled schema v13 differ");
        require(read(sql5.parent_path() / "014_market_approvals.sql") == detail::schemaV14,
                "SQL and compiled schema v14 differ");
        require(read(sql5.parent_path() / "027_encounter_item_parcels.sql") == detail::schemaV27,
                "SQL and compiled encounter parcel schema differ");
    });

    test("upgrade a populated v5 database without replaying prior migrations", [&] {
        const auto file = (root / "upgrade.sqlite").string();
        seedLegacyDatabase(file,5,
            "INSERT INTO gifts(id,creatorUuid,shareMinor,recipients,totalMinor,feeMinor,expiresAtMs,createdAtMs)"
            " VALUES(1,'seller',1000,3,3000,60,300100,100)");
        Commerce upgraded(file);
        equal(upgraded.gift(1).status, Status::Ok);
        equal(upgraded.settle("seller", "key", "gift", "order", 100,
                              [](auto) { return Payment::Committed; }), Status::Ok);
    });

    test("unknown purchase blocks other buyers and only the original key can resume", [&] {
        const auto file = (root / "pending-sale.sqlite").string();
        {
            Commerce commerce(file);
            equal(listFixture(commerce, "seller", "diamond", "{}", "diamond", 5000, 100).status,
                  Status::Ok);
            equal(commerce.settle("buyer", "key", "buy:1", "1", 200, [&](auto time) {
                equal(commerce.buyConsignment(1, "buyer", time), Status::Ok);
                return Payment::Unknown;
            }), Status::Busy);
            require(commerce.consignment(1).consignment->status == "listed", "Unconfirmed sale");
            equal(commerce.returnDueConsignments(consignmentLifetimeMs + 200), Status::Ok);
            equal(commerce.cancelConsignment(1, "seller", 300), Status::Busy);
            require(commerce.pendingDeliveries().empty(), "Unconfirmed sale queued a delivery");
        }
        Commerce commerce(file);
        const auto unexpected = [](auto) -> Payment { throw std::runtime_error("Duplicate charge"); };
        equal(commerce.settle("other", "another", "buy:1", "1", 300, unexpected), Status::Conflict);
        equal(commerce.settle("buyer", "key", "buy:1", "2", 300, unexpected), Status::Conflict);
        equal(commerce.settle("buyer", "key", "buy:1", "1", 300, [&](auto time) {
            require(time == 200, "Original request time lost");
            equal(commerce.buyConsignment(1, "buyer", time), Status::Ok);
            return Payment::Committed;
        }), Status::Ok);
        equal(commerce.settle("buyer", "key", "buy:1", "1", 400, unexpected), Status::Ok);
        require(commerce.consignment(1).consignment->status == "sold", "Missing committed sale");
        const auto queued = commerce.pendingDeliveries();
        require(queued.size() == 1 && queued.front().playerUuid == "buyer" &&
                queued.front().source == "consignment:1", "Wrong order delivery");
    });

    test("gift validation and 2% fee", [&] {
        Commerce commerce((root / "gift.sqlite").string());
        auto ok = commerce.createGift("creator", 10 * minorUnitsPerLiang, 3, 1000);
        equal(ok.status, Status::Ok);
        require(ok.gift.has_value(), "Missing gift");
        require(ok.gift->totalMinor == 30 * minorUnitsPerLiang, "Wrong total");
        require(ok.gift->feeMinor == 30 * minorUnitsPerLiang * 2 / 100, "Wrong fee");
        require(ok.gift->status == "open", "Wrong status");
        require(ok.gift->expiresAtMs == 1000 + giftLifetimeMs, "Wrong expiry");
        equal(commerce.createGift("creator", 9 * minorUnitsPerLiang, 3, 1000).status,
              Status::Invalid);
        equal(commerce.createGift("creator", 10 * minorUnitsPerLiang, 2, 1000).status,
              Status::Invalid);
        equal(commerce.createGift("creator", 10 * minorUnitsPerLiang, 21, 1000).status,
              Status::Invalid);
        equal(commerce.createGift("creator", 2000 * minorUnitsPerLiang, 3, 1000).status,
              Status::Overflow);
    });

    test("gift expires only after its lifetime", [&] {
        Commerce commerce((root / "gift-expire.sqlite").string());
        auto ok = commerce.createGift("creator", 10 * minorUnitsPerLiang, 3, 1000);
        equal(ok.status, Status::Ok);
        const auto id = ok.gift->id;
        equal(commerce.expireGift(id, 1000 + giftLifetimeMs - 1), Status::Ok);
        require(commerce.gift(id).gift->status == "open", "Expired before lifetime");
        equal(commerce.expireGift(id, 1000 + giftLifetimeMs), Status::Ok);
        require(commerce.gift(id).gift->status == "expired", "Did not expire");
        equal(commerce.expireGift(id, 1000 + giftLifetimeMs + 1), Status::Conflict);
    });

    test("gift claim enforces one share per player and settles", [&] {
        Commerce commerce((root / "gift-claim.sqlite").string());
        auto ok = commerce.createGift("creator", 10 * minorUnitsPerLiang, 3, 1000);
        equal(ok.status, Status::Ok);
        const auto id = ok.gift->id;
        equal(commerce.claimGift(id, "a", 1000), Status::Ok);
        equal(commerce.claimGift(id, "a", 1000), Status::Conflict);
        equal(commerce.claimGift(id, "b", 1000), Status::Ok);
        equal(commerce.claimGift(id, "c", 1000), Status::Ok);
        require(commerce.gift(id).gift->status == "settled", "Not settled when full");
        equal(commerce.claimGift(id, "d", 1000), Status::Conflict);
        auto g2 = commerce.createGift("creator", 10 * minorUnitsPerLiang, 3, 1000);
        equal(g2.status, Status::Ok);
        equal(commerce.claimGift(g2.gift->id, "a", 1000 + giftLifetimeMs), Status::Expired);
    });

    test("gift and claimed participant survive restart", [&] {
        std::int64_t id{};
        {
            Commerce commerce((root / "gift-restart.sqlite").string());
            auto ok = commerce.createGift("creator", 10 * minorUnitsPerLiang, 3, 1000);
            equal(ok.status, Status::Ok);
            equal(commerce.claimGift(ok.gift->id, "a", 1000), Status::Ok);
            id = ok.gift->id;
        }
        Commerce commerce((root / "gift-restart.sqlite").string());
        auto g = commerce.gift(id);
        equal(g.status, Status::Ok);
        require(g.gift->status == "open", "Restart changed status");
        equal(commerce.claimGift(id, "a", 1000), Status::Conflict);
    });

    const auto paid = [](auto) { return Payment::Committed; };
    const auto unexpectedCredit = [](auto, auto) -> Payment {
        throw std::runtime_error("Unexpected gift payment");
    };
    test("gift funding recorded once; unpaid and unlinked gifts cannot issue credits", [&] {
        Commerce c((root / "gift-funded.sqlite").string());
        const auto old = c.createGift("alice", 1000, 3, 100).gift->id;
        equal(c.reserveGiftShare(old, "bob", "c", 200).status, Status::Conflict);
        equal(c.settleGift(old, 0, "owner", "r", 301000, unexpectedCredit).status, Status::Conflict);
        equal(c.createGift("alice", 1000, 3, INT64_MAX).status, Status::Overflow);
        equal(c.fundGift("alice", "fail", 1000, 3, 100,
            [](auto) { return Payment::Rejected; }).status, Status::Conflict);
        equal(c.gift(old + 1).status, Status::NotFound);
        int charges = 0;
        const auto debit = [&](std::int64_t amount) {
            require(amount == 3060, "Wrong gift funding debit");
            ++charges;
            return Payment::Committed;
        };
        const auto g = c.fundGift("alice", "f", 1000, 3, 100, debit);
        equal(g.status, Status::Ok);
        const auto replay = c.fundGift("alice", "f", 1000, 3, 200, debit);
        equal(replay.status, Status::Ok);
        equal(c.fundGift("alice", "f", 1001, 3, 200, debit).status, Status::Conflict);
        require(charges == 1 && replay.giftId == g.giftId, "Duplicate funding or changed id");
        equal(c.claimGift(g.giftId, "a", 101), Status::Conflict);
        equal(c.expireGift(g.giftId, 301000), Status::Conflict);
        equal(c.nextGiftDue(100 + giftLifetimeMs - 1).status, Status::NotFound);
        equal(c.settleGift(g.giftId, 0, "owner", "early", 100 + giftLifetimeMs - 1,
                           unexpectedCredit).status, Status::Conflict);
    });

    test("gift expiry refunds principal only, preserves reserved shares across restart", [&] {
        const auto file = (root / "gift-refund.sqlite").string();
        constexpr auto deadline = 100 + giftLifetimeMs;
        std::int64_t id{}, ticket{};
        {
            Commerce c(file);
            id = c.fundGift("alice", "f", 1000, 3, 100, paid).giftId;
            const auto claim = c.reserveGiftShare(id, "bob", "b", deadline - 1);
            equal(claim.status, Status::Ok);
            ticket = claim.ticket;
            equal(c.reserveGiftShare(id, "bob", "dup", deadline - 1).status, Status::Conflict);
            equal(c.reserveGiftShare(id, "late", "l", deadline).status, Status::Expired);
            require(c.nextGiftDue(deadline - 1).ticket == ticket, "Claim not queued");
            const auto due = c.nextGiftDue(deadline);
            require(!due.ticket && due.giftId == id && due.amountMinor == 2000, "Refund incorrect");
            equal(c.settleGift(id, 0, "owner", "refund", deadline, [](auto target, auto amount) {
                require(target == "alice" && amount == 2000, "Wrong refund target or amount");
                return Payment::Unknown;
            }).status, Status::Busy);
            require(c.gift(id).gift->status == "open", "Premature expiry commit");
        }
        Commerce c(file);
        equal(c.nextGiftDue(deadline).status, Status::NotFound);
        equal(c.reserveGiftShare(id, "other", "o", deadline - 1).status, Status::Conflict);
        equal(c.settleGift(id, ticket, "owner", "pay", deadline, unexpectedCredit).status,
              Status::Conflict);
        equal(c.settleGift(id, 0, "owner", "new-key", deadline, unexpectedCredit).status,
              Status::Conflict);
        auto refund = c.settleGift(id, 0, "owner", "refund", deadline + 10, [](auto target, auto amount) {
            require(target == "alice" && amount == 2000, "Refund changed on replay");
            return Payment::Committed;
        });
        equal(refund.status, Status::Ok);
        require(c.gift(id).gift->status == "expired", "Missing confirmed expiry");
        equal(c.settleGift(id, 0, "owner", "refund", deadline, unexpectedCredit).status, Status::Ok);
        equal(c.settleGift(id, 0, "owner", "dup", deadline, unexpectedCredit).status, Status::Conflict);
        const auto retry = c.reserveGiftShare(id, "bob", "b", deadline + 1);
        require(retry.status == Status::Ok && retry.ticket == ticket, "Claim ticket changed");
        equal(c.settleGift(id, ticket, "owner", "pay", deadline, [](auto target, auto amount) {
            require(target == "bob" && amount == 1000, "Wrong reserved amount");
            return Payment::Committed;
        }).status, Status::Ok);
        equal(c.settleGift(id, ticket, "owner", "pay", deadline, unexpectedCredit).status, Status::Ok);
        equal(c.settleGift(id, ticket, "owner", "again", deadline, unexpectedCredit).status,
              Status::Conflict);
        equal(c.nextGiftDue(deadline).status, Status::NotFound);
    });

    test("gift credits use immutable ticket, block refund while uncertain and never overbook", [&] {
        Commerce c((root / "gift-credit.sqlite").string());
        const auto id = c.fundGift("alice", "f", 1000, 3, 100, paid).giftId;
        const auto other = c.fundGift("alice", "f2", 1000, 3, 100, paid).giftId;
        const auto ticket = c.reserveGiftShare(id, "bob", "claim", 101).ticket;
        equal(c.reserveGiftShare(other, "bob", "claim", 101).status, Status::Conflict);
        equal(c.settleGift(other, ticket, "owner", "wrong", 101, unexpectedCredit).status,
              Status::Conflict);
        equal(c.settleGift(id, ticket, "owner", "fail", 101,
            [](auto, auto) { return Payment::Rejected; }).status, Status::Conflict);
        equal(c.settleGift(id, ticket, "owner", "pay", 101,
            [](auto, auto) { return Payment::Unknown; }).status, Status::Busy);
        equal(c.settleGift(id, 0, "owner", "refund", 301000, unexpectedCredit).status, Status::Conflict);
        equal(c.settleGift(id, 0, "owner", "pay", 301000, unexpectedCredit).status, Status::Conflict);
        equal(c.settleGift(id, ticket, "owner", "pay", 102,
            [](auto, auto) { return Payment::Committed; }).status, Status::Ok);
        equal(c.reserveGiftShare(id, "b", "b", 103).status, Status::Ok);
        equal(c.reserveGiftShare(id, "c", "c", 104).status, Status::Ok);
        equal(c.reserveGiftShare(id, "d", "d", 105).status, Status::Conflict);
        equal(c.settleGift(id, 0, "owner", "refund", 301000, unexpectedCredit).status, Status::Conflict);
    });

    test("gift submission resumes with original lifetime and no unverified funding", [&] {
        const auto file = (root / "gift-lost-reply.sqlite").string();
        {
            Commerce c(file);
            equal(c.fundGift("alice", "send", 1000, 3, 100,
                [](auto) { return Payment::Unknown; }).status, Status::Busy);
            equal(c.gift(1).status, Status::NotFound);
            equal(c.reserveGiftShare(1, "bob", "claim", 200).status, Status::Conflict);
        }
        Commerce c(file);
        equal(c.fundGift("alice", "send", 1000, 4, 200, paid).status, Status::Conflict);
        const auto g = c.fundGift("alice", "send", 1000, 3, 500000, paid);
        equal(g.status, Status::Ok);
        require(c.gift(g.giftId).gift->expiresAtMs == 100 + giftLifetimeMs,
                "Gift deadline moved on retry");
        equal(c.settleGift(g.giftId, 0, "owner", "refund", 500000,
            [](auto target, auto amount) {
                require(target == "alice" && amount == 3000, "Fee must not be refunded");
                return Payment::Committed;
            }).status, Status::Ok);
        equal(c.nextGiftDue(500000).status, Status::NotFound);
    });

    test("last gift slot cannot be reserved twice by separate connections", [&] {
        const auto file = (root / "gift-race.sqlite").string();
        Commerce first(file), second(file);
        const auto id = first.fundGift("alice", "send", 1000, 3, 100, paid).giftId;
        equal(first.reserveGiftShare(id, "one", "1", 101).status, Status::Ok);
        equal(second.reserveGiftShare(id, "two", "2", 101).status, Status::Ok);
        std::atomic_int taken{};
        auto reserve = [&](Commerce &c, std::string_view who) {
            if (c.reserveGiftShare(id, who, "3", 102).status == Status::Ok)
                ++taken;
        };
        std::thread a(reserve, std::ref(first), "three");
        std::thread b(reserve, std::ref(second), "four");
        a.join();
        b.join();
        require(taken == 1 && first.gift(id).gift->status == "settled", "Overbooked gift");
        equal(second.settleGift(id, 0, "owner", "refund", 500000, unexpectedCredit).status,
              Status::Conflict);
    });

    test("tiered transfer tax applies brackets in order", [&] {
        const std::array<TaxTier, 3> tiers{{
            {1000, 20},
            {3000, 50},
            {0, 100},
        }};
        require(computeTieredTax(0, tiers) == 0, "Zero taxable");
        require(computeTieredTax(1000, tiers) == 20, "First bracket");
        require(computeTieredTax(2000, tiers) == 70, "Two brackets");
        require(computeTieredTax(4000, tiers) == 220, "All brackets");
    });

    test("transfer tax respects daily cumulative allowance", [&] {
        Commerce commerce((root / "transfer-allowance.sqlite").string());
        auto r1 = commerce.recordTransfer("alice", 500 * minorUnitsPerLiang, "k1", 1000000);
        equal(r1.status, Status::Ok);
        require(r1.taxFreeMinor == 500 * minorUnitsPerLiang && r1.taxableMinor == 0 &&
                    r1.taxMinor == 0 && r1.netMinor == 500 * minorUnitsPerLiang,
                "First transfer should be tax-free");
        auto r2 = commerce.recordTransfer("alice", 500 * minorUnitsPerLiang, "k2", 1000000);
        equal(r2.status, Status::Ok);
        require(r2.taxFreeMinor == 500 * minorUnitsPerLiang && r2.taxMinor == 0,
                "Cumulative allowance not applied");
        auto r3 = commerce.recordTransfer("alice", 100 * minorUnitsPerLiang, "k3", 1000000);
        equal(r3.status, Status::Ok);
        require(r3.taxFreeMinor == 0 && r3.taxableMinor == 100 * minorUnitsPerLiang,
                "Allowance exhausted");
        require(r3.taxMinor == 5 * minorUnitsPerLiang, "Minimum 5-liang fee did not apply");
        require(r3.netMinor == 100 * minorUnitsPerLiang - r3.taxMinor, "Wrong net");
    });

    test("transfer tax replay is idempotent", [&] {
        Commerce commerce((root / "transfer-idem.sqlite").string());
        auto r1 = commerce.recordTransfer("alice", 500 * minorUnitsPerLiang, "k1", 1000000);
        equal(r1.status, Status::Ok);
        auto r2 = commerce.recordTransfer("alice", 500 * minorUnitsPerLiang, "k1", 1000000);
        equal(r2.status, Status::Ok);
        require(r2.replayed && r2.transferId == r1.transferId, "Not replayed");
        require(r2.taxFreeMinor == r1.taxFreeMinor && r2.taxMinor == r1.taxMinor,
                "Replay changed result");
        auto r3 = commerce.recordTransfer("alice", 500 * minorUnitsPerLiang, "k2", 1000000);
        require(r3.taxFreeMinor == 500 * minorUnitsPerLiang, "Allowance double-counted");
    });

    test("transfer allowance resets at 04:00 UTC+8, not midnight", [&] {
        Commerce commerce((root / "transfer-day.sqlite").string());
        constexpr std::int64_t h = 3600000;
        const auto r1 = commerce.recordTransfer("alice", 100000, "k1", 15*h);
        equal(r1.status, Status::Ok);
        require(r1.taxFreeMinor == 100000, "First day not fully exempt");
        const auto late = commerce.previewTransfer("alice", 100000, 16*h);
        require(late.taxFreeMinor == 0 && late.taxMinor == 2000, "Midnight gave a second quota");
        const auto before = commerce.previewTransfer("alice", 100000, 20*h-1);
        require(before.taxFreeMinor == 0, "Quota reset before 04:00");
        const auto r2 = commerce.recordTransfer("alice", 100000, "k2", 20*h);
        equal(r2.status, Status::Ok);
        require(r2.taxFreeMinor == 100000, "Quota did not reset at 04:00");
        const auto replay = commerce.recordTransfer("alice", 100000, "k1", 20*h);
        require(replay.replayed && replay.transferId == r1.transferId, "Reset broke old receipts");
        equal(commerce.recordTransfer("alice", 100001, "k1", 20*h).status, Status::Conflict);
    });

    test("transfer rate switches at published boundaries and keeps withhold below gross", [&] {
        Commerce commerce((root / "transfer-exact-tiers.sqlite").string());
        equal(commerce.recordTransfer("alice",100000,"exempt",1000).status,Status::Ok);
        require(commerce.previewTransfer("alice",499999,1000).taxMinor == 9999, "2% boundary");
        require(commerce.previewTransfer("alice",500000,1000).taxMinor == 15000, "3% boundary");
        const auto case8000 = commerce.previewTransfer("alice",800000,1000);
        require(case8000.taxMinor == 24000 && case8000.netMinor == 776000, "Published 8,000 example");
        require(commerce.previewTransfer("alice",2000000,1000).taxMinor == 100000, "5% boundary");
        equal(commerce.recordTransfer("alice",500,"below-net",1000).status,Status::Invalid);
        const auto mixed = commerce.recordTransfer("bob",100100,"mixed",1000);
        require(mixed.taxFreeMinor == 100000 && mixed.taxableMinor == 100 && mixed.taxMinor == 500,
                "Partly exempt transfer did not apply the floor");
    });

    test("preview transfer does not consume allowance", [&] {
        Commerce commerce((root / "transfer-preview.sqlite").string());
        auto p = commerce.previewTransfer("alice", 500 * minorUnitsPerLiang, 1000000);
        equal(p.status, Status::Ok);
        require(p.taxFreeMinor == 500 * minorUnitsPerLiang, "Wrong preview");
        auto r = commerce.recordTransfer("alice", 500 * minorUnitsPerLiang, "k1", 1000000);
        require(r.taxFreeMinor == 500 * minorUnitsPerLiang, "Preview consumed allowance");
    });

    test("consignment lists and preserves item NBT and Chinese display", [&] {
        Commerce commerce((root / "consignment-list.sqlite").string());
        auto r = listFixture(commerce, "seller", "minecraft:diamond", "{tag:1}", "钻石",
                                          500 * minorUnitsPerLiang, 1000000);
        equal(r.status, Status::Ok);
        require(r.consignment.has_value(), "Missing consignment");
        require(r.consignment->item == "minecraft:diamond" && r.consignment->nbt == "{tag:1}" &&
                    r.consignment->displayName == "钻石",
                "Metadata lost");
        require(r.consignment->status == "listed", "Wrong status");
        require(r.consignment->expiresAtMs == 1000000 + consignmentLifetimeMs, "Wrong expiry");
        equal(listFixture(commerce, "seller", "minecraft:diamond", "{tag:1}", "钻石", 0,
                                       1000000)
                  .status,
              Status::Invalid);
        equal(listFixture(commerce, "seller", "", "{tag:1}", "钻石", 100, 1000000).status,
              Status::Invalid);
    });

    test("consignment buy is race-safe", [&] {
        Commerce commerce((root / "consignment-buy.sqlite").string());
        auto r = listFixture(commerce, "seller", "minecraft:diamond", "{tag:1}", "钻石",
                                          500 * minorUnitsPerLiang, 1000000);
        equal(r.status, Status::Ok);
        const auto id = r.consignment->id;
        equal(commerce.buyConsignment(id, "buyer1", 1000000), Status::Ok);
        equal(commerce.buyConsignment(id, "buyer2", 1000000), Status::Conflict);
        auto c = commerce.consignment(id).consignment;
        require(c->status == "sold" && c->buyerUuid == "buyer1", "Wrong buyer");
        auto r2 = listFixture(commerce, "seller", "minecraft:iron", "{tag:2}", "铁锭", 100,
                                           1000000);
        equal(commerce.buyConsignment(r2.consignment->id, "seller", 1000000), Status::Conflict);
    });

    test("concurrent buy settles exactly one buyer", [&] {
        Commerce commerce((root / "consignment-concurrent.sqlite").string());
        auto r = listFixture(commerce, "seller", "minecraft:diamond", "{tag:1}", "钻石",
                                          500 * minorUnitsPerLiang, 1000000);
        const auto id = r.consignment->id;
        std::atomic<int> ok{0}, conflict{0};
        auto attempt = [&](std::string_view buyer) {
            const auto s = commerce.buyConsignment(id, buyer, 1000000);
            if (s == Status::Ok)
                ++ok;
            else if (s == Status::Conflict)
                ++conflict;
        };
        std::thread t1(attempt, "buyer1");
        std::thread t2(attempt, "buyer2");
        t1.join();
        t2.join();
        require(ok.load() == 1 && conflict.load() == 1, "Concurrent buy not serialized");
        require(commerce.consignment(id).consignment->status == "sold", "Not sold");
        require(commerce.pendingDeliveries().size() == 1, "Duplicate sale delivery");
    });

    test("consignment buy after expiry is refused", [&] {
        Commerce commerce((root / "consignment-expire.sqlite").string());
        auto r = listFixture(commerce, "seller", "minecraft:diamond", "{tag:1}", "钻石",
                                          500 * minorUnitsPerLiang, 1000000);
        equal(commerce.buyConsignment(r.consignment->id, "buyer",
                                      1000000 + consignmentLifetimeMs),
              Status::Expired);
    });

    test("unsold consignment returns after seven days", [&] {
        Commerce commerce((root / "consignment-return.sqlite").string());
        auto r = listFixture(commerce, "seller", "minecraft:diamond", "{tag:1}", "钻石",
                                          500 * minorUnitsPerLiang, 1000000);
        const auto id = r.consignment->id;
        equal(commerce.returnExpiredConsignment(id, 1000000 + consignmentLifetimeMs - 1),
              Status::Ok);
        require(commerce.consignment(id).consignment->status == "listed", "Returned early");
        equal(commerce.returnExpiredConsignment(id, 1000000 + consignmentLifetimeMs), Status::Ok);
        require(commerce.consignment(id).consignment->status == "returned", "Not returned");
        const auto returned = commerce.deliveryBySource("consignment:" + std::to_string(id));
        require(returned.delivery && returned.delivery->playerUuid == "seller" &&
                returned.delivery->nbt == "{tag:1}", "Missing return or broken NBT");
        equal(commerce.returnExpiredConsignment(id, 1000000 + consignmentLifetimeMs + 1),
              Status::Conflict);
    });

    test("consignment cancel only by seller and preserves restart", [&] {
        Commerce commerce((root / "consignment-cancel.sqlite").string());
        auto r = listFixture(commerce, "seller", "minecraft:diamond", "{tag:1}", "钻石",
                                          500 * minorUnitsPerLiang, 1000000);
        const auto id = r.consignment->id;
        equal(commerce.cancelConsignment(id, "other", 1000000), Status::Conflict);
        equal(commerce.cancelConsignment(id, "seller", 1000000), Status::Ok);
        require(commerce.consignment(id).consignment->status == "cancelled", "Not cancelled");
        Commerce reopened((root / "consignment-cancel.sqlite").string());
        auto c = reopened.consignment(id).consignment;
        const auto queued = reopened.pendingDeliveries();
        require(queued.size() == 1 && queued.front().playerUuid == "seller" &&
                queued.front().source == "consignment:" + std::to_string(id),
                "Cancelled item return lost");
        require(c->item == "minecraft:diamond" && c->nbt == "{tag:1}" &&
                    c->displayName == "钻石",
                "Metadata lost on restart");
    });

    test("acquisition quota is enforced", [&] {
        Commerce commerce((root / "acquisition-quota.sqlite").string());
        auto r1 = commerce.requestAcquisition("alice", "minecraft:iron",
                                              300 * minorUnitsPerLiang, "k1", 1000000);
        equal(r1.status, Status::Ok);
        require(r1.remainingQuotaMinor == 200 * minorUnitsPerLiang, "Wrong remaining quota");
        auto r2 = commerce.requestAcquisition("alice", "minecraft:iron",
                                              300 * minorUnitsPerLiang, "k2", 1000000);
        equal(r2.status, Status::Conflict);
        require(r2.remainingQuotaMinor == 200 * minorUnitsPerLiang,
                "Wrong remaining after conflict");
        auto r3 = commerce.requestAcquisition("alice", "minecraft:iron",
                                              200 * minorUnitsPerLiang, "k3", 1000000);
        equal(r3.status, Status::Ok);
        require(r3.remainingQuotaMinor == 0, "Quota not exhausted");
        require(commerce.remainingAcquisitionQuota("alice", 1000000) == 0,
                "Wrong remaining query");
    });

    test("acquisition replay is idempotent", [&] {
        Commerce commerce((root / "acquisition-idem.sqlite").string());
        auto r1 = commerce.requestAcquisition("alice", "minecraft:iron",
                                              100 * minorUnitsPerLiang, "k1", 1000000);
        equal(r1.status, Status::Ok);
        auto r2 = commerce.requestAcquisition("alice", "minecraft:iron",
                                              100 * minorUnitsPerLiang, "k1", 1000000);
        equal(r2.status, Status::Ok);
        require(r2.replayed && r2.acquisition->id == r1.acquisition->id, "Not replayed");
        require(commerce.remainingAcquisitionQuota("alice", 1000000) == 400 * minorUnitsPerLiang,
                "Quota double-counted");
    });

    test("acquisition legacy key rejects changed payload", [&] {
        Commerce commerce((root / "acquisition-key-conflict.sqlite").string());
        equal(commerce.requestAcquisition("alice","minecraft:iron",1000,"key",100).status,Status::Ok);
        equal(commerce.requestAcquisition("alice","minecraft:gold",1000,"key",100).status,Status::Conflict);
        equal(commerce.requestAcquisition("alice","minecraft:iron",2000,"key",100).status,Status::Conflict);
        require(commerce.remainingAcquisitionQuota("alice",100)==acquisitionDailyQuotaMinor-1000,"Quota changed");
    });
    test("quoted acquisition enforces category quota and immutable quote", [&] {
        Commerce commerce((root / "quoted-acquisition.sqlite").string());
        auto first=commerce.requestQuotedAcquisition("alice","minecraft:iron_ingot",64,"key",100);
        equal(first.status,Status::Ok);
        require(first.order && first.order->amountMinor==28000,"Incorrect iron quote");
        auto replay=commerce.requestQuotedAcquisition("alice","minecraft:iron_ingot",64,"key",100);
        require(replay.status==Status::Ok && replay.order && replay.order->replayed &&
            replay.order->id==first.order->id,"Quote replay failed");
        equal(commerce.requestQuotedAcquisition("alice","minecraft:iron_ingot",8,"key",100).status,Status::Conflict);
        equal(commerce.requestQuotedAcquisition("alice","minecraft:iron_ingot",8,"other",100).status,Status::Conflict);
        equal(commerce.requestQuotedAcquisition("alice","minecraft:diamond",1,"bad",100).status,Status::Invalid);
        equal(commerce.requestQuotedAcquisition("bob","minecraft:wheat",320,"crop",100).status,Status::Ok);
        equal(commerce.requestQuotedAcquisition("bob","minecraft:carrot",16,"crop2",100).status,Status::Conflict);
        equal(commerce.cancelAcquisition(first.order->id,"alice",100),Status::Ok);
        equal(commerce.requestQuotedAcquisition("alice","minecraft:iron_ingot",8,"fresh",100).status,Status::Ok);
    });
    test("quoted acquisition price decay and uncertain settlement recovery", [&] {
        const auto file=(root/"quoted-pending.sqlite").string();
        std::int64_t id{};
        {
            Commerce commerce(file);
            for(int i=0;i<4;++i)
                equal(commerce.requestQuotedAcquisition("p"+std::to_string(i),"minecraft:wheat",320,"key",100).status,Status::Ok);
            auto quoted=commerce.requestQuotedAcquisition("seller","minecraft:carrot",16,"key",100);
            require(quoted.status==Status::Ok && quoted.order && quoted.order->amountMinor==640,"Decay missing");
            id=quoted.order->id;
            equal(commerce.fulfillQuotedAcquisition(id),Status::Conflict);
            equal(commerce.settle("owner","approve","acquisition:"+std::to_string(id),"confirm",200,[&](auto){
                equal(commerce.fulfillQuotedAcquisition(id),Status::Ok);return Payment::Unknown;
            }),Status::Busy);
            require(commerce.quotedAcquisition(id).order->status=="open","Unconfirmed payment changed state");
            equal(commerce.cancelAcquisition(id,"seller",300),Status::Busy);
        }
        Commerce commerce(file);
        equal(commerce.settle("owner","approve","acquisition:"+std::to_string(id),"confirm",300,[&](auto){
            equal(commerce.fulfillQuotedAcquisition(id),Status::Ok);return Payment::Committed;
        }),Status::Ok);
        require(commerce.quotedAcquisition(id).order->status=="fulfilled","Missing settlement");
        equal(commerce.settle("owner","approve","acquisition:"+std::to_string(id),"confirm",400,[](auto)->Payment{
            throw std::runtime_error("Duplicate payment");
        }),Status::Ok);
        equal(commerce.cancelAcquisition(id,"seller",500),Status::Conflict);
    });

    test("acquisition quota decays on the next UTC+8 day", [&] {
        Commerce commerce((root / "acquisition-day.sqlite").string());
        constexpr std::int64_t dayMs = 24ll * 3600 * 1000;
        auto r1 = commerce.requestAcquisition("alice", "minecraft:iron",
                                              500 * minorUnitsPerLiang, "k1", 1000000);
        equal(r1.status, Status::Ok);
        require(commerce.remainingAcquisitionQuota("alice", 1000000) == 0, "Quota not used");
        require(commerce.remainingAcquisitionQuota("alice", 1000000 + dayMs) ==
                    500 * minorUnitsPerLiang,
                "Quota did not decay");
        auto r2 = commerce.requestAcquisition("alice", "minecraft:iron",
                                              500 * minorUnitsPerLiang, "k2", 1000000 + dayMs);
        equal(r2.status, Status::Ok);
    });

    test("cancel acquisition refunds quota", [&] {
        Commerce commerce((root / "acquisition-cancel.sqlite").string());
        auto r1 = commerce.requestAcquisition("alice", "minecraft:iron",
                                              200 * minorUnitsPerLiang, "k1", 1000000);
        equal(r1.status, Status::Ok);
        require(commerce.remainingAcquisitionQuota("alice", 1000000) == 300 * minorUnitsPerLiang,
                "Quota wrong");
        equal(commerce.cancelAcquisition(r1.acquisition->id, "alice", 1000000), Status::Ok);
        require(commerce.remainingAcquisitionQuota("alice", 1000000) == 500 * minorUnitsPerLiang,
                "Quota not refunded");
        auto r2 = commerce.requestAcquisition("alice", "minecraft:iron",
                                              100 * minorUnitsPerLiang, "k2", 1000000);
        equal(commerce.cancelAcquisition(r2.acquisition->id, "bob", 1000000), Status::Conflict);
    });

    test("v8 migration quarantines unverified origins without reopening finished items", [&] {
        const auto file = (root / "unverified.sqlite").string();
        seedLegacyDatabase(file,8,
            "INSERT INTO delivery_requests(playerUuid,item,nbt,source,status,attemptCount,"
            "createdAtMs,updatedAtMs) VALUES('alice','outbox','{}','outbox:4','pending',0,1,1),"
            "('alice','gem','{}','consignment','delivering',1,2,2),"
            "('bob','gem','{}','consignment','delivered',1,2,2);"
            "INSERT INTO consignments(sellerUuid,item,nbt,displayName,priceMinor,listedAtMs,"
            "expiresAtMs) VALUES('alice','gem','{}','gem',100,1,100);");
        Commerce upgraded(file);
        require(upgraded.pendingDeliveries().empty() && upgraded.reconcilingDeliveries().empty() &&
                upgraded.reconcilingDeliveries(100, true).size() == 2,
                "Unverified handoff was not isolated");
        const auto valid = upgraded.createDelivery("alice", "gem", "{}", "fixture:4", 4);
        equal(valid.status, Status::Ok);
        equal(upgraded.beginDelivery(valid.delivery->id, 5), Status::Ok);
        equal(upgraded.failDelivery(valid.delivery->id, "check inventory", 6), Status::Ok);
        const auto first = upgraded.reconcilingDeliveries(1);
        require(first.size() == 1 && first.front().id == valid.delivery->id,
                "Quarantined history hid a reviewable inventory handoff");
        require(upgraded.delivery(3).delivery->status == "delivered", "Delivered row was reopened");
        equal(upgraded.reviewDelivery(2, 1, DeliveryReview::NotDelivered, "owner", "x", 10),
              Status::Conflict);
        equal(upgraded.buyConsignment(1, "bob", 10), Status::Conflict);
        equal(upgraded.returnExpiredConsignment(1, 110), Status::Conflict);
        require(upgraded.consignment(1).consignment->status == "listed",
                "Unverified listing was settled");
    });

    test("only trusted custody can be listed; request replay binds item, seller and price", [&] {
        Commerce commerce((root / "custody.sqlite").string());
        equal(commerce.listCustody("alice", "gem", 500, "list", 10).status, Status::NotFound);
        equal(commerce.recordCustody("gem", "alice", "diamond", "{tag:2}", "钻石", 10), Status::Ok);
        equal(commerce.recordCustody("gem", "alice", "diamond", "{tag:2}", "钻石", 11), Status::Ok);
        equal(commerce.recordCustody("gem", "alice", "diamond", "{tag:3}", "钻石", 11), Status::Conflict);
        equal(commerce.recordCustody("gem", "bob", "diamond", "{tag:2}", "钻石", 11), Status::Conflict);
        equal(commerce.listCustody("bob", "gem", 500, "list", 11).status, Status::NotFound);
        equal(commerce.listCustody("alice", "gem", 500, "list", 9).status, Status::Invalid);
        auto first = commerce.listCustody("alice", "gem", 500, "list", 11);
        equal(first.status, Status::Ok);
        auto replay = commerce.listCustody("alice", "gem", 500, "list", 12);
        equal(replay.status, Status::Ok);
        require(first.consignment->id == replay.consignment->id, "Duplicate listing");
        equal(commerce.listCustody("alice", "gem", 501, "list", 11).status, Status::Conflict);
        equal(commerce.listCustody("alice", "gem", 500, "other", 11).status, Status::Conflict);
        equal(commerce.recordCustody("gem2", "alice", "diamond", "{tag:4}", "钻石", 10), Status::Ok);
        equal(commerce.listCustody("alice", "gem2", 500, "list", 11).status, Status::Conflict);
        equal(commerce.listCustody("alice", "gem2", 500, "list2", 11).status, Status::Ok);
        equal(commerce.returnDueConsignments(11 + consignmentLifetimeMs, 1), Status::Ok);
        require(commerce.pendingDeliveries().size() == 1, "Sweep ignored limit");
        equal(commerce.returnDueConsignments(12 + consignmentLifetimeMs), Status::Ok);
        equal(commerce.returnDueConsignments(12 + consignmentLifetimeMs), Status::Ok);
        require(commerce.pendingDeliveries().size() == 2, "Sweep lost or duplicated a return");
    });

    test("timed verified consignments keep the original seller package and leave sale holds", [&] {
        const std::string world(32,'1'),other(32,'2'),seller(32,'3'),owner(32,'4');
        Commerce commerce((root/"isolated-consignment-expiry.sqlite").string());
        const auto list=[&](char tag,std::string_view source) {
            const auto id=std::string(32,tag),reference="native:"+id;
            equal(commerce.prepareNativeCustody(reference,seller,"minecraft:diamond","bds-le1:ab",
                "Diamond",2,4,10,source),Status::Ok);
            const auto plan=commerce.intakeAuditDetail(reference);
            equal(plan.status,Status::Ok);
            require(plan.sourceWorld==source,"Stored source world does not match");
            equal(commerce.reviewNativeCustody(reference,true,owner,id,11,"world-review-"+id,plan.attemptHash),
                  Status::Ok);
            const auto lot=commerce.listCustody(seller,reference,1500,id,12);
            equal(lot.status,Status::Ok);
            return lot.consignment->id;
        };
        const auto held=list('5',world),ready=list('6',world),foreign=list('7',other),old=list('8',"");
        equal(commerce.settle("buyer","original","buy:"+std::to_string(held),"original terms",13,
            [](std::int64_t){return Payment::Unknown;}),Status::Busy);
        const auto due=12+consignmentLifetimeMs;
        ConsignmentExpiryCursor cursor{};
        equal(commerce.returnVerifiedNativeConsignments(due-1,world,cursor),Status::Ok);
        require(commerce.pendingDeliveries().empty(),"Returned early");
        equal(commerce.returnVerifiedNativeConsignments(due,world,cursor),Status::Ok);
        equal(commerce.returnVerifiedNativeConsignments(due+1,world,cursor),Status::Ok);
        const auto parcels=commerce.pendingDeliveries();
        require(parcels.size()==1&&parcels[0].playerUuid==seller&&parcels[0].nbt=="bds-le1:ab"&&
                parcels[0].source=="consignment:"+std::to_string(ready),"Wrong or duplicate original parcel");
        for(const auto id:{held,foreign,old})
            require(commerce.consignment(id).consignment->status=="listed","Unsafe return");
    });

    test("consignment shelf shows verified available items and mine isolates history", [&] {
        Commerce commerce((root / "market-shelf.sqlite").string());
        const auto jade = listFixture(commerce,"seller","minecraft:emerald","{fixture:a}","玉石",500,10);
        const auto iron = listFixture(commerce,"other","minecraft:iron_ingot","{fixture:b}","铁锭",600,11);
        equal(jade.status,Status::Ok); equal(iron.status,Status::Ok);
        auto page = commerce.marketListings("","",12);
        equal(page.status,Status::Ok);
        require(page.rows.size()==2 && page.rows[0].id==iron.consignment->id,
                "Verified shelf order is wrong");
        page=commerce.marketListings("EMERALD","",12);
        require(page.rows.size()==1 && page.rows[0].displayName=="玉石","Item ID filter failed");
        require(commerce.marketListings("玉","",12).rows.size()==1,"UTF-8 name filter failed");
        require(commerce.marketListings("%","",12).rows.empty(),"Filter treated input as a wildcard");
        equal(commerce.cancelConsignment(iron.consignment->id,"other",12),Status::Ok);
        require(commerce.marketListings("","",12).rows.size()==1,"Cancelled item remained listed");
        page=commerce.marketListings("","other",12);
        require(page.rows.size()==1 && page.rows[0].id==iron.consignment->id &&
                page.rows[0].state=="cancelled","Private history returned another seller's item");
        page=commerce.marketListings("","seller",10+consignmentLifetimeMs);
        require(page.rows.size()==1 && page.rows[0].state=="return-due","Due return still advertised");
        require(commerce.marketListings("","",10+consignmentLifetimeMs).rows.empty(),
                "Expired parcel is still public");
    });

    test("consumer commits before ACK, deduplicates after restart and never grants inventory", [&] {
        const auto file = (root / "consumer-events.sqlite").string();
        const std::string a(32, 'a'), b(32, 'b');
        {
            Commerce commerce(file);
            equal(commerce.recordCoreEvent(1, a, 20), Status::Ok);
            equal(commerce.recordCoreEvent(0, a, 20), Status::Invalid);
            equal(commerce.recordCoreEvent(2, std::string(32, '0'), 20), Status::Invalid);
            equal(commerce.settle("alice", "charge", "sale", "1", 20, [&](auto t) {
                equal(commerce.recordCoreEvent(2, a, t), Status::Busy);
                return Payment::Rejected;
            }), Status::Conflict);
        }
        Commerce reopened(file);
        equal(reopened.recordCoreEvent(1, a, 30), Status::Ok);
        equal(reopened.recordCoreEvent(1, b, 30), Status::Conflict);
        equal(reopened.recordCoreEvent(2, b, 30), Status::Ok);
        equal(reopened.createDelivery("alice", "gem", "{}", "outbox:1", 30).status, Status::Invalid);
        equal(reopened.createDelivery("alice", "gem", "{}", "consignment:1", 30).status, Status::Invalid);
        require(reopened.pendingDeliveries().empty(), "Asset notification created inventory");
    });

    test("interrupted handoff requires attempt-scoped, idempotent manual review", [&] {
        const auto file = (root / "crash-recovery.sqlite").string();
        {
            Commerce commerce(file);
            equal(commerce.createDelivery("alice", "item", "{tag:2}", "fixture:2", 10).status,
                  Status::Ok);
            equal(commerce.beginDelivery(1, 20), Status::Ok);
        }
        Commerce commerce(file);
        equal(commerce.recoverInterruptedDeliveries(21), Status::Ok);
        equal(commerce.recoverInterruptedDeliveries(22), Status::Ok);
        require(commerce.reconcilingDeliveries().size() == 1 && commerce.pendingDeliveries().empty(),
                "Crash must not cause automatic reissue");
        equal(commerce.beginDelivery(1, 23), Status::Conflict);
        equal(commerce.reviewDelivery(1, 2, DeliveryReview::Delivered, "owner", "a", 24),
              Status::Conflict);
        equal(commerce.reviewDelivery(1, 1, DeliveryReview::NotDelivered, "owner", "a", 24),
              Status::Ok);
        equal(commerce.beginDelivery(1, 25), Status::Ok);
        equal(commerce.failDelivery(1, "uncertain", 26), Status::Ok);
        equal(commerce.reviewDelivery(1, 1, DeliveryReview::NotDelivered, "owner", "a", 27),
              Status::Ok);
        equal(commerce.reviewDelivery(1, 1, DeliveryReview::Delivered, "owner", "a", 27),
              Status::Conflict);
        equal(commerce.reviewDelivery(1, 1, DeliveryReview::NotDelivered, "owner", "b", 27),
              Status::Conflict);
        require(commerce.pendingDeliveries().empty(), "Stale review requeued a later attempt");
        equal(commerce.reviewDelivery(1, 2, DeliveryReview::Delivered, "owner", "b", 28),
              Status::Ok);
        require(commerce.delivery(1).delivery->status == "delivered", "Review lost");
        equal(commerce.beginDelivery(1, 29), Status::Conflict);
    });

    test("delivery lifecycle delivers after begin and complete", [&] {
        Commerce commerce((root / "delivery-lifecycle.sqlite").string());
        auto r = commerce.createDelivery("alice", "minecraft:diamond", "{tag:1}", "fixture:1",
                                         1000000);
        equal(r.status, Status::Ok);
        require(r.delivery->status == "pending", "Wrong initial status");
        const auto id = r.delivery->id;
        equal(commerce.beginDelivery(id, 1000000), Status::Ok);
        auto delivering = commerce.delivery(id).delivery;
        require(delivering->status == "delivering" && delivering->attemptCount == 1,
                "Not delivering");
        equal(commerce.completeDelivery(id, 1000000), Status::Ok);
        require(commerce.delivery(id).delivery->status == "delivered", "Not delivered");
        equal(commerce.completeDelivery(id, 1000000), Status::Conflict);
    });

    test("delivery failure stops auto-retry until reconciliation", [&] {
        Commerce commerce((root / "delivery-reconcile.sqlite").string());
        auto r = commerce.createDelivery("alice", "minecraft:diamond", "{tag:1}", "fixture:1",
                                         1000000);
        const auto id = r.delivery->id;
        equal(commerce.beginDelivery(id, 1000000), Status::Ok);
        equal(commerce.failDelivery(id, "inventory full", 1000000), Status::Ok);
        auto reconciling = commerce.delivery(id).delivery;
        require(reconciling->status == "reconciling", "Not reconciling");
        require(reconciling->lastError == "inventory full", "Error lost");
        require(commerce.pendingDeliveries().empty(), "Reconciling should not be pending");
        require(commerce.reconcilingDeliveries().size() == 1, "Reconciling not listed");
        equal(commerce.reviewDelivery(id, 1, DeliveryReview::NotDelivered,
                                      "owner", "review-1", 1000000), Status::Ok);
        require(commerce.delivery(id).delivery->status == "pending",
                "Not pending after reconcile");
        equal(commerce.beginDelivery(id, 1000000), Status::Ok);
        equal(commerce.completeDelivery(id, 1000000), Status::Ok);
    });

    test("delivery preserves item NBT across restart", [&] {
        std::int64_t id{};
        {
            Commerce commerce((root / "delivery-restart.sqlite").string());
            auto r = commerce.createDelivery("alice", "minecraft:diamond", "{tag:1}",
                                             "fixture:1", 1000000);
            id = r.delivery->id;
            equal(commerce.beginDelivery(id, 1000000), Status::Ok);
            equal(commerce.failDelivery(id, "crash", 1000000), Status::Ok);
        }
        Commerce commerce((root / "delivery-restart.sqlite").string());
        auto d = commerce.delivery(id).delivery;
        require(d->item == "minecraft:diamond" && d->nbt == "{tag:1}" &&
                    d->status == "reconciling",
                "Delivery state lost on restart");
    });

    test("private order history separates committed, rejected and unknown original payments", [&] {
        const auto file=(root/"inbox-orders.sqlite").string();
        const std::string digest(64,'a'), receipt(32,'b'), refusal(32,'c');
        std::int64_t paidId{}, refusedId{}, parcel{};
        {
            Commerce c(file);
            equal(c.reviewSystemMarket(digest,true,"owner","audit-1","recipe-test",100),Status::Ok);
            const auto p=c.quoteSystemOrder("alice","minecraft:bread",1,120,110,digest);
            const auto r=c.quoteSystemOrder("alice","minecraft:bread",2,240,111,digest);
            require(p.order&&r.order,"Missing test quotes");
            paidId=p.order->id;refusedId=r.order->id;
            const auto state=[&](std::int64_t id,std::int64_t at=120) {
                const auto page=c.personalInbox("alice",InboxKind::MarketOrders,0,at,digest);
                equal(page.status,Status::Ok);
                for(const auto& row:page.rows)if(row.id==id)return row.state;
                throw std::runtime_error("Missing original order");
            };
            require(state(paidId)=="quoted"&&state(paidId,60110)=="expired","Quote/expiry mismatch");
            for(const auto* original:{&*p.order,&*r.order}){
                const auto key="market:"+std::to_string(original->id);
                equal(c.settle("alice",key,key,original->item+" "+std::to_string(original->quantity)+" "+
                    std::to_string(original->totalMinor),120,[](auto){return Payment::Unknown;}),Status::Busy);
                require(state(original->id)=="payment-review","Unknown debit shown as paid");
            }
            auto held=c.recoverPaidSystemOrder("alice",*p.order,receipt,130);
            auto denied=c.closeRejectedSystemOrder("alice",*r.order,refusal,MarketRejection::Denied,130);
            require(held.status==Status::Ok&&!held.deliveryId&&denied.status==Status::Ok&&!denied.closed,
                    "Original receipts not held for approval");
            require(state(paidId)=="paid-awaiting-parcel"&&state(refusedId)=="rejected-review",
                    "Receipt-backed outcomes collapsed");
            require(c.personalInbox("bob",InboxKind::MarketOrders,0,130,digest).rows.empty(),"Other buyer visible");
            require(c.personalInbox("alice",InboxKind::Parcels,0,130,digest).rows.empty(),"Read created parcel");
            equal(c.approveSystemOrderDisposition(paidId,receipt,MarketDisposition::PaidRecovery,"owner","case-1",140),Status::Ok);
            equal(c.approveSystemOrderDisposition(refusedId,refusal,MarketDisposition::RejectedClosure,"owner","case-2",140),Status::Ok);
            held=c.recoverPaidSystemOrder("alice",*p.order,receipt,150);
            require(held.status==Status::Ok&&held.deliveryId>0,"Original parcel missing");parcel=held.deliveryId;
            require(c.closeRejectedSystemOrder("alice",*r.order,refusal,MarketRejection::Denied,150).closed,"Rejected not closed");
            require(state(paidId)=="available"&&state(refusedId)=="rejected-closed","Final state mismatch");
            equal(c.prepareNativeCustody("native:"+std::string(32,'1'),"alice","minecraft:bread","bds-le1:ab",
                 "bread",0,1,160),Status::Ok);
            require(state(paidId)=="inventory-review","Conflicting outstanding inventory action ignored");
            const auto inbox=c.personalInbox("alice",InboxKind::Parcels,0,160,digest);
            require(inbox.rows.size()==1&&inbox.rows[0].id==parcel&&inbox.rows[0].state=="inventory-review",
                    "Order and parcel disagree about readiness");
        }
        Commerce reopened(file);
        const auto rows=reopened.personalInbox("alice",InboxKind::MarketOrders,0,190,digest);
        require(rows.rows.size()==2&&rows.rows[0].id==refusedId&&rows.rows[0].state=="rejected-closed"&&
                rows.rows[1].id==paidId&&rows.rows[1].parcelId==parcel,"Restart lost original states");
        require(reopened.personalInbox("bob",InboxKind::Parcels,0,190,digest).rows.empty(),"Other buyer parcel visible");
    });

    test("starter batch stages exact disjoint originals atomically and remains pending after restart", [&] {
        const auto file=(root/"starter-batch.sqlite").string();
        std::array<StarterItemKey,4> keys{};
        std::array<ParcelSlotPlan,4> plans{};
        const auto before=detail::sha256(parcelEmptySlotCanonical);
        {
            Commerce c(file);
            for(std::size_t i=0;i<keys.size();++i) {
                keys[i]={std::string(32,'a'),std::string(32,'b'),std::string(32,'c'),
                         static_cast<std::int64_t>(i+1),0};
                const auto row=c.reserveStarterItem(keys[i],100);
                require(row.delivery.has_value(),"Starter original missing");
                keys[i].originalId=row.delivery->id;
                plans[i]={static_cast<std::int64_t>(i),before,detail::sha256("expected-"+std::to_string(i))};
            }
            const auto untouched=c.starterBatchState(keys);
            equal(untouched.status,Status::Ok);
            require(untouched.ready==15&&untouched.saved==0&&untouched.unknown==0,"Ready state mismatch");
            auto stale=keys;stale[1].claim=std::string(32,'d');
            equal(c.starterBatchState(stale).status,Status::Invalid);
            auto duplicate=plans;duplicate[1].slot=duplicate[0].slot;
            equal(c.stageStarterBatch(keys,15,duplicate,110),Status::Invalid);
            equal(c.stageStarterBatch(keys,7,plans,110),Status::Conflict);
            require(c.starterBatchState(keys).ready==15,"Invalid preflight changed originals");
            equal(c.stageStarterBatch(keys,15,plans,120),Status::Ok);
            const auto staged=c.starterBatchState(keys);
            equal(staged.status,Status::Ok);
            require(staged.unknown==15&&staged.ready==0&&staged.saved==0,"Live reservation counted as saved");
            equal(c.stageStarterBatch(keys,15,plans,130),Status::Conflict);
            for(const auto& k:keys) {
                const auto row=c.delivery(k.originalId);
                require(row.delivery&&row.delivery->attemptCount==1&&row.delivery->status=="reconciling","Original not staged exactly once");
            }
            equal(c.prepareNativeCustody("native:"+std::string(32,'d'),keys[0].player,"minecraft:bread","bds-le1:ab","bread",0,1,135),Status::Busy);
            equal(c.prepareNativeCustody("native:"+std::string(32,'e'),std::string(32,'e'),"minecraft:bread","bds-le1:ab","bread",0,1,135),Status::Ok);
        }
        Commerce reopened(file);
        equal(reopened.recoverInterruptedDeliveries(140),Status::Ok);
        const auto durable=reopened.starterBatchState(keys);
        equal(durable.status,Status::Ok);
        require(durable.unknown==15&&durable.saved==0&&durable.ready==0,"Restart inferred durable delivery");
        equal(reopened.stageStarterBatch(keys,15,plans,150),Status::Conflict);
        for(std::size_t i=0;i<keys.size();++i) {
            const auto audit=reopened.parcelAuditDetail(keys[i].originalId,1);
            equal(audit.status,Status::Ok);
            require(audit.slot==plans[i].slot&&audit.beforeHash==before&&audit.afterHash==plans[i].afterHash,"Review plan lost");
            const auto decision=i==3?DeliveryReview::NotDelivered:DeliveryReview::Delivered;
            equal(reopened.reviewDelivery(keys[i].originalId,1,decision,"owner","review-"+std::to_string(i),
                160+static_cast<std::int64_t>(i),"synthetic-save-"+std::to_string(i),audit.attemptHash),Status::Ok);
        }
        const auto reviewed=reopened.starterBatchState(keys);
        equal(reviewed.status,Status::Ok);
        require(reviewed.saved==7&&reviewed.reviewedMissing==8&&reviewed.unknown==0&&reviewed.ready==0,
                "Reviewed missing item or saved evidence misclassified");
        equal(reopened.stageStarterBatch(keys,8,plans,180),Status::Conflict);
    });

    test("system market reads an audited snapshot and quotes only configured supplies", [] {
        SystemMarket market;
        require(!market.quote("minecraft:bread", 1), "An empty market must not set default prices");
        std::istringstream config("# prices are minor units per item\r\n"
            "minecraft:bread 120 100 0\r\n"
            "minecraft:iron_ingot 800 700 660 # checked crafting/recycling floor\r\n");
        require(market.load(config), "Valid catalog refused");
        require(market.quote("minecraft:bread", 4).totalMinor == 480, "Wrong bread total");
        require(market.quote("minecraft:iron_ingot", 64).totalMinor == 51200, "Wrong iron total");
        require(!market.quote("minecraft:iron_ingot", 0) && !market.quote("minecraft:iron_ingot", 65),
                "Quantity outside the allowed range");
        require(!market.quote("minecraft:paper", 1), "Unpriced item was advertised");
    });

    test("system market rejects partial, duplicate, nonnumeric, and unverified pricing", [] {
        for (const auto* invalid : {
                "minecraft:bread 120 100 0\nminecraft:diamond 900 800 500\n",
                "minecraft:bread 100 100 0\n",
                "minecraft:iron_ingot 625 600 0\n",
                "minecraft:oak_log 95 90 150\n",
                "minecraft:bread 120 0 0\n",
                "minecraft:iron_ingot 800 700 624\n",
                "minecraft:bread 1000001 100 0\n",
                "minecraft:bread 120 100 -1\n",
                "minecraft:bread 120 100 0\nminecraft:bread 150 100 0\n",
                "minecraft:bread 120x 100 0\n",
                "minecraft:bread 120 100\n"}) {
            SystemMarket market;
            std::istringstream first("minecraft:bread 120 100 0");
            require(market.load(first), "Test precondition failed");
            std::istringstream bad(invalid);
            require(!market.load(bad), "Invalid or unverified catalog accepted");
            require(!market.quote("minecraft:bread", 1), "Partial or stale catalog remained open");
        }
        SystemMarket market;
        std::istringstream overflow("minecraft:bread " +
            std::to_string(std::numeric_limits<std::int64_t>::max()) + " 100 0");
        require(!market.load(overflow), "A stack would overflow the price type");
    });

    std::cout << "Commerce Domain: " << groups
              << " groups passed; no Core, BDS or player validation performed.\n";
    return 0;
}
