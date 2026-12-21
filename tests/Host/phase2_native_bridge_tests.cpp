#include "../../host/JiangHuWorldHost/runtime/Host.hpp"
#include "EternalSDK/Core/native_ingress_abi.h"
#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <thread>
#include <unordered_map>

using namespace eternal::host;
namespace {
struct Fixture {
    std::string id;
    EmModuleDescriptor descriptor{};
    EmDependency dependency{};
    EmHostContext context{};
};
struct Binding {
    EternalCorePhase2Api api{};
    std::string module;
    uint64_t generation{}, caps{};
    bool active{true};
    bool routeRegistered{};
};
std::array<Fixture, 3> modules;
std::unordered_map<uint64_t, Binding> bindings;
std::vector<EcNativeModuleBindingRequest> requests;
std::vector<std::string> boundNames, trace;
EcNativeIngressApi native{};
EternalCorePhase2Api discovery{};
std::filesystem::path folder;
bool publishIngress{}, malformedBinding{}, denyBinding{}, wrongGeneration{}, missingRouteEntry{}, missingConsumerEntry{};
uint32_t publishedMinor{}, returnedMinor{}, returnedSize{};
uint64_t epoch{}, serial{};
int groupCount{}, bindCalls{}, revokeCalls{};
const uint32_t statusTable = 9;
Host *probe{};
bool revokeBeforeServiceDelete{};
EmUtf8View emView(std::string_view s) { return {s.data(), static_cast<uint32_t>(s.size()), 0}; }
void require(bool value, const std::string &message) {
    if (!value)
        throw std::runtime_error(message);
}
bool equal(EcId128 a, EcId128 b) { return a.low == b.low && a.high == b.high; }
EcStatus EC_CALL readAsset(const EcPhase2AssetRequest *request, EcPhase2AssetSnapshot *) noexcept {
    if (!request)
        return EC_INVALID_ARGUMENT;
    const auto found = bindings.find(request->meta.caller_context.low);
    return found != bindings.end() && found->second.active ? EC_OK : EC_REVOKED;
}
EcStatus EC_CALL registerRoute(const EcPhase2CommandRouteRequest *request) noexcept {
    if (!request)
        return EC_INVALID_ARGUMENT;
    const auto found = bindings.find(request->caller_context.low);
    if (found == bindings.end() || !found->second.active)
        return EC_REVOKED;
    found->second.routeRegistered = true;
    return EC_OK;
}
EcStatus EC_CALL unregisterRoute(const EcPhase2RouteRemovalRequest *request) noexcept {
    if (!request)
        return EC_INVALID_ARGUMENT;
    const auto found = bindings.find(request->caller_context.low);
    if (found == bindings.end() || !found->second.active)
        return EC_REVOKED;
    found->second.routeRegistered = false;
    return EC_OK;
}
EcStatus EC_CALL authorizeInvocation(const EcPhase2InvocationAuthorization*,
                                      EcPhase2InvocationGrant*) noexcept {
    return EC_UNSUPPORTED; // Core authority is covered by its own Runtime tests.
}
EcStatus EC_CALL registerConsumer(const EcPhase2ConsumerRegistrationRequest*, EcPhase2ConsumerRegistration*) noexcept { return EC_UNSUPPORTED; }
EcStatus EC_CALL queryConsumer(const EcPhase2ConsumerQueryRequest*, EcPhase2ConsumerBuffer*) noexcept { return EC_UNSUPPORTED; }
EcStatus EC_CALL ackConsumer(const EcPhase2ConsumerEventRequest*) noexcept { return EC_UNSUPPORTED; }
EcStatus EC_CALL retryConsumer(const EcPhase2ConsumerRetryRequest*) noexcept { return EC_UNSUPPORTED; }
EcStatus EC_CALL bindModule(EcNativeBridgeToken token, const EcNativeModuleBindingRequest *request,
                            EcNativeModuleBindingResult *out) noexcept {
    if (!equal(token, native.bridge_nonce) || !request || !out)
        return EC_DENIED;
    ++bindCalls;
    if (denyBinding)
        return EC_DENIED;
    const auto name = std::string(request->module_id.data, request->module_id.length);
    boundNames.push_back(name);
    requests.push_back(*request);
    requests.back().module_id = {};
    trace.push_back("bind:" + name);
    auto [it, inserted] = bindings.emplace(++serial, Binding{});
    if (!inserted)
        return EC_CONFLICT;
    auto &b = it->second;
    b.module = name;
    b.generation = request->module_generation + (wrongGeneration ? 1 : 0);
    b.caps = request->approved_module_capabilities;
    b.api = discovery;
    b.api.caller_context = {serial, epoch};
    b.api.caller_generation = b.generation;
    b.api.instance_epoch = epoch;
    b.api.api_minor = returnedMinor;
    b.api.struct_size = returnedSize;
    b.api.read_asset = readAsset;
    if (missingRouteEntry)
        b.api.authorize_invocation = nullptr;
    if (missingConsumerEntry)
        b.api.ack_consumer_event = nullptr;
    *out = {sizeof(*out),
            EC_NATIVE_INGRESS_STRUCT_VERSION,
            &b.api,
            returnedSize,
            0,
            b.api.caller_context,
            b.generation,
            epoch,
            0};
    if (malformedBinding)
        b.api.caller_context = {};
    return EC_OK;
}
EcStatus EC_CALL revokeModule(EcNativeBridgeToken token,
                              const EcNativeModuleRevokeRequest *request) noexcept {
    if (!equal(token, native.bridge_nonce) || !request)
        return EC_DENIED;
    const auto found = bindings.find(request->caller_context.low);
    if (found == bindings.end())
        return EC_NOT_FOUND;
    ++revokeCalls;
    auto &b = found->second;
    trace.push_back("revoke:" + b.module);
    if (probe) {
        const auto serviceId = b.module + ".status";
        EmServiceRequest q{sizeof(q), EM_STRUCT_VERSION, emView(serviceId), 1, 0, 0, 0};
        EmServiceReference r{};
        r.struct_size = sizeof(r);
        r.struct_version = EM_STRUCT_VERSION;
        if (probe->queryService(q, r) == EM_OK)
            revokeBeforeServiceDelete = true;
    }
    b.active = false;
    b.routeRegistered = false;
    return EC_OK;
}
void reset() {
    probe = nullptr;
    revokeBeforeServiceDelete = false;
    bindings.clear();
    requests.clear();
    boundNames.clear();
    trace.clear();
    bindCalls = revokeCalls = 0;
    serial = 0;
    epoch = 0;
    publishIngress = true;
    malformedBinding = denyBinding = wrongGeneration = missingRouteEntry = missingConsumerEntry = false;
    publishedMinor = returnedMinor = EC_PHASE2_API_MINOR;
    returnedSize = sizeof(EternalCorePhase2Api);
    discovery = {};
    discovery.v1_0.struct_size = sizeof(EternalCoreApi);
    discovery.v1_0.api_major = EC_API_MAJOR;
    discovery.struct_size = sizeof(discovery);
    discovery.struct_version = EC_PHASE2_STRUCT_VERSION;
    discovery.api_major = EC_PHASE2_API_MAJOR;
    discovery.api_minor = EC_PHASE2_API_MINOR;
    discovery.register_command_route = registerRoute;
    discovery.unregister_command_route = unregisterRoute;
    discovery.authorize_invocation = authorizeInvocation;
    discovery.register_consumer = registerConsumer;
    discovery.query_consumer = queryConsumer;
    discovery.ack_consumer_event = ackConsumer;
    discovery.retry_consumer_event = retryConsumer;
    discovery.read_coin_leaders = [](const EcPhase2AssetRequest*, EcPhase2CoinLeaders*) noexcept -> EcStatus { return EC_UNSUPPORTED; };
    discovery.read_coin_ledger = [](const EcPhase2AssetRequest*, EcPhase2CoinLedger*) noexcept -> EcStatus { return EC_UNSUPPORTED; };
    discovery.submit_coin_gift = [](const EcPhase2CoinGiftRequest*, EcPhase2CoinGiftResult*) noexcept -> EcStatus { return EC_UNSUPPORTED; };
    discovery.submit_market_debit = [](const EcPhase2MarketDebitRequest*, EcPhase2MarketDebitResult*) noexcept -> EcStatus { return EC_UNSUPPORTED; };
    discovery.read_market_debit_receipt = [](const EcPhase2MarketReceiptRequest*, EcPhase2MarketReceiptResult*) noexcept -> EcStatus { return EC_UNSUPPORTED; };
    discovery.read_acquisition_credit = [](const EcPhase2AcquisitionReceiptRequest*, EcPhase2AcquisitionReceiptResult*) noexcept -> EcStatus { return EC_UNSUPPORTED; };
    native = {};
    native.struct_size = sizeof(native);
    native.struct_version = EC_NATIVE_INGRESS_STRUCT_VERSION;
    native.api_major = EC_NATIVE_INGRESS_MAJOR;
    native.api_minor = EC_NATIVE_INGRESS_MINOR;
    native.bind_module = bindModule;
    native.revoke_module = revokeModule;
    for (size_t i = 0; i < modules.size(); ++i) {
        modules[i] = {};
        auto &m = modules[i];
        m.id = i == 0 ? "core" : i == 1 ? "market" : "quests";
        m.descriptor = {sizeof(m.descriptor),
                        EM_STRUCT_VERSION,
                        emView(m.id),
                        emView(m.id),
                        {0, 2, 0, 0},
                        EM_ABI_MAJOR,
                        EM_ABI_MINOR,
                        EM_HOST_CAPABILITIES,
                        0,
                        i == 0 ? EC_MODULE_CAP_ALL : 0,
                        nullptr,
                        0,
                        0,
                        {0, 0}};
        if (i != 0) {
            m.dependency = {sizeof(m.dependency),
                            EM_STRUCT_VERSION,
                            emView("core"),
                            {0, 2, 0, 0},
                            EC_MODULE_CAP_PLAYER_READ | EC_MODULE_CAP_MONEY,
                            0,
                            0};
            m.descriptor.dependencies = &m.dependency;
            m.descriptor.dependency_count = 1;
        }
    }
}
template <size_t I> const EmModuleDescriptor *EM_CALL descriptor() noexcept {
    return &modules[I].descriptor;
}
template <size_t I> EmStatus EM_CALL load(const EmHostContext *context) noexcept {
    modules[I].context = *context;
    return EM_OK;
}
template <size_t I> EmStatus EM_CALL enable() noexcept {
    auto &m = modules[I];
    trace.push_back("enable:" + m.id);
    const auto serviceId = m.id + ".status";
    EmServiceOffer status{sizeof(status),
                          EM_STRUCT_VERSION,
                          emView(serviceId),
                          1,
                          0,
                          0,
                          &statusTable,
                          sizeof(statusTable),
                          0};
    auto result = m.context.publish_service(m.context.instance, &status);
    if (result != EM_OK)
        return result;
    if constexpr (I == 0) {
        ++epoch;
        native.instance_epoch = epoch;
        native.bridge_nonce = {1234, epoch};
        discovery.instance_epoch = epoch;
        EmServiceOffer p2{sizeof(p2),          EM_STRUCT_VERSION,   emView(EC_PHASE2_SERVICE_ID),
                          EC_PHASE2_API_MAJOR, publishedMinor, EC_MODULE_CAP_ALL,
                          &discovery,          sizeof(discovery),   0};
        result = m.context.publish_service(m.context.instance, &p2);
        if (result != EM_OK)
            return result;
        if (publishIngress) {
            EmServiceOffer ingress{sizeof(ingress),
                                   EM_STRUCT_VERSION,
                                   emView(EC_NATIVE_INGRESS_SERVICE_ID),
                                   EC_NATIVE_INGRESS_MAJOR,
                                   EC_NATIVE_INGRESS_MINOR,
                                   0,
                                   &native,
                                   sizeof(native),
                                   0};
            result = m.context.publish_service(m.context.instance, &ingress);
        }
    }
    return result;
}
template <size_t I> EmStatus EM_CALL disable() noexcept {
    trace.push_back("disable:" + modules[I].id);
    if constexpr (I == 0)
        for (auto &[id, b] : bindings) {
            (void)id;
            b.active = false;
        }
    return EM_OK;
}
template <size_t I> EmStatus EM_CALL unload() noexcept {
    trace.push_back("unload:" + modules[I].id);
    return EM_OK;
}
const std::array<EmGetDescriptorFn, 3> descriptors{descriptor<0>, descriptor<1>, descriptor<2>};
const std::array<EmLoadFn, 3> loaders{load<0>, load<1>, load<2>};
const std::array<EmLifecycleFn, 3> enablers{enable<0>, enable<1>, enable<2>},
    disablers{disable<0>, disable<1>, disable<2>}, unloaders{unload<0>, unload<1>, unload<2>};
class FakeLibrary final : public Library {
    size_t index_;

  public:
    explicit FakeLibrary(size_t i) : index_(i) {}
    void *symbol(const char *name) noexcept override {
        const std::string_view n(name);
        if (n == EM_GET_DESCRIPTOR_EXPORT)
            return reinterpret_cast<void *>(descriptors[index_]);
        if (n == EM_LOAD_EXPORT)
            return reinterpret_cast<void *>(loaders[index_]);
        if (n == EM_ENABLE_EXPORT)
            return reinterpret_cast<void *>(enablers[index_]);
        if (n == EM_DISABLE_EXPORT)
            return reinterpret_cast<void *>(disablers[index_]);
        if (n == EM_UNLOAD_EXPORT)
            return reinterpret_cast<void *>(unloaders[index_]);
        return nullptr;
    }
    void quarantine() noexcept override {}
};
class FakeLoader final : public LibraryLoader {
  public:
    std::unique_ptr<Library> open(const std::filesystem::path &path, std::string &) override {
        for (size_t i = 0; i < modules.size(); ++i)
            if (path.stem() == modules[i].id)
                return std::make_unique<FakeLibrary>(i);
        return {};
    }
};
std::vector<Candidate> candidates() {
    return {{"market", folder / "market.dll", true, true},
            {"core", folder / "core.dll", true, true},
            {"quests", folder / "quests.dll", true, true}};
}
EmServiceRequest request(std::string_view id, uint64_t caps = EC_MODULE_CAP_PLAYER_READ) {
    return {sizeof(EmServiceRequest),
            EM_STRUCT_VERSION,
            emView(id),
            1,
            id == EC_PHASE2_SERVICE_ID ? EC_PHASE2_API_MINOR : 0,
            id == EC_PHASE2_SERVICE_ID ? caps : 0,
            0};
}
EmServiceReference reference() {
    EmServiceReference r{};
    r.struct_size = sizeof(r);
    r.struct_version = EM_STRUCT_VERSION;
    return r;
}
EmStatus query(size_t who, const EmServiceRequest &q, EmServiceReference &r) {
    return modules[who].context.query_service(modules[who].context.instance, &q, &r);
}
std::unique_ptr<Host> started() {
    auto h = std::make_unique<Host>(std::make_unique<FakeLoader>());
    std::string error;
    require(h->load(candidates(), error) && h->enable(error), error);
    return h;
}
template <class F> void test(const std::string &label, F fn) {
    reset();
    fn();
    ++groupCount;
    std::cout << "PASS " << label << '\n';
}
} // namespace
int main() {
    try {
        folder = std::filesystem::temp_directory_path() / "EternalHostPhase2NativeBridgeFixtures";
        std::filesystem::create_directories(folder);
        for (auto id : {"core", "market", "quests"})
            std::ofstream(folder / (std::string(id) + ".dll")) << "mock";
        test("private ingress is denied to every module including Core, trusted Host may query",
             [] {
                 auto host = started();
                 for (size_t i = 0; i < 3; ++i) {
                     auto r = reference();
                     require(query(i, request(EC_NATIVE_INGRESS_SERVICE_ID), r) == EM_CONFLICT,
                             "Module obtained private ingress");
                     require(query(i, request("core.native.missing"), r) == EM_CONFLICT,
                             "Private policy depends on service existence");
                 }
                 auto r = reference();
                 require(host->queryService(request(EC_NATIVE_INGRESS_SERVICE_ID), r) == EM_OK &&
                             r.table == &native,
                         "Trusted Host ingress rejected");
             });
        test("Phase2 discovery substitutes real Node ID and declared-request capability "
             "intersection",
             [] {
                 auto host = started();
                 auto r = reference();
                 require(query(1, request(EC_PHASE2_SERVICE_ID, EC_MODULE_CAP_PLAYER_READ), r) ==
                             EM_OK,
                         "Scoped query failed");
                 const auto *api = static_cast<const EternalCorePhase2Api *>(r.table);
                 require(api != &discovery && api->caller_context.low != 0 &&
                             boundNames == std::vector<std::string>{"market"},
                         "Unbound API or caller spoof");
                 require(requests.size() == 1 && requests[0].module_generation > 0 &&
                             requests[0].approved_module_capabilities == EC_MODULE_CAP_PLAYER_READ,
                         "Module generation/cap substitution wrong");
                 require(requests[0].approved_permissions == EC_P2_PERMISSION_ALL &&
                             requests[0].money_limit_per_request == INT64_MAX &&
                             requests[0].budget_period_ms == 60000,
                         "Host protocol upper bounds wrong");
             });
        test("undeclared Core dependency and over-declared capability requests are refused", [] {
            modules[1].descriptor.dependency_count = 0;
            auto host = started();
            auto r = reference();
            require(query(1, request(EC_PHASE2_SERVICE_ID), r) == EM_CONFLICT,
                    "Undeclared Core allowed");
            require(query(2, request(EC_PHASE2_SERVICE_ID, EC_MODULE_CAP_REPUTATION), r) ==
                        EM_UNSUPPORTED,
                    "Undeclared capabilities allowed");
            require(query(2, request(EC_PHASE2_SERVICE_ID, UINT64_C(1) << 63), r) == EM_UNSUPPORTED,
                    "Unknown capabilities allowed");
            require(bindCalls == 0, "Rejected query minted binding");
        });
        test("scoped binding cache is shared for same-provider subset queries only", [] {
            auto host = started();
            auto first = reference(), second = reference();
            const auto caps = EC_MODULE_CAP_PLAYER_READ | EC_MODULE_CAP_MONEY;
            require(query(1, request(EC_PHASE2_SERVICE_ID, caps), first) == EM_OK &&
                        query(1, request(EC_PHASE2_SERVICE_ID, EC_MODULE_CAP_PLAYER_READ),
                              second) == EM_OK,
                    "Cache query failed");
            require(bindCalls == 1 && first.table == second.table &&
                        first.generation == second.generation,
                    "Binding not cached");
            auto other = reference();
            require(query(2, request(EC_PHASE2_SERVICE_ID, EC_MODULE_CAP_PLAYER_READ), other) ==
                            EM_OK &&
                        other.table != first.table,
                    "Two module scopes shared API");
            require(query(2, request(EC_PHASE2_SERVICE_ID, caps), other) == EM_UNSUPPORTED &&
                        bindCalls == 2,
                    "Immutable binding expanded capabilities");
        });
        test("zero Phase2 requested capabilities do not mint a binding", [] {
            auto host = started();
            auto r = reference();
            require(query(1, request(EC_PHASE2_SERVICE_ID, 0), r) == EM_INVALID_ARGUMENT &&
                        !r.table && bindCalls == 0,
                    "Zero-capability query minted a caller scope");
        });
        test("legacy 1.1 prefix remains queryable and cannot satisfy a 1.2 request", [] {
            static_assert(sizeof(EternalCorePhase2ApiV1_1) == EC_PHASE2_API_V1_1_SIZE);
            publishedMinor = returnedMinor = 1;
            returnedSize = EC_PHASE2_API_V1_1_SIZE;
            discovery.api_minor = 1;
            discovery.struct_size = returnedSize;
            auto host = started();
            auto q = request(EC_PHASE2_SERVICE_ID);
            q.minimum_minor = 1;
            auto r = reference();
            require(query(1, q, r) == EM_OK && r.api_minor == 1 &&
                        r.table_size == EC_PHASE2_API_V1_1_SIZE,
                    "Compatible 1.1 prefix was rejected or misreported");
            q.minimum_minor = 2;
            require(query(1, q, r) == EM_ABI_MISMATCH && !r.table && bindCalls == 1,
                    "Legacy provider fulfilled 1.2 or minted a second binding");
        });
        test("cached scoped version is checked independently from advertised discovery", [] {
            returnedMinor = 1;
            returnedSize = EC_PHASE2_API_V1_1_SIZE;
            auto host = started();
            auto q = request(EC_PHASE2_SERVICE_ID);
            q.minimum_minor = 1;
            auto r = reference();
            require(query(1, q, r) == EM_OK && r.api_minor == 1,
                    "Actual scoped version was replaced by Host build version");
            q.minimum_minor = 2;
            require(query(1, q, r) == EM_ABI_MISMATCH && !r.table && bindCalls == 1,
                    "Cached 1.1 scope escaped newer-version validation");
        });
        test("legacy 1.2 prefix remains queryable and cannot satisfy a 1.3 consumer request", [] {
            publishedMinor = returnedMinor = 2;
            returnedSize = EC_PHASE2_API_V1_2_SIZE;
            discovery.api_minor = 2;
            discovery.struct_size = returnedSize;
            auto host = started();
            auto q = request(EC_PHASE2_SERVICE_ID);
            q.minimum_minor = 2;
            auto r = reference();
            require(query(1, q, r) == EM_OK && r.api_minor == 2 && r.table_size == EC_PHASE2_API_V1_2_SIZE,
                    "Compatible 1.2 prefix rejected");
            q.minimum_minor = 3;
            require(query(1, q, r) == EM_ABI_MISMATCH && !r.table && bindCalls == 1,
                    "Legacy provider satisfied 1.3 or minted another binding");
        });
        test("legacy 1.3 binding remains usable but cannot provide 1.4 bank reads", [] {
            publishedMinor = returnedMinor = 3;
            returnedSize = EC_PHASE2_API_V1_3_SIZE;
            discovery.api_minor = 3;
            discovery.struct_size = returnedSize;
            auto host = started();
            auto q = request(EC_PHASE2_SERVICE_ID);
            q.minimum_minor = 3;
            auto r = reference();
            require(query(1, q, r) == EM_OK && r.table_size == EC_PHASE2_API_V1_3_SIZE, "Legacy 1.3 binding");
            q.minimum_minor = 4;
            require(query(1, q, r) == EM_ABI_MISMATCH && !r.table && bindCalls == 1, "No 1.4 tail on 1.3");
        });
        test("1.4 stays compatible and cannot expose a 1.5 coin gift callback", [] {
            publishedMinor=returnedMinor=4;
            returnedSize=EC_PHASE2_API_V1_4_SIZE;
            discovery.api_minor=4;
            discovery.struct_size=returnedSize;
            discovery.submit_coin_gift=nullptr;
            auto host=started();
            auto q=request(EC_PHASE2_SERVICE_ID);
            q.minimum_minor=4;
            auto r=reference();
            require(query(1,q,r)==EM_OK && r.table_size==EC_PHASE2_API_V1_4_SIZE,"Legacy 1.4 binding");
            q.minimum_minor=5;
            require(query(1,q,r)==EM_ABI_MISMATCH && !r.table && bindCalls==1,"No 1.5 tail on 1.4");
        });
        test("1.5 binding with missing coin gift tail is revoked", [] {
            discovery.submit_coin_gift=nullptr;
            auto host=started();
            auto r=reference();
            require(query(1,request(EC_PHASE2_SERVICE_ID),r)==EM_ABI_MISMATCH && !r.table && revokeCalls==1,
                    "Missing coin gift method accepted");
        });
        test("1.5 stays compatible and cannot expose a 1.6 market debit callback", [] {
            publishedMinor=returnedMinor=5;
            returnedSize=EC_PHASE2_API_V1_5_SIZE;
            discovery.api_minor=5;
            discovery.struct_size=returnedSize;
            discovery.submit_market_debit=nullptr;
            auto host=started();
            auto q=request(EC_PHASE2_SERVICE_ID);
            q.minimum_minor=5;
            auto r=reference();
            require(query(1,q,r)==EM_OK && r.table_size==EC_PHASE2_API_V1_5_SIZE,"Legacy 1.5 binding");
            q.minimum_minor=6;
            require(query(1,q,r)==EM_ABI_MISMATCH && !r.table && bindCalls==1,"No 1.6 tail on 1.5");
        });
        test("1.4 binding with missing bank tail is revoked", [] {
            discovery.read_coin_ledger = nullptr;
            auto host = started();
            auto r = reference();
            require(query(1, request(EC_PHASE2_SERVICE_ID), r) == EM_ABI_MISMATCH && !r.table && revokeCalls == 1,
                    "Missing bank method accepted");
        });
        test("1.3 scoped table rejects a missing consumer entry and revokes its token", [] {
            missingConsumerEntry = true;
            auto host = started();
            auto r = reference();
            require(query(1, request(EC_PHASE2_SERVICE_ID), r) == EM_ABI_MISMATCH && !r.table && revokeCalls == 1,
                    "Missing consumer ACK entry returned usable scope");
        });
        test("1.2 scoped table requires complete append-only route entries", [] {
            returnedSize = EC_PHASE2_API_V1_1_SIZE;
            auto host = started();
            auto q = request(EC_PHASE2_SERVICE_ID);
            q.minimum_minor = 1;
            auto r = reference();
            require(query(1, q, r) == EM_ABI_MISMATCH && !r.table && revokeCalls == 1,
                    "Truncated table claiming 1.2 was accepted");
        });
        test("missing 1.2 authorization entry and wrong Node generation are revoked", [] {
            missingRouteEntry = true;
            auto host = started();
            auto r = reference();
            require(query(1, request(EC_PHASE2_SERVICE_ID), r) == EM_ABI_MISMATCH &&
                        !r.table && revokeCalls == 1,
                    "Incomplete route table returned a caller context");
            missingRouteEntry = false;
            wrongGeneration = true;
            require(query(2, request(EC_PHASE2_SERVICE_ID), r) == EM_ABI_MISMATCH &&
                        !r.table && revokeCalls == 2,
                    "Wrong actual module generation was accepted");
        });
        test("native binding revocation removes registered routes before module teardown", [] {
            auto host = started();
            auto r = reference();
            require(query(1, request(EC_PHASE2_SERVICE_ID), r) == EM_OK,
                    "Route scope unavailable");
            const auto* api = static_cast<const EternalCorePhase2Api*>(r.table);
            EcPhase2CommandRouteRequest route{};
            route.caller_context = api->caller_context;
            require(api->register_command_route(&route) == EC_OK &&
                        bindings.at(route.caller_context.low).routeRegistered,
                    "Mock Core route not registered");
            std::string error;
            require(host->disable(error) &&
                        !bindings.at(route.caller_context.low).routeRegistered &&
                        api->register_command_route(&route) == EC_REVOKED,
                    "Revoked Core binding retained a module route");
            const auto revoked = std::find(trace.begin(), trace.end(), "revoke:market");
            const auto disabled = std::find(trace.begin(), trace.end(), "disable:market");
            require(revoked < disabled, "Route revoke happened after the DLL Disable callback");
        });
        test("trusted native callback guard rejects reentrant teardown until return", [] {
            auto host = started();
            auto r = reference();
            require(query(1, request(EC_PHASE2_SERVICE_ID), r) == EM_OK,
                    "Initial native scope missing");
            std::string error;
            {
                auto guard = host->guardTrustedDispatch();
                require(static_cast<bool>(guard) && host->isDispatching(),
                        "Native callback did not retain dispatch");
                auto moved = std::move(guard);
                require(!guard && static_cast<bool>(moved), "Guard move lost ownership");
                {
                    auto nested = host->guardTrustedDispatch();
                    require(static_cast<bool>(nested) && host->isDispatching(),
                            "Nested native dispatch was refused");
                }
                require(host->isDispatching(), "Nested return released its outer callback");
                require(!host->disable(error) && !host->shutdown(error) &&
                            !host->enable(error),
                        "Direct callback could tear down its active DLL stack");
                require(host->snapshot().enabled && revokeCalls == 0,
                        "Rejected lifecycle call revoked an active route scope");
            }
            require(!host->isDispatching() && host->disable(error) && revokeCalls == 1,
                    "Returning callback did not release teardown exclusion");
            require(!host->guardTrustedDispatch(), "Disabled Host accepted native dispatch");
        });
        test("trusted native guard releases on exceptions and rejects foreign threads", [] {
            auto host = started();
            bool foreignAccepted = true;
            std::thread worker([&] {
                auto guard = host->guardTrustedDispatch();
                foreignAccepted = static_cast<bool>(guard);
            });
            worker.join();
            require(!foreignAccepted && !host->isDispatching(),
                    "Foreign thread obtained trusted dispatch");
            try {
                auto guard = host->guardTrustedDispatch();
                require(static_cast<bool>(guard), "Native guard unavailable");
                throw std::runtime_error("Synthetic callback failure");
            } catch (const std::runtime_error&) {}
            std::string error;
            require(!host->isDispatching() && host->shutdown(error),
                    "Callback exception retained dispatch or leaked modules");
        });
        test("Disable revokes before deleting registrations and re-enable gets fresh generations",
             [] {
                 auto host = started();
                 auto first = reference();
                 const auto req = request(EC_PHASE2_SERVICE_ID, EC_MODULE_CAP_PLAYER_READ);
                 require(query(1, req, first) == EM_OK, "Initial scoped query failed");
                 const auto *old = static_cast<const EternalCorePhase2Api *>(first.table);
                 const auto generation = old->caller_generation;
                 probe = host.get();
                 std::string error;
                 require(host->disable(error), error);
                 probe = nullptr;
                 require(revokeCalls == 1 && revokeBeforeServiceDelete,
                         "Revoke happened after service deletion");
                 const auto revoke = std::find(trace.begin(), trace.end(), "revoke:market"),
                            disabled = std::find(trace.begin(), trace.end(), "disable:market");
                 require(revoke < disabled && host->snapshot().service_count == 0,
                         "Disable did not revoke before callback");
                 EcPhase2AssetRequest read{};
                 read.meta.caller_context = old->caller_context;
                 EcPhase2AssetSnapshot out{};
                 require(old->read_asset(&read, &out) == EC_REVOKED, "Old context remains usable");
                 require(host->enable(error), error);
                 auto renewed = reference();
                 require(query(1, req, renewed) == EM_OK, "Renewed query failed");
                 const auto *current = static_cast<const EternalCorePhase2Api *>(renewed.table);
                 require(current->caller_generation > generation &&
                             renewed.generation > first.generation &&
                             current->instance_epoch > old->instance_epoch,
                         "Re-enable reused generation/epoch");
             });
        test("missing private ingress never returns shared unbound Phase2 table", [] {
            publishIngress = false;
            auto host = started();
            auto r = reference();
            r.table = &discovery;
            require(query(1, request(EC_PHASE2_SERVICE_ID), r) == EM_NOT_FOUND &&
                        r.table == nullptr && bindCalls == 0,
                    "Missing ingress fell back to unbound table");
        });
        test("Core independent default denial is returned without a scoped binding", [] {
            denyBinding = true;
            auto host = started();
            auto r = reference();
            require(query(1, request(EC_PHASE2_SERVICE_ID, EC_MODULE_CAP_MONEY), r) ==
                            EM_CONFLICT &&
                        !r.table,
                    "Core policy denial was bypassed");
        });
        test("malformed scoped result is rejected and its issued context is revoked", [] {
            malformedBinding = true;
            auto host = started();
            auto r = reference();
            require(query(1, request(EC_PHASE2_SERVICE_ID), r) == EM_ABI_MISMATCH && !r.table &&
                        revokeCalls == 1,
                    "Malformed scoped table leaked");
        });
        test("Core disable invalidates all module scoped tables", [] {
            auto host = started();
            auto a = reference(), b = reference();
            const auto req = request(EC_PHASE2_SERVICE_ID);
            require(query(1, req, a) == EM_OK && query(2, req, b) == EM_OK,
                    "Initial bindings failed");
            std::string error;
            require(host->disable(error), error);
            require(revokeCalls == 2, "Not all bindings revoked");
            for (const auto &[id, binding] : bindings) {
                (void)id;
                require(!binding.active, "Binding active after Core stop");
            }
            auto r = reference();
            require(host->queryService(request(EC_PHASE2_SERVICE_ID), r) == EM_NOT_FOUND,
                    "Core service survived Disable");
        });
        for (auto id : {"core", "market", "quests"})
            std::filesystem::remove(folder / (std::string(id) + ".dll"));
        std::filesystem::remove(folder);
        std::cout << "PASS " << groupCount
                  << " Phase 2 Host native bridge groups (mock only; BDS NOT RUN)\n";
        return 0;
    } catch (const std::exception &error) {
        std::cerr << "FAIL " << error.what() << '\n';
        return 1;
    }
}
