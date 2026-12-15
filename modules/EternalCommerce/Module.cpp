#include "EternalSDK/Core/Phase2Client.hpp"
#include "domain/Commerce.hpp"
#include <array>
#include <charconv>
#include <cstring>
#include <chrono>
#include <filesystem>
#include <memory>
#include <string>

namespace {
using namespace eternal::sdk;
EcUtf8View ecView(std::string_view text) {
    return {text.data(), static_cast<uint32_t>(text.size()), 0};
}
constexpr uint64_t caps = EC_MODULE_CAP_PLAYER_READ | EC_MODULE_CAP_PERMISSION_CHECK |
                          EC_MODULE_CAP_MONEY | EC_MODULE_CAP_REPUTATION |
                          EC_MODULE_CAP_AUDIT | EC_MODULE_CAP_EVENTS;
const EmDependency dependencies[]{
    {sizeof(EmDependency), EM_STRUCT_VERSION, view("core"), {0, 1, 0, 0}, caps, 0, 0}};
const EmModuleDescriptor descriptor{sizeof(descriptor), EM_STRUCT_VERSION, view("commerce"),
                                    view("EternalCommerce"), {0, 1, 0, 0}, EM_ABI_MAJOR,
                                    EM_ABI_MINOR,
                                    EM_HOST_LOGGING | EM_HOST_SERVICES | EM_HOST_EVENTS, 0, 0,
                                    dependencies, 1, 0, {0, 0}};
EmHostContext host{};
Phase2Client client;
std::unique_ptr<eternal::commerce::Commerce> commerce;
EcConsumerHandle deliveryConsumer{};
uint64_t deliverySerial{};
bool loaded{}, enabled{};

bool zero(EcId128 value) { return value.low == 0 && value.high == 0; }
std::string hex128(EcId128 value) {
    static constexpr char digits[] = "0123456789abcdef";
    std::string out(32, '0');
    for (int i = 0; i < 16; ++i) {
        out[i] = digits[(value.high >> ((15 - i) * 4)) & 15];
        out[16 + i] = digits[(value.low >> ((15 - i) * 4)) & 15];
    }
    return out;
}
int hexValue(char c) {
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}
EcId128 parse128(std::string_view value) {
    EcId128 out{};
    if (value.size() != 32)
        return out;
    for (int i = 0; i < 16; ++i) {
        const int a = hexValue(value[i]);
        const int b = hexValue(value[16 + i]);
        if (a < 0 || b < 0)
            return {};
        out.high = (out.high << 4) | static_cast<uint64_t>(a);
        out.low = (out.low << 4) | static_cast<uint64_t>(b);
    }
    return out;
}
std::int64_t wall() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}
EcStatus replyText(EcUtf8Buffer *reply, std::string_view message, EcStatus status) {
    const auto length = static_cast<uint32_t>(message.size() + 1);
    if (!reply->data || reply->capacity < length)
        return EC_BUFFER_TOO_SMALL;
    std::memcpy(reply->data, message.data(), message.size());
    reply->data[message.size()] = 0;
    reply->required = length;
    return status;
}

EcStatus pollDelivery() noexcept {
    try {
        if (!enabled || !commerce)
            return EC_NOT_READY;
        std::array<EcPhase2ConsumerEvent, 100> events{};
        EcPhase2ConsumerQueryRequest query{};
        query.consumer = deliveryConsumer;
        query.limit = 100;
        EcPhase2ConsumerBuffer buffer{};
        buffer.data = events.data();
        buffer.capacity = 100;
        auto result = client.queryConsumer(query, buffer);
        if (result != EC_OK)
            return result;
        for (uint32_t i = 0; i < buffer.count; ++i) {
            const auto &event = events[i];
            const auto source = "outbox:" + std::to_string(event.event.event_id);
            if (commerce->deliveryBySource(source).status == eternal::commerce::Status::NotFound) {
                const auto created = commerce->createDelivery(hex128(event.event.target), "outbox",
                                                              "{}", source, wall());
                if (created.status != eternal::commerce::Status::Ok)
                    return EC_INTERNAL_ERROR;
            }
            EcPhase2ConsumerEventRequest ack{};
            ack.consumer = deliveryConsumer;
            ack.delivery = event.delivery;
            ack.event_id = event.event.event_id;
            ack.request_id = {++deliverySerial, UINT64_C(0xcc01)};
            result = client.acknowledgeConsumer(ack);
            if (result != EC_OK)
                return result;
        }
        return EC_OK;
    } catch (...) {
        return EC_INTERNAL_ERROR;
    }
}

void EM_CALL onOutboxNotice(void *, const EmEvent *) noexcept { (void)pollDelivery(); }

using eternal::commerce::Payment;
using eternal::commerce::Status;

struct Charge {
    const EcPhase2Invocation &invocation;
    EcStatus status{EC_DENIED};

    Payment submit(uint32_t operation, EcPlayerId recipient, std::int64_t amount,
                   std::string_view reason, std::int64_t tax = 0, EcPlayerId target = {}) {
        EcPhase2InvocationAuthorization auth{};
        auth.invocation = invocation.invocation;
        auth.target = zero(target) ? invocation.subject : target;
        auth.recipient = recipient;
        auth.operation = operation;
        auth.asset = EC_P2_ASSET_MONEY;
        auth.minor_units = amount;
        if (tax) {
            auth.reserved[0] = static_cast<uint64_t>(tax);
            auth.reserved[1] = EC_P2_TRANSFER_WITHHOLD_V1;
        }
        EcPhase2InvocationGrant grant{};
        status = client.authorize(auth, grant);
        if (status != EC_OK)
            return Payment::Rejected;
        EcPhase2MutationRequest mutation{};
        mutation.meta.capability = grant.capability;
        mutation.meta.request_id = invocation.request_id;
        mutation.meta.idempotency_key = invocation.request_id;
        mutation.target = auth.target;
        mutation.recipient = auth.recipient;
        mutation.operation = auth.operation;
        mutation.asset = auth.asset;
        mutation.minor_units = auth.minor_units;
        mutation.reserved[0] = auth.reserved[0];
        mutation.reserved[1] = auth.reserved[1];
        mutation.reason = ecView(reason);
        EcPhase2Submission submission{};
        status = client.submit(mutation, submission);
        if (status == EC_OK && submission.state == EC_RECEIPT_COMMITTED)
            return Payment::Committed;
        if (status == EC_PENDING || status == EC_STORAGE_FAILURE || status == EC_INTERNAL_ERROR ||
            status == EC_OK)
            return Payment::Unknown;
        return Payment::Rejected;
    }

    EcStatus result(EcUtf8Buffer *reply, Status outcome, std::string_view accepted) const {
        if (outcome == Status::Ok)
            return replyText(reply, accepted, EC_OK);
        if (outcome == Status::Busy)
            return replyText(reply, "Settlement pending reconciliation", EC_PENDING);
        if (outcome == Status::StorageError)
            return replyText(reply, "Settlement storage failure", EC_STORAGE_FAILURE);
        return replyText(reply, "Settlement rejected", status == EC_OK ? EC_DENIED : status);
    }
};

EcStatus EM_CALL onTransfer(void *, const EcPhase2Invocation *invocation,
                            EcUtf8Buffer *reply) noexcept {
    try {
        if (!invocation || !reply || !reply->data || !reply->capacity)
            return EC_INVALID_ARGUMENT;
        if (!commerce)
            return replyText(reply, "Commerce not ready", EC_NOT_READY);
        const std::string_view args(invocation->arguments.data, invocation->arguments.length);
        const auto space = args.find(' ');
        if (space != 32)
            return replyText(reply, "usage: transfer <recipientId32> <amountMinor>",
                             EC_INVALID_ARGUMENT);
        const auto recipient = parse128(args.substr(0, 32));
        std::int64_t amount = 0;
        const auto amountText = args.substr(space + 1);
        const auto parsed =
            std::from_chars(amountText.data(), amountText.data() + amountText.size(), amount);
        if (zero(recipient) || parsed.ec != std::errc{} ||
            parsed.ptr != amountText.data() + amountText.size() || amount <= 0)
            return replyText(reply, "invalid recipient or amount", EC_INVALID_ARGUMENT);
        const auto senderUuid = hex128(invocation->subject);
        const auto key = hex128(invocation->request_id);
        Charge charge{*invocation};
        const auto outcome = commerce->settle(senderUuid, key, "transfer:" + senderUuid, args, wall(),
            [&](std::int64_t time) {
                const auto transfer = commerce->recordTransfer(senderUuid, amount, key, time);
                if (transfer.status != Status::Ok)
                    return Payment::Rejected;
                return charge.submit(EC_P2_OP_TRANSFER, recipient, amount, "Commerce transfer",
                                     transfer.taxMinor);
            });
        return charge.result(reply, outcome, "Commerce transfer accepted");
    } catch (...) {
        return EC_INTERNAL_ERROR;
    }
}

EcStatus EM_CALL onGift(void *, const EcPhase2Invocation *invocation,
                        EcUtf8Buffer *reply) noexcept {
    try {
        if (!invocation || !reply || !reply->data || !reply->capacity)
            return EC_INVALID_ARGUMENT;
        if (!commerce)
            return replyText(reply, "Commerce not ready", EC_NOT_READY);
        const std::string_view args(invocation->arguments.data, invocation->arguments.length);
        const auto space = args.find(' ');
        if (space == std::string_view::npos)
            return replyText(reply, "usage: gift <shareMinor> <recipients>", EC_INVALID_ARGUMENT);
        std::int64_t shareMinor = 0, recipients = 0;
        const auto first = std::from_chars(args.data(), args.data() + space, shareMinor);
        const auto rest = args.substr(space + 1);
        const auto second =
            std::from_chars(rest.data(), rest.data() + rest.size(), recipients);
        if (first.ec != std::errc{} || first.ptr != args.data() + space || second.ec != std::errc{} ||
            second.ptr != rest.data() + rest.size())
            return replyText(reply, "invalid gift parameters", EC_INVALID_ARGUMENT);
        const auto senderUuid = hex128(invocation->subject);
        const auto key = hex128(invocation->request_id);
        Charge charge{*invocation};
        const auto outcome = commerce->settle(senderUuid, key, "gift:" + senderUuid + ":" + key,
            args, wall(), [&](std::int64_t time) {
                const auto gift = commerce->createGift(senderUuid, shareMinor, recipients, time);
                if (gift.status != Status::Ok)
                    return Payment::Rejected;
                return charge.submit(EC_P2_OP_ASSET_DEDUCT, {}, gift.gift->totalMinor + gift.gift->feeMinor,
                                     "Commerce gift");
            });
        return charge.result(reply, outcome, "Commerce gift accepted");
    } catch (...) {
        return EC_INTERNAL_ERROR;
    }
}

EcStatus EM_CALL onList(void *, const EcPhase2Invocation *invocation,
                        EcUtf8Buffer *reply) noexcept {
    try {
        if (!invocation || !reply || !reply->data || !reply->capacity)
            return EC_INVALID_ARGUMENT;
        if (!commerce)
            return replyText(reply, "Commerce not ready", EC_NOT_READY);
        const std::string_view args(invocation->arguments.data, invocation->arguments.length);
        const auto space = args.find(' ');
        if (space == std::string_view::npos)
            return replyText(reply, "usage: list <item> <priceMinor>", EC_INVALID_ARGUMENT);
        const auto item = args.substr(0, space);
        std::int64_t price = 0;
        const auto rest = args.substr(space + 1);
        const auto parsed = std::from_chars(rest.data(), rest.data() + rest.size(), price);
        if (item.empty() || parsed.ec != std::errc{} || parsed.ptr != rest.data() + rest.size() ||
            price <= 0)
            return replyText(reply, "invalid list parameters", EC_INVALID_ARGUMENT);
        const auto result =
            commerce->listConsignment(hex128(invocation->subject), item, "{tag:1}", item, price,
                                     wall());
        if (result.status != eternal::commerce::Status::Ok)
            return replyText(reply, "List creation rejected", EC_DENIED);
        return replyText(reply, std::to_string(result.consignment->id), EC_OK);
    } catch (...) {
        return EC_INTERNAL_ERROR;
    }
}

EcStatus EM_CALL onBuy(void *, const EcPhase2Invocation *invocation,
                       EcUtf8Buffer *reply) noexcept {
    try {
        if (!invocation || !reply || !reply->data || !reply->capacity)
            return EC_INVALID_ARGUMENT;
        if (!commerce)
            return replyText(reply, "Commerce not ready", EC_NOT_READY);
        const std::string_view args(invocation->arguments.data, invocation->arguments.length);
        std::int64_t id = 0;
        const auto parsed = std::from_chars(args.data(), args.data() + args.size(), id);
        if (parsed.ec != std::errc{} || parsed.ptr != args.data() + args.size() || id <= 0)
            return replyText(reply, "usage: buy <consignmentId>", EC_INVALID_ARGUMENT);
        const auto buyerUuid = hex128(invocation->subject);
        Charge charge{*invocation};
        const auto outcome = commerce->settle(buyerUuid, hex128(invocation->request_id),
            "buy:" + std::to_string(id), args, wall(), [&](std::int64_t time) {
                if (commerce->buyConsignment(id, buyerUuid, time) != Status::Ok)
                    return Payment::Rejected;
                const auto sale = commerce->consignment(id).consignment;
                if (!sale || commerce->createDelivery(buyerUuid, sale->item, sale->nbt,
                                                      "consignment", time).status != Status::Ok)
                    return Payment::Rejected;
                return charge.submit(EC_P2_OP_TRANSFER, parse128(sale->sellerUuid),
                                     sale->priceMinor, "Commerce buy", sale->priceMinor / 20);
            });
        return charge.result(reply, outcome, "Commerce buy accepted");
    } catch (...) {
        return EC_INTERNAL_ERROR;
    }
}
EcStatus domainStatus(Status status) {
    switch(status) {
    case Status::Ok: return EC_OK;
    case Status::Invalid: case Status::Overflow: return EC_INVALID_ARGUMENT;
    case Status::NotFound: return EC_NOT_FOUND;
    case Status::Busy: return EC_PENDING;
    case Status::StorageError: return EC_STORAGE_FAILURE;
    default: return EC_CONFLICT;
    }
}
bool parsePositive(std::string_view value,std::int64_t &out) {
    if(value.empty()) return false;
    auto parsed=std::from_chars(value.data(),value.data()+value.size(),out);
    return parsed.ec==std::errc{} && parsed.ptr==value.data()+value.size() && out>0;
}
EcStatus readBalance(const EcPhase2Invocation &invocation,EcPhase2AssetSnapshot &snapshot) {
    EcPhase2InvocationAuthorization auth{};
    auth.invocation=invocation.invocation;auth.target=invocation.subject;
    auth.operation=EC_P2_OP_ASSET_READ;auth.asset=EC_P2_ASSET_MONEY;
    EcPhase2InvocationGrant grant{};
    auto status=client.authorize(auth,grant);
    if(status!=EC_OK) return status;
    EcPhase2AssetRequest request{};
    request.meta.capability=grant.capability;request.target=invocation.subject;
    request.asset=EC_P2_ASSET_MONEY;
    return client.asset(request,snapshot);
}
EcStatus requireOwner(const EcPhase2Invocation &invocation) {
    EcPhase2InvocationAuthorization auth{};
    auth.invocation=invocation.invocation;auth.target=invocation.subject;
    auth.operation=EC_P2_OP_ROLE_READ;
    EcPhase2InvocationGrant grant{};
    auto status=client.authorize(auth,grant);
    if(status!=EC_OK) return status;
    EcPhase2QueryRequest request{};
    request.meta.capability=grant.capability;request.target=invocation.subject;
    EcPhase2RoleSnapshot roles{};
    status=client.roles(request,roles);
    return status!=EC_OK?status:(roles.role_mask&EC_P2_ROLE_OWNER)?EC_OK:EC_DENIED;
}
EcStatus EM_CALL onBalance(void *,const EcPhase2Invocation *invocation,EcUtf8Buffer *reply) noexcept {
    try {
        if(!invocation||!reply||invocation->arguments.length) return EC_INVALID_ARGUMENT;
        EcPhase2AssetSnapshot balance{};
        auto status=readBalance(*invocation,balance);
        if(status!=EC_OK) return replyText(reply,"Balance unavailable",status);
        const auto amount=balance.minor_units;
        if(amount<0) return EC_INTERNAL_ERROR;
        const auto fraction=amount%100;
        return replyText(reply,"身上碎银："+std::to_string(amount/100)+"."+
            (fraction<10?"0":"")+std::to_string(fraction)+" 两",EC_OK);
    }catch(...){return EC_INTERNAL_ERROR;}
}
EcStatus EM_CALL onAcquire(void *,const EcPhase2Invocation *invocation,EcUtf8Buffer *reply) noexcept {
    try {
        if(!invocation||!reply||!commerce) return EC_NOT_READY;
        const std::string_view args(invocation->arguments.data,invocation->arguments.length);
        auto space=args.find(' ');std::int64_t count{};
        if(space==std::string_view::npos||!parsePositive(args.substr(space+1),count))
            return replyText(reply,"usage: acquire <itemId> <quantity>",EC_INVALID_ARGUMENT);
        EcPhase2AssetSnapshot balance{};
        auto access=readBalance(*invocation,balance);
        if(access!=EC_OK) return access;
        auto result=commerce->requestQuotedAcquisition(hex128(invocation->subject),args.substr(0,space),
            count,hex128(invocation->request_id),wall());
        if(result.status!=Status::Ok||!result.order)
            return replyText(reply,"Acquisition rejected",domainStatus(result.status));
        return replyText(reply,std::to_string(result.order->id)+" "+std::to_string(result.order->amountMinor)+
            " "+result.order->status,EC_OK);
    }catch(...){return EC_INTERNAL_ERROR;}
}
EcStatus EM_CALL onAcquireCancel(void *,const EcPhase2Invocation *invocation,EcUtf8Buffer *reply) noexcept {
    try {
        if(!invocation||!reply||!commerce) return EC_NOT_READY;
        std::int64_t id{};
        if(!parsePositive({invocation->arguments.data,invocation->arguments.length},id)) return EC_INVALID_ARGUMENT;
        EcPhase2AssetSnapshot balance{};
        auto access=readBalance(*invocation,balance);
        if(access!=EC_OK) return access;
        auto order=commerce->quotedAcquisition(id);
        if(order.status!=Status::Ok||!order.order) return domainStatus(order.status);
        if(order.order->requesterUuid!=hex128(invocation->subject)) return EC_DENIED;
        if(order.order->status=="cancelled") return replyText(reply,"Acquisition cancelled",EC_OK);
        auto status=commerce->cancelAcquisition(id,hex128(invocation->subject),wall());
        return replyText(reply,status==Status::Ok?"Acquisition cancelled":"Cancellation rejected",domainStatus(status));
    }catch(...){return EC_INTERNAL_ERROR;}
}
EcStatus EM_CALL onAcquireApprove(void *,const EcPhase2Invocation *invocation,EcUtf8Buffer *reply) noexcept {
    try {
        if(!invocation||!reply||!commerce) return EC_NOT_READY;
        // Only a real Core-authenticated Owner can attest that the physical items were received.
        // A player request never supplies a payment amount or grants itself an ADD capability.
        auto access=requireOwner(*invocation);
        if(access!=EC_OK) return access;
        const std::string_view args(invocation->arguments.data,invocation->arguments.length);
        const auto split=args.find(' ');std::int64_t id{};
        if(split==std::string_view::npos||args.substr(split+1)!="items-received"||
            !parsePositive(args.substr(0,split),id))
            return replyText(reply,"usage: acquire-approve <id> items-received",EC_INVALID_ARGUMENT);
        const auto order=commerce->quotedAcquisition(id);
        if(order.status!=Status::Ok||!order.order) return domainStatus(order.status);
        const auto target=parse128(order.order->requesterUuid);
        if(zero(target)) return EC_INVALID_ARGUMENT;
        Charge charge{*invocation};
        const auto outcome=commerce->settle(hex128(invocation->subject),hex128(invocation->request_id),
            "acquisition:"+std::to_string(id),args,wall(),[&](std::int64_t) {
                if(commerce->fulfillQuotedAcquisition(id)!=Status::Ok) return Payment::Rejected;
                return charge.submit(EC_P2_OP_ASSET_ADD,{},order.order->amountMinor,
                    "Commerce acquisition approved",0,target);
            });
        return charge.result(reply,outcome,"Acquisition paid");
    }catch(...){return EC_INTERNAL_ERROR;}
}
struct RouteSpec { const char *name; uint64_t operations; EcPhase2CommandCallback callback; };
constexpr uint64_t op(uint32_t code){return UINT64_C(1)<<(code-1);}
constexpr RouteSpec routes[]{
    {"transfer",op(EC_P2_OP_TRANSFER),onTransfer},
    {"gift",op(EC_P2_OP_ASSET_DEDUCT),onGift},
    {"list",op(EC_P2_OP_ASSET_READ),onList},
    {"buy",op(EC_P2_OP_TRANSFER),onBuy},
    {"balance",op(EC_P2_OP_ASSET_READ),onBalance},
    {"acquire",op(EC_P2_OP_ASSET_READ),onAcquire},
    {"acquire-cancel",op(EC_P2_OP_ASSET_READ),onAcquireCancel},
    {"acquire-approve",op(EC_P2_OP_ROLE_READ)|op(EC_P2_OP_ASSET_ADD),onAcquireApprove},
};
void removeRoutes(std::size_t count) noexcept {
    while(count) {
        EcPhase2RouteRemovalRequest removal{};
        removal.route_id=ecView(routes[--count].name);
        (void)client.unregisterRoute(removal);
    }
}
} // namespace

extern "C" EM_EXPORT const EmModuleDescriptor *EM_CALL EternalModule_GetDescriptor() noexcept {
    return &descriptor;
}
extern "C" EM_EXPORT EmStatus EM_CALL EternalModule_Load(const EmHostContext *context) noexcept {
    if (loaded)
        return EM_CONFLICT;
    if (!context || !accepts(*context) || !context->instance || !context->query_service ||
        !context->log)
        return EM_ABI_MISMATCH;
    if ((context->capabilities & descriptor.required_host_capabilities) !=
        descriptor.required_host_capabilities)
        return EM_UNSUPPORTED;
    host = *context;
    loaded = true;
    return EM_OK;
}
extern "C" EM_EXPORT EmStatus EM_CALL EternalModule_Enable() noexcept {
    try {
        if (!loaded)
            return EM_NOT_READY;
        if (enabled)
            return EM_CONFLICT;
        const auto discovered = Phase2Client::discover(host, caps, client);
        if (discovered != EM_OK)
            return discovered;
#ifdef ETERNAL_COMMERCE_VALIDATION_BUILD
        client.setDevelopmentValidation(true);
#endif
        auto directory = std::filesystem::u8path(
            std::string(host.data_directory.data, host.data_directory.length));
        std::filesystem::create_directories(directory);
        auto u8path = (directory / "commerce.sqlite3").u8string();
        commerce = std::make_unique<eternal::commerce::Commerce>(
            std::string(reinterpret_cast<const char *>(u8path.data()), u8path.size()));
        std::size_t registered=0;
        for(const auto &spec:routes) {
            EcPhase2CommandRouteRequest route{};
            route.route_id=ecView(spec.name);route.operation_mask=spec.operations;
            route.callback=spec.callback;
            const auto status=client.registerRoute(route);
            if(status!=EC_OK) {
                removeRoutes(registered);commerce.reset();client.reset();return status;
            }
            ++registered;
        }
#ifdef ETERNAL_COMMERCE_VALIDATION_BUILD
        EcPhase2ConsumerRegistrationRequest registration{};
        registration.local_key = ecView("delivery");
        EcPhase2ConsumerRegistration consumerRegistration{};
        if (client.registerConsumer(registration, consumerRegistration) != EC_OK) {
            removeRoutes(registered);
            commerce.reset();
            client.reset();
            return EM_UNSUPPORTED;
        }
        deliveryConsumer = consumerRegistration.consumer;
        EmSubscription subscription{sizeof(subscription), EM_STRUCT_VERSION,
                                    view("core.outbox.changed"), onOutboxNotice, nullptr, 0};
        uint64_t token{};
        if (host.subscribe(host.instance, &subscription, &token) != EM_OK) {
            deliveryConsumer = {};
            removeRoutes(registered);
            commerce.reset();
            client.reset();
            return EM_UNSUPPORTED;
        }
#endif
        enabled = true;
#ifdef ETERNAL_COMMERCE_VALIDATION_BUILD
        (void)pollDelivery();
#endif
        host.log(host.instance, EM_LOG_INFO, view("Commerce enabled; routes registered"));
        return EM_OK;
    } catch (...) {
        enabled = false;
        commerce.reset();
        client.reset();
        return EM_INTERNAL_ERROR;
    }
}
extern "C" EM_EXPORT EmStatus EM_CALL EternalModule_Disable() noexcept {
    if(enabled) removeRoutes(std::size(routes));
    deliveryConsumer = {};
    enabled = false;
    commerce.reset();
    client.reset();
    return EM_OK;
}
extern "C" EM_EXPORT EmStatus EM_CALL EternalModule_Unload() noexcept {
    if (enabled)
        return EM_CONFLICT;
    loaded = false;
    host = {};
    return EM_OK;
}
