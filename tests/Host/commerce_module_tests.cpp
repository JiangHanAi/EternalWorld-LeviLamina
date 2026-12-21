#include "Host.hpp"
#include "EternalSDK/Core/native_ingress_abi.h"
#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <sqlite3.h>
#include <vector>

// REAL_DLL: actual validation Core and Commerce DLLs + actual Host; identities are SYNTHETIC.
namespace {
using eternal::host::Host;
void require(bool condition, const std::string &message) {
    if (!condition)
        throw std::runtime_error(message);
}
EcUtf8View view(std::string_view value) {
    return {value.data(), static_cast<uint32_t>(value.size()), 0};
}
std::string hex128(EcId128 value) {
    static constexpr char digits[] = "0123456789abcdef";
    std::string out(32, '0');
    for (int i = 0; i < 16; ++i) {
        out[i] = digits[(value.high >> ((15 - i) * 4)) & 15];
        out[16 + i] = digits[(value.low >> ((15 - i) * 4)) & 15];
    }
    return out;
}
struct Scratch {
    std::filesystem::path path;
    explicit Scratch()
        : path(std::filesystem::absolute("artifacts") /
               ("commerce-module-" +
                std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()))) {}
    ~Scratch() {
        std::error_code error;
        std::filesystem::remove_all(path, error);
    }
};
struct Running {
    std::unique_ptr<Host> host;
    const EcNativeIngressApi *native{};
    uint64_t serial{};
    EcNativePlayerIdentity owner{};
    EcNativePlayerIdentity recipient{};
    EcPlayerId ownerId{}, recipientId{};

    EcNativePlayerIdentity identity(unsigned char marker, uint64_t xuid, const char *name) {
        EcNativePlayerIdentity value{};
        value.struct_size = sizeof(value);
        value.struct_version = EC_NATIVE_INGRESS_STRUCT_VERSION;
        value.trusted_uuid.bytes[0] = marker;
        value.trusted_uuid.bytes[15] = 1;
        value.client_uuid = value.trusted_uuid;
        value.trusted_xuid = xuid;
        value.display_name = view(name);
        value.is_fully_authenticated = 1;
        return value;
    }
    EcNativeJoinResult authenticate(const EcNativePlayerIdentity &who) {
        EcNativeJoinResult joined{sizeof(joined), EC_NATIVE_INGRESS_STRUCT_VERSION};
        require(native->authenticated_player(native->bridge_nonce, &who, &joined) == EC_OK,
                "Synthetic identity rejected");
        return joined;
    }
    std::string command(const EcNativePlayerIdentity &who, std::string_view text,
                        bool expectSuccess = true, EcId128 requestId = {}) {
        EcNativeCommandRequest request{};
        request.struct_size = sizeof(request);
        request.struct_version = EC_NATIVE_INGRESS_STRUCT_VERSION;
        request.request_id = {++serial,
                              static_cast<uint64_t>(
                                  std::chrono::steady_clock::now().time_since_epoch().count())};
        request.origin = EC_NATIVE_ORIGIN_PLAYER;
        if (requestId.high || requestId.low)
            request.request_id = requestId;
        request.player = who;
        request.command_text = view(text);
        std::array<char, 16384> output{};
        EcUtf8Buffer buffer{output.data(), static_cast<uint32_t>(output.size()), 0};
        EcNativeReply reply{sizeof(reply), EC_NATIVE_INGRESS_STRUCT_VERSION};
        auto guard = host->guardTrustedDispatch();
        require(static_cast<bool>(guard), "Controller dispatch guard missing");
        const auto status =
            native->native_command(native->bridge_nonce, &request, &reply, &buffer);
        require((status == EC_OK && reply.result == EC_OK) == expectSuccess,
                "Unexpected command result: " + std::string(output.data()));
        return std::string(output.data());
    }
    void notice() {
        EcPhase2OutboxNotice hint{sizeof(hint), EC_PHASE2_STRUCT_VERSION, 0, native->instance_epoch,
                                  0};
        EmEvent event{sizeof(event), EM_STRUCT_VERSION, {"core.outbox.changed", 19, 0}, &hint,
                      sizeof(hint), EC_PHASE2_STRUCT_VERSION, 0};
        require(host->publishEvent(event) == EM_OK, "Formal EventBus publish failed");
    }

    explicit Running(const std::filesystem::path &root) {
        host = std::make_unique<Host>();
        std::vector<eternal::host::Candidate> candidates;
        std::string error;
        require(Host::discover(root,
                               {{"core", "modules/JiangHuWorldCore.dll", true, true},
                                {"commerce", "modules/EternalCommerceValidation.dll", true, true}},
                               candidates, error),
                error);
        require(host->load(candidates, error) && host->enable(error), error);
        EmServiceRequest request{sizeof(request), EM_STRUCT_VERSION,
                                 {EC_NATIVE_INGRESS_SERVICE_ID,
                                  sizeof(EC_NATIVE_INGRESS_SERVICE_ID) - 1, 0},
                                 1, 0, 0, 0};
        EmServiceReference reference{sizeof(reference), EM_STRUCT_VERSION};
        require(host->queryService(request, reference) == EM_OK,
                "Trusted test controller ingress missing");
        native = static_cast<const EcNativeIngressApi *>(reference.table);
        owner = identity(0xaa, 1000, "SyntheticOwner");
        recipient = identity(0xbb, 1001, "SyntheticRecipient");
        ownerId = authenticate(owner).player_id;
        recipientId = authenticate(recipient).player_id;
    }
    ~Running() {
        if (host) {
            std::string error;
            host->shutdown(error);
            host.reset();
        }
    }
};
void prepare(const std::filesystem::path &root, const std::filesystem::path &core,
             const std::filesystem::path &commerce) {
    std::filesystem::create_directories(root / "modules");
    std::filesystem::create_directories(root / "config/core");
    std::filesystem::copy_file(core, root / "modules/JiangHuWorldCore.dll");
    std::filesystem::copy_file(commerce, root / "modules/EternalCommerceValidation.dll");
    std::ofstream config(root / "config/core/core.json");
    config << R"({"ownerXuid":"1000","developmentValidation":true,"validatedAssets":false,"moduleCapabilities":{"core":["core.player.read.v1","core.permission.check.v1","core.transaction.money.v1","core.transaction.reputation.v1","core.audit.write.v1","core.events.v1"],"commerce":["core.player.read.v1","core.permission.check.v1","core.transaction.money.v1","core.transaction.reputation.v1","core.audit.write.v1","core.events.v1"]}})";
    require(static_cast<bool>(config), "Synthetic config failed");
}
int groups{};
void pass(const char *label) {
    ++groups;
    std::cout << "PASS " << label << '\n';
}
std::int64_t scalar(const std::filesystem::path &path, const char *sql) {
    const auto filename = path.u8string();
    sqlite3 *database{};
    require(sqlite3_open_v2(reinterpret_cast<const char *>(filename.c_str()), &database,
                            SQLITE_OPEN_READONLY, nullptr) == SQLITE_OK,
            "Test database not readable");
    sqlite3_stmt *statement{};
    const auto code = sqlite3_prepare_v2(database, sql, -1, &statement, nullptr);
    const bool good = code == SQLITE_OK && sqlite3_step(statement) == SQLITE_ROW &&
                      sqlite3_column_type(statement, 0) == SQLITE_INTEGER;
    const auto result = good ? sqlite3_column_int64(statement, 0) : -1;
    sqlite3_finalize(statement);
    sqlite3_close(database);
    require(good, std::string("Query failed: ") + sql);
    return result;
}
void marketQuoteTests(const std::filesystem::path &core, const std::filesystem::path &commerce) {
    Scratch scratch;
    prepare(scratch.path, core, commerce);
    const auto directory = scratch.path / "data/commerce";
    std::filesystem::create_directories(directory);
    {
        std::ofstream config(directory / "market-prices.txt");
        config << "minecraft:bread 120 100 0\n";
        require(static_cast<bool>(config), "Synthetic market data could not be written");
    }
    Running run(scratch.path);
    const auto accounts = scratch.path / "data/core/core.sqlite3";
    const auto before = scalar(accounts, "SELECT coalesce(sum(balance),0) FROM accounts");
    const auto transferPreview = run.command(run.recipient, "invoke commerce transfer-quote 110000");
    require(transferPreview.find("手续费 500") != std::string::npos &&
            transferPreview.find("到账 109500") != std::string::npos,
            "Transfer preview did not include the verified fee and net");
    // Synthetic approval fixture, never an attestation about the real world recipes.
    const auto audit=run.command(run.owner,"invoke commerce market audit");
    constexpr std::string_view marker="SHA-256：";
    const auto start=audit.find(marker);
    require(start!=std::string::npos&&audit.size()>=start+marker.size()+64,"Missing candidate fingerprint");
    const auto digest=audit.substr(start+marker.size(),64);
    run.command(run.owner,"invoke commerce market approve "+digest+" fixture.recipes-1");
    const auto catalog = run.command(run.recipient, "invoke commerce market");
    require(catalog.find("minecraft:bread 120") != std::string::npos &&
            catalog.find("minecraft:iron_ingot") == std::string::npos,
            "Only audited catalog items should appear");
    const auto quote = run.command(run.recipient, "invoke commerce market minecraft:bread 8");
    require(quote.find("960") != std::string::npos && quote.find("未扣款") != std::string::npos,
            "Quotation mismatch or incomplete read-only status");
    run.command(run.recipient,"invoke commerce market minecraft:bread 65",false);
    run.command(run.recipient,"invoke commerce market minecraft:diamond 1",false);
    require(scalar(accounts, "SELECT coalesce(sum(balance),0) FROM accounts") == before,
            "A quotation modified a Core balance");
    const auto db = scratch.path / "data/commerce/commerce.sqlite3";
    require(scalar(db,"SELECT count(*) FROM transfers") == 0 &&
            scalar(db,"SELECT count(*) FROM transfer_allowance") == 0,
            "Transfer preview modified tax quota or created a payment");
    require(scalar(db, "SELECT count(*) FROM delivery_requests") == 0,
            "A quotation created an item delivery");
    pass("REAL_DLL Market and transfer previews do not debit, consume quota or create deliveries");
}
// Synthetic test database only. This simulates the trusted inventory adapter;
// no player command can manufacture a custody receipt in the shipping module.
void writeCommerceFixture(const std::filesystem::path &path, const std::string &sql) {
    const auto filename = path.u8string();
    sqlite3 *database{};
    require(sqlite3_open_v2(reinterpret_cast<const char *>(filename.c_str()), &database,
                            SQLITE_OPEN_READWRITE, nullptr) == SQLITE_OK,
            "Could not open synthetic Commerce fixture");
    const auto result = sqlite3_exec(database, sql.c_str(), nullptr, nullptr, nullptr);
    sqlite3_close(database);
    require(result == SQLITE_OK, "Could not prepare synthetic Commerce fixture");
}
std::string custodyListing(Running &run, const std::filesystem::path &db) {
    run.command(run.owner, "invoke commerce list diamond 5000", false);
    writeCommerceFixture(db,
        "INSERT INTO consignment_custody(reference,sellerUuid,item,nbt,displayName,receivedAtMs) "
        "VALUES('gem-1','" + hex128(run.ownerId) + "','minecraft:diamond','{tag:2}','钻石',1)");
    run.command(run.recipient, "invoke commerce list gem-1 5000", false);
    const EcId128 request{111, 911};
    const auto listing = run.command(run.owner, "invoke commerce list gem-1 5000", true, request);
    require(run.command(run.owner, "invoke commerce list gem-1 5000", true, request) == listing,
            "Custody replay produced a new listing");
    run.command(run.owner, "invoke commerce list gem-1 5001", false, request);
    const auto shelf = run.command(run.recipient, "invoke commerce stalls search 钻");
    require(shelf.find("钻石") != std::string::npos &&
            shelf.find("gem-1") == std::string::npos && shelf.find("{tag:2}") == std::string::npos,
            "Public shelf must show the item but never its custody reference or NBT");
    const auto privateShelf = run.command(run.recipient, "invoke commerce stalls mine");
    require(privateShelf.find("钻石") == std::string::npos,
            "Buyer received another seller's private listing history");
    return listing;
}
void settlementTests(const std::filesystem::path &core, const std::filesystem::path &commerce) {
    Scratch scratch;
    prepare(scratch.path, core, commerce);
    Running run(scratch.path);
    const auto db = scratch.path / "data/commerce/commerce.sqlite3";
    const auto accounts = scratch.path / "data/core/core.sqlite3";
    const auto transfer = "invoke commerce transfer " + hex128(run.recipientId) + " 100000";
    const auto buy = "invoke commerce buy " + custodyListing(run, db);
    run.command(run.recipient, buy, false);
    const bool listed = scalar(db, "SELECT count(*) FROM consignments WHERE status='listed'") == 1 &&
                        scalar(db, "SELECT count(*) FROM delivery_requests") == 0;
    run.command(run.owner, "invoke commerce gift 1000 3", false);
    const bool closed = scalar(accounts, "SELECT count(*) FROM coin_gift_escrow") == 0;
    run.command(run.owner, transfer, false);
    const bool exempt = scalar(db, "SELECT coalesce(sum(exemptUsedMinor),0) FROM transfer_allowance") == 0 &&
                        scalar(db, "SELECT count(*) FROM transfers") == 0;
    run.command(run.owner, "asset self money 200000 settlement-seed settlement-seed");
    const auto bankQuote=run.command(run.owner,"invoke commerce transfer-quote ui 100000");
    require(bankQuote=="bank-v1 100000 0","Exact bank confirmation quote mismatch");
    const auto send="invoke commerce transfer confirm "+hex128(run.recipientId)+" 100000 0";
    const EcId128 first{101, 901};
    run.command(run.owner, send, true, first);
    const bool firstFree = scalar(db, "SELECT taxMinor FROM transfers ORDER BY id DESC LIMIT 1") == 0;
    run.command(run.owner, send, true, first);
    const auto stale=run.command(run.owner,send,false);
    require(stale.find("未付款")!=std::string::npos &&
            scalar(db,"SELECT count(*) FROM transfers")==1 &&
            scalar(accounts,"SELECT max(balance) FROM accounts WHERE asset='coin'")==100000,
            "Fee drift must not consume new quota or send money");
    run.command(run.owner, transfer);
    const bool taxed = scalar(accounts, "SELECT min(balance) FROM accounts WHERE asset='coin'") == 0 &&
                       scalar(accounts, "SELECT max(balance) FROM accounts WHERE asset='coin'") == 198000 &&
                       scalar(db, "SELECT count(*) FROM transfers") == 2 &&
                       scalar(db, "SELECT sum(taxMinor) FROM transfers") == 2000;
    const auto leaders=run.command(run.recipient,"invoke commerce rich-list");
    require(leaders.find("1. SyntheticRecipient")!=std::string::npos &&
            leaders.find("2. SyntheticOwner")!=std::string::npos &&
            leaders.find("1980")==std::string::npos && leaders.find(hex128(run.recipientId))==std::string::npos,
            "Public names only, ordered by coin");
    const auto entries=run.command(run.recipient,"invoke commerce ledger");
    require(entries.find("+980.00")<entries.find("+1000.00") &&
            entries.find("+1000.00")!=std::string::npos && entries.find("1980.00")!=std::string::npos &&
            entries.find("SyntheticOwner")==std::string::npos && entries.find("settlement-seed")==std::string::npos,
            "Personal ledger must contain only recipient credits in reverse order");
    run.command(run.owner,"invoke commerce ledger "+hex128(run.recipientId),false);
    run.command(run.owner,"invoke commerce rich-list 100",false);
    pass("REAL_DLL Public name ranking and owner-isolated private coin entries");
    std::cout << "Settlement checks: listed=" << listed << " giftClosed=" << closed
              << " allowanceIntact=" << exempt << " firstFree=" << firstFree << " taxed=" << taxed << '\n';
    require(listed, "Unpaid consignment sold or delivery created");
    require(closed, "Unpaid gift left open");
    require(exempt && firstFree, "Unpaid transfer consumed allowance");
    require(taxed, "Gross debit, net credit, tax or replay mismatch");
    pass("REAL_DLL Failed transfer preserves allowance; successful replay uses it once");
    pass("REAL_DLL Taxed transfer debits gross and credits net");
    run.command(run.recipient, buy);
    run.command(run.recipient, buy, false);
    require(scalar(db, "SELECT count(*) FROM consignments WHERE status='sold'") == 1 &&
            scalar(db, "SELECT count(*) FROM delivery_requests WHERE source='consignment:1' AND nbt='{tag:2}'") == 1 &&
            scalar(accounts, "SELECT min(balance) FROM accounts WHERE asset='coin'") == 4750,
            "Funded retry did not settle exactly once");
    pass("REAL_DLL Failed purchase remains listed and can be bought once after funding");
    const EcId128 gift{102, 902};
    constexpr std::string_view label="Commerce gift accepted ";
    const auto sent=run.command(run.recipient, "invoke commerce gift 1000 3", true, gift);
    require(sent.starts_with(label) && sent.size()==label.size()+32,"Gift identifier invalid");
    require(run.command(run.recipient, "invoke commerce gift 1000 3", true, gift)==sent,
            "Gift debit returned a different receipt");
    run.command(run.recipient, "invoke commerce gift 1001 3", false, gift);
    require(scalar(accounts, "SELECT count(*) FROM coin_gift_escrow WHERE remaining=3") == 1 &&
            scalar(db, "SELECT count(*) FROM gift_receipts") == 0,
            "New player-funded gift must use Core escrow exclusively");
    const auto credit = "invoke commerce gift-claim " + sent.substr(label.size());
    const auto prior = scalar(accounts, "SELECT sum(balance) FROM accounts WHERE asset='coin'");
    const EcId128 payout{104, 904};
    constexpr std::string_view claimPrefix="伴礼入账：1000（最小货币单位），回执 ";
    const auto credited=run.command(run.owner, credit, true, payout);
    require(credited.starts_with(claimPrefix) && credited.size()==claimPrefix.size()+32,
            "Gift credit receipt unavailable");
    const auto receipt=credited.substr(claimPrefix.size());
    require(receipt.find_first_not_of("0123456789abcdef")==std::string::npos,
            "Gift credit receipt is not a canonical ID");
    require(run.command(run.owner,credit,true,payout)==credited,
            "Gift claim replay returned a different receipt");
    run.command(run.owner,credit,false);
    const auto recover="invoke commerce gift-claim recover "+sent.substr(label.size());
    require(run.command(run.owner,recover)=="已核验原伴礼入账：1000（最小货币单位），回执 "+receipt+"。未再次入账。",
            "Gift recovery did not return the exact original receipt");
    run.command(run.recipient,recover,false);
    require(scalar(accounts, "SELECT sum(balance) FROM accounts WHERE asset='coin'") == prior + 1000 &&
            scalar(accounts, "SELECT count(*) FROM coin_gift_escrow WHERE remaining=2") == 1 &&
            scalar(accounts, "SELECT count(*) FROM coin_gift_claims") == 1,
            "Wrong gift beneficiary or duplicate credit");
    pass("REAL_DLL Ordinary player funds self-only gift; authenticated claim credits exactly once");
    auto quote=run.command(run.recipient,"invoke commerce acquire minecraft:iron_ingot 8");
    const auto sep=quote.find(' ');
    require(sep!=std::string::npos && quote.substr(sep+1)=="3500 open","Wrong server quote");
    const auto approve="invoke commerce acquire-approve "+quote.substr(0,sep)+" items-received";
    run.command(run.recipient,approve,false);
    const auto before=scalar(accounts,"SELECT sum(balance) FROM accounts WHERE asset='coin'");
    const EcId128 approval{103,903};
    constexpr std::string_view salePrefix="收购已结算，Core 回执 ";
    constexpr std::string_view saleSuffix="；不会重复支付。";
    const auto paid=run.command(run.owner,approve,true,approval);
    require(paid.starts_with(salePrefix) && paid.ends_with(saleSuffix) &&
            paid.size()==salePrefix.size()+32+saleSuffix.size() &&
            paid.substr(salePrefix.size(),32).find_first_not_of("0123456789abcdef")==std::string::npos,
            "Acquisition payment did not return a canonical Core receipt");
    require(run.command(run.owner,approve,true,approval)==paid,
            "Acquisition transport replay changed the Core receipt");
    require(run.command(run.owner,approve)==paid,
            "Fresh request for the same acquisition did not return the original receipt");
    run.command(run.recipient,approve,false);
    require(scalar(accounts,"SELECT sum(balance) FROM accounts WHERE asset='coin'")==before+3500 &&
        scalar(db,"SELECT count(*) FROM acquisitions WHERE status='fulfilled'")==1,
        "Acquisition payment was not exactly once");
    require(!run.command(run.recipient,"invoke commerce balance").empty(),"Balance unavailable");
    pass("REAL_DLL Owner-approved acquisition pays the quoted amount once; player cannot self-pay");
}
} // namespace

int main(int argc, char **argv) {
    try {
        require(argc == 4,
                "Usage: CommerceModuleTests <JiangHuWorld root> <Validation Core DLL> <Commerce DLL>");
        settlementTests(std::filesystem::absolute(argv[2]), std::filesystem::absolute(argv[3]));
        marketQuoteTests(std::filesystem::absolute(argv[2]), std::filesystem::absolute(argv[3]));
        Scratch scratch;
        prepare(scratch.path, std::filesystem::absolute(argv[2]),
                std::filesystem::absolute(argv[3]));
        Running run(scratch.path);
        run.command(run.owner, "asset self money 100000 commerce-seed commerce-seed-reason");
        const auto reply =
            run.command(run.owner, "invoke commerce transfer " + hex128(run.recipientId) +
                                       " 30000");
        require(reply.find("Commerce transfer accepted") != std::string::npos,
                "Transfer route did not accept");
        pass("REAL_DLL Commerce transfer authorize and Core submit closed loop");
        run.notice();
        const auto commerceDb = scratch.path / "data/commerce/commerce.sqlite3";
        const auto count = scalar(commerceDb, "SELECT count(*) FROM commerce_events");
        run.notice();
        require(count >= 1 && count == scalar(commerceDb, "SELECT count(*) FROM commerce_events") &&
                scalar(commerceDb, "SELECT count(*) FROM delivery_requests") == 0,
                "Receipt event was lost, duplicated, or manufactured an inventory grant");
        pass("REAL_DLL Commerce deduplicates Core receipts without granting items");
        const auto giftReply = run.command(run.owner, "invoke commerce gift 1000 3");
        require(giftReply.find("Commerce gift accepted") != std::string::npos,
                "Gift route did not accept");
        pass("REAL_DLL Commerce gift authorize and Core deduct closed loop");
        run.command(run.owner, "asset SyntheticRecipient money 10000 buy-fund buy-fund-reason");
        const auto listReply = custodyListing(run, commerceDb);
        const auto buyReply =
            run.command(run.recipient, "invoke commerce buy " + listReply);
        require(buyReply.find("Commerce buy accepted") != std::string::npos,
                "Buy route did not accept");
        require(scalar(commerceDb, "SELECT count(*) FROM delivery_requests WHERE "
                                  "source='consignment:1' AND status='pending' AND nbt='{tag:2}'") == 1,
                "Custody metadata lost or queued twice");
        pass("REAL_DLL Verified listing queues a single pending inventory handoff");
        writeCommerceFixture(commerceDb, "UPDATE delivery_requests SET status='reconciling',"
                                         "attemptCount=1 WHERE source='consignment:1'");
        run.command(run.recipient, "invoke commerce delivery queue", false);
        run.command(run.recipient, "invoke commerce delivery 1 1 delivered fixture.save-1", false);
        require(run.command(run.owner, "invoke commerce delivery queue").find("1:1 reconciling")
                    != std::string::npos, "Recovery queue missing");
        const EcId128 decision{112, 912};
        run.command(run.owner, "invoke commerce delivery 1 1 delivered fixture.save-1", true, decision);
        run.command(run.owner, "invoke commerce delivery 1 1 delivered fixture.save-1", true, decision);
        run.command(run.owner, "invoke commerce delivery 1 1 not-delivered fixture.save-1", false, decision);
        require(scalar(commerceDb, "SELECT count(*) FROM delivery_reviews") == 1 &&
                scalar(commerceDb, "SELECT count(*) FROM delivery_requests WHERE status='delivered'") == 1,
                "Manual review was not authoritative or replay-safe");
        pass("REAL_DLL Only an authenticated Owner can resolve an uncertain handoff");
        std::cout << "PASS CommerceModuleTests: " << groups
                  << " groups (REAL_DLL; synthetic identities; REAL_CLIENT NOT RUN)\n";
        return 0;
    } catch (const std::exception &error) {
        std::cerr << "FAIL " << error.what() << '\n';
        return 1;
    }
}
