#include "EternalSDK/Core/Phase2Client.hpp"
#include "domain/Commerce.hpp"
#include "domain/SystemMarket.hpp"
#include <array>
#include <charconv>
#include <cstring>
#include <chrono>
#include <filesystem>
#include <fstream>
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
eternal::commerce::SystemMarket systemMarket;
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
            // A Core outbox record describes an asset/role change, not an inventory grant.
            // Commit its immutable reference first. A replay after a lost ACK is harmless.
            const auto saved = commerce->recordCoreEvent(event.event.event_id,
                                                        hex128(event.event.receipt_id), wall());
            if (saved != eternal::commerce::Status::Ok) {
                EcPhase2ConsumerRetryRequest retry{};
                retry.consumer = deliveryConsumer;
                retry.delivery = event.delivery;
                retry.event_id = event.event.event_id;
                retry.request_id = {++deliverySerial, UINT64_C(0xcc02)};
                retry.delay_ms = saved == eternal::commerce::Status::Busy ? 0 : 60000;
                retry.error = ecView("Commerce receipt unavailable; not acknowledged");
                result = client.retryConsumer(retry);
                if (result != EC_OK)
                    return result;
                continue;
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
        const auto result = commerce->fundGift(senderUuid, key, shareMinor, recipients, wall(),
            [&](std::int64_t amount) {
                return charge.submit(EC_P2_OP_ASSET_DEDUCT, {}, amount, "Commerce gift");
            });
        return charge.result(reply, result.status,
                             "Commerce gift accepted " + std::to_string(result.giftId));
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
                if (!sale)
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
EcStatus bankReadRequest(const EcPhase2Invocation &invocation,EcPhase2AssetRequest &request) {
    EcPhase2InvocationAuthorization auth{};
    auth.invocation=invocation.invocation;auth.target=invocation.subject;
    auth.operation=EC_P2_OP_ASSET_READ;auth.asset=EC_P2_ASSET_MONEY;
    EcPhase2InvocationGrant grant{};
    auto status=client.authorize(auth,grant);
    if(status!=EC_OK) return status;
    request={};
    request.meta.capability=grant.capability;request.target=invocation.subject;
    request.asset=EC_P2_ASSET_MONEY;
    return EC_OK;
}
EcStatus readBalance(const EcPhase2Invocation &invocation,EcPhase2AssetSnapshot &snapshot) {
    EcPhase2AssetRequest request{};
    const auto status=bankReadRequest(invocation,request);
    return status==EC_OK?client.asset(request,snapshot):status;
}
EcStatus EM_CALL onTransferQuote(void *, const EcPhase2Invocation *invocation,
                                EcUtf8Buffer *reply) noexcept {
    try {
        if (!invocation || !reply || !commerce) return EC_NOT_READY;
        std::int64_t amount{};
        if (!invocation->arguments.length || !invocation->arguments.data ||
            !parsePositive({invocation->arguments.data, invocation->arguments.length}, amount))
            return replyText(reply,"用法：transfer-quote <转账金额，最小货币单位>",
                             EC_INVALID_ARGUMENT);
        EcPhase2AssetSnapshot snapshot{};
        const auto access = readBalance(*invocation, snapshot);
        if (access != EC_OK) return access;
        const auto quote = commerce->previewTransfer(hex128(invocation->subject), amount, wall());
        if (quote.status != Status::Ok)
            return replyText(reply, "无法报价：金额须足以覆盖内扣手续费", domainStatus(quote.status));
        return replyText(reply, "转账预览（最小货币单位）：总扣 " + std::to_string(amount) +
            " / 免税 " + std::to_string(quote.taxFreeMinor) + " / 手续费 " +
            std::to_string(quote.taxMinor) + " / 到账 " + std::to_string(quote.netMinor) +
            "。未扣款；提交时以实时额度为准。", EC_OK);
    } catch (...) { return EC_INTERNAL_ERROR; }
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
EcStatus EM_CALL onGiftClaim(void *, const EcPhase2Invocation *invocation,
                             EcUtf8Buffer *reply) noexcept {
    try {
        if (!invocation || !reply || !commerce)
            return EC_NOT_READY;
        std::int64_t id{};
        if (!parsePositive({invocation->arguments.data, invocation->arguments.length}, id))
            return replyText(reply, "usage: gift-claim <giftId>", EC_INVALID_ARGUMENT);
        EcPhase2AssetSnapshot balance{};
        const auto access = readBalance(*invocation, balance);
        if (access != EC_OK)
            return access;
        const auto claim = commerce->reserveGiftShare(id, hex128(invocation->subject),
                                                      hex128(invocation->request_id), wall());
        if (claim.status != Status::Ok)
            return replyText(reply, "Gift reservation unavailable", domainStatus(claim.status));
        return replyText(reply, "Gift reserved; credit requires settlement. Ticket " +
                                    std::to_string(claim.ticket), EC_OK);
    } catch (...) {
        return EC_INTERNAL_ERROR;
    }
}

// Core API 1.3 only allows a live actor with MoneyAdjust to credit a wallet.
// The queue is read-only; the Owner approves an explicit immutable ticket/refund.
EcStatus EM_CALL onGiftSettle(void *, const EcPhase2Invocation *invocation,
                              EcUtf8Buffer *reply) noexcept {
    try {
        if (!invocation || !reply || !commerce)
            return EC_NOT_READY;
        const auto access = requireOwner(*invocation);
        if (access != EC_OK)
            return access;
        const std::string_view args(invocation->arguments.data, invocation->arguments.length);
        if (args.empty()) {
            const auto next = commerce->nextGiftDue(wall());
            if (next.status == Status::NotFound)
                return replyText(reply, "No gift payment ready", EC_OK);
            if (next.status != Status::Ok)
                return domainStatus(next.status);
            return replyText(reply, "Due " + std::to_string(next.amountMinor) +
                " minor: invoke commerce gift-settle " + std::to_string(next.giftId) + " " +
                (next.ticket ? std::to_string(next.ticket) : "refund"), EC_OK);
        }
        const auto split = args.find(' ');
        std::int64_t id{}, ticket{};
        if (split == std::string_view::npos || !parsePositive(args.substr(0, split), id) ||
            (args.substr(split + 1) != "refund" && !parsePositive(args.substr(split + 1), ticket)))
            return replyText(reply, "usage: gift-settle [<giftId> <ticket|refund>]",
                             EC_INVALID_ARGUMENT);
        Charge charge{*invocation};
        const auto result = commerce->settleGift(id, ticket, hex128(invocation->subject),
            hex128(invocation->request_id), wall(), [&](std::string_view player, std::int64_t amount) {
                const auto target = parse128(player);
                if (zero(target))
                    return Payment::Rejected;
                const auto reason = "Commerce gift " + std::to_string(id) +
                    (ticket ? " ticket " + std::to_string(ticket) : " refund");
                return charge.submit(EC_P2_OP_ASSET_ADD, {}, amount, reason, 0, target);
            });
        return charge.result(reply, result.status, (ticket ? "Gift credited " : "Gift refunded ") +
                                                       std::to_string(result.amountMinor));
    } catch (...) {
        return EC_INTERNAL_ERROR;
    }
}

std::string twoDigits(std::uint64_t number) {
    return (number<10?"0":"")+std::to_string(number);
}
std::string silver(std::int64_t amount) {
    const auto magnitude=amount<0?UINT64_C(0)-static_cast<std::uint64_t>(amount):static_cast<std::uint64_t>(amount);
    return (amount<0?"-":"")+std::to_string(magnitude/100)+"."+twoDigits(magnitude%100)+" 两";
}
std::string ledgerTime(std::int64_t timeMs) {
    using namespace std::chrono;
    const sys_seconds instant{seconds{timeMs/1000}+hours{8}};
    const auto date=floor<days>(instant);
    const year_month_day ymd{date};
    const hh_mm_ss clock{instant-date};
    return std::to_string(static_cast<int>(ymd.year()))+"-"+twoDigits(static_cast<unsigned>(ymd.month()))+
           "-"+twoDigits(static_cast<unsigned>(ymd.day()))+" "+twoDigits(clock.hours().count())+
           ":"+twoDigits(clock.minutes().count());
}
EcStatus EM_CALL onRichList(void *,const EcPhase2Invocation *invocation,EcUtf8Buffer *reply) noexcept {
    try {
        if(!invocation||!reply||invocation->arguments.length)return EC_INVALID_ARGUMENT;
        EcPhase2AssetRequest request{};
        auto status=bankReadRequest(*invocation,request);
        EcPhase2CoinLeaders page{};
        if(status==EC_OK)status=client.coinLeaders(request,page);
        if(status!=EC_OK)return replyText(reply,"富甲榜暂不可用",status);
        std::string text="富甲榜";
        if(!page.count)text+="：暂无上榜玩家";
        for(uint32_t i=0;i<page.count;++i) {
            std::string name(page.rows[i].name,page.rows[i].name_length);
            // Do not interpret display names as Bedrock formatting codes.
            for(std::size_t pos=0;(pos=name.find("§",pos))!=std::string::npos;pos+=2)
                name.replace(pos,2,"·");
            text+=" ｜ "+std::to_string(i+1)+". "+name;
        }
        return replyText(reply,text,EC_OK);
    }catch(...){return EC_INTERNAL_ERROR;}
}
EcStatus EM_CALL onLedger(void *,const EcPhase2Invocation *invocation,EcUtf8Buffer *reply) noexcept {
    try {
        if(!invocation||!reply||invocation->arguments.length)return EC_INVALID_ARGUMENT;
        EcPhase2AssetRequest request{};
        auto status=bankReadRequest(*invocation,request);
        EcPhase2CoinLedger page{};
        if(status==EC_OK)status=client.coinLedger(request,page);
        if(status!=EC_OK)return replyText(reply,"钱庄账簿暂不可用",status);
        if(!page.count)return replyText(reply,"钱庄账簿：暂无银两收支",EC_OK);
        std::string text="钱庄账簿 · 最近 "+std::to_string(page.count)+" 笔（北京时间）";
        for(uint32_t i=0;i<page.count;++i) {
            const auto& row=page.rows[i];
            if(row.created_at_unix_ms<0||row.created_at_unix_ms>253402271999999LL||row.balance_after<0)
                return EC_STORAGE_FAILURE;
            text+=" ｜ "+ledgerTime(row.created_at_unix_ms)+" "+(row.delta>0?"+":"")+
                  silver(row.delta)+"，余 "+silver(row.balance_after);
        }
        return replyText(reply,text,EC_OK);
    }catch(...){return EC_INTERNAL_ERROR;}
}
EcStatus EM_CALL onList(void *, const EcPhase2Invocation *invocation, EcUtf8Buffer *reply) noexcept {
    try {
        if (!invocation || !reply || !reply->data || !reply->capacity || !invocation->arguments.length)
            return EC_INVALID_ARGUMENT;
        if (!commerce)
            return EC_NOT_READY;
        EcPhase2AssetSnapshot snapshot{};
        const auto access = readBalance(*invocation, snapshot);
        if (access != EC_OK)
            return access;
        const std::string_view args(invocation->arguments.data, invocation->arguments.length);
        const auto space = args.find(' ');
        std::int64_t value{};
        if (space == std::string_view::npos || !space || !parsePositive(args.substr(space + 1), value))
            return replyText(reply, "usage: list <custodyRef> <priceMinor> | list cancel <id>",
                             EC_INVALID_ARGUMENT);
        const auto seller = hex128(invocation->subject);
        const auto time = wall();
        const auto sweep = commerce->returnDueConsignments(time);
        if (sweep != Status::Ok)
            return domainStatus(sweep);
        const auto reference = args.substr(0, space);
        if (reference == "cancel") {
            const auto status = commerce->cancelConsignment(value, seller, time);
            return replyText(reply, status == Status::Ok ? "Return queued" : "Cancel rejected",
                             domainStatus(status));
        }
        const auto result = commerce->listCustody(seller, reference, value,
                                                  hex128(invocation->request_id), time);
        if (!result.consignment)
            return replyText(reply, "Verified custody required", domainStatus(result.status));
        return replyText(reply, std::to_string(result.consignment->id), EC_OK);
    } catch (...) {
        return EC_INTERNAL_ERROR;
    }
}

EcStatus EM_CALL onDelivery(void *, const EcPhase2Invocation *invocation,
                            EcUtf8Buffer *reply) noexcept {
    try {
        if (!invocation || !reply || !reply->data || !reply->capacity || !invocation->arguments.length)
            return EC_INVALID_ARGUMENT;
        if (!commerce)
            return EC_NOT_READY;
        const auto access = requireOwner(*invocation);
        if (access != EC_OK)
            return access;
        const std::string_view args(invocation->arguments.data, invocation->arguments.length);
        if (args == "queue") {
            const auto sweep = commerce->returnDueConsignments(wall());
            if (sweep != Status::Ok)
                return domainStatus(sweep);
            std::string summary;
            for (const auto &row : commerce->reconcilingDeliveries(20))
                summary += std::to_string(row.id) + ":" + std::to_string(row.attemptCount) +
                           " reconciling " + row.item + " ｜ ";
            return replyText(reply, summary.empty() ? "No reviews pending" : summary, EC_OK);
        }
        const auto first = args.find(' ');
        const auto second = first == std::string_view::npos ? first : args.find(' ', first + 1);
        std::int64_t id{}, attempt{};
        if (second == std::string_view::npos || !parsePositive(args.substr(0, first), id) ||
            !parsePositive(args.substr(first + 1, second - first - 1), attempt))
            return replyText(reply, "usage: delivery queue | delivery <id> <attempt> delivered|not-delivered",
                             EC_INVALID_ARGUMENT);
        const auto result = args.substr(second + 1);
        if (result != "delivered" && result != "not-delivered")
            return EC_INVALID_ARGUMENT;
        using eternal::commerce::DeliveryReview;
        const auto decision = result == "delivered" ? DeliveryReview::Delivered
                                                    : DeliveryReview::NotDelivered;
        const auto status = commerce->reviewDelivery(id, attempt, decision, hex128(invocation->subject),
                                                     hex128(invocation->request_id), wall());
        return replyText(reply, status == Status::Ok ? "Review recorded" : "Review rejected",
                         domainStatus(status));
    } catch (...) {
        return EC_INTERNAL_ERROR;
    }
}

EcStatus EM_CALL onBalance(void *,const EcPhase2Invocation *invocation,EcUtf8Buffer *reply) noexcept {
    try {
        if(!invocation||!reply||invocation->arguments.length) return EC_INVALID_ARGUMENT;
        EcPhase2AssetSnapshot balance{};
        auto status=readBalance(*invocation,balance);
        if(status!=EC_OK) return replyText(reply,"Balance unavailable",status);
        const auto amount=balance.minor_units;
        if(amount<0) return EC_INTERNAL_ERROR;
        return replyText(reply,"身上碎银："+silver(amount),EC_OK);
    }catch(...){return EC_INTERNAL_ERROR;}
}
EcStatus EM_CALL onConsignmentShelf(void *, const EcPhase2Invocation *invocation,
                                   EcUtf8Buffer *reply) noexcept {
    try {
        if (!invocation || !reply || !commerce) return EC_NOT_READY;
        EcPhase2AssetSnapshot snapshot{};
        const auto access = readBalance(*invocation, snapshot);
        if (access != EC_OK) return access;
        std::string_view args;
        if (invocation->arguments.length) {
            if (!invocation->arguments.data) return EC_INVALID_ARGUMENT;
            args = {invocation->arguments.data, invocation->arguments.length};
        }
        const bool mine = args == "mine";
        if (!args.empty() && !mine && (!args.starts_with("search ") || args.size() <= 7))
            return replyText(reply,"用法：stalls [mine | search <关键词>]",EC_INVALID_ARGUMENT);
        const auto rows = commerce->marketListings(args.starts_with("search ") ? args.substr(7)
            : std::string_view{}, mine ? hex128(invocation->subject) : std::string{}, wall());
        if (rows.status != Status::Ok)
            return replyText(reply,"无法读取大侠商铺",domainStatus(rows.status));
        std::string out = mine ? "我的寄售（最近 12 项）" : "大侠商铺（最近 12 项）";
        if (rows.rows.empty()) out += "：暂无符合条件的托管商品";
        for (const auto& row : rows.rows) {
            auto name = row.displayName;
            for(std::size_t i=0;(i=name.find("§",i))!=std::string::npos;i+=2)
                name.replace(i,2,"·");
            out += " ｜ #" + std::to_string(row.id) + " " + name + " (" + row.item +
                   ") " + silver(row.priceMinor) + " / " + row.state;
        }
        return replyText(reply,out,EC_OK);
    } catch (...) { return EC_INTERNAL_ERROR; }
}

EcStatus EM_CALL onSystemMarket(void *,const EcPhase2Invocation *invocation,
                               EcUtf8Buffer *reply) noexcept {
    try {
        if (!invocation || !reply || !commerce) return EC_NOT_READY;
        EcPhase2AssetSnapshot snapshot{};
        const auto access = readBalance(*invocation, snapshot);
        if (access != EC_OK) return access;
        const auto length = invocation->arguments.length;
        if (!length) {
            std::string out = "江湖集市（仅报价，尚不扣款或发货）";
            const auto startSize = out.size();
            for (const auto& item : eternal::commerce::marketItems) {
                const auto offer = systemMarket.quote(item.id, 1);
                if (!offer) continue;
                out += " ｜ "; out += item.stall; out += " / "; out += item.label;
                out += " "; out += item.id; out += " "; out += std::to_string(offer.totalMinor);
            }
            if (out.size() == startSize) out += "：暂无已审核的售价";
            return replyText(reply, out, EC_OK);
        }
        if (!invocation->arguments.data) return EC_INVALID_ARGUMENT;
        const std::string_view args(invocation->arguments.data, length);
        std::int64_t quantity{};
        const auto split = args.find(' ');
        if (split == args.npos || !parsePositive(args.substr(split+1),quantity) || quantity > 64)
            return replyText(reply,"用法：market <itemId> <数量 1–64>",EC_INVALID_ARGUMENT);
        const auto quote = systemMarket.quote(args.substr(0,split), quantity);
        if (!quote) return replyText(reply,"无已审核报价",EC_NOT_FOUND);
        return replyText(reply,std::string(quote.item->label)+" × "+std::to_string(quantity)
            +"，报价 "+std::to_string(quote.totalMinor)+"（最小货币单位，未扣款）",EC_OK);
    } catch (...) { return EC_INTERNAL_ERROR; }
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
    {"transfer-quote",op(EC_P2_OP_ASSET_READ),onTransferQuote},
    {"gift",op(EC_P2_OP_ASSET_DEDUCT),onGift},
    {"gift-claim",op(EC_P2_OP_ASSET_READ),onGiftClaim},
    {"gift-settle",op(EC_P2_OP_ROLE_READ)|op(EC_P2_OP_ASSET_ADD),onGiftSettle},
    {"list",op(EC_P2_OP_ASSET_READ),onList},
    {"delivery",op(EC_P2_OP_ROLE_READ),onDelivery},
    {"buy",op(EC_P2_OP_TRANSFER),onBuy},
    {"balance",op(EC_P2_OP_ASSET_READ),onBalance},
    {"market",op(EC_P2_OP_ASSET_READ),onSystemMarket},
    {"stalls",op(EC_P2_OP_ASSET_READ),onConsignmentShelf},
    {"rich-list",op(EC_P2_OP_ASSET_READ),onRichList},
    {"ledger",op(EC_P2_OP_ASSET_READ),onLedger},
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
        systemMarket = {};
        const auto marketPath = directory / "market-prices.txt";
        std::error_code marketError;
        if (std::filesystem::exists(marketPath, marketError) && !marketError) {
            const auto regular = std::filesystem::is_regular_file(marketPath, marketError);
            const auto size = regular && !marketError
                ? std::filesystem::file_size(marketPath, marketError) : 0;
            std::ifstream marketFile;
            if (regular && !marketError && size <= 16384) marketFile.open(marketPath, std::ios::binary);
            if (!marketFile || !systemMarket.load(marketFile))
                host.log(host.instance, EM_LOG_WARNING, view("Market price snapshot rejected; no offers"));
        }
        auto u8path = (directory / "commerce.sqlite3").u8string();
        commerce = std::make_unique<eternal::commerce::Commerce>(
            std::string(reinterpret_cast<const char *>(u8path.data()), u8path.size()));
        const auto startupTime = wall();
        if (commerce->recoverInterruptedDeliveries(startupTime) != Status::Ok ||
            commerce->returnDueConsignments(startupTime) != Status::Ok) {
            commerce.reset();
            client.reset();
            return EM_INTERNAL_ERROR;
        }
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
