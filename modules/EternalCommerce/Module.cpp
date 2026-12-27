#include "EternalSDK/Commerce/native_consignment_expiry_abi.h"
#include "EternalSDK/Commerce/acquisition_wire.hpp"
#include "EternalSDK/Core/Phase2Client.hpp"
#include "EternalSDK/Core/commerce_inventory_abi.h"
#include "EternalSDK/Encounters/native_encounter_items_abi.h"
#include "EternalSDK/Encounters/encounter_item.hpp"
#include "EternalSDK/Life/native_starter_items_abi.h"
#include "EternalSDK/Life/native_checkin_material_abi.h"
#include "EternalSDK/Life/native_checkin_material_proof_abi.h"
#include "domain/Commerce.hpp"
#include "domain/SystemMarket.hpp"
#include "domain/MakeupEconomy.hpp"
#include "domain/StreakMaterialPolicy.hpp"
#include "EternalSDK/Life/native_makeup_reservation_abi.h"
#include "EternalSDK/Life/native_makeup_material_preflight_abi.h"
#include "domain/Sha256.hpp"
#include <algorithm>
#include <array>
#include <charconv>
#include <cstring>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <string>
#include <sstream>
#include <utility>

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
std::string marketCandidateDigest;
#ifdef ETERNAL_COMMERCE_VALIDATION_BUILD
std::optional<eternal::commerce::MakeupEconomyPolicy> makeupCandidate;
#endif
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
                   std::string_view reason, std::int64_t tax = 0, EcPlayerId target = {},
                   EcId128 settlementKey = {}, EcPhase2Submission* evidence = nullptr,
                   bool preserveOverflowRejection = false) {
        if(evidence)*evidence={};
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
        mutation.meta.idempotency_key = zero(settlementKey) ? invocation.request_id : settlementKey;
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
        if (status == EC_OK && submission.state == EC_RECEIPT_COMMITTED) {
            // Acquisition and confirmed consignment may require durable provenance. Keep
            // the result of this exact actor/module/idempotency-key submission.
            if(evidence) {
                if(submission.struct_size!=sizeof(submission)||submission.struct_version!=EC_PHASE2_STRUCT_VERSION||
                   submission.result!=EC_OK||submission.reserved0||submission.reserved1||zero(submission.receipt_id)||
                   submission.request_id.low!=invocation.request_id.low||submission.request_id.high!=invocation.request_id.high)
                    return Payment::Unknown;
                *evidence=submission;
            }
            return Payment::Committed;
        }
        // Keep custody and the original pending key until the Owner's separate
        // scoped lookup validates the exact persistent overflow receipt.
        if(preserveOverflowRejection&&status==EC_LIMIT_EXCEEDED&&!zero(submission.receipt_id))
            return Payment::Unknown;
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
        if (!invocation->arguments.data || !invocation->arguments.length)
            return EC_INVALID_ARGUMENT;
        const std::string_view original(invocation->arguments.data, invocation->arguments.length);
        const bool confirm=original.starts_with("confirm ");
        auto args=confirm?original.substr(8):original;
        const auto space=args.find(' ');
        if(space!=32)return replyText(reply,"需提供准确收款人和金额。",EC_INVALID_ARGUMENT);
        const auto recipient=parse128(args.substr(0,32));
        args.remove_prefix(space+1);
        const auto split=args.find(' ');
        const auto amountText=args.substr(0,split);
        auto number=[](std::string_view value,std::int64_t& out){
            if(value.empty() || (value.size()>1 && value.front()=='0'))return false;
            const auto parsed=std::from_chars(value.data(),value.data()+value.size(),out);
            return parsed.ec==std::errc{} && parsed.ptr==value.data()+value.size() && out>=0;
        };
        std::int64_t amount{},expectedFee{};
        if(zero(recipient)||!number(amountText,amount)||amount<=0||
           (!confirm&&split!=std::string_view::npos)||
           (confirm&&(split==std::string_view::npos||!number(args.substr(split+1),expectedFee)||expectedFee>=amount)))
            return replyText(reply,"收款人、金额或确认手续费无效。",EC_INVALID_ARGUMENT);
        const auto senderUuid=hex128(invocation->subject);
        const auto key=hex128(invocation->request_id);
        Charge charge{*invocation};
        bool quoteChanged=false;
        const auto outcome=commerce->settle(senderUuid,key,"transfer:"+senderUuid,original,wall(),
            [&](std::int64_t time) {
                const auto transfer=commerce->recordTransfer(senderUuid,amount,key,time);
                if(transfer.status!=Status::Ok)return Payment::Rejected;
                if(confirm&&transfer.taxMinor!=expectedFee){quoteChanged=true;return Payment::Rejected;}
                return charge.submit(EC_P2_OP_TRANSFER,recipient,amount,"Commerce transfer",transfer.taxMinor);
            });
        if(!confirm)return charge.result(reply,outcome,"Commerce transfer accepted");
        if(outcome==Status::Ok)
            return replyText(reply,"原转账已记账。可查看本人钱庄账簿。单号 "+key,EC_OK);
        if(quoteChanged&&outcome==Status::Conflict)
            return replyText(reply,"当前手续费与确认时不符，未付款。请重新报价。",EC_CONFLICT);
        if(outcome==Status::Busy||outcome==Status::StorageError)
            return replyText(reply,"原转账未能核对，请勿重付。请记下单号 "+key+"，先查本人账簿。",EC_PENDING);
        return replyText(reply,"转账未获批准。单号 "+key,
                         charge.status==EC_OK?EC_DENIED:charge.status);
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
        EcPhase2CoinGiftResult gift{};
        const auto status=client.coinGift(invocation->invocation,gift);
        if(status!=EC_OK)
            return replyText(reply,"Gift funding rejected; usage: gift <shareMinor> <recipients>",status);
        return replyText(reply,"Commerce gift accepted " + hex128(gift.gift_id),EC_OK);
    } catch (...) {
        return EC_INTERNAL_ERROR;
    }
}

EcStatus domainStatus(Status status);

// A validation route may not bypass Host's isolated world proof by opening a menu.
Status legacyConsignmentSweep(std::int64_t at) {
#ifdef ETERNAL_COMMERCE_VALIDATION_BUILD
    (void)at;
    return Status::Ok;
#else
    return commerce->returnDueConsignments(at);
#endif
}


#ifdef ETERNAL_COMMERCE_VALIDATION_BUILD
using ConsignmentTerms=eternal::commerce::ConsignmentCheckout;
bool checkoutPositive(std::string_view text,std::int64_t& value) {
    if(text.empty()||text.front()<'1'||text.front()>'9')return false;
    const auto end=std::from_chars(text.data(),text.data()+text.size(),value);
    return end.ec==std::errc{}&&end.ptr==text.data()+text.size()&&value>0;
}

#ifdef ETERNAL_COMMERCE_VALIDATION_BUILD
EcId128 consignmentExpiryWorld{};
eternal::commerce::ConsignmentExpiryCursor consignmentExpiryCursor{};
EcStatus EM_CALL nativeConsignmentExpiry(EcId128 verifiedWorld) noexcept {
    try {
        if(!enabled||!commerce)return EC_NOT_READY;
        if(!acquisitionId(verifiedWorld))return EC_DENIED;
        if(!acquisitionIdEqual(verifiedWorld,consignmentExpiryWorld)) {
            consignmentExpiryWorld=verifiedWorld;consignmentExpiryCursor={};
        }
        return domainStatus(commerce->returnVerifiedNativeConsignments(wall(),hex128(verifiedWorld),
                                                                      consignmentExpiryCursor));
    }catch(...){return EC_INTERNAL_ERROR;}
}
const EcNativeConsignmentExpiryApi consignmentExpiryApi{sizeof(consignmentExpiryApi),
    EC_NATIVE_CONSIGNMENT_EXPIRY_VERSION,EC_NATIVE_CONSIGNMENT_EXPIRY_MAJOR,EC_NATIVE_CONSIGNMENT_EXPIRY_MINOR,
    nativeConsignmentExpiry};
#endif
std::optional<ConsignmentTerms> parseConsignmentConfirmation(std::string_view fields) {
    std::array<std::string_view,5> parts{};
    for(std::size_t i=0;i<parts.size();++i) {
        const auto split=fields.find(' ');
        if(i+1<parts.size()){
            if(split==0||split==fields.npos)return {};
            parts[i]=fields.substr(0,split);fields.remove_prefix(split+1);
        }else{
            if(split!=fields.npos)return {};
            parts[i]=fields;
        }
    }
    ConsignmentTerms terms{};
    if(!checkoutPositive(parts[0],terms.id)||!checkoutPositive(parts[2],terms.stackCount)||
       terms.stackCount>64||!checkoutPositive(parts[3],terms.priceMinor)||
       parts[1].empty()||parts[1].size()>96||
       parts[1].find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_:./-")!=parts[1].npos||
       parts[4].size()!=64||parts[4].find_first_not_of("0123456789abcdef")!=parts[4].npos)return {};
    terms.item=parts[1];terms.termsHash=parts[4];
    return terms;
}
EcStatus readConsignmentDebitProof(const EcPhase2Invocation& invocation,std::string_view settlementKey,
        std::string_view seller,std::int64_t gross,EcPhase2Receipt& proof) {
    const auto buyer=hex128(invocation.subject);
    const auto key=parse128(settlementKey);
    if(zero(key)||zero(parse128(seller))||gross<=0)return EC_INVALID_ARGUMENT;
    EcPhase2InvocationAuthorization auth{};
    auth.invocation=invocation.invocation;auth.target=invocation.subject;auth.operation=EC_P2_OP_RECEIPT_READ;
    EcPhase2InvocationGrant grant{};
    auto status=client.authorize(auth,grant);
    if(status!=EC_OK)return status;
    if(hex128(grant.subject)!=buyer)return EC_DENIED;
    EcPhase2ReceiptRequest query{};
    query.meta.capability=grant.capability;query.receipt_id=key;
    query.reserved=EC_P2_RECEIPT_CONSIGNMENT_BUY_V1;
    status=client.receipt(query,proof);
    if(status!=EC_OK)return status;
    if(proof.struct_size!=sizeof(proof)||proof.struct_version!=EC_PHASE2_STRUCT_VERSION||
       proof.reserved0||proof.reserved1||proof.flags||zero(proof.receipt_id)||
       hex128(proof.request_id)!=settlementKey||
       proof.operation!=EC_P2_OP_TRANSFER||proof.asset!=EC_P2_ASSET_MONEY||proof.result!=EC_OK||
       proof.state!=EC_RECEIPT_COMMITTED||hex128(proof.target)!=buyer||hex128(proof.recipient)!=seller||
       proof.minor_units!=gross||proof.completed_at_unix_ms==0||
       proof.completed_at_unix_ms>static_cast<uint64_t>(INT64_MAX))return EC_CONFLICT;
    return EC_OK;
}
EcStatus recoverConsignmentPurchase(const EcPhase2Invocation& invocation,std::int64_t order,EcUtf8Buffer* reply) {
    const auto buyer=hex128(invocation.subject);
    const auto original=commerce->consignmentRecoveryIntent(order,buyer);
    if(original.status!=Status::Ok)
        return replyText(reply,"未找到本人可核验的原寄售结算。未变更物品和款项。",domainStatus(original.status));
    EcPhase2Receipt proof{};
    const auto status=readConsignmentDebitProof(invocation,original.settlementKey,original.seller,original.grossMinor,proof);
    if(status!=EC_OK)return replyText(reply,"未证实原寄售款已扣，保留原单，不另扣款或发货。",
        status==EC_NOT_FOUND||status==EC_CONFLICT?EC_PENDING:status);
    const auto done=commerce->recoverConsignment(order,buyer,original,hex128(proof.receipt_id),
        static_cast<std::int64_t>(proof.completed_at_unix_ms),wall());
    return replyText(reply,done==Status::Ok?
        "原寄售结算已补记或此前已完成，可在取件箱查看。没有重复付款或补发。":
        "Core 已确认原付款，但本地订单或托管核验未通过。未补发。",domainStatus(done));
}
EcStatus buyConfirmedConsignment(const EcPhase2Invocation& invocation,const ConsignmentTerms& chosen,
                                  EcUtf8Buffer* reply) {
    const auto buyer=hex128(invocation.subject),key=hex128(invocation.request_id);
    const auto id=std::to_string(chosen.id);
    Charge charge{invocation};
    bool changed=false;
    const auto outcome=commerce->settle(buyer,key,"buy:"+id,"consignment-checkout:"+chosen.termsHash,
        wall(),[&](std::int64_t time) {
        const auto offer=commerce->consignmentCheckout(buyer,time,chosen.id,key);
        if(offer.status!=Status::Ok||offer.rows.size()!=1){changed=true;return Payment::Rejected;}
        const auto& current=offer.rows.front();
        const auto seller=parse128(current.seller);
        if(current.id!=chosen.id||current.item!=chosen.item||current.stackCount!=chosen.stackCount||
           current.priceMinor!=chosen.priceMinor||current.termsHash!=chosen.termsHash||zero(seller)||
           commerce->buyConsignment(chosen.id,buyer,time)!=Status::Ok){
            changed=true;return Payment::Rejected;
        }
        EcPhase2Submission submitted{};
        const auto paid=charge.submit(EC_P2_OP_TRANSFER,seller,current.priceMinor,
            "Commerce buy",current.priceMinor/20,{},invocation.request_id,&submitted);
        if(paid!=Payment::Committed){
            // A transport or original-key mismatch is not evidence of zero debit.
            if(charge.status==EC_CONFLICT||charge.status==EC_ABI_MISMATCH)return Payment::Unknown;
            return paid;
        }
        // Keep the existing pending original if Core paid but local proof or
        // commit fails. buy recover revalidates the exact original terms hash.
        EcPhase2Receipt proof{};
        if(submitted.flags!=0||readConsignmentDebitProof(invocation,key,current.seller,current.priceMinor,proof)!=EC_OK||
           hex128(proof.receipt_id)!=hex128(submitted.receipt_id)||
           proof.completed_at_unix_ms<static_cast<uint64_t>(time))return Payment::Unknown;
        return Payment::Committed;
    },eternal::commerce::PendingSettlementReplay::ReconcileOnly);
    if(outcome==Status::Ok)return replyText(reply,"原寄售单已记账。可在取件箱查看。",EC_OK);
    if(outcome==Status::Busy||outcome==Status::Conflict){
        if(commerce->consignmentRecoveryIntent(chosen.id,buyer).status==Status::Ok)
            return replyText(reply,"原寄售结算待核对。请用 buy recover "+id+"，不要重复购买。",EC_PENDING);
    }
    if(changed)return replyText(reply,"寄售条款、托管或状态不再吻合，未提交新扣款。",EC_CONFLICT);
    return charge.result(reply,outcome,"原寄售单已记账。");
}
#endif

EcStatus EM_CALL onBuy(void *, const EcPhase2Invocation *invocation,
                       EcUtf8Buffer *reply) noexcept {
    try {
        if (!invocation || !reply || !reply->data || !reply->capacity)
            return EC_INVALID_ARGUMENT;
        if (!commerce)
            return replyText(reply, "Commerce not ready", EC_NOT_READY);
        if(!invocation->arguments.data||!invocation->arguments.length)return EC_INVALID_ARGUMENT;
        const std::string_view args(invocation->arguments.data, invocation->arguments.length);
        if(args.starts_with("confirm ")){
#ifdef ETERNAL_COMMERCE_VALIDATION_BUILD
            const auto terms=parseConsignmentConfirmation(args.substr(8));
            if(!terms)return EC_INVALID_ARGUMENT;
            return buyConfirmedConsignment(*invocation,*terms,reply);
#else
            return EC_UNSUPPORTED;
#endif
        }
        auto field=args;
        const auto recovering=field.starts_with("recover ");
        if(recovering)field.remove_prefix(8);
        std::int64_t id = 0;
        const auto parsed = std::from_chars(field.data(),field.data()+field.size(),id);
        if (parsed.ec != std::errc{}||parsed.ptr!=field.data()+field.size()||id<=0||field.starts_with("0"))
            return replyText(reply, "用法：buy <寄售单号> 或 buy recover <原寄售单号>（隔离验证）",EC_INVALID_ARGUMENT);
        if(recovering) {
#ifdef ETERNAL_COMMERCE_VALIDATION_BUILD
            return recoverConsignmentPurchase(*invocation,id,reply);
#else
            return EC_UNSUPPORTED;
#endif
        }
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
            },eternal::commerce::PendingSettlementReplay::ReconcileOnly);
#ifdef ETERNAL_COMMERCE_VALIDATION_BUILD
        if(outcome==Status::Busy||outcome==Status::Conflict){
            if(commerce->consignmentRecoveryIntent(id,buyerUuid).status==Status::Ok)
                return replyText(reply,"原寄售结算待核对，可用 buy recover "+std::to_string(id)+
                    "，不要另开购买。",EC_PENDING);
        }
#endif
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
        if(!invocation->arguments.length||!invocation->arguments.data)return EC_INVALID_ARGUMENT;
        auto input=std::string_view(invocation->arguments.data,invocation->arguments.length);
        const bool ui=input.starts_with("ui ");
        if(ui)input.remove_prefix(3);
        if(!parsePositive(input,amount))
            return replyText(reply,"用法：transfer-quote <转账金额，最小货币单位>",EC_INVALID_ARGUMENT);
        EcPhase2AssetSnapshot snapshot{};
        const auto access = readBalance(*invocation, snapshot);
        if (access != EC_OK) return access;
        const auto quote = commerce->previewTransfer(hex128(invocation->subject), amount, wall());
        if (quote.status != Status::Ok)
            return replyText(reply, "无法报价：金额须足以覆盖内扣手续费", domainStatus(quote.status));
        if(ui){
            if(snapshot.minor_units<amount)return replyText(reply,"本人余额不足。",EC_DENIED);
            return replyText(reply,"bank-v1 "+std::to_string(amount)+" "+std::to_string(quote.taxMinor),EC_OK);
        }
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
        if(!invocation->arguments.data||!invocation->arguments.length)return EC_INVALID_ARGUMENT;
        const std::string_view args(invocation->arguments.data,invocation->arguments.length);
        const auto recovery=args.starts_with("recover ");
        if(args.size()==32||recovery){
            EcPhase2CoinGiftResult gift{};
            const auto status=client.coinGift(invocation->invocation,gift);
            if(status!=EC_OK)
                return replyText(reply,recovery?"未能核验本人的伴礼入账回执；没有再次领取。":
                    "伴礼不可领取、已过期或已领取。用 gift-claim recover <礼包号> 核对本人原回执。",status);
            return replyText(reply,(recovery?"已核验原伴礼入账：":"伴礼入账：")+std::to_string(gift.principal_minor) +
                                   "（最小货币单位），回执 "+hex128(gift.receipt_id)+
                                   (recovery?"。未再次入账。":""),EC_OK);
        }
        // Numbered migration-008 gifts had different custody. Their manual
        // review process is never handed to the new Core worker.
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
        const auto seller = hex128(invocation->subject);
        const auto time = wall();
        if (args.starts_with("withdraw ")) {
            const auto parcel=commerce->returnUnlistedNativeCustody(args.substr(9),seller,time);
            return parcel.delivery
                ? replyText(reply,"Return queued: /ecore custody claim "+std::to_string(parcel.delivery->id),EC_OK)
                : replyText(reply,"No unlisted custody to return",domainStatus(parcel.status));
        }
        const auto space = args.find(' ');
        std::int64_t value{};
        if (space == std::string_view::npos || !space || !parsePositive(args.substr(space + 1), value))
            return replyText(reply, "usage: list <custodyRef> <priceMinor> | list cancel <id> | list withdraw <custodyRef>",
                             EC_INVALID_ARGUMENT);
        const auto sweep = legacyConsignmentSweep(time);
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

bool auditRefValid(std::string_view ref) {
    return ref.starts_with("native:")&&ref.size()==39&&
           ref.substr(7).find_first_not_of("0123456789abcdef")==ref.npos;
}
std::string auditItem(std::string_view item) {
    return !item.empty()&&item.size()<=96&&
           item.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_:./-")==item.npos
        ?std::string(item):"unknown";
}
EcStatus custodyAuditReply(EcUtf8Buffer* reply,std::string_view args) {
    using eternal::commerce::CustodyAuditKind;
    args.remove_prefix(6); // "audit "
    const auto sectionEnd=args.find(' ');
    if(sectionEnd==args.npos)return EC_INVALID_ARGUMENT;
    const auto section=args.substr(0,sectionEnd);
    if(section!="intake"&&section!="parcel")return EC_INVALID_ARGUMENT;
    const auto kind=section=="intake"?CustodyAuditKind::Intake:CustodyAuditKind::Parcel;
    args.remove_prefix(sectionEnd+1);
    const auto modeEnd=args.find(' ');
    if(modeEnd==args.npos)return EC_INVALID_ARGUMENT;
    const auto mode=args.substr(0,modeEnd);
    args.remove_prefix(modeEnd+1);
    if(mode=="list"){
        std::int64_t before{};
        if(args!="0"&&(args.starts_with("0")||!parsePositive(args,before)))return EC_INVALID_ARGUMENT;
        const auto page=commerce->custodyAuditQueue(kind,before);
        if(page.status!=Status::Ok)return domainStatus(page.status);
        std::string out="{\"v\":1,\"mode\":\"list\",\"section\":\""+std::string(section)+
                        "\",\"next\":"+std::to_string(page.next)+",\"rows\":[";
        bool first=true;
        for(const auto& row:page.rows) {
            // use the canonical ID/reference only, never a persisted free-form label.
            if(kind==CustodyAuditKind::Intake&&!auditRefValid(row.reference))return EC_STORAGE_FAILURE;
            if(!first)out+=',';
            first=false;
            const auto ref=kind==CustodyAuditKind::Intake?row.reference:std::to_string(row.cursor);
            out+="{\"cursor\":"+std::to_string(row.cursor)+",\"ref\":\""+ref+
                 "\",\"item\":\""+auditItem(row.item)+"\",\"attempt\":"+std::to_string(row.attempt)+"}";
        }
        return replyText(reply,out+"]}",EC_OK);
    }
    if(mode!="detail")return EC_INVALID_ARGUMENT;
    eternal::commerce::CustodyAuditDetail detail;
    if(kind==CustodyAuditKind::Intake){
        if(!auditRefValid(args))return EC_INVALID_ARGUMENT;
        detail=commerce->intakeAuditDetail(args);
    } else {
        const auto split=args.find(' ');
        std::int64_t id{}, attempt{};
        if(split==args.npos||args.starts_with("0")||args.substr(split+1).starts_with("0")||
           !parsePositive(args.substr(0,split),id)||!parsePositive(args.substr(split+1),attempt))
            return EC_INVALID_ARGUMENT;
        detail=commerce->parcelAuditDetail(id,attempt);
    }
    if(detail.status!=Status::Ok)
        return replyText(reply,"此交割已不在本次待核验队列",domainStatus(detail.status));
    return replyText(reply,"{\"v\":3,\"mode\":\"detail\",\"section\":\""+std::string(section)+
        "\",\"ref\":\""+detail.reference+"\",\"item\":\""+auditItem(detail.item)+
        "\",\"attempt\":"+std::to_string(detail.attempt)+",\"loggedAtMs\":"+std::to_string(detail.loggedAtMs)+
        ",\"quantity\":"+std::to_string(detail.quantity)+",\"slot\":"+std::to_string(detail.slot)+
        ",\"observation\":\""+detail.observation+"\",\"payloadHash\":\""+detail.payloadHash+
        "\",\"attemptHash\":\""+detail.attemptHash+"\",\"beforeHash\":\""+detail.beforeHash+
        "\",\"afterHash\":\""+detail.afterHash+"\""+
        (detail.sourceWorld.empty()?std::string{}:",\"sourceWorld\":\""+detail.sourceWorld+"\"")+
        (detail.streakPackagePlayer.empty()?std::string{}:",\"streakPackagePlayer\":\""+detail.streakPackagePlayer+"\"")+"}",EC_OK);
}

std::optional<std::pair<std::string_view,std::string_view>> auditProofFields(std::string_view tail) {
    if(tail.empty())return {};
    const auto split=tail.find(' ');
    if(split==tail.npos)return std::pair{tail,std::string_view{}}; // Non-native / exact historical replay.
    const auto hash=tail.substr(split+1);
    if(!split||hash.size()!=64||hash.find_first_not_of("0123456789abcdef")!=hash.npos)return {};
    return std::pair{tail.substr(0,split),hash};
}

// This validates archived operator exports from the exact saved slot; a
// generated local attempt hash, game-memory snapshot, or unsupported string
// reference alone is not proof of a streak package delivery.
bool streakPackageReviewArchive(const eternal::commerce::CustodyAuditDetail& d,std::string_view evidence,
                                std::string_view requestedHash,bool delivered,std::int64_t now) {
    namespace fs=std::filesystem;
    using eternal::commerce::detail::sha256;
    if(d.streakPackagePlayer.empty()||d.attempt!=1||d.attemptHash!=requestedHash||
       !streakMaterialHex(evidence,64)||now<d.loggedAtMs)return false;
    const auto dir=host.config_directory;
    if(!dir.data||!dir.length)return false;
    const auto root=fs::u8path(std::string_view(dir.data,dir.length))/"streak-package-review-v1";
    const auto archive=root/std::string(evidence);
    if(fs::symlink_status(root).type()!=fs::file_type::directory||
       fs::symlink_status(archive).type()!=fs::file_type::directory)return false;
    const auto read=[&](const char* leaf)->std::optional<std::string> {
        const auto file=archive/leaf;
        if(fs::symlink_status(file).type()!=fs::file_type::regular)return {};
        std::array<char,8193> bytes{};
        std::ifstream input(file,std::ios::binary);
        if(!input)return {};
        input.read(bytes.data(),bytes.size());
        if(input.bad()||!input.eof()||input.gcount()<1||input.gcount()>8192)return {};
        return std::string(bytes.data(),static_cast<std::size_t>(input.gcount()));
    };
    const auto manifest=read("review.txt"),before=read("before.slot"),saved=read("saved.slot"),reload=read("reload.slot"),
        saveTrace=read("save.trace"),reloadTrace=read("reload.trace");
    if(!manifest||sha256(*manifest)!=evidence||!before||!saved||!reload||!saveTrace||!reloadTrace||
       *before!=eternal::commerce::parcelEmptySlotCanonical||sha256(*before)!=d.beforeHash||
       *saved!=*reload||sha256(*saved)!=(delivered?d.afterHash:d.beforeHash)||
       (delivered?!saved->starts_with("bds-le1:"):*saved!=*before))return false;
    const auto savedHash=sha256(*saveTrace),reloadHash=sha256(*reloadTrace);
    if(savedHash==reloadHash)return false;
    const std::string exact="version=1\nplayer="+d.streakPackagePlayer+"\nworld="+d.sourceWorld+
        "\nparcel="+d.reference+"\nslot="+std::to_string(d.slot)+"\nattempt="+std::to_string(d.attempt)+
        "\nattempt_sha256="+d.attemptHash+"\ndecision="+(delivered?"delivered":"not-delivered")+
        "\nsave_trace_sha256="+savedHash+"\nreload_trace_sha256="+reloadHash+"\n";
    if(!manifest->starts_with(exact))return false;
    auto remaining=std::string_view(*manifest).substr(exact.size());
    constexpr std::string_view savedKey="saved_at_ms=",reloadKey="reloaded_at_ms=";
    const auto lf=remaining.find('\n');
    if(lf==remaining.npos||!remaining.starts_with(savedKey)||lf<=savedKey.size())return false;
    const auto savedAt=remaining.substr(savedKey.size(),lf-savedKey.size());
    remaining.remove_prefix(lf+1);
    if(!remaining.starts_with(reloadKey)||!remaining.ends_with('\n')||remaining.size()<=reloadKey.size()+1)return false;
    const auto reloadAt=remaining.substr(reloadKey.size(),remaining.size()-reloadKey.size()-1);
    std::int64_t a{},b{};
    return parsePositive(savedAt,a)&&parsePositive(reloadAt,b)&&a>d.loggedAtMs&&b>a&&b<=now;
}

EcStatus EM_CALL onDelivery(void *, const EcPhase2Invocation *invocation,
                            EcUtf8Buffer *reply) noexcept {
    try {
        if (!invocation || !reply || !reply->data || !reply->capacity ||
            !invocation->arguments.data || !invocation->arguments.length)
            return EC_INVALID_ARGUMENT;
        if (!commerce)
            return EC_NOT_READY;
        const auto access = requireOwner(*invocation);
        if (access != EC_OK)
            return access;
        const std::string_view args(invocation->arguments.data, invocation->arguments.length);
        // This branch is read-only and does not trigger a sweep or audit decision.
        // Require the same fresh Core Owner authorization as the existing reviews.
        if (args.starts_with("audit ")) return custodyAuditReply(reply,args);
        if (args=="intake") {
            std::string summary;
            for (const auto& line:commerce->uncertainNativeCustody(10)) {
                if (summary.size()+line.size()+1>1600) break;
                summary+=line+"\n";
            }
            return replyText(reply, summary.empty() ? "No inventory intake reviews" : summary, EC_OK);
        }
        if (args.starts_with("intake ")) {
            const auto review=args.substr(7);
            const auto first=review.find(' ');
            const auto second=first==review.npos?review.npos:review.find(' ',first+1);
            const auto proof=second==review.npos?std::nullopt:auditProofFields(review.substr(second+1));
            if (!proof)
                return replyText(reply,"usage: delivery intake <reference> taken|not-taken <saveEvidenceRef> <attemptHash>",
                                 EC_INVALID_ARGUMENT);
            const auto decision=review.substr(first+1,second-first-1);
            if (decision!="taken" && decision!="not-taken") return EC_INVALID_ARGUMENT;
            const auto result=commerce->reviewNativeCustody(review.substr(0,first),decision=="taken",
                hex128(invocation->subject),hex128(invocation->request_id),wall(),proof->first,proof->second);
            if(result==Status::Invalid&&proof->second.empty())
                return replyText(reply,"New native reviews require the current audit attempt hash",EC_INVALID_ARGUMENT);
            return replyText(reply,result==Status::Ok ? "Saved-inventory intake review recorded" :
                             "Intake review not recorded",domainStatus(result));
        }
        if (args == "queue") {
            const auto sweep = legacyConsignmentSweep(wall());
            if (sweep != Status::Ok)
                return domainStatus(sweep);
            std::string summary;
            for (const auto &row : commerce->reconcilingDeliveries(20))
                summary += std::to_string(row.id) + ":" + std::to_string(row.attemptCount) +
                           " reconciling " + row.item + " ｜ ";
            return replyText(reply, summary.empty() ? "No reviews pending" : summary, EC_OK);
        }
        const auto first = args.find(' ');
        const auto second = first == args.npos ? args.npos : args.find(' ', first + 1);
        const auto third = second == args.npos ? args.npos : args.find(' ', second + 1);
        std::int64_t id{}, attempt{};
        const auto proof=third==args.npos?std::nullopt:auditProofFields(args.substr(third+1));
        if (!proof || !parsePositive(args.substr(0, first), id) ||
            !parsePositive(args.substr(first + 1, second - first - 1), attempt))
            return replyText(reply, "usage: delivery queue | delivery <id> <attempt> delivered|not-delivered <saveEvidenceRef> <attemptHash>",
                             EC_INVALID_ARGUMENT);
        const auto result = args.substr(second + 1,third - second - 1);
        if (result != "delivered" && result != "not-delivered") return EC_INVALID_ARGUMENT;
        using eternal::commerce::DeliveryReview;
        const auto decision = result == "delivered" ? DeliveryReview::Delivered
                                                    : DeliveryReview::NotDelivered;
        const auto reviewedAt=wall();
        const auto original=commerce->delivery(id);
        if(original.delivery&&original.delivery->source.starts_with("streak-pack-v1:")){
            const auto current=commerce->parcelAuditDetail(id,attempt);
            if(current.status!=Status::Ok||!streakPackageReviewArchive(current,proof->first,proof->second,
               decision==DeliveryReview::Delivered,reviewedAt))
                return replyText(reply,"连签补给须核对同一原存档、背包格与尝试的独立保存和重载证据。",EC_DENIED);
        }
        const auto status = commerce->reviewDelivery(id, attempt, decision, hex128(invocation->subject),
            hex128(invocation->request_id),reviewedAt,proof->first,proof->second);
        if(status==Status::Invalid&&proof->second.empty())
            return replyText(reply,"New native reviews require the current audit attempt hash",EC_INVALID_ARGUMENT);
        return replyText(reply,status==Status::Ok?"Saved-inventory parcel review recorded":"Review rejected",
                         domainStatus(status));
    } catch (...) {
        return EC_INTERNAL_ERROR;
    }
}

// No command can inject this payload or call the engine table. Only Host's
// live authenticated connection can start a take or claim for its Core ID.
EcStatus nativeTakeImpl(EcId128 world,EcPlayerId player, EcRequestId request, uint32_t slot, uint32_t stackCount,
    EcUtf8View item, EcUtf8View nbt, EcUtf8View display, EcCommerceApplyStack apply,
    void* context, EcUtf8Buffer* out) noexcept {
    try {
        if (!enabled || !commerce) return EC_NOT_READY;
        if (zero(player) || zero(request) || !apply || !out || !out->data || out->capacity < 40 ||
            item.reserved || nbt.reserved || display.reserved ||
            !item.data || !item.length || item.length > 256 ||
            !nbt.data || !nbt.length || nbt.length > EC_COMMERCE_INVENTORY_MAX_NBT ||
            !display.data || !display.length || display.length > 256 || slot > 8 || !stackCount || stackCount > 64) return EC_INVALID_ARGUMENT;
        const auto ref = "native:" + hex128(request);
        const auto seller = hex128(player);
        const auto started = wall();
        if (apply(context, 0, item, nbt) != EC_COMMERCE_INVENTORY_APPLIED) return EC_NOT_READY;
        const auto saved = commerce->prepareNativeCustody(ref, seller, {item.data,item.length},
            {nbt.data,nbt.length}, {display.data,display.length}, static_cast<int>(slot), static_cast<int>(stackCount), started,
            zero(world)?std::string{}:hex128(world));
        if (saved != Status::Ok) return domainStatus(saved);
        // The immutable intent survived first. A live inventory update is not a
        // player-data commit; only the explicit saved-record review can promote it.
        const auto result = apply(context, 1, item, nbt);
        if (result==EC_COMMERCE_INVENTORY_UNCHANGED) {
            const auto cancelled=commerce->cancelNativeCustody(ref,seller,std::max(started,wall()));
            if (cancelled==Status::Ok) return EC_CONFLICT;
        } else if (result==EC_COMMERCE_INVENTORY_APPLIED) {
            (void)commerce->observeNativeCustody(ref,seller,std::max(started,wall()));
        }
        // Failure of a follow-up write still leaves the original intent on the queue.
        return replyText(out,ref,EC_PENDING);
    } catch (...) { return EC_INTERNAL_ERROR; }
}
EcStatus EC_CALL nativeTake(EcPlayerId player,EcRequestId request,uint32_t slot,uint32_t count,
    EcUtf8View item,EcUtf8View nbt,EcUtf8View display,EcCommerceApplyStack apply,void* ctx,EcUtf8Buffer* out) noexcept {
    return nativeTakeImpl({},player,request,slot,count,item,nbt,display,apply,ctx,out);
}
#ifdef ETERNAL_COMMERCE_VALIDATION_BUILD
EcStatus EC_CALL nativeAcquisitionTake(EcId128 world,EcPlayerId player,EcRequestId request,uint32_t slot,uint32_t count,
    EcUtf8View item,EcUtf8View nbt,EcUtf8View display,EcCommerceApplyStack apply,void* ctx,EcUtf8Buffer* out) noexcept {
    if(zero(world))return EC_DENIED;
    return nativeTakeImpl(world,player,request,slot,count,item,nbt,display,apply,ctx,out);
}
const EcAcquisitionIntakeApi acquisitionIntakeApi{sizeof(acquisitionIntakeApi),
    EC_ACQUISITION_PAYOUT_VERSION,EC_ACQUISITION_PAYOUT_MAJOR,EC_ACQUISITION_PAYOUT_MINOR,nativeAcquisitionTake};
#endif
EcStatus nativeClaimImpl(EcPlayerId player,uint64_t id,EcCommerceApplyStack apply,
    void* context,std::optional<std::int64_t> expectedAttempt,EcCommercePrepareClaim prepare=nullptr,
    const eternal::commerce::StarterItemKey* starter=nullptr,
    const eternal::commerce::CheckinMaterialKey* material=nullptr,
    const eternal::commerce::EncounterItemKey* encounter=nullptr,
    const eternal::commerce::MakeupMaterialKey* makeup=nullptr) noexcept {
    try {
        if (!enabled || !commerce) return EC_NOT_READY;
        if (!id || id > INT64_MAX || zero(player) || !apply) return EC_INVALID_ARGUMENT;
        const auto delivery = commerce->delivery(static_cast<int64_t>(id));
        if (!delivery.delivery || delivery.delivery->playerUuid != hex128(player)) return EC_NOT_FOUND;
        const auto& row = *delivery.delivery;
        // Generic custody commands and older clients cannot claim a world-bound Life parcel.
        if (row.source.starts_with("starter-v1:")!=(starter!=nullptr)) return EC_NOT_FOUND;
        if(row.source.starts_with("checkin-v1:")!=(material!=nullptr))return EC_NOT_FOUND;
        if(row.source.starts_with(encounterItemPrefix)!=(encounter!=nullptr))return EC_NOT_FOUND;
        if(row.source.starts_with(makeupMaterialPrefix)!=(makeup!=nullptr))return EC_NOT_FOUND;
        if(row.source.starts_with("streak-pack-v1:"))return EC_NOT_FOUND;
        if(makeup&&(!prepare||!expectedAttempt||*expectedAttempt!=0||makeup->id!=row.id))return EC_CONFLICT;
        if(encounter&&(!prepare||!expectedAttempt||encounter->originalId!=row.id))return EC_CONFLICT;
        if (starter&&(!prepare||!expectedAttempt||starter->originalId!=row.id))return EC_CONFLICT;
        if (material&&(!prepare||!expectedAttempt||material->originalId!=row.id))return EC_CONFLICT;
        if (row.status == "delivered") return EC_OK;
        if (row.status=="delivering"||row.status=="reconciling")return EC_PENDING;
        if (expectedAttempt&&row.attemptCount!=*expectedAttempt)return EC_CONFLICT;
        const bool custody=(row.source.starts_with("consignment:") ||
                            row.source.starts_with("custody-return:native:")) && row.nbt.starts_with("bds-le1:");
        const bool market=row.source.starts_with("market:") && row.nbt.starts_with("market-v1:") &&
            std::any_of(eternal::commerce::marketItems.begin(),eternal::commerce::marketItems.end(),
                [&](const auto& item){ return item.id==row.item; });
        if (row.status != "pending" || (!custody && !market && !starter && !material && !encounter && !makeup) || row.nbt.size() > EC_COMMERCE_INVENTORY_MAX_NBT)
            return EC_CONFLICT;
        std::optional<eternal::commerce::ParcelSlotPlan> slot;
        if(prepare){
            EcCommerceClaimPlan plan{sizeof(plan),0,{},0};
            if(prepare(context,ecView(row.item),ecView(row.nbt),&plan)!=EC_COMMERCE_INVENTORY_APPLIED)
                return EC_NOT_READY;
            if(plan.struct_size!=sizeof(plan)||plan.reserved||plan.slot>=36||
               !plan.expected_after.data||plan.expected_after.reserved||
               plan.expected_after.length>EC_COMMERCE_INVENTORY_MAX_NBT)
                return EC_INVALID_ARGUMENT;
            const std::string_view after(plan.expected_after.data,plan.expected_after.length);
            if(!after.starts_with("bds-le1:")||after.size()<=8||after.size()%2||
               after.substr(8).find_first_not_of("0123456789abcdef")!=after.npos||
               (custody&&after!=row.nbt))return EC_CONFLICT;
            slot=eternal::commerce::ParcelSlotPlan{plan.slot,
                eternal::commerce::detail::sha256(eternal::commerce::parcelEmptySlotCanonical),
                eternal::commerce::detail::sha256(after)};
        } else if(apply(context,0,ecView(row.item),ecView(row.nbt))!=EC_COMMERCE_INVENTORY_APPLIED) {
            return EC_NOT_READY; // full/offline: no mutation, preserve Pending
        }
        const auto started = wall();
        // Pin the observed attempt even when the direct command had no prior form.
        const auto began = commerce->beginDelivery(row.id,started,
            prepare?std::optional<std::int64_t>{row.attemptCount}:expectedAttempt,slot?&*slot:nullptr,starter,material,encounter,makeup);
        if (began != Status::Ok) return domainStatus(began);
        const auto outcome = apply(context, 1, ecView(row.item), ecView(row.nbt));
        const auto note=outcome==EC_COMMERCE_INVENTORY_APPLIED
            ? "Inventory changed in memory; saved player data not verified"
            : "Native inventory handoff uncertain; saved player data must be verified";
        (void)commerce->failDelivery(row.id,note,std::max(started,wall()));
        // Even if storing the observation fails, the pre-existing 'delivering'
        // row prevents a second apply and moves to reconciliation on restart.
        return EC_PENDING;
    } catch (...) { return EC_INTERNAL_ERROR; }
}
EcStatus EC_CALL nativeClaim(EcPlayerId player,uint64_t id,EcCommerceApplyStack apply,
                             void* context) noexcept {
    return nativeClaimImpl(player,id,apply,context,std::nullopt);
}
EcStatus EC_CALL nativeClaimIfAttempt(EcPlayerId player,uint64_t id,uint64_t expectedAttempt,
                                      EcCommerceApplyStack apply,void* context) noexcept {
    if(expectedAttempt>INT64_MAX)return EC_INVALID_ARGUMENT;
    return nativeClaimImpl(player,id,apply,context,static_cast<std::int64_t>(expectedAttempt));
}
EcStatus EC_CALL nativeClaimWithPlan(EcPlayerId player,uint64_t id,uint64_t expected,
                                     EcCommercePrepareClaim prepare,EcCommerceApplyStack apply,void* context) noexcept {
    if(!prepare||(expected!=UINT64_MAX&&expected>INT64_MAX))return EC_INVALID_ARGUMENT;
    std::optional<std::int64_t> attempt;
    if(expected!=UINT64_MAX)attempt=static_cast<std::int64_t>(expected);
    return nativeClaimImpl(player,id,apply,context,attempt,prepare);
}
#ifdef ETERNAL_COMMERCE_VALIDATION_BUILD
bool validStarterRequest(const ElStarterItemRequest* request) {
    return request&&request->struct_size==sizeof(*request)&&request->struct_version==EL_STARTER_ITEMS_VERSION&&
           request->plan_version==1&&request->line>=1&&request->line<=4&&request->expected_attempt>=0&&
           request->delivery_id>=0&&!zero(request->player_id)&&!zero(request->world_instance)&&!zero(request->claim_id);
}
eternal::commerce::StarterItemKey starterKey(const ElStarterItemRequest& r) {
    return {hex128(r.player_id),hex128(r.claim_id),hex128(r.world_instance),r.line,r.delivery_id};
}
EcStatus EC_CALL reserveStarter(const ElStarterItemRequest* request,int64_t* original) noexcept {
    try {
        if (!enabled||!commerce) return EC_NOT_READY;
        if (!validStarterRequest(request)||!original) return EC_INVALID_ARGUMENT;
        if (!request->delivery_id&&request->expected_attempt) return EC_CONFLICT;
        const auto result=commerce->reserveStarterItem(starterKey(*request),wall());
        if (!result.delivery) return domainStatus(result.status);
        *original=result.delivery->id;
        return EC_OK;
    } catch (...) {return EC_INTERNAL_ERROR;}
}
EcStatus EC_CALL pickupStarter(const ElStarterItemRequest* request,EcCommercePrepareClaim prepare,
                               EcCommerceApplyStack apply,void* context) noexcept {
    try {
        if (!enabled||!commerce) return EC_NOT_READY;
        if (!validStarterRequest(request)||!request->delivery_id||!prepare||!apply||!context)
            return EC_INVALID_ARGUMENT;
        const auto key=starterKey(*request);
        // Positive original ID enforces read-only lookup here, including completed replays.
        const auto row=commerce->reserveStarterItem(key,wall());
        if (!row.delivery) return domainStatus(row.status);
        return nativeClaimImpl(request->player_id,static_cast<uint64_t>(key.originalId),apply,context,
                               request->expected_attempt,prepare,&key);
    } catch (...) {return EC_INTERNAL_ERROR;}
}
EcStatus EC_CALL executeStarterBatch(const EcStarterBatchRequest* q,EcStarterBatchPrepare prepare,
    EcStarterBatchApply apply,void* context,EcStarterBatchResult* out) noexcept {
    try {
        if(!enabled||!commerce)return EC_NOT_READY;
        if(!q||q->struct_size!=sizeof(*q)||q->struct_version!=EC_STARTER_BATCH_VERSION||
           !prepare||!apply||!context||!out||out->struct_size!=sizeof(*out)||out->struct_version!=EC_STARTER_BATCH_VERSION)
            return EC_INVALID_ARGUMENT;
        std::array<eternal::commerce::StarterItemKey,4> keys{};
        for(std::size_t i=0;i<keys.size();++i){
            const auto& line=q->lines[i];
            if(!validStarterRequest(&line)||line.line!=i+1||line.delivery_id<=0||line.expected_attempt!=0)return EC_INVALID_ARGUMENT;
            keys[i]=starterKey(line);
        }
        const auto state=commerce->starterBatchState(keys);
        if(state.status!=eternal::commerce::Status::Ok)return domainStatus(state.status);
        *out={sizeof(*out),EC_STARTER_BATCH_VERSION,state.saved,state.unknown,state.ready,state.reviewedMissing};
        if(state.saved==EC_STARTER_BATCH_ALL)return EC_OK;
        if(state.unknown||state.reviewedMissing)return EC_PENDING;
        if(!state.ready)return EC_CONFLICT;
        std::array<EcCommerceClaimPlan,4> nativePlans{};
        for(auto& plan:nativePlans)plan.struct_size=sizeof(plan);
        if(prepare(context,state.ready,nativePlans.data())!=EC_COMMERCE_INVENTORY_APPLIED)return EC_NOT_READY;
        std::array<eternal::commerce::ParcelSlotPlan,4> plans{};
        for(std::size_t i=0;i<plans.size();++i)if(state.ready&(1u<<i)){
            const auto& p=nativePlans[i];
            if(p.struct_size!=sizeof(p)||p.reserved||p.slot>=36||!p.expected_after.data||
               p.expected_after.reserved||p.expected_after.length>EC_COMMERCE_INVENTORY_MAX_NBT)return EC_INVALID_ARGUMENT;
            const std::string_view stack(p.expected_after.data,p.expected_after.length);
            if(!stack.starts_with("bds-le1:")||stack.size()<=8||stack.size()%2||
               stack.substr(8).find_first_not_of("0123456789abcdef")!=stack.npos)return EC_INVALID_ARGUMENT;
            plans[i]={p.slot,eternal::commerce::detail::sha256(eternal::commerce::parcelEmptySlotCanonical),
                      eternal::commerce::detail::sha256(stack)};
        }
        const auto staged=commerce->stageStarterBatch(keys,state.ready,plans,wall());
        if(staged!=eternal::commerce::Status::Ok)return domainStatus(staged);
        out->unknown_mask|=state.ready;out->ready_mask=0;
        // The durable batch is reserved. Even a true live result is not a save.
        (void)apply(context,state.ready);
        return EC_PENDING;
    }catch(...){return EC_INTERNAL_ERROR;}
}
const EcStarterBatchApi starterBatchApi{sizeof(starterBatchApi),EC_STARTER_BATCH_VERSION,
    EC_STARTER_BATCH_MAJOR,EC_STARTER_BATCH_MINOR,executeStarterBatch};

bool validCheckinMaterial(const ElCheckinMaterial* request) {
    const auto at=wall();
    return request&&request->struct_size==sizeof(*request)&&request->struct_version==EL_CHECKIN_MATERIAL_VERSION&&
           request->original_id>=0&&request->expected_attempt>=0&&
           !zero(request->player_id)&&!zero(request->world_instance)&&!zero(request->claim_id)&&!zero(request->core_receipt)&&
           at>=259200000&&at<=253402271999999LL&&(at+14400000)/86400000==request->day;
}
eternal::commerce::CheckinMaterialKey checkinMaterialKey(const ElCheckinMaterial& r) {
    return {hex128(r.player_id),hex128(r.claim_id),hex128(r.world_instance),hex128(r.core_receipt),
        r.day,r.original_id,r.item_code,r.count};
}
EcStatus EC_CALL reserveCheckinMaterial(const ElCheckinMaterial* request,int64_t* id) noexcept {
    try {
        if(!enabled||!commerce)return EC_NOT_READY;
        if(!validCheckinMaterial(request)||!id||(!request->original_id&&request->expected_attempt))
            return EC_INVALID_ARGUMENT;
        const auto result=commerce->reserveCheckinMaterial(checkinMaterialKey(*request),wall());
        if(!result.delivery)return domainStatus(result.status);
        *id=result.delivery->id;
        return EC_OK;
    }catch(...){return EC_INTERNAL_ERROR;}
}
EcStatus EC_CALL pickupCheckinMaterial(const ElCheckinMaterial* request,EcCommercePrepareClaim prepare,
    EcCommerceApplyStack apply,void* context) noexcept {
    try {
        if(!enabled||!commerce)return EC_NOT_READY;
        if(!validCheckinMaterial(request)||!request->original_id||!prepare||!apply||!context)
            return EC_INVALID_ARGUMENT;
        const auto key=checkinMaterialKey(*request);
        const auto row=commerce->reserveCheckinMaterial(key,wall());
        if(!row.delivery)return domainStatus(row.status);
        return nativeClaimImpl(request->player_id,static_cast<uint64_t>(key.originalId),apply,context,
                              request->expected_attempt,prepare,nullptr,&key);
    }catch(...){return EC_INTERNAL_ERROR;}
}
const EcCheckinMaterialApi checkinMaterialApi{sizeof(checkinMaterialApi),EL_CHECKIN_MATERIAL_VERSION,
    EL_CHECKIN_MATERIAL_MAJOR,EL_CHECKIN_MATERIAL_MINOR,reserveCheckinMaterial,pickupCheckinMaterial};
EcStatus EC_CALL readCheckinMaterialProof(const ElCheckinMaterial* request,
                                         EcCheckinMaterialProof* out) noexcept {
    try {
        if(!enabled||!commerce)return EC_NOT_READY;
        // This is a read of an existing original, so do not apply today's
        // reservation restriction. A previous day's later Owner review can be read.
        if(!request||request->struct_size!=sizeof(*request)||request->struct_version!=EL_CHECKIN_MATERIAL_VERSION||
           request->original_id<=0||request->expected_attempt<0||request->day<0||
           !out||out->struct_size!=sizeof(*out)||out->struct_version!=EC_CHECKIN_MATERIAL_PROOF_VERSION)
            return EC_INVALID_ARGUMENT;
        const auto result=commerce->readCheckinMaterialSavedProof(checkinMaterialKey(*request),request->expected_attempt);
        if(result.status!=Status::Ok)return domainStatus(result.status);
        EcCheckinMaterialProof proof{sizeof(proof),EC_CHECKIN_MATERIAL_PROOF_VERSION};
        proof.route=*request;
        proof.route.expected_attempt=result.attempt;
        proof.reviewed_at_unix_ms=static_cast<uint64_t>(result.reviewedAtMs);
        proof.slot=static_cast<uint32_t>(result.slot);
        std::memcpy(proof.before_hash,result.beforeHash.data(),sizeof(proof.before_hash));
        std::memcpy(proof.after_hash,result.afterHash.data(),sizeof(proof.after_hash));
        std::memcpy(proof.proof_digest,result.proofDigest.data(),sizeof(proof.proof_digest));
        *out=proof;
        return EC_OK;
    }catch(...){return EC_INTERNAL_ERROR;}
}
const EcCheckinMaterialProofApi checkinMaterialProofApi{sizeof(checkinMaterialProofApi),
    EC_CHECKIN_MATERIAL_PROOF_VERSION,EC_CHECKIN_MATERIAL_PROOF_MAJOR,EC_CHECKIN_MATERIAL_PROOF_MINOR,
    readCheckinMaterialProof};

std::optional<eternal::commerce::MakeupMaterialKey> makeupMaterialKey(const EcMakeupMaterialRoute* r) {
    if(!r)return {};
    const auto o=makeupMaterialOriginal(*r);
    if(!o||wall()<o->frozenAt)return {};
    return eternal::commerce::MakeupMaterialKey{*o,r->original_id,r->admitted_at_ms,
        makeupId(r->admission_id)?makeupHexId(r->admission_id):std::string{}};
}
EcStatus EC_CALL reserveMakeupMaterial(const EcMakeupMaterialRoute* r,int64_t* id) noexcept {
    try {
        if(!enabled||!commerce)return EC_NOT_READY;
        const auto k=makeupMaterialKey(r);
        if(!k||!id||r->mode||r->expected_attempt||k->admittedAt||!k->admission.empty())return EC_INVALID_ARGUMENT;
        *id=0;
        if(!k->origin.code)return EC_OK; // Independently decoded original cash-only branch, not a missing plan.
        const auto parcel=commerce->reserveMakeupMaterial(*k,wall());
        if(!parcel.delivery)return domainStatus(parcel.status);
        *id=parcel.delivery->id;
        return EC_OK;
    }catch(...){return EC_INTERNAL_ERROR;}
}
EcStatus EC_CALL pickupMakeupMaterial(const EcMakeupMaterialRoute* r,EcCommercePrepareClaim prepare,
                                      EcCommerceApplyStack apply,void* context) noexcept {
    try {
        if(!enabled||!commerce)return EC_NOT_READY;
        const auto k=makeupMaterialKey(r);const auto now=wall();
        if(!k||r->mode!=EL_MAKEUP_MATERIAL_ADMIT||!k->origin.code||k->id<=0||
           k->admittedAt<k->origin.frozenAt||now<k->admittedAt||now-k->admittedAt>15000||
           k->admission.empty()||r->expected_attempt||!prepare||!apply||!context)return EC_INVALID_ARGUMENT;
        const auto parcel=commerce->reserveMakeupMaterial(*k,now);
        if(!parcel.delivery)return domainStatus(parcel.status);
        if(parcel.delivery->status=="delivered")return EC_CONFLICT; // Only READ is allowed to prove completion.
        return nativeClaimImpl(r->original_draw.player_id,static_cast<std::uint64_t>(k->id),apply,context,
                               0,prepare,nullptr,nullptr,nullptr,&*k);
    }catch(...){return EC_INTERNAL_ERROR;}
}
EcStatus EC_CALL readMakeupMaterialSaved(const EcMakeupMaterialRoute* r,EcMakeupMaterialProof* out) noexcept {
    try {
        if(!enabled||!commerce)return EC_NOT_READY;
        const auto k=makeupMaterialKey(r);
        if(!k||r->mode||!out||out->struct_size!=sizeof(*out)||out->struct_version!=EC_MAKEUP_MATERIAL_VERSION)
            return EC_INVALID_ARGUMENT;
        EcMakeupMaterialProof proof{sizeof(proof),EC_MAKEUP_MATERIAL_VERSION};
        if(!k->origin.code) {
            const auto digest=eternal::commerce::detail::sha256(
                eternal::sdk::makeupMaterialSealInput(k->origin)+":signed-empty");
            proof.flags=EC_MAKEUP_MATERIAL_EMPTY;
            std::memcpy(proof.proof_digest,digest.data(),64);
        } else {
            const auto evidence=commerce->readMakeupMaterialProof(*k,r->expected_attempt);
            if(evidence.status!=Status::Ok)return domainStatus(evidence.status);
            if(evidence.attempt!=1||evidence.slot<0||evidence.slot>35||
               evidence.beforeHash.size()!=64||evidence.afterHash.size()!=64||evidence.proofDigest.size()!=64)
                return EC_STORAGE_FAILURE;
            proof.flags=EC_MAKEUP_MATERIAL_SAVED;proof.slot=static_cast<std::uint32_t>(evidence.slot);
            proof.original_id=k->id;proof.attempt=evidence.attempt;proof.reviewed_at_ms=evidence.reviewedAtMs;
            proof.admission_id=r->admission_id;
            std::memcpy(proof.before_hash,evidence.beforeHash.data(),64);
            std::memcpy(proof.after_hash,evidence.afterHash.data(),64);
            std::memcpy(proof.proof_digest,evidence.proofDigest.data(),64);
        }
        *out=proof;
        return EC_OK;
    }catch(...){return EC_INTERNAL_ERROR;}
}
const EcMakeupMaterialApi makeupMaterialApi{sizeof(makeupMaterialApi),EC_MAKEUP_MATERIAL_VERSION,
    EC_MAKEUP_MATERIAL_MAJOR,EC_MAKEUP_MATERIAL_MINOR,reserveMakeupMaterial,pickupMakeupMaterial,readMakeupMaterialSaved};

std::optional<std::string_view> encounterText(const char (&input)[65]) {
    const auto* end=std::find(input,input+65,'\0');
    if(end==input||end==input+65||!std::all_of(end,input+65,[](char c){return !c;}))return {};
    return std::string_view(input,static_cast<std::size_t>(end-input));
}
bool encounterTemplateKey(std::string_view key) {
    return !key.empty()&&key.size()<=64&&key.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_:-./")==key.npos;
}
std::optional<eternal::commerce::EncounterItemKey> encounterKey(const EcEncounterItemsRoute* r,bool reserve) {
    if(!r||r->struct_size!=sizeof(*r)||r->struct_version!=EC_ENCOUNTER_ITEMS_VERSION||
       (r->flags&~EC_ENCOUNTER_ITEM_REQUIRES_WALLET)||zero(r->player_id)||zero(r->world_instance)||
       zero(r->round_id)||zero(r->plan_id)||zero(r->preparation_id)||zero(r->approval_id)||
       r->template_revision<=0||r->original_id<0||r->expected_attempt<0)return {};
    const bool wallet=(r->flags&EC_ENCOUNTER_ITEM_REQUIRES_WALLET)!=0;
    if(reserve?(!zero(r->core_receipt)||r->expected_attempt!=0):
       (r->original_id<=0||wallet==zero(r->core_receipt)))return {};
    const auto key=encounterText(r->template_key),item=encounterText(r->item_key);
    if(!key||!encounterTemplateKey(*key)||!item||!encounterItemAllowed(*item,r->count))return {};
    return eternal::commerce::EncounterItemKey{hex128(r->player_id),hex128(r->world_instance),hex128(r->round_id),
        hex128(r->plan_id),hex128(r->preparation_id),hex128(r->approval_id),
        zero(r->core_receipt)?std::string{}:hex128(r->core_receipt),std::string(*key),std::string(*item),
        r->template_revision,r->original_id,r->count,wallet};
}
// Independent opt-in, no public defaults, no permission from a reward or
// recipe alone. Read during reserve/pickup so a removed policy stops new writes;
// saved-proof lookup never reissues or requires a present-day reward budget.
bool encounterPolicyAllows(const eternal::commerce::EncounterItemKey& k) {
    namespace fs=std::filesystem;
    const auto dir=host.config_directory;
    if(!dir.data||!dir.length||dir.reserved)return false;
    const auto path=fs::u8path(dir.data,dir.data+dir.length)/"encounter-items-validation.tsv";
    if(fs::symlink_status(path).type()!=fs::file_type::regular)return false;
    std::ifstream input(path,std::ios::binary);
    std::array<char,8193> bytes{};
    if(!input)return false;
    input.read(bytes.data(),static_cast<std::streamsize>(bytes.size()));
    if(input.bad()||!input.eof()||input.gcount()<1||input.gcount()>=static_cast<std::streamsize>(bytes.size()))return false;
    std::string_view rest(bytes.data(),static_cast<std::size_t>(input.gcount()));
    std::array<std::string,64> seen;
    std::size_t used=0;
    bool match=false;
    while(!rest.empty()){
        const auto newline=rest.find('\n');
        auto line=rest.substr(0,newline);
        rest=newline==rest.npos?std::string_view{}:rest.substr(newline+1);
        if(line.ends_with('\r'))line.remove_suffix(1);
        if(line.empty())continue;
        std::array<std::string_view,5> columns;
        for(std::size_t i=0;i<columns.size();++i){
            const auto tab=line.find('\t');
            if((i+1==columns.size())!=(tab==line.npos))return false;
            columns[i]=line.substr(0,tab);
            if(tab!=line.npos)line.remove_prefix(tab+1);
        }
        std::int64_t revision{};
        std::uint32_t count{};
        const auto number=[](auto text,auto& value) {
            if(text.empty()||text.front()<'1'||text.front()>'9')return false;
            const auto parsed=std::from_chars(text.data(),text.data()+text.size(),value);
            return parsed.ec==std::errc{}&&parsed.ptr==text.data()+text.size()&&value>0;
        };
        if(used==seen.size()||columns[0].size()!=32||columns[0].find_first_not_of("0123456789abcdef")!=columns[0].npos||
           columns[0].find_first_not_of('0')==columns[0].npos||!encounterTemplateKey(columns[1])||
           !number(columns[2],revision)||!number(columns[4],count)||!encounterItemAllowed(columns[3],count))return false;
        auto identity=std::string(columns[0])+"\t"+std::string(columns[1])+"\t"+std::string(columns[2]);
        if(std::find(seen.begin(),seen.begin()+used,identity)!=seen.begin()+used)return false;
        seen[used++]=std::move(identity);
        if(columns[0]==k.world&&columns[1]==k.templateKey&&revision==k.revision&&columns[3]==k.item&&count==k.count)
            match=true;
    }
    return match;
}
EcStatus EC_CALL reserveEncounterItems(const EcEncounterItemsRoute* r,int64_t* original) noexcept {
    try {
        if(!enabled||!commerce)return EC_NOT_READY;
        const auto key=encounterKey(r,true);
        if(!key||!original)return EC_INVALID_ARGUMENT;
        if(!encounterPolicyAllows(*key))return EC_DENIED;
        const auto row=commerce->reserveEncounterItem(*key,wall());
        if(!row.delivery)return domainStatus(row.status);
        *original=row.delivery->id;
        return EC_OK;
    } catch(...){return EC_DENIED;}
}
EcStatus EC_CALL pickupEncounterItems(const EcEncounterItemsRoute* r,EcCommercePrepareClaim prepare,
    EcCommerceApplyStack apply,void* context) noexcept {
    try {
        if(!enabled||!commerce)return EC_NOT_READY;
        const auto key=encounterKey(r,false);
        if(!key||!prepare||!apply||!context)return EC_INVALID_ARGUMENT;
        if(!encounterPolicyAllows(*key))return EC_DENIED;
        const auto row=commerce->encounterItemForPickup(*key);
        if(!row.delivery)return domainStatus(row.status);
        if(row.delivery->status=="delivered")
            return domainStatus(commerce->readEncounterItemSavedProof(*key,r->expected_attempt).status);
        return nativeClaimImpl(r->player_id,static_cast<uint64_t>(key->originalId),apply,context,r->expected_attempt,
                               prepare,nullptr,nullptr,&*key);
    } catch(...){return EC_DENIED;}
}
EcStatus EC_CALL readEncounterItemsSaved(const EcEncounterItemsRoute* r,EcEncounterItemProof* out) noexcept {
    try {
        if(!enabled||!commerce)return EC_NOT_READY;
        const auto key=encounterKey(r,false);
        if(!key||!out||out->struct_size!=sizeof(*out)||out->struct_version!=EC_ENCOUNTER_ITEMS_VERSION)
            return EC_INVALID_ARGUMENT;
        const auto result=commerce->readEncounterItemSavedProof(*key,r->expected_attempt);
        if(result.status!=Status::Ok)return domainStatus(result.status);
        if(result.attempt<=0||result.slot<0||result.slot>=36||result.reviewedAtMs<=0||
           result.beforeHash.size()!=64||result.afterHash.size()!=64||result.proofDigest.size()!=64)return EC_STORAGE_FAILURE;
        EcEncounterItemProof proof{sizeof(proof),EC_ENCOUNTER_ITEMS_VERSION};
        proof.route=*r;proof.route.expected_attempt=result.attempt;
        proof.reviewed_at_unix_ms=static_cast<uint64_t>(result.reviewedAtMs);
        proof.slot=static_cast<uint32_t>(result.slot);
        std::memcpy(proof.before_hash,result.beforeHash.data(),sizeof(proof.before_hash));
        std::memcpy(proof.after_hash,result.afterHash.data(),sizeof(proof.after_hash));
        std::memcpy(proof.proof_digest,result.proofDigest.data(),sizeof(proof.proof_digest));
        *out=proof;
        return EC_OK;
    } catch(...){return EC_INTERNAL_ERROR;}
}
const EcEncounterItemsApi encounterItemsApi{sizeof(encounterItemsApi),EC_ENCOUNTER_ITEMS_VERSION,
    EC_ENCOUNTER_ITEMS_MAJOR,EC_ENCOUNTER_ITEMS_MINOR,reserveEncounterItems,pickupEncounterItems,readEncounterItemsSaved};

const EcStarterItemsApi starterApi{sizeof(starterApi),EL_STARTER_ITEMS_VERSION,
    EL_STARTER_ITEMS_MAJOR,EL_STARTER_ITEMS_MINOR,reserveStarter,pickupStarter};
#endif
const EcCommerceInventoryApi inventoryApi{sizeof(inventoryApi),
    EC_COMMERCE_INVENTORY_MAJOR, EC_COMMERCE_INVENTORY_MINOR, 0,
    nativeTake,nativeClaim,nativeClaimIfAttempt,nativeClaimWithPlan};

bool inboxSafeToken(std::string_view value) {
    return !value.empty()&&value.size()<=96&&
           value.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_:./-")==value.npos;
}
// This payload is a private, bounded projection sent through a normal authenticated
// invocation. It is never an action DTO and contains no identity or executable command.
EcStatus inboxPage(const EcPhase2Invocation &invocation,EcUtf8Buffer *reply,
                   std::string_view args) {
    using eternal::commerce::InboxKind;
    args.remove_prefix(3); // "ui "
    const auto split=args.find(' ');
    if(split==args.npos||split+1==args.size())return EC_INVALID_ARGUMENT;
    const auto viewName=args.substr(0,split);
    const auto cursor=args.substr(split+1);
    if(viewName=="pickup"){
        std::int64_t id{};
        if(cursor.starts_with("0")||!parsePositive(cursor,id))return EC_INVALID_ARGUMENT;
        const auto ready=commerce->pendingNativeParcel(hex128(invocation.subject),id);
        if(!ready.delivery)return domainStatus(ready.status);
        const auto& row=*ready.delivery;
        const auto item=inboxSafeToken(row.item)?std::string_view(row.item):std::string_view("unknown");
        return replyText(reply,"{\"v\":1,\"view\":\"pickup\",\"id\":"+std::to_string(row.id)+
            ",\"item\":\""+std::string(item)+"\",\"attempt\":"+std::to_string(row.attemptCount)+"}",EC_OK);
    }
    InboxKind kind;
    if(viewName=="parcels")kind=InboxKind::Parcels;
    else if(viewName=="orders")kind=InboxKind::MarketOrders;
    else if(viewName=="acquisitions")kind=InboxKind::AcquisitionOrders;
    else return EC_INVALID_ARGUMENT;
    std::int64_t before{};
    if(cursor!="0"&&(cursor.starts_with("0")||!parsePositive(cursor,before)))
        return EC_INVALID_ARGUMENT;
    const auto page=commerce->personalInbox(hex128(invocation.subject),kind,before,wall(),marketCandidateDigest);
    if(page.status!=Status::Ok)return domainStatus(page.status);
    std::string out="{\"v\":1,\"view\":\""+std::string(viewName)+"\",\"next\":"+
                    std::to_string(page.next)+",\"rows\":[";
    bool first=true;
    for(const auto &row:page.rows) {
        // Only namespaced resource IDs survive. No item display/NBT text or
        // formatting codes can be copied from the engine or a seller.
        const auto item=inboxSafeToken(row.item)?std::string_view(row.item):std::string_view("unknown");
        if(!inboxSafeToken(row.state))return EC_STORAGE_FAILURE;
        if(!first)out+=',';
        first=false;
        out+="{\"id\":"+std::to_string(row.id)+",\"item\":\""+std::string(item)+
             "\",\"state\":\""+row.state+"\",\"quantity\":"+std::to_string(row.quantity)+
             ",\"totalMinor\":"+std::to_string(row.totalMinor)+
             ",\"parcelId\":"+std::to_string(row.parcelId)+"}";
    }
    return replyText(reply,out+"]}",EC_OK);
}

EcStatus EM_CALL onParcels(void*,const EcPhase2Invocation* invocation,EcUtf8Buffer* reply) noexcept {
    try {
        if (!invocation || !reply || !commerce) return EC_INVALID_ARGUMENT;
        std::string_view args;
        if(invocation->arguments.length) {
            if(!invocation->arguments.data)return EC_INVALID_ARGUMENT;
            args={invocation->arguments.data,invocation->arguments.length};
            if(!args.starts_with("ui "))return EC_INVALID_ARGUMENT;
        }
        EcPhase2AssetSnapshot own{};
        const auto auth=readBalance(*invocation,own);
        if (auth!=EC_OK) return auth;
        if(!args.empty())return inboxPage(*invocation,reply,args);
        const auto sweep=legacyConsignmentSweep(wall());
        if (sweep!=Status::Ok) return domainStatus(sweep);
        std::string result;
        for (const auto& row:commerce->listNativeParcels(hex128(invocation->subject),10)) {
            const auto line=std::to_string(row.id)+" "+row.item+" "+
                (row.status=="pending" ? "(待领) /ecore custody claim "+std::to_string(row.id) :
                 "(待核验)")+"\n";
            if (result.size()+line.size()>1600) break;
            result+=line;
        }
        return replyText(reply,result.empty() ? "取件箱暂无物品" : result,EC_OK);
    } catch (...) { return EC_INTERNAL_ERROR; }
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
#ifdef ETERNAL_COMMERCE_VALIDATION_BUILD
        if(args=="ui catalog"){
            const auto offers=commerce->consignmentCheckout(hex128(invocation->subject),wall());
            if(offers.status!=Status::Ok)return domainStatus(offers.status);
            std::string json="{\"v\":1,\"view\":\"consignment-catalog\",\"rows\":[";
            bool first=true;
            for(const auto& offer:offers.rows){
                if(!first)json+=',';
                first=false;
                json+="{\"id\":"+std::to_string(offer.id)+",\"item\":\""+offer.item+
                    "\",\"quantity\":"+std::to_string(offer.stackCount)+",\"grossMinor\":"+
                    std::to_string(offer.priceMinor)+",\"terms\":\""+offer.termsHash+"\"}";
            }
            return replyText(reply,json+"]}",EC_OK);
        }
#endif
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

#ifdef ETERNAL_COMMERCE_VALIDATION_BUILD
EcStatus EC_CALL readMakeupApproval(EcId128 world,EcMakeupReservationApproval* output) noexcept {
    try{
        if(!enabled||!commerce)return EC_NOT_READY;
        if(zero(world)||!output||output->struct_size!=sizeof(*output)||
           output->struct_version!=EL_MAKEUP_RESERVATION_VERSION)return EC_INVALID_ARGUMENT;
        const auto path=std::filesystem::u8path(std::string_view(host.data_directory.data,host.data_directory.length))/
            "makeup-economy-v1.txt";
        if(std::filesystem::symlink_status(path).type()!=std::filesystem::file_type::regular)return EC_DENIED;
        std::ifstream file(path,std::ios::binary);
        std::array<char,4097> bytes{};
        if(!file)return EC_DENIED;
        file.read(bytes.data(),static_cast<std::streamsize>(bytes.size()));
        if(file.bad()||!file.eof()||file.gcount()<1||file.gcount()>=static_cast<std::streamsize>(bytes.size()))return EC_DENIED;
        std::istringstream source(std::string(bytes.data(),static_cast<std::size_t>(file.gcount())));
        const auto candidate=eternal::commerce::loadMakeupEconomy(source);
        if(!candidate||candidate->world!=hex128(world))return EC_DENIED;
        const auto at=wall();
        const auto approval=commerce->makeupReservationApproval(*candidate,at);
        if(approval.status!=Status::Ok)return domainStatus(approval.status);
        if(!approval.approved)return EC_DENIED;
        *output={sizeof(*output),EL_MAKEUP_RESERVATION_VERSION,world,approval.reviewId,approval.reviewedAt,
            (at+14400000)/86400000,approval.firstDay,approval.endDay,eternal::commerce::makeupFixedFeeMinor,
            approval.expectedUpperNumerator,{},{},{}};
        std::memcpy(output->scope_digest,approval.digest.data(),64);
        std::memcpy(output->system_snapshot,approval.systemSnapshot.data(),64);
        std::memcpy(output->assessment_hash,approval.assessmentHash.data(),64);
        return EC_OK;
    }catch(...){return EC_DENIED;}
}
const EcMakeupApprovalApi makeupApprovalApi{sizeof(makeupApprovalApi),EL_MAKEUP_RESERVATION_VERSION,
    EL_MAKEUP_RESERVATION_MAJOR,EL_MAKEUP_RESERVATION_MINOR,readMakeupApproval};
EcStatus EC_CALL readMakeupMaterialPreflight(const ElHistoricalMakeupOriginal* o,
    EcMakeupMaterialPreflightResult* out) noexcept {
    try {
        if(!enabled||!commerce)return EC_NOT_READY;
        if(!o||!out||o->struct_size!=sizeof(*o)||o->struct_version!=EL_MAKEUP_ORIGINAL_VERSION||
           o->ordinary_conflict||o->plan_version!=1||zero(o->player_id)||zero(o->world_instance)||
           zero(o->reservation_id)||out->struct_size!=sizeof(*out)||
           out->struct_version!=EC_MAKEUP_MATERIAL_PREFLIGHT_VERSION)return EC_INVALID_ARGUMENT;
        EcMakeupReservationApproval current{sizeof(current),EL_MAKEUP_RESERVATION_VERSION};
        if(const auto read=readMakeupApproval(o->world_instance,&current);read!=EC_OK)return read;
        const auto& old=o->original_approval;
        if(old.struct_size!=sizeof(old)||old.struct_version!=EL_MAKEUP_RESERVATION_VERSION||
           !makeupIdEqual(old.world_instance,o->world_instance)||current.review_id!=old.review_id||
           current.approved_at!=old.approved_at||current.first_day!=old.first_day||current.end_day!=old.end_day||
           current.fee_minor!=old.fee_minor||current.expected_upper_numerator!=old.expected_upper_numerator||
           current.execution_day<old.execution_day||o->missed_day<0||current.execution_day<=o->missed_day||
           current.execution_day-o->missed_day>7||std::memcmp(current.scope_digest,old.scope_digest,64)||
           std::memcmp(current.system_snapshot,old.system_snapshot,64)||
           std::memcmp(current.assessment_hash,old.assessment_hash,64))return EC_CONFLICT;
        std::uint32_t variants{};
        for(const auto& branch:checkinV1Drops) {
            if(branch.id.empty())continue;
            std::uint32_t code=0;
            for(std::uint32_t i=1;i<=checkinMaterials.size();++i) {
                const auto& spec=checkinMaterials[i-1];
                if(spec.item!=branch.id)continue;
                if(code||spec.minimum!=static_cast<std::uint32_t>(branch.min)||
                   spec.maximum!=static_cast<std::uint32_t>(branch.max))return EC_STORAGE_FAILURE;
                code=i;
                for(auto n=spec.minimum;n<=spec.maximum;++n) {
                    const auto decoded=makeupNativeStack(spec.stackItem(),makeupMaterialInstruction(code,n));
                    if(!decoded||decoded->code!=code||decoded->count!=n||decoded->aux!=spec.aux)
                        return EC_STORAGE_FAILURE;
                }
            }
            if(!code||(variants&(1u<<(code-1))))return EC_STORAGE_FAILURE;
            variants|=1u<<(code-1);
        }
        if(variants!=EC_MAKEUP_MATERIAL_PREFLIGHT_ALL)return EC_STORAGE_FAILURE;
        const auto status=commerce->preflightMakeupMaterial(hex128(o->player_id),hex128(o->reservation_id),o->missed_day);
        if(status!=Status::Ok)return domainStatus(status);
        *out={sizeof(*out),EC_MAKEUP_MATERIAL_PREFLIGHT_VERSION,variants,0,current};
        return EC_OK;
    }catch(...){return EC_STORAGE_FAILURE;}
}
const EcMakeupMaterialPreflightApi makeupMaterialPreflightApi{sizeof(makeupMaterialPreflightApi),
    EC_MAKEUP_MATERIAL_PREFLIGHT_VERSION,EC_MAKEUP_MATERIAL_PREFLIGHT_MAJOR,EC_MAKEUP_MATERIAL_PREFLIGHT_MINOR,
    readMakeupMaterialPreflight};
EcStatus makeupReviewCommand(const EcPhase2Invocation& invocation,EcUtf8Buffer* reply,std::string_view args) {
    const auto authority=requireOwner(invocation);
    if(authority!=EC_OK)return authority;
    if(args=="makeup-audit"){
        if(!makeupCandidate)return replyText(reply,"暂无通过算术上界的补签候选；未开放扣费。",EC_OK);
        const auto& row=*makeupCandidate;
        const auto bound=eternal::commerce::makeupExpectedUpperNumerator(row);
        if(!bound)return EC_STORAGE_FAILURE;
        const auto digest=eternal::commerce::detail::sha256(eternal::commerce::makeupEconomyCanonical(row));
        const auto active=commerce->makeupEconomyApproval(row.world);
        if(active.status!=eternal::commerce::Status::Ok&&active.status!=eternal::commerce::Status::NotFound)
            return domainStatus(active.status);
        const auto activeMatch=active.approved&&active.digest==digest;
        return replyText(reply,"补签候选："+digest+"；隔离世界："+row.world+
            "；执行服务日 ["+std::to_string(row.firstDay)+", "+std::to_string(row.endDay)+
            ")；条件期望上界 "+std::to_string(*bound)+"/10 最小货币单位。"+
            (activeMatch?"已记录服主批准。":"这份候选尚未批准。")+"审计不开放扣费或发奖。",EC_OK);
    }
    const bool approve=args.starts_with("makeup-approve ");
    constexpr std::string_view approvalPrefix="makeup-approve ",revokePrefix="makeup-revoke ";
    if(!approve&&!args.starts_with(revokePrefix))return EC_INVALID_ARGUMENT;
    args.remove_prefix(approve?approvalPrefix.size():revokePrefix.size());
    const auto f1=args.find(' ');
    if(f1!=32)return EC_INVALID_ARGUMENT;
    const auto world=args.substr(0,f1);
    args.remove_prefix(f1+1);
    const auto f2=args.find(' ');
    if(f2!=64)return EC_INVALID_ARGUMENT;
    const auto digest=args.substr(0,f2);
    args.remove_prefix(f2+1);
    const auto f3=args.find(' ');
    if(f3==args.npos||args.substr(f3+1)!="confirm")return EC_INVALID_ARGUMENT;
    const auto* candidate=approve&&makeupCandidate?&*makeupCandidate:nullptr;
    const auto decision=commerce->reviewMakeupEconomy(candidate,world,digest,approve,
        hex128(invocation.subject),hex128(invocation.request_id),args.substr(0,f3),wall());
    if(decision!=Status::Ok)return replyText(reply,"证据候选、世界、现行规则或审批原单不符。",domainStatus(decision));
    return replyText(reply,approve?"已封存算术审计的服主批准；未开放补签扣费。":
        "已撤回该世界的当前补签审计批准。",EC_OK);
}
#endif

EcStatus marketReviewCommand(const EcPhase2Invocation &invocation,EcUtf8Buffer *reply,std::string_view args) {
    const auto owner=requireOwner(invocation);
    if(owner!=EC_OK)return owner;
    if(args=="audit") {
        const auto active=commerce->systemMarketApproval();
        if(active.status!=Status::Ok&&active.status!=Status::NotFound)return domainStatus(active.status);
        auto summary=marketCandidateDigest.empty()?std::string("暂无有效售价候选快照。"):
            "售价候选 SHA-256："+marketCandidateDigest;
        if(active.status==Status::Ok) {
            summary+=" ｜ 最近决定 #"+std::to_string(active.revision)+" "+
                (active.approved?"已批准 ":"已撤回 ")+active.digest;
            if(active.approved && active.digest==marketCandidateDigest)summary+=" ｜ 当前候选可报价";
            else summary+=" ｜ 当前候选未开放";
        } else summary+=" ｜ 尚未批准";
        return replyText(reply,summary,EC_OK);
    }
    const bool approving=args.starts_with("approve ");
    auto details=args.substr(approving?8:7);
    const auto split=details.find(' ');
    if(split==details.npos || split!=64 || split+1==details.size())
        return replyText(reply,"用法：market approve|revoke <快照 SHA-256> <配方审计记录编号>",
                         EC_INVALID_ARGUMENT);
    const auto candidate=details.substr(0,split);
    if(approving&&(marketCandidateDigest.empty()||candidate!=marketCandidateDigest))
        return replyText(reply,"批准目标与当前加载的售价候选不符",EC_CONFLICT);
    const auto status=commerce->reviewSystemMarket(candidate,approving,hex128(invocation.subject),
        hex128(invocation.request_id),details.substr(split+1),wall());
    if(status!=Status::Ok)return replyText(reply,"未记录该集市审批决定",domainStatus(status));
    return replyText(reply,approving?"集市审批已记录":"集市撤回已记录",EC_OK);
}

using eternal::commerce::MarketDisposition;
using eternal::commerce::MarketRejection;
enum class MarketReceiptUse { Inspect, Recover, CloseRejected };

#ifdef ETERNAL_COMMERCE_VALIDATION_BUILD
std::optional<MarketRejection> terminalMarketRejection(EcStatus result) {
    switch(result){
    case EC_DENIED:return MarketRejection::Denied;
    case EC_LIMIT_EXCEEDED:return MarketRejection::Limit;
    case EC_NOT_FOUND:return MarketRejection::NotFound;
    case EC_INSUFFICIENT_COIN:return MarketRejection::InsufficientFunds;
    default:return {};
    }
}
EcStatus marketDispositionApprove(const EcPhase2Invocation& invocation,EcUtf8Buffer* reply,
                                  std::string_view args,MarketDisposition disposition) {
    const auto owner=requireOwner(invocation);
    if(owner!=EC_OK)return owner;
    const bool rejecting=disposition==MarketDisposition::RejectedClosure;
    const auto first=args.find(' ');
    const auto second=first==args.npos?args.npos:args.find(' ',first+1);
    std::int64_t order{};
    if(second==args.npos||args.starts_with("0")||!parsePositive(args.substr(0,first),order)||
       args.substr(second+1)!="confirm")
        return replyText(reply,rejecting?"用法：market close-rejected-approve <原单> <Core回执> confirm":
                         "用法：market recover-approve <原单> <Core回执> confirm",EC_INVALID_ARGUMENT);
    const auto reference=args.substr(first+1,second-first-1);
    const auto status=commerce->approveSystemOrderDisposition(order,reference,disposition,
        hex128(invocation.subject),hex128(invocation.request_id),wall());
    if(status!=Status::Ok)
        return replyText(reply,"没有匹配的待审核原单、回执或结论，或原单已发生变化。",domainStatus(status));
    return replyText(reply,rejecting?"已确认关闭拒绝原单。买家仍须重新核对 Core 回执，本指令不改余额或库存。":
                     "已确认原单恢复。买家须再次核对 Core 回执，本指令未扣款或发放物品。",EC_OK);
}
#endif

EcStatus marketReceiptCommand(const EcPhase2Invocation& invocation,EcUtf8Buffer* reply,
                              std::string_view args,MarketReceiptUse use=MarketReceiptUse::Inspect) {
#ifndef ETERNAL_COMMERCE_VALIDATION_BUILD
    if(use!=MarketReceiptUse::Inspect)return EC_UNSUPPORTED;
#endif
    const bool recover=use==MarketReceiptUse::Recover;
    const bool close=use==MarketReceiptUse::CloseRejected;
    std::int64_t orderId{};
    if(args.starts_with("0")||!parsePositive(args,orderId))
        return replyText(reply,close?"用法：market close-rejected <原报价单编号>":
                         recover?"用法：market recover <原报价单编号>":"用法：market receipt <原报价单编号>",
                         EC_INVALID_ARGUMENT);
    const auto buyer=hex128(invocation.subject);
    const auto order=commerce->systemOrder(buyer,orderId);
    if(!order.order){
        if(order.status==Status::NotFound)
            return replyText(reply,"当前账号没有这张报价单",EC_NOT_FOUND);
        return replyText(reply,"暂时无法读取原报价单",domainStatus(order.status));
    }
    const auto& original=*order.order;
    EcPhase2MarketReceiptResult receipt{};
    const auto found=client.marketDebitReceipt(invocation.invocation,ecView(original.item),
        original.quantity,original.totalMinor,receipt);
    if(found==EC_NOT_FOUND)
        return replyText(reply,"Core 没有找到这张原单的扣款回执。查询没有扣款或补发。",EC_NOT_FOUND);
    if(found==EC_CONFLICT)
        return replyText(reply,"原报价与 Core 记录不一致，需人工核对。",EC_CONFLICT);
    if(found!=EC_OK)
        return replyText(reply,"暂无法核对 Core 回执，不能据此判断是否扣款。",found);
    if(zero(receipt.receipt_id))return EC_STORAGE_FAILURE;
    const auto reference=hex128(receipt.receipt_id);
    if(receipt.state==EC_RECEIPT_REJECTED){
        if(original.deliveryId||receipt.result==EC_OK||receipt.minor_units!=0)
            return replyText(reply,"拒绝回执和本地取件记录不一致。停止处理，保留原单。",EC_CONFLICT);
#ifdef ETERNAL_COMMERCE_VALIDATION_BUILD
        if(close){
            const auto reason=terminalMarketRejection(receipt.result);
            if(!reason)return replyText(reply,"Core 没有可用于关闭的明确拒绝结论。保留原单。",EC_CONFLICT);
            const auto result=commerce->closeRejectedSystemOrder(buyer,original,reference,*reason,wall());
            if(result.status!=Status::Ok)
                return replyText(reply,"拒绝回执与本地待结算或审核记录无法匹配。保留原单。",
                                 domainStatus(result.status));
            if(!result.closed)
                return replyText(reply,"已登记原单 "+std::to_string(orderId)+" 的拒绝回执 "+reference+
                    "。请由服主确认；确认后再次执行本指令。没有扣款、退款或发放。",EC_PENDING);
            return replyText(reply,"原单已按 Core 拒绝结论关闭。没有扣款、退款或发放。回执："+reference,EC_OK);
        }
#endif
        return replyText(reply,(original.rejectedClosed?"Core 拒绝，原单已关闭。回执：":
                         "Core 已拒绝该单，本单未扣款。回执：")+reference,recover?EC_CONFLICT:EC_OK);
    }
    if(receipt.state!=EC_RECEIPT_COMMITTED||receipt.result!=EC_OK||receipt.minor_units!=original.totalMinor)
        return EC_STORAGE_FAILURE;
    if(close||original.rejectedClosed)
        return replyText(reply,"Core 回执确认已扣款，不能按拒绝单关闭。",EC_CONFLICT);
#ifdef ETERNAL_COMMERCE_VALIDATION_BUILD
    if(recover){
        const auto result=commerce->recoverPaidSystemOrder(buyer,original,reference,wall());
        if(result.status!=Status::Ok)
            return replyText(reply,"已查到扣款，但原待结算单或审核不匹配。保持原单，需人工核对。",
                             domainStatus(result.status));
        if(!result.deliveryId)
            return replyText(reply,"已登记原单 "+std::to_string(orderId)+"，Core 回执 "+reference+
                "。请由服主核对并明确确认；确认后再次执行本指令。未扣款或发放。",EC_PENDING);
        return replyText(reply,"原单取件编号："+std::to_string(result.deliveryId)+
                         "。未重复扣款或发放。",EC_OK);
    }
#endif
    auto message="Core 已确认原单扣款 "+std::to_string(receipt.minor_units)+
                 "（最小货币单位）。回执："+reference;
    if(original.deliveryId)
        message+="。原取件编号："+std::to_string(original.deliveryId);
    else
#ifdef ETERNAL_COMMERCE_VALIDATION_BUILD
        message+="。尚未生成取件单；可用 market recover "+std::to_string(orderId)+
                 " 登记已付款原单，等待服主确认。本查询不发货。";
#else
        message+="。尚未生成取件单，请保留原订单编号交服主核对；当前配置不可恢复发货。";
#endif
    return replyText(reply,message,EC_OK);
}

#ifdef ETERNAL_COMMERCE_VALIDATION_BUILD
EcStatus marketCatalogUi(EcUtf8Buffer* reply,bool approved) {
    std::string json="{\"v\":1,\"view\":\"market-catalog\",\"rows\":[";
    bool first=true;
    if(approved)for(const auto& item:eternal::commerce::marketItems) {
        const auto offer=systemMarket.quote(item.id,1);
        if(!offer)continue;
        // The IDs and display labels come only from the compiled allowlist.
        // Check JSON delimiters even there so future labels cannot break the wire format.
        if(item.label.empty()||item.label.size()>72||item.label.find_first_of("\"\\")!=item.label.npos||
           std::any_of(item.label.begin(),item.label.end(),[](unsigned char c){return c<32||c==127;}))
            return EC_STORAGE_FAILURE;
        if(!first)json+=',';
        first=false;
        json+="{\"item\":\""+std::string(item.id)+"\",\"label\":\""+std::string(item.label)+
            "\",\"unitMinor\":"+std::to_string(offer.totalMinor)+"}";
    }
    return replyText(reply,json+"]}",EC_OK);
}
#endif

#ifdef ETERNAL_COMMERCE_VALIDATION_BUILD
std::optional<std::string> readPrivateStreakPolicyFile(std::uint32_t tier,bool approval) {
    if(!eternal::sdk::streakMaterialKind(tier))return {};
    const auto dir=host.config_directory;
    if(!dir.data||!dir.length)return {};
    const auto path=std::filesystem::u8path(std::string_view(dir.data,dir.length))/
        ("streak-material-"+std::to_string(tier)+(approval?"-approval-v1.txt":"-v1.txt"));
    if(std::filesystem::symlink_status(path).type()!=std::filesystem::file_type::regular)return {};
    std::array<char,eternal::commerce::streak_material::maximumFile+1> raw{};
    std::ifstream file(path,std::ios::binary);
    if(!file)return {};
    file.read(raw.data(),static_cast<std::streamsize>(raw.size()));
    if(file.bad()||!file.eof()||file.gcount()<1||file.gcount()>=static_cast<std::streamsize>(raw.size()))return {};
    return std::string(raw.data(),static_cast<std::size_t>(file.gcount()));
}
template<std::size_t N> bool writeStreakMaterialField(char (&output)[N],std::string_view value) {
    if(value.size()>=N)return false;
    std::copy(value.begin(),value.end(),output);
    return true;
}
EcStatus EC_CALL readStreakMaterialPolicy(const EcStreakMaterialPolicyQuery* q,EcStreakMaterialPolicyProof* out) noexcept {
    using namespace eternal::sdk;
    using namespace eternal::commerce;
    try {
        if(!enabled||!commerce)return EC_NOT_READY;
        if(!q||!out||q->struct_size!=sizeof(*q)||q->struct_version!=EC_STREAK_MATERIAL_POLICY_VERSION||
           out->struct_size!=sizeof(*out)||out->struct_version!=EC_STREAK_MATERIAL_POLICY_VERSION)
            return EC_INVALID_ARGUMENT;
        const auto now=wall();const auto& o=q->original;
        if(!streakMaterialOriginalValid(o,now))return EC_INVALID_ARGUMENT;
        const std::string_view expected(q->expected_digest,64);
        const bool pinned=expected.find_first_not_of('\0')!=expected.npos;
        if(pinned&&!streakMaterialHex(expected,64))return EC_INVALID_ARGUMENT;
        const auto privatePolicy=readPrivateStreakPolicyFile(o.tier,false);
        const auto privateApproval=readPrivateStreakPolicyFile(o.tier,true);
        if(!privatePolicy||!privateApproval)return EC_NOT_READY;
        const auto policy=parseStreakMaterialPolicy(*privatePolicy,o.tier);
        if(!policy||policy->world!=streakMaterialKey(o.world_instance)||policy->month!=o.calendar_month)return EC_DENIED;
        const auto approval=matchStreakMaterialApproval(*privateApproval,*policy,now);
        if(!approval)return EC_DENIED;
        const auto binding=streakMaterialOriginalPolicyDigest(o,*policy,*approval);
        if(pinned&&expected!=binding)return EC_CONFLICT;
        EcStreakMaterialPolicyProof proof{sizeof(proof),EC_STREAK_MATERIAL_POLICY_VERSION};
        proof.original=o;proof.stack_count=policy->stackCount;proof.page_count=policy->pageCount;
        proof.revision=policy->revision;proof.approved_at_unix_ms=approval->at;
        for(std::uint32_t i=0;i<policy->stackCount;++i) {
            if(!writeStreakMaterialField(proof.stacks[i].item,policy->stacks[i].item))return EC_STORAGE_FAILURE;
            proof.stacks[i].quantity=policy->stacks[i].quantity;
        }
        if(o.tier==30){
            if(!writeStreakMaterialField(proof.collectible_item,monthlyStreakBook)||
               !writeStreakMaterialField(proof.collectible_title,monthlyStreakTitle)||
               !writeStreakMaterialField(proof.collectible_author,policy->author))return EC_STORAGE_FAILURE;
            for(std::uint32_t i=0;i<policy->pageCount;++i)
                if(!writeStreakMaterialField(proof.pages[i],policy->pages[i]))return EC_STORAGE_FAILURE;
        }
        std::memcpy(proof.policy_digest,policy->digest.data(),64);
        std::memcpy(proof.assessment_digest,policy->assessment.data(),64);
        std::memcpy(proof.original_policy_digest,binding.data(),64);
        // Neither a mixed read during operator replacement nor a rollover can
        // leak a usable authority. The caller receives no item capability.
        const auto rechecked=wall();
        if(rechecked<now||!streakMaterialOriginalValid(o,rechecked)||
           privatePolicy!=readPrivateStreakPolicyFile(o.tier,false)||
           privateApproval!=readPrivateStreakPolicyFile(o.tier,true))return EC_EXPIRED;
        *out=proof;return EC_OK;
    }catch(...){return EC_DENIED;}
}
const EcStreakMaterialPolicyApi streakMaterialPolicyApi{sizeof(streakMaterialPolicyApi),
    EC_STREAK_MATERIAL_POLICY_VERSION,EC_STREAK_MATERIAL_POLICY_MAJOR,EC_STREAK_MATERIAL_POLICY_MINOR,
    readStreakMaterialPolicy};

EcStatus EC_CALL canStageStreakPackage(const EcStreakMaterialPolicyQuery* q) noexcept {
    if(!enabled||!commerce)return EC_NOT_READY;
    if(!q||!streakMaterialHex({q->expected_digest,64},64))return EC_INVALID_ARGUMENT;
    try {
        EcStreakMaterialPolicyProof proof{sizeof(proof),EC_STREAK_MATERIAL_POLICY_VERSION};
        const auto authorized=readStreakMaterialPolicy(q,&proof);
        if(authorized!=EC_OK)return authorized;
        return domainStatus(commerce->canStageStreakPackage(proof.original,wall()));
    }catch(...){return EC_STORAGE_FAILURE;}
}
EcStatus EC_CALL lookupStreakPackage(const EcStreakPackageRequest* q,EcStreakPackageResult* out) noexcept {
    if(!enabled||!commerce)return EC_NOT_READY;
    if(!q||!out||out->struct_size!=sizeof(*out)||out->struct_version!=EC_STREAK_PACKAGE_VERSION)
        return EC_INVALID_ARGUMENT;
    try {return domainStatus(commerce->readStreakPackage(*q,wall(),*out));}
    catch(...){return EC_STORAGE_FAILURE;}
}
EcStatus EC_CALL stageStreakPackage(const EcStreakPackageRequest* q,const EcStreakPackageLine* plan,
                                    std::uint32_t count,EcStreakPackageResult* out) noexcept {
    if(!enabled||!commerce)return EC_NOT_READY;
    if(!q||q->struct_size!=sizeof(*q)||q->struct_version!=EC_STREAK_PACKAGE_VERSION||!plan||!count||
       count>EC_STREAK_MATERIAL_MAX_STACKS||!out||out->struct_size!=sizeof(*out)||
       out->struct_version!=EC_STREAK_PACKAGE_VERSION)return EC_INVALID_ARGUMENT;
    try {
        EcStreakMaterialPolicyQuery query{sizeof(query),EC_STREAK_MATERIAL_POLICY_VERSION,q->original,{}};
        std::memcpy(query.expected_digest,q->original_policy_digest,64);
        EcStreakMaterialPolicyProof approved{sizeof(approved),EC_STREAK_MATERIAL_POLICY_VERSION};
        const auto status=readStreakMaterialPolicy(&query,&approved);
        if(status!=EC_OK)return status;
        return domainStatus(commerce->stageStreakPackage(*q,approved,{plan,count},wall(),*out));
    }catch(...){return EC_STORAGE_FAILURE;}
}
const EcStreakPackageApi streakPackageApi{sizeof(streakPackageApi),EC_STREAK_PACKAGE_VERSION,
    EC_STREAK_PACKAGE_MAJOR,EC_STREAK_PACKAGE_MINOR,canStageStreakPackage,lookupStreakPackage,stageStreakPackage};

EcStatus streakMaterialAudit(const EcPhase2Invocation& inv,EcUtf8Buffer* reply,std::string_view tierText) {
    const auto owner=requireOwner(inv);
    if(owner!=EC_OK)return owner;
    std::int64_t tier=0;
    if(!eternal::commerce::streak_material::positive(tierText,tier)||(tier!=3&&tier!=7&&tier!=30))
        return replyText(reply,"用法：market streak-material-audit 3|7|30",EC_INVALID_ARGUMENT);
    const auto choice=static_cast<std::uint32_t>(tier);
    const auto source=readPrivateStreakPolicyFile(choice,false);
    const auto policy=source?eternal::commerce::parseStreakMaterialPolicy(*source,choice):std::nullopt;
    const auto now=wall();
    if(!policy||eternal::sdk::streakMaterialMonth(now)!=policy->month)
        return replyText(reply,"暂无本月合法候选文件；没有批准或发放物资。",EC_NOT_READY);
    const auto approval=readPrivateStreakPolicyFile(choice,true);
    const auto exact=approval?eternal::commerce::matchStreakMaterialApproval(*approval,*policy,now):std::nullopt;
    return replyText(reply,"连签物资候选：世界 "+policy->world+"，月份 "+std::to_string(policy->month)+
        "，档位 "+std::to_string(tier)+"，版本 "+std::to_string(policy->revision)+
        "。候选 SHA-256 "+policy->digest+"；评估 SHA-256 "+policy->assessment+
        (exact?"；当前有匹配的私有批准记录。":"；当前没有匹配的私有批准。")+
        "没有授予或发放物资。",EC_OK);
}
#endif

EcStatus EM_CALL onSystemMarket(void *,const EcPhase2Invocation *invocation,
                               EcUtf8Buffer *reply) noexcept {
    try {
        if (!invocation || !reply || !commerce) return EC_NOT_READY;
        const auto length=invocation->arguments.length;
        if(length&&!invocation->arguments.data)return EC_INVALID_ARGUMENT;
        const auto args=length?std::string_view(invocation->arguments.data,length):std::string_view{};
        if(args.starts_with("streak-material-audit ")) {
#ifdef ETERNAL_COMMERCE_VALIDATION_BUILD
            return streakMaterialAudit(*invocation,reply,args.substr(22));
#else
            return EC_UNSUPPORTED;
#endif
        }
        if(args=="makeup-audit"||args.starts_with("makeup-approve ")||args.starts_with("makeup-revoke ")){
#ifdef ETERNAL_COMMERCE_VALIDATION_BUILD
            return makeupReviewCommand(*invocation,reply,args);
#else
            return EC_UNSUPPORTED;
#endif
        }
        if(args=="audit" || args.starts_with("approve ") || args.starts_with("revoke "))
            return marketReviewCommand(*invocation,reply,args);
        if(args=="recover-approve"||args.starts_with("recover-approve ")){
#ifdef ETERNAL_COMMERCE_VALIDATION_BUILD
            return marketDispositionApprove(*invocation,reply,args.size()>16?args.substr(16):std::string_view{},
                                            MarketDisposition::PaidRecovery);
#else
            return EC_UNSUPPORTED;
#endif
        }
        constexpr std::string_view closeApproval="close-rejected-approve";
        if(args==closeApproval||args.starts_with("close-rejected-approve ")){
#ifdef ETERNAL_COMMERCE_VALIDATION_BUILD
            return marketDispositionApprove(*invocation,reply,
                args.size()>closeApproval.size()?args.substr(closeApproval.size()+1):std::string_view{},
                MarketDisposition::RejectedClosure);
#else
            return EC_UNSUPPORTED;
#endif
        }
        EcPhase2AssetSnapshot snapshot{};
        const auto access=readBalance(*invocation,snapshot);
        if(access!=EC_OK)return access;
        // Historical evidence remains readable even after approval changes or
        // quote expiry. Do not enter the current pricing or checkout flow here.
        if(args=="receipt"||args.starts_with("receipt "))
            return marketReceiptCommand(*invocation,reply,args.size()>8?args.substr(8):std::string_view{});
        if(args=="recover"||args.starts_with("recover "))
            return marketReceiptCommand(*invocation,reply,args.size()>8?args.substr(8):std::string_view{},
                                        MarketReceiptUse::Recover);
        if(args=="close-rejected"||args.starts_with("close-rejected "))
            return marketReceiptCommand(*invocation,reply,args.size()>15?args.substr(15):std::string_view{},
                                        MarketReceiptUse::CloseRejected);
        const auto active=commerce->systemMarketApproval();
        if(active.status!=Status::Ok&&active.status!=Status::NotFound)return domainStatus(active.status);
        const bool approved=!marketCandidateDigest.empty()&&active.approved&&active.digest==marketCandidateDigest;
#ifdef ETERNAL_COMMERCE_VALIDATION_BUILD
        if(args=="ui catalog")return marketCatalogUi(reply,approved);
#endif
        if(!approved)
            return replyText(reply,"江湖集市暂无已审核售价",args.empty()?EC_OK:EC_NOT_FOUND);
        if(args.empty()) {
            #ifdef ETERNAL_COMMERCE_VALIDATION_BUILD
            std::string out = "江湖集市（隔离验证）";
#else
            std::string out = "江湖集市（仅报价，尚未开放扣款或发货）";
#endif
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
        auto input=args;
#ifdef ETERNAL_COMMERCE_VALIDATION_BUILD
        const bool uiQuote=input.starts_with("ui quote ");
        if(uiQuote)input.remove_prefix(9);
#endif
        std::int64_t quantity{};
        const auto split = input.find(' ');
        if (split == input.npos || !parsePositive(input.substr(split+1),quantity) || quantity > 64)
            return replyText(reply,"用法：market <itemId> <数量 1–64>",EC_INVALID_ARGUMENT);
        const auto quote = systemMarket.quote(input.substr(0,split), quantity);
        if (!quote) return replyText(reply,"无已审核报价",EC_NOT_FOUND);
        auto message=std::string(quote.item->label)+" × "+std::to_string(quantity)
            +"，报价 "+std::to_string(quote.totalMinor)+"（最小货币单位，未扣款）";
#ifdef ETERNAL_COMMERCE_VALIDATION_BUILD
        const auto at=wall();
        const auto order=commerce->quoteSystemOrder(hex128(invocation->subject),quote.item->id,
            quantity,quote.totalMinor,at,marketCandidateDigest);
        if (!order.order) return replyText(reply,"暂不能创建购买单",domainStatus(order.status));
        if(uiQuote){
            const auto& frozen=*order.order;
            if(frozen.id<=0||frozen.item!=quote.item->id||frozen.quantity!=quantity||
               frozen.totalMinor!=quote.totalMinor||frozen.deliveryId||frozen.rejectedClosed||
               frozen.expiresAtMs<=at||frozen.expiresAtMs-at>60000) return EC_CONFLICT;
            return replyText(reply,"{\"v\":1,\"view\":\"market-quote\",\"id\":"+std::to_string(frozen.id)+
                ",\"item\":\""+frozen.item+"\",\"quantity\":"+std::to_string(frozen.quantity)+
                ",\"totalMinor\":"+std::to_string(frozen.totalMinor)+",\"remainingMs\":"+
                std::to_string(frozen.expiresAtMs-at)+"}",EC_OK);
        }
        message+="。60 秒内确认：/ecore native invoke commerce market-buy "
            +std::to_string(order.order->id)+" "+std::string(quote.item->id)+" "
            +std::to_string(quantity)+" "+std::to_string(quote.totalMinor);
#endif
        return replyText(reply,message,EC_OK);
    } catch (...) { return EC_INTERNAL_ERROR; }
}
#ifdef ETERNAL_COMMERCE_VALIDATION_BUILD
EcStatus EM_CALL onMarketBuy(void*, const EcPhase2Invocation* invocation, EcUtf8Buffer* reply) noexcept {
    try {
        if (!invocation || !reply || !commerce || !invocation->arguments.data) return EC_INVALID_ARGUMENT;
        std::string_view args(invocation->arguments.data,invocation->arguments.length);
        std::array<std::string_view,4> fields{};
        for (std::size_t i=0;i<fields.size();++i) {
            const auto split=args.find(' ');
            if (i+1<fields.size()) {
                if (!split || split==args.npos) return EC_INVALID_ARGUMENT;
                fields[i]=args.substr(0,split); args.remove_prefix(split+1);
            } else {
                if (split!=args.npos || args.empty()) return EC_INVALID_ARGUMENT;
                fields[i]=args;
            }
        }
        std::int64_t id{}, count{}, total{};
        if (fields[0].starts_with("0") || fields[2].starts_with("0") || fields[3].starts_with("0") ||
            !parsePositive(fields[0],id) || !parsePositive(fields[2],count) ||
            !parsePositive(fields[3],total) || count>64)
            return replyText(reply,"用法：market-buy <报价单> <物品> <数量> <报价>",EC_INVALID_ARGUMENT);
        const auto buyer=hex128(invocation->subject);
        const auto order=commerce->systemOrder(buyer,id);
        if (!order.order || order.order->item!=fields[1] ||
            order.order->quantity!=count || order.order->totalMinor!=total)
            return replyText(reply,"报价单不存在或明细不符",EC_NOT_FOUND);
        if(order.order->rejectedClosed)
            return replyText(reply,"原单已按拒绝结论关闭，不能再次确认。",EC_CONFLICT);
        if (order.order->deliveryId)
            return replyText(reply,"取件编号："+std::to_string(order.order->deliveryId),EC_OK);
        const auto key="market:"+std::to_string(id);
        const auto payload=std::string(fields[1])+" "+std::to_string(count)+" "+std::to_string(total);
        EcStatus debitStatus=EC_DENIED;
        auto stageStatus=Status::Invalid;
        const auto status=commerce->settle(buyer,key,key,payload,wall(),[&](std::int64_t settledAt) {
            stageStatus=commerce->stageSystemOrder(buyer,id,settledAt,marketCandidateDigest);
            if (stageStatus!=Status::Ok) return Payment::Rejected;
            EcPhase2MarketDebitResult debit{};
            debitStatus=client.marketDebit(invocation->invocation,debit);
            if (debitStatus==EC_OK && !zero(debit.receipt_id) && debit.minor_units==total)
                return Payment::Committed;
            if (debitStatus==EC_OK || debitStatus==EC_PENDING || debitStatus==EC_CONFLICT ||
                debitStatus==EC_ABI_MISMATCH || debitStatus==EC_STORAGE_FAILURE ||
                debitStatus==EC_INTERNAL_ERROR) return Payment::Unknown;
            return Payment::Rejected;
        },eternal::commerce::PendingSettlementReplay::ReconcileOnly);
        if (status==Status::Ok) {
            const auto closed=commerce->systemOrder(buyer,id);
            if (!closed.order || !closed.order->deliveryId) return EC_STORAGE_FAILURE;
            return replyText(reply,"购买已记账，取件：/ecore custody claim "+
                             std::to_string(closed.order->deliveryId),EC_OK);
        }
        if (status==Status::Busy)
            return replyText(reply,"扣款结果待核验。先用 /ecore native invoke commerce market receipt "+
                             std::to_string(id)+" 查询原单，不要重复确认。",EC_PENDING);
        if (stageStatus==Status::Expired) return replyText(reply,"报价已过期，请重新报价",EC_EXPIRED);
        if (stageStatus==Status::Conflict || stageStatus==Status::NotFound)
            return replyText(reply,"原审批已失效，请重新查询报价",EC_CONFLICT);
        if (status==Status::StorageError) return replyText(reply,"购买记录无法写入",EC_STORAGE_FAILURE);
        return replyText(reply,"购买未完成",stageStatus!=Status::Ok ? domainStatus(stageStatus) :
            debitStatus==EC_OK ? domainStatus(status) : debitStatus);
    } catch (...) { return EC_INTERNAL_ERROR; }
}
#endif
EcStatus EM_CALL onAcquire(void *,const EcPhase2Invocation *invocation,EcUtf8Buffer *reply) noexcept {
    try {
        if(!invocation||!reply||!commerce) return EC_NOT_READY;
        const std::string_view args(invocation->arguments.data,invocation->arguments.length);
        if (args.starts_with("attach ")) {
            const auto rest=args.substr(7);
            const auto space=rest.find(' ');
            std::int64_t order{};
            if (space==rest.npos || !parsePositive(rest.substr(0,space),order)) return EC_INVALID_ARGUMENT;
            EcPhase2AssetSnapshot snapshot{};
            const auto access=readBalance(*invocation,snapshot);
            if (access!=EC_OK) return access;
            const auto status=commerce->attachAcquisitionCustody(order,hex128(invocation->subject),rest.substr(space+1),wall());
            if (status!=Status::Ok) return replyText(reply,"该托管凭证无法用于此收购单",domainStatus(status));
            return replyText(reply,"收货已登记 "+std::to_string(commerce->acquisitionCustodyCount(order)),EC_OK);
        }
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
EcId128 acquisitionSettlementKey(std::int64_t id) noexcept {
    return {static_cast<uint64_t>(id),EC_PHASE2_ACQUISITION_KEY_DOMAIN};
}
bool sameAuditId(EcId128 first,EcId128 second) noexcept {
    return first.low==second.low&&first.high==second.high;
}
EcStatus readAcquisitionCreditReceipt(const EcPhase2Invocation& invocation,EcId128 originalReceipt,
        EcId128 seller,std::int64_t amount,EcId128 expectedOriginalRequest,EcPhase2Receipt& proof) {
    if(zero(originalReceipt)||zero(seller)||amount<=0)return EC_INVALID_ARGUMENT;
    // Core's generic receipt lookup binds to this exact invocation subject
    // and the Commerce module scope; it must not be an unscoped read.
    EcPhase2InvocationAuthorization auth{};
    auth.invocation=invocation.invocation;auth.target=invocation.subject;
    auth.operation=EC_P2_OP_RECEIPT_READ;
    EcPhase2InvocationGrant grant{};
    auto status=client.authorize(auth,grant);
    if(status!=EC_OK)return status;
    if(!sameAuditId(grant.subject,invocation.subject))return EC_DENIED;
    EcPhase2ReceiptRequest request{};
    request.meta.capability=grant.capability;request.receipt_id=originalReceipt;
    status=client.receipt(request,proof);
    if(status!=EC_OK)return status;
    if(proof.struct_size!=sizeof(proof)||proof.struct_version!=EC_PHASE2_STRUCT_VERSION||
       proof.reserved0||proof.reserved1||!sameAuditId(proof.receipt_id,originalReceipt)||
       proof.state!=EC_RECEIPT_COMMITTED||proof.result!=EC_OK||
       proof.operation!=EC_P2_OP_ASSET_ADD||proof.asset!=EC_P2_ASSET_MONEY||
       !sameAuditId(proof.target,seller)||!zero(proof.recipient)||proof.role_mask||
       proof.minor_units!=amount||zero(proof.request_id)||
       (!zero(expectedOriginalRequest)&&!sameAuditId(proof.request_id,expectedOriginalRequest))||
       !proof.completed_at_unix_ms||proof.completed_at_unix_ms>static_cast<uint64_t>(INT64_MAX))
        return EC_CONFLICT;
    return EC_OK;
}
EcStatus acquisitionProofReply(const EcPhase2Invocation& invocation,std::int64_t id,
                                  EcUtf8Buffer* reply,bool recover) {
    const auto actor=hex128(invocation.subject),key=hex128(acquisitionSettlementKey(id));
    const auto original=commerce->acquisitionCreditIntent(id,actor,key);
    if(original.status!=Status::Ok)
        return replyText(reply,"未找到同一审批人、原键和确认方式绑定的收购记录；不据此判断款项结果。",
            original.status==Status::NotFound||original.status==Status::Conflict
                ?EC_PENDING:domainStatus(original.status));
    if(original.rejected)
        return replyText(reply,"原收购已经关闭，不可补记付款或再次发放。",EC_CONFLICT);
    EcPhase2AcquisitionReceiptResult receipt{};
    const auto status=client.acquisitionCredit(invocation.invocation,parse128(original.seller),
                                              original.amountMinor,receipt);
    if(status!=EC_OK||receipt.completed_at_unix_ms<static_cast<uint64_t>(original.startedAtMs))
        return replyText(reply,"没有可核验的原入账证据；保持原记录，不另发付款、不按拒付关闭。",
            status==EC_NOT_FOUND||status==EC_CONFLICT||status==EC_OK?EC_PENDING:status);
    const eternal::commerce::AcquisitionCreditProof evidence{Status::Ok,hex128(receipt.receipt_id),
        hex128(receipt.original_request_id),static_cast<std::int64_t>(receipt.completed_at_unix_ms)};
    if(recover) {
        const auto local=commerce->recoverAcquisitionCredit(id,actor,key,original,evidence);
        if(local!=Status::Ok)
            return replyText(reply,"Core 原入账已核验，但本地订单或托管无法安全补记；未重复付款。",
                local==Status::Conflict||local==Status::NotFound?EC_PENDING:domainStatus(local));
    } else if(original.settled) {
        const auto saved=commerce->acquisitionCredit(id,actor,key);
        if(saved.status==Status::Ok&&(saved.receiptId!=evidence.receiptId||
           saved.originalRequestId!=evidence.originalRequestId||saved.completedAtMs!=evidence.completedAtMs))
            return replyText(reply,"Core 原入账与本地引用不符；未修改记录。",EC_CONFLICT);
        if(saved.status!=Status::Ok&&saved.status!=Status::NotFound)
            return domainStatus(saved.status);
    }
    const auto message="原收购入账已核验，回执 "+evidence.receiptId+"，金额 "+
        std::to_string(receipt.minor_units)+"（最小货币单位）。";
    if(recover)return replyText(reply,message+"本地结算已补记或此前已完成；没有重复付款。",EC_OK);
    if(!original.settled)
        return replyText(reply,message+"本地仍待补记；原审批人可执行 acquire-approve recover "+
                         std::to_string(id)+"。此查询未修改记录。",EC_OK);
    return replyText(reply,message+"本次只查证，没有重复付款。",EC_OK);
}
#ifdef ETERNAL_COMMERCE_VALIDATION_BUILD
EcStatus closeRejectedAcquisitionReply(const EcPhase2Invocation& invocation,std::int64_t id,
                                         EcUtf8Buffer* reply) {
    const auto actor=hex128(invocation.subject),key=hex128(acquisitionSettlementKey(id));
    const auto original=commerce->acquisitionCreditIntent(id,actor,key);
    if(original.status!=Status::Ok||!original.custody||original.settled)
        return replyText(reply,"未找到可关闭的同一审批人原托管单。人工收货或已入账的订单不会被关闭。",
            original.status==Status::StorageError?EC_STORAGE_FAILURE:EC_CONFLICT);
    EcPhase2AcquisitionReceiptResult receipt{};
    const auto status=client.acquisitionCredit(invocation.invocation,parse128(original.seller),
                                                original.amountMinor,receipt,true);
    if(status!=EC_OK||receipt.completed_at_unix_ms<static_cast<uint64_t>(original.startedAtMs))
        return replyText(reply,"原单没有核验通过的零入账拒绝回执，保留原记录和托管。",
            status==EC_NOT_FOUND||status==EC_CONFLICT||status==EC_OK?EC_PENDING:status);
    const eternal::commerce::AcquisitionRejectionProof evidence{hex128(receipt.receipt_id),
        hex128(receipt.original_request_id),static_cast<std::int64_t>(receipt.completed_at_unix_ms)};
    const auto closed=commerce->closeRejectedAcquisition(id,actor,key,original,evidence,wall());
    if(closed!=Status::Ok)
        return replyText(reply,"原拒绝回执已查到，但本地单据或托管不符，不能关闭。",domainStatus(closed));
    return replyText(reply,"原收购单已按 Core 零入账拒绝回执关闭："+evidence.receiptId+
        "。未再次付款；卖家可通过原托管撤回流程取回物品，不会自动发货。",EC_OK);
}
#endif
#ifdef ETERNAL_COMMERCE_VALIDATION_BUILD
EcAcquisitionOrigin acquisitionWire(const eternal::commerce::AcquisitionOrigin& o) {
    EcAcquisitionOrigin r{parse128(o.world),parse128(o.seller),parse128(o.quote),
        parse128(std::string_view(o.custody).substr(7)),parse128(o.approval),
        o.order,o.quantity,o.amount,o.quotedAt,o.approvedAt,{},{}};
    if(o.item.size()<sizeof(r.item))std::copy(o.item.begin(),o.item.end(),r.item);
    if(o.seal.size()<sizeof(r.seal))std::copy(o.seal.begin(),o.seal.end(),r.seal);
    return r;
}
EcStatus EM_CALL acquisitionApproval(const EcAcquisitionApprovalRequest* q,const EcAcquisitionEarnReply* core,
                                      EcAcquisitionApprovalReply* out) noexcept {
    try {
        if(!enabled||!commerce)return EC_NOT_READY;
        if(!q||!out||q->struct_size!=sizeof(*q)||q->struct_version!=EC_ACQUISITION_PAYOUT_VERSION||
           out->struct_size!=sizeof(*out)||out->struct_version!=EC_ACQUISITION_PAYOUT_VERSION||
           q->reserved||q->action>EC_ACQUISITION_FINISH||q->order_id<=0||zero(q->world)||zero(q->player)||
           (q->action==EC_ACQUISITION_BEGIN)==zero(q->attempted_request)||
           (q->action==EC_ACQUISITION_FINISH)!=bool(core))return EC_INVALID_ARGUMENT;
        auto p=commerce->acquisitionPayout(q->order_id,hex128(q->world),hex128(q->player));
        if(p.status!=Status::Ok)return domainStatus(p.status);
        const auto original=acquisitionWire(p.origin);
        if(!acquisitionOriginValid(original))return EC_STORAGE_FAILURE;
        if(q->action==EC_ACQUISITION_BEGIN) {
            p=commerce->stageAcquisitionPayout(p.origin,hex128(q->attempted_request),wall());
        } else if(q->action==EC_ACQUISITION_FINISH) {
            if(core->struct_size!=sizeof(*core)||core->struct_version!=EC_ACQUISITION_PAYOUT_VERSION||
               !acquisitionOriginValid(core->origin)||!sameAcquisitionOrigin(core->origin,original)||
               zero(core->receipt)||zero(core->original_attempt)||hex128(core->original_attempt)!=p.attempt||
               core->staged_at_ms!=p.stagedAt||core->completed_at_ms<p.stagedAt||core->completed_at_ms>wall())
                return EC_CONFLICT;
            p.receipt=hex128(core->receipt);p.completedAt=core->completed_at_ms;
            p=commerce->finishAcquisitionPayout(p);
        }
        if(p.status!=Status::Ok)return domainStatus(p.status);
        *out={sizeof(*out),EC_ACQUISITION_PAYOUT_VERSION,
            p.attempt.empty()?0u:p.receipt.empty()?std::uint32_t(EC_ACQUISITION_STAGED):
                std::uint32_t(EC_ACQUISITION_STAGED|EC_ACQUISITION_RECORDED),
            0,original,parse128(p.attempt),parse128(p.receipt),p.stagedAt,p.completedAt};
        return EC_OK;
    }catch(...){return EC_INTERNAL_ERROR;}
}
const EcAcquisitionApprovalApi acquisitionApprovalApi{sizeof(acquisitionApprovalApi),
    EC_ACQUISITION_PAYOUT_VERSION,EC_ACQUISITION_PAYOUT_MAJOR,EC_ACQUISITION_PAYOUT_MINOR,acquisitionApproval};
#endif

EcStatus EM_CALL onAcquireApprove(void *,const EcPhase2Invocation *invocation,EcUtf8Buffer *reply) noexcept {
    try {
        if(!invocation||!reply||!commerce) return EC_NOT_READY;
        // Only a real Core-authenticated Owner can attest that the physical items were received.
        // A player request never supplies a payment amount or grants itself an ADD capability.
        auto access=requireOwner(*invocation);
        if(access!=EC_OK) return access;
        if(!invocation->arguments.data&&invocation->arguments.length)return EC_INVALID_ARGUMENT;
        const std::string_view args(invocation->arguments.data?invocation->arguments.data:"",
                                    invocation->arguments.length);
        std::int64_t id{};
        if(args.starts_with("authorize ")) {
#ifndef ETERNAL_COMMERCE_VALIDATION_BUILD
            return EC_UNSUPPORTED;
#else
            std::istringstream parsed{std::string(args.substr(10))};
            std::string order,world,assessment,confirm,extra;
            if(!(parsed>>order>>world>>assessment>>confirm)||parsed>>extra||confirm!="confirm"||
               order.starts_with('0')||!parsePositive(order,id)||!acquisitionHex(world,32)||
               !acquisitionHex(assessment,64))return EC_INVALID_ARGUMENT;
            const auto p=commerce->approveAcquisitionPayout(id,world,assessment,hex128(invocation->subject),
                                                              hex128(invocation->request_id),wall());
            if(p.status!=Status::Ok)return replyText(reply,
                "未批准原报价：需要同日、整件托管及独立存档证据；本命令不付款。",domainStatus(p.status));
            const auto& o=p.origin;
            return replyText(reply,"审核原件（未付款；此 JSON 仅供单笔私有 Core 校验白名单）："
                "\n{\"world\":\""+o.world+"\",\"seller\":\""+o.seller+"\",\"quote\":\""+o.quote+
                "\",\"custody\":\""+o.custody.substr(7)+"\",\"approval\":\""+o.approval+
                "\",\"order\":"+std::to_string(o.order)+",\"item\":\""+o.item+
                "\",\"quantity\":"+std::to_string(o.quantity)+",\"amountMinor\":"+std::to_string(o.amount)+
                ",\"quotedAtMs\":"+std::to_string(o.quotedAt)+",\"approvedAtMs\":"+std::to_string(o.approvedAt)+
                ",\"seal\":\""+o.seal+"\"}",EC_OK);
#endif
        }
        if(args.starts_with("close-rejected ")) {
#ifndef ETERNAL_COMMERCE_VALIDATION_BUILD
            return EC_UNSUPPORTED;
#else
            if(args.size()<=23||!args.ends_with(" confirm"))return EC_INVALID_ARGUMENT;
            const auto field=args.substr(15,args.size()-23);
            if(field.starts_with("0")||!parsePositive(field,id))return EC_INVALID_ARGUMENT;
            return closeRejectedAcquisitionReply(*invocation,id,reply);
#endif
        }
        if(args.starts_with("proof ")||args.starts_with("recover ")) {
            const auto recover=args.starts_with("recover ");
            const auto field=args.substr(recover?8:6);
            if(field.starts_with("0")||!parsePositive(field,id))return EC_INVALID_ARGUMENT;
            return acquisitionProofReply(*invocation,id,reply,recover);
        }
        const auto split=args.find(' ');
        if(split==std::string_view::npos||!parsePositive(args.substr(0,split),id)||
            (args.substr(split+1)!="items-received" && args.substr(split+1)!="custody"))
            return replyText(reply,"用法：acquire-approve <id> custody|items-received；acquire-approve proof|recover <id>"
                "；acquire-approve close-rejected <id> confirm（隔离验证）",EC_INVALID_ARGUMENT);
        const bool requireCustody=args.substr(split+1)=="custody";
#ifdef ETERNAL_COMMERCE_VALIDATION_BUILD
        const bool preserveOverflowRejection=requireCustody;
#else
        constexpr bool preserveOverflowRejection=false;
#endif
        const auto order=commerce->quotedAcquisition(id);
        if(order.status!=Status::Ok||!order.order) return domainStatus(order.status);
        if(order.order->status=="cancelled")
            return replyText(reply,"原收购单已关闭，不可再次付款。",EC_CONFLICT);
        const auto target=parse128(order.order->requesterUuid);
        if(zero(target)) return EC_INVALID_ARGUMENT;
        Charge charge{*invocation};
        // Bedrock allocates a new native request ID on each command. Use a
        // durable order-scoped key for settlement and Core. Only a new exact
        // settlement may submit a credit. Pending rows may use read-only proof
        // or local recovery, but never another approval/mutation.
        const auto settlementKey=acquisitionSettlementKey(id);
        const auto actor=hex128(invocation->subject),key=hex128(settlementKey);
        const auto outcome=commerce->settle(actor,key,
            "acquisition:"+std::to_string(id),
            std::to_string(id)+(requireCustody ? " custody" : " items-received"),
            wall(),[&](std::int64_t) {
                if(commerce->fulfillQuotedAcquisition(id,requireCustody)!=Status::Ok) return Payment::Rejected;
                EcPhase2Submission original{};
                const auto paid=charge.submit(EC_P2_OP_ASSET_ADD,{},order.order->amountMinor,
                    "Commerce acquisition approved",0,target,settlementKey,&original,preserveOverflowRejection);
                if(paid!=Payment::Committed)return paid;
                // A fresh local approval may not silently adopt an old Core
                // result. Only the proof/recover path reconciles an original key.
                if(original.flags&EC_P2_SUBMISSION_REPLAYED)return Payment::Unknown;
                EcPhase2Receipt evidence{};
                if(readAcquisitionCreditReceipt(*invocation,original.receipt_id,target,
                       order.order->amountMinor,invocation->request_id,evidence)!=EC_OK)return Payment::Unknown;
                if(commerce->recordAcquisitionCredit(id,actor,key,requireCustody,hex128(evidence.receipt_id),
                       hex128(evidence.request_id),static_cast<std::int64_t>(evidence.completed_at_unix_ms))!=Status::Ok)
                    return Payment::Unknown;
                return Payment::Committed;
            },eternal::commerce::PendingSettlementReplay::ReconcileOnly);
        if(outcome==Status::Busy)
            return replyText(reply,"原收购状态待核验，请用 acquire-approve proof "+std::to_string(id)+
                " 查询；仅在证据确立后用 recover 补记；确有原账本限额拒绝的整批托管单才可用 close-rejected 关闭。",EC_PENDING);
        if(outcome!=Status::Ok)return charge.result(reply,outcome,"Acquisition paid");
        const auto recorded=commerce->acquisitionCredit(id,actor,key);
        if(recorded.status==Status::Ok)
            return replyText(reply,"收购已结算，Core 回执 "+recorded.receiptId+"；不会重复支付。",EC_OK);
        if(recorded.status==Status::NotFound)
            return replyText(reply,"原收购单已标记结算，旧记录缺少可核验的 Core 回执链接；不会重复支付。",EC_OK);
        return replyText(reply,"收购状态已登记，回执记录暂不可核验。",domainStatus(recorded.status));
    }catch(...){return EC_INTERNAL_ERROR;}
}
struct RouteSpec { const char *name; uint64_t operations; EcPhase2CommandCallback callback; };
constexpr uint64_t op(uint32_t code){return UINT64_C(1)<<(code-1);}
constexpr RouteSpec routes[]{
    {"transfer",op(EC_P2_OP_TRANSFER),onTransfer},
    {"transfer-quote",op(EC_P2_OP_ASSET_READ),onTransferQuote},
    {"gift",op(EC_P2_OP_ASSET_READ),onGift},
    {"gift-claim",op(EC_P2_OP_ASSET_READ),onGiftClaim},
    {"gift-settle",op(EC_P2_OP_ROLE_READ)|op(EC_P2_OP_ASSET_ADD),onGiftSettle},
    {"list",op(EC_P2_OP_ASSET_READ),onList},
    {"delivery",op(EC_P2_OP_ROLE_READ),onDelivery},
    {"parcels",op(EC_P2_OP_ASSET_READ),onParcels},
#ifdef ETERNAL_COMMERCE_VALIDATION_BUILD
    {"buy",op(EC_P2_OP_TRANSFER)|op(EC_P2_OP_RECEIPT_READ),onBuy},
#else
    {"buy",op(EC_P2_OP_TRANSFER),onBuy},
#endif
    {"balance",op(EC_P2_OP_ASSET_READ),onBalance},
    {"market",op(EC_P2_OP_ASSET_READ)|op(EC_P2_OP_ROLE_READ),onSystemMarket},
#ifdef ETERNAL_COMMERCE_VALIDATION_BUILD
    {"market-buy",op(EC_P2_OP_ASSET_READ),onMarketBuy},
#endif
    {"stalls",op(EC_P2_OP_ASSET_READ),onConsignmentShelf},
    {"rich-list",op(EC_P2_OP_ASSET_READ),onRichList},
    {"ledger",op(EC_P2_OP_ASSET_READ),onLedger},
    {"acquire",op(EC_P2_OP_ASSET_READ),onAcquire},
    {"acquire-cancel",op(EC_P2_OP_ASSET_READ),onAcquireCancel},
    {"acquire-approve",op(EC_P2_OP_ROLE_READ)|op(EC_P2_OP_ASSET_ADD)|op(EC_P2_OP_RECEIPT_READ),onAcquireApprove},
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
        !context->log || !context->publish_service)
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
        systemMarket={};
        marketCandidateDigest.clear();
        const auto marketPath=directory/"market-prices.txt";
        std::error_code marketError;
        if(std::filesystem::exists(marketPath,marketError)&&!marketError) {
            constexpr std::size_t limit=16384;
            const auto regular=std::filesystem::is_regular_file(marketPath,marketError);
            std::ifstream marketFile;
            if(regular&&!marketError)marketFile.open(marketPath,std::ios::binary);
            if(marketFile) {
                // Bounded and immutable bytes: hash precisely the snapshot we parsed.
                std::array<char,limit+1> raw{};
                marketFile.read(raw.data(),static_cast<std::streamsize>(raw.size()));
                if(marketFile.eof()&&!marketFile.bad()&&marketFile.gcount()<=static_cast<std::streamsize>(limit)) {
                    const std::string body(raw.data(),static_cast<std::size_t>(marketFile.gcount()));
                    std::istringstream parsed(body);
                    if(systemMarket.load(parsed)&&
                       std::any_of(eternal::commerce::marketItems.begin(),eternal::commerce::marketItems.end(),
                           [](const auto& item){return bool(systemMarket.quote(item.id,1));})) {
                        marketCandidateDigest=eternal::commerce::detail::sha256("system-market-recipe-audit-v1\n"+body);
                    }
                }
            }
            if(marketCandidateDigest.empty())
                host.log(host.instance,EM_LOG_WARNING,view("Market price snapshot rejected; no offers"));
        }
#ifdef ETERNAL_COMMERCE_VALIDATION_BUILD
        makeupCandidate.reset();
        const auto makeupPath=directory/"makeup-economy-v1.txt";
        std::error_code makeupError;
        if(std::filesystem::exists(makeupPath,makeupError)&&!makeupError){
            const auto type=std::filesystem::symlink_status(makeupPath,makeupError);
            if(!makeupError&&std::filesystem::is_regular_file(type)){
                std::ifstream file(makeupPath,std::ios::binary);
                std::array<char,4097> data{};
                if(file){
                    file.read(data.data(),static_cast<std::streamsize>(data.size()));
                    if(file.eof()&&!file.bad()&&file.gcount()<=4096) {
                        std::istringstream parsed(std::string(data.data(),static_cast<std::size_t>(file.gcount())));
                        makeupCandidate=eternal::commerce::loadMakeupEconomy(parsed);
                    }
                }
            }
            if(!makeupCandidate)host.log(host.instance,EM_LOG_WARNING,
                view("Makeup economy audit candidate rejected; no assessed policy"));
        }
#endif
        auto u8path = (directory / "commerce.sqlite3").u8string();
        commerce = std::make_unique<eternal::commerce::Commerce>(
            std::string(reinterpret_cast<const char *>(u8path.data()), u8path.size()));
        const auto startupTime = wall();
        if (commerce->recoverInterruptedDeliveries(startupTime) != Status::Ok ||
            legacyConsignmentSweep(startupTime) != Status::Ok) {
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
#ifdef ETERNAL_COMMERCE_VALIDATION_BUILD
        const EmServiceOffer checkinMaterialOffer{sizeof(EmServiceOffer),EM_STRUCT_VERSION,
            view(EC_CHECKIN_MATERIAL_SERVICE),EL_CHECKIN_MATERIAL_MAJOR,EL_CHECKIN_MATERIAL_MINOR,0,
            &checkinMaterialApi,sizeof(checkinMaterialApi),0};
        if(host.publish_service(host.instance,&checkinMaterialOffer)!=EM_OK) {
            removeRoutes(registered);commerce.reset();client.reset();return EM_INTERNAL_ERROR;
        }
        const EmServiceOffer streakMaterialOffer{sizeof(EmServiceOffer),EM_STRUCT_VERSION,
            view(EC_STREAK_MATERIAL_POLICY_SERVICE),EC_STREAK_MATERIAL_POLICY_MAJOR,
            EC_STREAK_MATERIAL_POLICY_MINOR,0,&streakMaterialPolicyApi,sizeof(streakMaterialPolicyApi),0};
        if(host.publish_service(host.instance,&streakMaterialOffer)!=EM_OK) {
            removeRoutes(registered);commerce.reset();client.reset();return EM_INTERNAL_ERROR;
        }
        const EmServiceOffer streakPackageOffer{sizeof(EmServiceOffer),EM_STRUCT_VERSION,
            view(EC_STREAK_PACKAGE_SERVICE),EC_STREAK_PACKAGE_MAJOR,EC_STREAK_PACKAGE_MINOR,0,
            &streakPackageApi,sizeof(streakPackageApi),0};
        if(host.publish_service(host.instance,&streakPackageOffer)!=EM_OK) {
            removeRoutes(registered);commerce.reset();client.reset();return EM_INTERNAL_ERROR;
        }
        const EmServiceOffer makeupMaterialOffer{sizeof(EmServiceOffer),EM_STRUCT_VERSION,
            view(EC_MAKEUP_MATERIAL_SERVICE),EC_MAKEUP_MATERIAL_MAJOR,EC_MAKEUP_MATERIAL_MINOR,0,
            &makeupMaterialApi,sizeof(makeupMaterialApi),0};
        if(host.publish_service(host.instance,&makeupMaterialOffer)!=EM_OK) {
            removeRoutes(registered);commerce.reset();client.reset();return EM_INTERNAL_ERROR;
        }
        const EmServiceOffer makeupMaterialPreflightOffer{sizeof(EmServiceOffer),EM_STRUCT_VERSION,
            view(EC_MAKEUP_MATERIAL_PREFLIGHT_SERVICE),EC_MAKEUP_MATERIAL_PREFLIGHT_MAJOR,EC_MAKEUP_MATERIAL_PREFLIGHT_MINOR,0,
            &makeupMaterialPreflightApi,sizeof(makeupMaterialPreflightApi),0};
        if(host.publish_service(host.instance,&makeupMaterialPreflightOffer)!=EM_OK) {
            removeRoutes(registered);commerce.reset();client.reset();return EM_INTERNAL_ERROR;
        }
        const EmServiceOffer checkinMaterialProofOffer{sizeof(EmServiceOffer),EM_STRUCT_VERSION,
            view(EC_CHECKIN_MATERIAL_PROOF_SERVICE),EC_CHECKIN_MATERIAL_PROOF_MAJOR,
            EC_CHECKIN_MATERIAL_PROOF_MINOR,0,&checkinMaterialProofApi,sizeof(checkinMaterialProofApi),0};
        if(host.publish_service(host.instance,&checkinMaterialProofOffer)!=EM_OK) {
            removeRoutes(registered);commerce.reset();client.reset();return EM_INTERNAL_ERROR;
        }
        const EmServiceOffer encounterOffer{sizeof(EmServiceOffer),EM_STRUCT_VERSION,
            view(EC_ENCOUNTER_ITEMS_SERVICE),EC_ENCOUNTER_ITEMS_MAJOR,EC_ENCOUNTER_ITEMS_MINOR,0,
            &encounterItemsApi,sizeof(encounterItemsApi),0};
        if(host.publish_service(host.instance,&encounterOffer)!=EM_OK) {
            removeRoutes(registered);commerce.reset();client.reset();return EM_INTERNAL_ERROR;
        }
        const EmServiceOffer starterOffer{sizeof(EmServiceOffer),EM_STRUCT_VERSION,view(EC_STARTER_ITEMS_SERVICE),
            EL_STARTER_ITEMS_MAJOR,EL_STARTER_ITEMS_MINOR,0,&starterApi,sizeof(starterApi),0};
        if (host.publish_service(host.instance,&starterOffer)!=EM_OK) {
            removeRoutes(registered);
            commerce.reset();
            client.reset();
            return EM_INTERNAL_ERROR;
        }
        const EmServiceOffer starterBatchOffer{sizeof(EmServiceOffer),EM_STRUCT_VERSION,view(EC_STARTER_BATCH_SERVICE),
            EC_STARTER_BATCH_MAJOR,EC_STARTER_BATCH_MINOR,0,&starterBatchApi,sizeof(starterBatchApi),0};
        if(host.publish_service(host.instance,&starterBatchOffer)!=EM_OK) {
            removeRoutes(registered);commerce.reset();client.reset();return EM_INTERNAL_ERROR;
        }
        const EmServiceOffer makeupOffer{sizeof(EmServiceOffer),EM_STRUCT_VERSION,view(EC_MAKEUP_APPROVAL_SERVICE),
            EL_MAKEUP_RESERVATION_MAJOR,EL_MAKEUP_RESERVATION_MINOR,0,&makeupApprovalApi,sizeof(makeupApprovalApi),0};
        if(host.publish_service(host.instance,&makeupOffer)!=EM_OK) {
            removeRoutes(registered);commerce.reset();client.reset();return EM_INTERNAL_ERROR;
        }
        const EmServiceOffer expiryOffer{sizeof(EmServiceOffer),EM_STRUCT_VERSION,
            view(EC_NATIVE_CONSIGNMENT_EXPIRY_SERVICE),EC_NATIVE_CONSIGNMENT_EXPIRY_MAJOR,
            EC_NATIVE_CONSIGNMENT_EXPIRY_MINOR,0,&consignmentExpiryApi,sizeof(consignmentExpiryApi),0};
        if(host.publish_service(host.instance,&expiryOffer)!=EM_OK) {
            removeRoutes(registered);commerce.reset();client.reset();return EM_INTERNAL_ERROR;
        }
        const EmServiceOffer acquisitionIntakeOffer{sizeof(EmServiceOffer),EM_STRUCT_VERSION,
            view(EC_ACQUISITION_INTAKE_SERVICE),EC_ACQUISITION_PAYOUT_MAJOR,EC_ACQUISITION_PAYOUT_MINOR,
            0,&acquisitionIntakeApi,sizeof(acquisitionIntakeApi),0};
        if(host.publish_service(host.instance,&acquisitionIntakeOffer)!=EM_OK) {
            removeRoutes(registered);commerce.reset();client.reset();return EM_INTERNAL_ERROR;
        }
        const EmServiceOffer acquisitionOffer{sizeof(EmServiceOffer),EM_STRUCT_VERSION,
            view(EC_ACQUISITION_APPROVAL_SERVICE),EC_ACQUISITION_PAYOUT_MAJOR,EC_ACQUISITION_PAYOUT_MINOR,
            0,&acquisitionApprovalApi,sizeof(acquisitionApprovalApi),0};
        if(host.publish_service(host.instance,&acquisitionOffer)!=EM_OK) {
            removeRoutes(registered);commerce.reset();client.reset();return EM_INTERNAL_ERROR;
        }
        const EmServiceOffer inventoryOffer{sizeof(EmServiceOffer), EM_STRUCT_VERSION,
            view(EC_COMMERCE_INVENTORY_SERVICE), EC_COMMERCE_INVENTORY_MAJOR,
            EC_COMMERCE_INVENTORY_MINOR, 0, &inventoryApi, sizeof(inventoryApi), 0};
        if (host.publish_service(host.instance, &inventoryOffer) != EM_OK) {
            removeRoutes(registered);
            commerce.reset();
            client.reset();
            return EM_INTERNAL_ERROR;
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
#ifdef ETERNAL_COMMERCE_VALIDATION_BUILD
    consignmentExpiryWorld={};consignmentExpiryCursor={};
#endif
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
