#pragma once
#include "EternalSDK/Life/makeup_material.hpp"
#include "EternalSDK/Life/native_streak_package_abi.h"
#include <span>

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace eternal::commerce {

// Commerce uses Core minor units (cents): 100 cents == 1 liang.
inline constexpr std::int64_t minorUnitsPerLiang = 100;
inline constexpr std::int64_t giftMinShareMinor = 10 * minorUnitsPerLiang;
inline constexpr std::int64_t giftMaxTotalMinor = 3000 * minorUnitsPerLiang;
inline constexpr std::int64_t giftMinRecipients = 3;
inline constexpr std::int64_t giftMaxRecipients = 20;
inline constexpr std::int64_t giftFeePermille = 20;
inline constexpr std::int64_t giftLifetimeMs = 300000;
inline constexpr std::int64_t transferDailyExemptMinor = 1000 * minorUnitsPerLiang;
inline constexpr std::int64_t transferMinimumFeeMinor = 5 * minorUnitsPerLiang;
inline constexpr std::int64_t consignmentLifetimeMs = 7ll * 24 * 3600 * 1000;
inline constexpr std::int64_t acquisitionDailyQuotaMinor = 500 * minorUnitsPerLiang;

enum class Status {
    Ok,
    Busy,
    Invalid,
    Overflow,
    Conflict,
    NotFound,
    Expired,
    StorageError
};

enum class Payment { Committed, Rejected, Unknown };
enum class PendingSettlementReplay { SameKey, ReconcileOnly };

struct Gift {
    std::int64_t id{};
    std::string creatorUuid;
    std::int64_t shareMinor{};
    std::int64_t recipients{};
    std::int64_t totalMinor{};
    std::int64_t feeMinor{};
    std::int64_t expiresAtMs{};
    std::string status;
    std::int64_t createdAtMs{};
};

struct GiftResult {
    Status status{Status::Invalid};
    std::optional<Gift> gift;
    std::string error;
};

// A claim is a durable reservation, not a credit. Only a confirmed Core payment
// creates a pay/refund receipt; the amount and beneficiary are server-derived.
struct GiftReceipt {
    Status status{Status::Invalid};
    std::int64_t giftId{};
    std::int64_t ticket{};
    std::int64_t amountMinor{};
};
using GiftDebit = std::function<Payment(std::int64_t)>;
using GiftCredit = std::function<Payment(std::string_view, std::int64_t)>;

struct TaxTier {
    std::int64_t upToMinor{};   // Cumulative exclusive upper bound; <=0 means remainder.
    std::int32_t ratePermille{}; // 20 == 2%, 30 == 3%, 50 == 5%.
};

struct TransferResult {
    Status status{Status::Invalid};
    std::int64_t transferId{};
    std::int64_t taxFreeMinor{};
    std::int64_t taxableMinor{};
    std::int64_t taxMinor{};
    std::int64_t netMinor{};
    bool replayed{};
    std::string error;
};

struct Consignment {
    std::int64_t id{};
    std::string sellerUuid;
    std::string item;
    std::string nbt;
    std::string displayName;
    std::int64_t priceMinor{};
    std::int64_t listedAtMs{};
    std::int64_t expiresAtMs{};
    std::string status;
    std::string buyerUuid;
    std::int64_t soldAtMs{};
};

struct ConsignmentResult {
    Status status{Status::Invalid};
    std::optional<Consignment> consignment;
    std::string error;
};

struct ConsignmentCheckout {
    std::int64_t id{},priceMinor{},stackCount{};
    std::string item, seller,termsHash;
};
struct ConsignmentCheckoutPage {
    Status status{Status::Invalid};
    std::vector<ConsignmentCheckout> rows;
};

struct ConsignmentRecoveryIntent {
    Status status{Status::Invalid};
    std::string settlementKey,seller,settlementDigest;
    std::int64_t grossMinor{},startedAtMs{},deliveryId{};
};

struct MarketListing {
    std::int64_t id{}, priceMinor{}, expiresAtMs{};
    std::string item, displayName, state;
};

struct MarketListingsResult {
    Status status{Status::Invalid};
    std::vector<MarketListing> rows;
};

struct Acquisition {
    std::int64_t id{};
    std::string requesterUuid;
    std::string item;
    std::int64_t amountMinor{};
    std::string status;
    std::int64_t createdAtMs{};
};

struct AcquisitionResult {
    Status status{Status::Invalid};
    std::optional<Acquisition> acquisition;
    std::int64_t remainingQuotaMinor{};
    bool replayed{};
    std::string error;
};

struct QuotedAcquisition {
    std::int64_t id{};
    std::string requesterUuid;
    std::string item;
    std::string category;
    std::int64_t quantity{};
    std::int64_t amountMinor{};
    std::string status;
    bool replayed{};
};
struct AcquisitionCreditProof {
    Status status{Status::Invalid};
    std::string receiptId, originalRequestId;
    std::int64_t completedAtMs{};
};

struct AcquisitionRejectionProof {
    std::string receiptId, originalRequestId;
    std::int64_t completedAtMs{};
};

struct AcquisitionCreditIntent {
    Status status{Status::Invalid};
    std::string seller;
    std::int64_t amountMinor{}, startedAtMs{};
    bool custody{}, settled{}, rejected{};
};

struct AcquisitionOrigin {
    std::string world, seller, quote, custody, approval, item, seal;
    std::int64_t order{}, quantity{}, amount{}, quotedAt{}, approvedAt{};
    bool operator==(const AcquisitionOrigin&) const = default;
};
struct AcquisitionPayout {
    Status status{Status::Invalid};
    AcquisitionOrigin origin;
    std::string attempt, receipt;
    std::int64_t stagedAt{}, completedAt{};
};

// Ephemeral bounded cursor. Durability belongs to the original order and its one parcel.
struct ConsignmentExpiryCursor {
    std::int64_t expiresAt{},listingId{};
};

struct QuotedAcquisitionResult {
    Status status{Status::Invalid};
    std::optional<QuotedAcquisition> order;
};

struct MakeupEconomyPolicy;
struct MakeupEconomyApproval {
    Status status{Status::NotFound};
    bool approved{};
    std::string digest,systemSnapshot,assessmentHash;
    std::int64_t firstDay{},endDay{},expectedUpperNumerator{},reviewId{},reviewedAt{};
};
struct MarketApproval {
    Status status{Status::NotFound};
    std::int64_t revision{};
    std::string digest;
    bool approved{};
};
struct SystemOrder {
    std::int64_t id{}, quantity{}, totalMinor{}, expiresAtMs{}, deliveryId{};
    std::string item;
    bool rejectedClosed{};
};
struct SystemOrderResult {
    Status status{Status::Invalid};
    std::optional<SystemOrder> order;
};
struct SystemOrderRecovery {
    Status status{Status::Invalid};
    std::int64_t deliveryId{}; // Zero on success means the verified request awaits Owner approval.
};
enum class MarketDisposition { PaidRecovery, RejectedClosure };
enum class MarketRejection { Denied, Limit, NotFound, InsufficientFunds };
struct SystemOrderClosure {
    Status status{Status::Invalid};
    bool closed{}; // False on success means the verified request awaits Owner approval.
};

enum class InboxKind { Parcels, MarketOrders, AcquisitionOrders };
inline constexpr std::size_t inboxPageSize=6;
struct InboxRow {
    std::int64_t id{};
    std::string item,state;
    std::int64_t quantity{},totalMinor{},parcelId{};
};
struct InboxPage {
    Status status{Status::Invalid};
    std::int64_t next{};
    std::vector<InboxRow> rows;
};

enum class CustodyAuditKind { Intake, Parcel };
inline constexpr std::size_t custodyAuditPageSize=6;
struct CustodyAuditRow {
    std::int64_t cursor{},attempt{};
    std::string reference,item;
};
struct CustodyAuditPage {
    Status status{Status::Invalid};
    std::int64_t next{};
    std::vector<CustodyAuditRow> rows;
};
struct CustodyAuditDetail {
    Status status{Status::Invalid};
    std::string reference,item,observation,payloadHash;
    std::int64_t attempt{},slot{-1},quantity{},loggedAtMs{};
    std::string attemptHash; // Current local attempt tag, not a saved-player acknowledgement.
    std::string beforeHash,afterHash; // Planned native intake / parcel slot hashes, not saved evidence.
    std::string sourceWorld; // Verified save identity on World-bound custody routes.
    std::string streakPackagePlayer; // Only Owner audit for a preplanned streak package line.
};
inline constexpr std::string_view parcelEmptySlotCanonical="bds-empty-slot-v1";
struct ParcelSlotPlan {
    std::int64_t slot{-1};
    std::string beforeHash,afterHash;
};
enum class DeliveryReview { Delivered, NotDelivered };

struct CheckinMaterialKey {
    std::string player,claim,world,coreReceipt;
    std::int64_t day{},originalId{};
    std::uint32_t code{},count{};
};
struct MakeupMaterialKey {
    eternal::sdk::MakeupMaterialOriginal origin;
    std::int64_t id{},admittedAt{};
    std::string admission;
};
struct CheckinMaterialSavedProof {
    Status status{Status::Invalid};
    std::int64_t attempt{},slot{-1},reviewedAtMs{};
    std::string beforeHash,afterHash,proofDigest;
};
struct EncounterItemKey {
    std::string player,world,round,plan,preparation,approval,coreReceipt,templateKey,item;
    std::int64_t revision{},originalId{};
    std::uint32_t count{};
    bool requiresWallet{};
};
struct StarterItemKey {
    std::string player,claim,world;
    std::int64_t line{},originalId{};
};
struct StarterBatchState {Status status{Status::Invalid};std::uint32_t saved{},unknown{},ready{},reviewedMissing{};};
struct Delivery {
    std::int64_t id{};
    std::string playerUuid;
    std::string item;
    std::string nbt;
    std::string source;
    std::string status;
    std::int64_t attemptCount{};
    std::int64_t createdAtMs{};
    std::int64_t updatedAtMs{};
    std::string lastError;
};

struct DeliveryResult {
    Status status{Status::Invalid};
    std::optional<Delivery> delivery;
    std::string error;
};

std::int64_t computeTieredTax(std::int64_t taxableMinor, std::span<const TaxTier> tiers);

class Commerce {
  public:
    Status canStageStreakPackage(const ElStreakMaterialOriginal&,std::int64_t) const;
    Status stageStreakPackage(const EcStreakPackageRequest&,const EcStreakMaterialPolicyProof&,
                              std::span<const EcStreakPackageLine>,std::int64_t,EcStreakPackageResult&);
    Status readStreakPackage(const EcStreakPackageRequest&,std::int64_t,EcStreakPackageResult&) const;

    explicit Commerce(std::string dbPath);
    ~Commerce();
    Commerce(const Commerce &) = delete;
    Commerce &operator=(const Commerce &) = delete;

    Status settle(std::string_view actor, std::string_view requestId, std::string_view resource,
                  std::string_view payload, std::int64_t nowMs,
                  const std::function<Payment(std::int64_t)> &apply,
                  PendingSettlementReplay replay = PendingSettlementReplay::SameKey);

    GiftReceipt fundGift(std::string_view creator, std::string_view key, std::int64_t shareMinor,
                         std::int64_t recipients, std::int64_t nowMs, const GiftDebit &debit);
    GiftReceipt reserveGiftShare(std::int64_t id, std::string_view player, std::string_view key,
                                 std::int64_t nowMs);
    // A positive ticket pays that reservation. Zero refunds all unclaimed shares
    // at the deadline; pending reservations remain payable after expiry.
    GiftReceipt settleGift(std::int64_t id, std::int64_t ticket, std::string_view owner,
                           std::string_view key, std::int64_t nowMs, const GiftCredit &credit);
    GiftReceipt nextGiftDue(std::int64_t nowMs) const;

    // Legacy unlinked gifts have no proof of debit and never enter payout paths.
    GiftResult createGift(std::string_view creatorUuid, std::int64_t shareMinor,
                          std::int64_t recipients, std::int64_t nowMs);
    GiftResult gift(std::int64_t id) const;
    Status claimGift(std::int64_t id, std::string_view playerUuid, std::int64_t nowMs);
    Status expireGift(std::int64_t id, std::int64_t nowMs);
    TransferResult recordTransfer(std::string_view senderUuid, std::int64_t amountMinor,
                                  std::string_view idempotencyKey, std::int64_t nowMs);
    TransferResult previewTransfer(std::string_view senderUuid, std::int64_t amountMinor,
                                   std::int64_t nowMs) const;
    // Trusted inventory adapter only. Commands may only reference an existing custody receipt.
    Status recordCustody(std::string_view reference, std::string_view sellerUuid,
                         std::string_view item, std::string_view nbt, std::string_view displayName,
                         std::int64_t receivedAtMs);
    // Before an engine mutation, persist the exact item. An interrupted take
    // remains unavailable for listing until explicitly reviewed.
    Status prepareNativeCustody(std::string_view reference, std::string_view seller,
                                std::string_view item, std::string_view nbt,
                                std::string_view displayName, int slot, int stackCount, std::int64_t at, std::string_view sourceWorld={});
    // The Host can record a no-op or a live-memory observation, never a saved item.
    Status cancelNativeCustody(std::string_view reference, std::string_view seller, std::int64_t at);
    Status observeNativeCustody(std::string_view reference, std::string_view seller, std::int64_t at);

    DeliveryResult returnUnlistedNativeCustody(std::string_view reference,
                                               std::string_view seller, std::int64_t at);
    // Viewer is the Core-derived subject. The read model never contains owner IDs,
    // counterparty data, NBT, evidence refs, staff notes or financial receipt payloads.
    // Host-only validation flow. A nonzero original ID is never replaced or re-created.
    DeliveryResult reserveMakeupMaterial(const MakeupMaterialKey&,std::int64_t at);
    Status preflightMakeupMaterial(std::string_view player,std::string_view reservation,std::int64_t missed) const;
    CheckinMaterialSavedProof readMakeupMaterialProof(const MakeupMaterialKey&,std::int64_t attempt) const;
    DeliveryResult reserveCheckinMaterial(const CheckinMaterialKey&,std::int64_t nowMs);
    CheckinMaterialSavedProof readCheckinMaterialSavedProof(const CheckinMaterialKey&,
                                                           std::int64_t expectedAttempt) const;
    DeliveryResult reserveStarterItem(const StarterItemKey&,std::int64_t nowMs);
    StarterBatchState starterBatchState(const std::array<StarterItemKey,4>&) const;
    Status stageStarterBatch(const std::array<StarterItemKey,4>&,std::uint32_t mask,const std::array<ParcelSlotPlan,4>&,std::int64_t nowMs);
    // Trusted isolated Host only; reserve has no wallet or native mutation.
    DeliveryResult reserveEncounterItem(const EncounterItemKey&,std::int64_t nowMs);
    DeliveryResult encounterItemForPickup(const EncounterItemKey&) const;
    CheckinMaterialSavedProof readEncounterItemSavedProof(const EncounterItemKey&,std::int64_t expectedAttempt) const;
    DeliveryResult pendingNativeParcel(std::string_view player,std::int64_t id) const;
    InboxPage personalInbox(std::string_view player,InboxKind kind,std::int64_t before,
                           std::int64_t nowMs,std::string_view candidateDigest) const;
    std::vector<Delivery> listNativeParcels(std::string_view player, std::size_t limit = 20) const;
    // Core-authenticated Owner read models only. No raw player identity,
    // NBT, historical evidence payloads or write operation in these projections.
    CustodyAuditPage custodyAuditQueue(CustodyAuditKind kind,std::int64_t before) const;
    CustodyAuditDetail intakeAuditDetail(std::string_view reference) const;
    CustodyAuditDetail parcelAuditDetail(std::int64_t id,std::int64_t attempt) const;
    std::vector<std::string> uncertainNativeCustody(std::size_t limit = 20) const;
    Status reviewNativeCustody(std::string_view reference, bool confirmedTaken,
                               std::string_view reviewer, std::string_view requestId,
                               std::int64_t at, std::string_view evidenceRef, std::string_view attemptHash = {});
    ConsignmentResult listCustody(std::string_view sellerUuid, std::string_view reference,
                                  std::int64_t priceMinor, std::string_view requestId,
                                  std::int64_t nowMs);
    ConsignmentResult consignment(std::int64_t id) const;
    // An empty seller means public shelf; personal rows must use a Core-derived seller ID.
    MarketListingsResult marketListings(std::string_view filter, std::string_view seller,
                                        std::int64_t nowMs) const;
    Status buyConsignment(std::int64_t id, std::string_view buyerUuid, std::int64_t nowMs);
    Status returnDueConsignments(std::int64_t nowMs, std::size_t limit = 100);
    Status returnVerifiedNativeConsignments(std::int64_t nowMs,std::string_view verifiedWorld,ConsignmentExpiryCursor&);
    // View only exact verified native custody which can be bought by this player.
    // ownPendingKey is private to the current write transaction's confirmation.
    ConsignmentCheckoutPage consignmentCheckout(std::string_view buyer,std::int64_t nowMs,
        std::int64_t id=0,std::string_view ownPendingKey={}) const;
    ConsignmentRecoveryIntent consignmentRecoveryIntent(std::int64_t id,std::string_view buyer) const;
    Status recoverConsignment(std::int64_t id,std::string_view buyer,
                              const ConsignmentRecoveryIntent& original,std::string_view receipt,
                              std::int64_t completedAt,std::int64_t now);
    Status cancelConsignment(std::int64_t id, std::string_view sellerUuid, std::int64_t nowMs);
    Status returnExpiredConsignment(std::int64_t id, std::int64_t nowMs);
    AcquisitionResult requestAcquisition(std::string_view requesterUuid, std::string_view item,
                                         std::int64_t amountMinor,
                                         std::string_view idempotencyKey, std::int64_t nowMs);
    std::int64_t remainingAcquisitionQuota(std::string_view requesterUuid,
                                           std::int64_t nowMs) const;
    Status cancelAcquisition(std::int64_t id, std::string_view requesterUuid,
                             std::int64_t nowMs);
    // Server-priced reservations. The legacy amount-only API cannot be paid out.
    QuotedAcquisitionResult requestQuotedAcquisition(std::string_view requesterUuid,
        std::string_view item, std::int64_t quantity, std::string_view idempotencyKey,
        std::int64_t nowMs);
    QuotedAcquisitionResult quotedAcquisition(std::int64_t id) const;
    Status fulfillQuotedAcquisition(std::int64_t id, bool requireNativeCustody = false);
    // Record only an authoritative receipt positively bound to this order's
    // original same-key, same-actor approval. Must be inside settle().
    Status recordAcquisitionCredit(std::int64_t id, std::string_view actor, std::string_view key,
        bool custody, std::string_view receipt, std::string_view originalRequestId, std::int64_t completedAt);
    AcquisitionCreditProof acquisitionCredit(std::int64_t id, std::string_view actor, std::string_view key) const;
    // Resolve the immutable quote and exact original mode/actor lock. Recovery
    // consumes already-committed Core proof, never a fresh settlement callback.
    AcquisitionCreditIntent acquisitionCreditIntent(std::int64_t id,std::string_view actor,
                                                     std::string_view key) const;
    Status recoverAcquisitionCredit(std::int64_t id,std::string_view actor,std::string_view key,
                                    const AcquisitionCreditIntent& original,
                                    const AcquisitionCreditProof& evidence);
    // Close only a fully held native-custody order after its exact persisted
    // zero-credit refusal. This never mutates inventory or submits another payment.
    Status closeRejectedAcquisition(std::int64_t id,std::string_view actor,std::string_view key,
                                    const AcquisitionCreditIntent& original,
                                    const AcquisitionRejectionProof& evidence,std::int64_t at);
    Status attachAcquisitionCustody(std::int64_t order, std::string_view buyer,
                                    std::string_view reference, std::int64_t at);
    AcquisitionPayout approveAcquisitionPayout(std::int64_t order,std::string_view world,
        std::string_view assessment,std::string_view reviewer,std::string_view approval,std::int64_t at);
    AcquisitionPayout acquisitionPayout(std::int64_t order,std::string_view world,
        std::string_view seller) const;
    AcquisitionPayout stageAcquisitionPayout(const AcquisitionOrigin&,std::string_view attempt,std::int64_t at);
    AcquisitionPayout finishAcquisitionPayout(const AcquisitionPayout&);
    std::int64_t acquisitionCustodyCount(std::int64_t order) const;
    MakeupEconomyApproval makeupEconomyApproval(std::string_view world) const;
    MakeupEconomyApproval makeupReservationApproval(const MakeupEconomyPolicy&,std::int64_t at) const;
    Status reviewMakeupEconomy(const MakeupEconomyPolicy* candidate,std::string_view world,
        std::string_view digest,bool approve,std::string_view reviewer,std::string_view requestId,
        std::string_view evidenceRef,std::int64_t at);
    MarketApproval systemMarketApproval() const;
    Status reviewSystemMarket(std::string_view digest,bool approve,std::string_view reviewer,
                              std::string_view requestId,std::string_view evidenceRef,std::int64_t at);
    SystemOrderResult quoteSystemOrder(std::string_view buyer, std::string_view item,
        std::int64_t quantity, std::int64_t total, std::int64_t nowMs, std::string_view candidateDigest);
    SystemOrderResult systemOrder(std::string_view buyer, std::int64_t id) const;
    // Callable only from the durable settlement transaction. Reverted together
    // with its parcel on rejection/unknown payment; never callable by Host.
    Status stageSystemOrder(std::string_view buyer, std::int64_t id, std::int64_t settlementTime,
                            std::string_view candidateDigest);
    // Only after an exact, fresh committed original receipt from Core. Never
    // submits money; the original pending settlement and Owner approval must match.
    SystemOrderRecovery recoverPaidSystemOrder(std::string_view buyer,const SystemOrder& original,
                                               std::string_view receiptId,std::int64_t at);
    // Only after the original buyer's fresh authoritative REJECTED receipt.
    SystemOrderClosure closeRejectedSystemOrder(std::string_view buyer,const SystemOrder& original,
                                               std::string_view receiptId,MarketRejection reason,std::int64_t at);
    // Current Core Owner confirms the exact original order, receipt and outcome.
    Status approveSystemOrderDisposition(std::int64_t orderId,std::string_view receiptId,MarketDisposition,
                                        std::string_view reviewer,std::string_view requestId,std::int64_t at);
    DeliveryResult createDelivery(std::string_view playerUuid, std::string_view item,
                                  std::string_view nbt, std::string_view source,
                                  std::int64_t nowMs);
    DeliveryResult delivery(std::int64_t id) const;
    DeliveryResult deliveryBySource(std::string_view source) const;
    Status beginDelivery(std::int64_t id,std::int64_t nowMs,
                         std::optional<std::int64_t> expectedAttempt={},const ParcelSlotPlan* plan=nullptr,
                         const StarterItemKey* starter=nullptr,const CheckinMaterialKey* material=nullptr,
                         const EncounterItemKey* encounter=nullptr,const MakeupMaterialKey* makeup=nullptr);
    Status completeDelivery(std::int64_t id, std::int64_t nowMs);
    Status failDelivery(std::int64_t id, std::string_view error, std::int64_t nowMs);
    Status recordCoreEvent(std::uint64_t eventId, std::string_view receiptId, std::int64_t nowMs);
    // Run only on exclusive service startup, before accepting Host work.
    Status recoverInterruptedDeliveries(std::int64_t nowMs);
    Status reviewDelivery(std::int64_t id, std::int64_t attempt, DeliveryReview decision,
                          std::string_view reviewer, std::string_view requestId, std::int64_t nowMs,
                          std::string_view evidenceRef = {}, std::string_view attemptHash = {});
    std::vector<Delivery> pendingDeliveries(std::size_t limit = 100) const;
    // Exclude quarantined legacy rows from bounded, actionable review queues.
    std::vector<Delivery> reconcilingDeliveries(std::size_t limit = 100,
                                               bool includeQuarantine = false) const;

  private:
    Status addParticipant(std::int64_t id, std::string_view player, std::int64_t nowMs, bool funded);
    ConsignmentResult listConsignment(std::string_view sellerUuid, std::string_view item,
                                      std::string_view nbt, std::string_view displayName,
                                      std::int64_t priceMinor, std::int64_t nowMs);
    Status finishNativeCustody(std::string_view reference, std::string_view seller,
                               bool confirmedTaken, std::int64_t at);
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace eternal::commerce
