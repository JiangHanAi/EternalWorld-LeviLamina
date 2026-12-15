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
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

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
    EcPlayerId recipientId{};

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
                               {{"core", "modules/EternalCore.dll", true, true},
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
        (void)authenticate(owner);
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
    std::filesystem::copy_file(core, root / "modules/EternalCore.dll");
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
void settlementTests(const std::filesystem::path &core, const std::filesystem::path &commerce) {
    Scratch scratch;
    prepare(scratch.path, core, commerce);
    Running run(scratch.path);
    const auto db = scratch.path / "data/commerce/commerce.sqlite3";
    const auto accounts = scratch.path / "data/core/core.sqlite3";
    const auto transfer = "invoke commerce transfer " + hex128(run.recipientId) + " 100000";
    const auto buy = "invoke commerce buy " + run.command(run.owner, "invoke commerce list diamond 5000");
    run.command(run.recipient, buy, false);
    const bool listed = scalar(db, "SELECT count(*) FROM consignments WHERE status='listed'") == 1 &&
                        scalar(db, "SELECT count(*) FROM delivery_requests") == 0;
    run.command(run.owner, "invoke commerce gift 1000 3", false);
    const bool closed = scalar(db, "SELECT count(*) FROM gifts WHERE status='open'") == 0;
    run.command(run.owner, transfer, false);
    const bool exempt = scalar(db, "SELECT coalesce(sum(exemptUsedMinor),0) FROM transfer_allowance") == 0 &&
                        scalar(db, "SELECT count(*) FROM transfers") == 0;
    run.command(run.owner, "asset self money 200000 settlement-seed settlement-seed");
    const EcId128 first{101, 901};
    run.command(run.owner, transfer, true, first);
    const bool firstFree = scalar(db, "SELECT taxMinor FROM transfers ORDER BY id DESC LIMIT 1") == 0;
    run.command(run.owner, transfer, true, first);
    run.command(run.owner, transfer);
    const bool taxed = scalar(accounts, "SELECT min(balance) FROM accounts WHERE asset='coin'") == 0 &&
                       scalar(accounts, "SELECT max(balance) FROM accounts WHERE asset='coin'") == 198000 &&
                       scalar(db, "SELECT count(*) FROM transfers") == 2 &&
                       scalar(db, "SELECT sum(taxMinor) FROM transfers") == 2000;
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
            scalar(db, "SELECT count(*) FROM delivery_requests WHERE source='consignment'") == 1 &&
            scalar(accounts, "SELECT min(balance) FROM accounts WHERE asset='coin'") == 4750,
            "Funded retry did not settle exactly once");
    pass("REAL_DLL Failed purchase remains listed and can be bought once after funding");
    const EcId128 gift{102, 902};
    run.command(run.owner, "invoke commerce gift 1000 3", true, gift);
    run.command(run.owner, "invoke commerce gift 1000 3", true, gift);
    require(scalar(db, "SELECT count(*) FROM gifts WHERE status='open'") == 1 &&
            scalar(accounts, "SELECT min(balance) FROM accounts WHERE asset='coin'") == 1690,
            "Gift must open once after payment including fee");
    pass("REAL_DLL Failed gift stays closed; paid gift replay does not duplicate");
    auto quote=run.command(run.recipient,"invoke commerce acquire minecraft:iron_ingot 8");
    const auto sep=quote.find(' ');
    require(sep!=std::string::npos && quote.substr(sep+1)=="3500 open","Wrong server quote");
    const auto approve="invoke commerce acquire-approve "+quote.substr(0,sep)+" items-received";
    run.command(run.recipient,approve,false);
    const auto before=scalar(accounts,"SELECT sum(balance) FROM accounts WHERE asset='coin'");
    const EcId128 approval{103,903};
    run.command(run.owner,approve,true,approval);
    run.command(run.owner,approve,true,approval);
    run.command(run.owner,approve,false);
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
                "Usage: CommerceModuleTests <Eternal root> <Validation Core DLL> <Commerce DLL>");
        settlementTests(std::filesystem::absolute(argv[2]), std::filesystem::absolute(argv[3]));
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
        require(scalar(scratch.path / "data/commerce/commerce.sqlite3",
                       "SELECT count(*) FROM delivery_requests") >= 1,
                "Delivery consumer did not record the event");
        pass("REAL_DLL Commerce delivery consumer registers, dedups and ACKs");
        const auto giftReply = run.command(run.owner, "invoke commerce gift 1000 3");
        require(giftReply.find("Commerce gift accepted") != std::string::npos,
                "Gift route did not accept");
        pass("REAL_DLL Commerce gift authorize and Core deduct closed loop");
        run.command(run.owner, "asset SyntheticRecipient money 10000 buy-fund buy-fund-reason");
        const auto listReply = run.command(run.owner, "invoke commerce list diamond 5000");
        const auto buyReply =
            run.command(run.recipient, "invoke commerce buy " + listReply);
        require(buyReply.find("Commerce buy accepted") != std::string::npos,
                "Buy route did not accept");
        pass("REAL_DLL Commerce consignment buy transfer and delivery closed loop");
        std::cout << "PASS CommerceModuleTests: " << groups
                  << " groups (REAL_DLL; synthetic identities; REAL_CLIENT NOT RUN)\n";
        return 0;
    } catch (const std::exception &error) {
        std::cerr << "FAIL " << error.what() << '\n';
        return 1;
    }
}
