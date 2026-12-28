#pragma once
#include "EternalSDK/Life/makeup_material.hpp"
#include "EternalSDK/Life/streak_material_policy.hpp"
#include "EternalSDK/Life/honorary_titles.hpp"
#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace eternal::life {
constexpr std::int64_t msPerDay = 86400000;
enum class Status { Ok, Invalid, Conflict, StorageError };
enum class Period { Daily = 1, Weekly = 2, Event = 3 };
enum class CheckinState { Unrequested, AwaitingSettlement, Settled };
enum class StarterState { Unverified=0, GuideRequired=1, Ready=2, AwaitingSettlement=3 };
struct StarterItemRoute {
    Status status{Status::StorageError};
    std::int64_t deliveryId{};
};
enum class StarterSilverAccess { Inspect, FindBound, Bind, Link };
struct StarterSilverRoute {
    Status status{Status::StorageError};
    bool eligible{};
    bool linked{};
};
struct StarterHandbook {
    Status status{Status::StorageError};
    // 1 = account-bound edition 1; 0 = no access. Never return another player's IDs.
    std::uint32_t edition{};
    bool eligibleToAttach{};
};
struct StarterClaim {
    Status status{Status::StorageError};
    StarterState state{StarterState::Unverified};
    std::string receipt; // Private opaque reference, never authority to issue assets.
    std::int64_t submittedAt{};
    bool silverLinked{};
    bool handbookLinked{};
};
enum class FriendAction { Code=1, Rotate, Request, Accept, Reject, Withdraw, Remove, Block, Unblock, Hide, Presence };
enum class FriendStatus { Ok, Invalid, Unavailable, Conflict, Limit, StorageError };
struct FriendResult {
    FriendStatus status{FriendStatus::StorageError};
    std::int64_t id{};
    std::string code; // Only returned for the caller's own Code / Rotate.
};
struct FriendPage {
    FriendStatus status{FriendStatus::StorageError};
    bool hidden{};
    std::vector<std::int64_t> incoming, outgoing, connected, blocked;
    bool presenceEnabled{};
};

struct Cycle {
    std::int64_t day{}, week{};
};
Cycle shanghaiCycle(std::int64_t unixMs) noexcept;

struct Title {
    std::string_view name;
    std::int64_t reputation, costMinor;
};
std::span<const Title> titles() noexcept;
struct PaidTitleAppearance {
    Status status{Status::StorageError};
    std::uint32_t rank{};
    std::string world,original;
};
struct TitleWardrobe {
    Status status{Status::StorageError};
    honorary::Title active{honorary::Title::Default};
    std::uint32_t unlocked{}; // Verified honorary titles, not price/reputation previews.
    std::uint32_t paidRank{}; // A selection only; Host rechecks actual ownership.
};
unsigned friendCapacity(std::int64_t reputation) noexcept;

struct Checkin {
    Status status{Status::StorageError};
    CheckinState state{CheckinState::Unrequested};
    bool replayed{};
    std::string receipt; // Returned only for the authenticated owner's pending claim.
};
struct CheckinReceipt {
    std::int64_t day{};
    std::string receipt;
    bool settled{};
};
struct CheckinReceiptPage {
    Status status{Status::StorageError};
    std::vector<CheckinReceipt> rows;
};
struct MakeupReservationAuthority {
    std::int64_t reviewId{},approvedAt{},firstDay{},endDay{},feeMinor{},expectedUpperNumerator{};
    std::string scopeDigest,systemSnapshot,assessmentHash;
};
struct HistoricalMakeup {
    Status status{Status::StorageError};
    std::string id;
    std::int64_t missedDay{},executionDay{},calendarMonth{},reservedAt{},feeMinor{};
    bool created{};
};
struct HistoricalMakeupOriginal {
    HistoricalMakeup reservation;
    std::string world;
    MakeupReservationAuthority authority;
    bool ordinaryConflict{};
};
struct HistoricalMakeupStart {
    Status status{Status::StorageError};
    std::string id;
    std::int64_t day{},stagedAt{};
    bool fresh{},existingDraw{};
};
struct HistoricalMakeupFeeProof {
    std::string_view world,reservation,order,receipt;
    std::int64_t missedDay{},chargedDay{},feeMinor{},committedAt{};
};
struct HistoricalMakeupDraw {
    Status status{Status::StorageError};
    bool found{},created{};
    std::int64_t frozenAt{},baseCoinMinor{},xp{},reputation{},itemCount{},extraCoinMinor{};
    std::string item;
};
struct HistoricalMakeupXpScope {
    std::string_view player,world,reservation,feeOrder,feeReceipt;
    std::int64_t missedDay{},frozenAt{},xp{};
};
struct HistoricalMakeupXpAttempt {
    Status status{Status::StorageError};
    std::string attempt,world;
    std::int64_t day{},xp{},before{},stagedAt{},liveAt{},reviewedAt{};
    bool created{};
};
struct HistoricalMakeupCloseInput {
    std::string_view world,reservation,feeReceipt,walletReceipt,xpAttempt,materialAdmission,materialDigest;
    std::int64_t missedDay{},walletAt{},coinMinor{},reputation{},xpAt{},xp{},materialId{},materialAt{};
};
struct HistoricalMakeupClose {
    Status status{Status::StorageError};
    bool found{},created{};
    std::int64_t closedAt{};
};
struct CheckinProofPlan {
    Status status{Status::StorageError};
    bool found{}, prepared{}, recordedSettled{};
    std::int64_t day{}, coinMinor{}, reputation{}, xp{}, itemCount{};
    std::string item;
};
enum class CheckinLedgerAccess { FindBound, BindToday, PreviewToday };
struct CheckinLedgerPlan {
    Status status{Status::StorageError};
    bool found{};
    std::int64_t day{}, baseCoinMinor{}, extraCoinMinor{}, reputation{};
};
struct CheckinMaterialRoute {
    Status status{Status::StorageError};
    std::int64_t day{},originalId{};
    std::string coreReceipt;
    std::uint32_t code{},count{};
};
struct OrdinaryClosurePlan {
    Status status{Status::StorageError};
    bool ready{},unsupported{};
    std::int64_t day{},materialId{},coreCommittedAt{},recordedAt{};
    std::string coreReceipt,xpAttempt;
    std::uint32_t itemCode{},count{};
};
struct CheckinSavedMaterial {
    std::int64_t id{},attempt{},reviewedAt{};
    std::uint32_t code{},count{},slot{};
    std::string beforeHash,afterHash,proofHash;
};
struct CommissionXpPlan {
    Status status{Status::StorageError};
    bool found{};
    std::string orderId,coreReceipt,definitionKey;
    std::int64_t version{},coinMinor{},reputation{},xp{},startsAt{},endsAt{},preparedAt{},committedAt{};
    std::uint32_t period{};
};
struct NativeCommissionXp {
    Status status{Status::StorageError};
    std::string attempt,world;
    std::int64_t version{},amount{},before{},startedAt{},exactLiveAt{};
    bool verified{},created{};
    std::string permitId;
    std::int64_t protocol{},permitIssuedAt{},permitExpiresAt{};
};
struct NativeCheckinXp {
    Status status{Status::StorageError};
    std::string attempt,world;
    std::int64_t day{}, amount{}, before{}, startedAt{}, exactLiveAt{};
    bool verified{}, created{};
};
enum class StreakParcel { None, BasicSupplies, BetterSupplies, MonthlyInvitation };
struct StreakMilestone {
    std::int64_t threshold{},triggerDay{},earnedAt{},coinMinor{},xp{},reputation{};
    StreakParcel parcel{};
    bool madeByMakeup{};
};
struct StreakMaterialOriginal {
    Status status{Status::Invalid};
    std::string origin;
    std::int64_t triggerDay{},earnedAt{};
    bool makeup{};
};
struct Streak15Original {
    Status status{Status::StorageError};
    std::string origin;
    std::int64_t calendarMonth{},triggerDay{},earnedAt{},coinMinor{},xp{},reputation{};
    bool madeByMakeup{};
};
struct Streak15XpSource {
    std::string player,world,origin,walletOrder,walletReceipt;
    std::int64_t month{},day{},earnedAt{},walletAt{};
    bool makeup{};
    bool operator==(const Streak15XpSource&) const=default;
};
struct Streak15XpLease {
    std::string permit,attempt,epoch;
    std::int64_t generation{},before{},stagedAt{},issuedAt{},expiresAt{};
};
struct Streak15XpAttempt {
    Status status{Status::StorageError};
    Streak15XpSource source;
    Streak15XpLease lease;
    std::int64_t pinnedAt{},observedAt{},reviewedAt{};
    bool created{};
};
struct StreakPackageXpSource {
    std::string player,world,origin,walletOrder,walletReceipt;
    std::int64_t month{},day{},earnedAt{},walletAt{};
    std::uint32_t tier{};
    bool makeup{};
    bool operator==(const StreakPackageXpSource&) const=default;
};
struct StreakPackageXpAttempt {
    Status status{Status::StorageError};
    StreakPackageXpSource source;
    Streak15XpLease lease;
    std::int64_t pinnedAt{},observedAt{},reviewedAt{};
    bool created{};
};
enum class Streak15LifecycleAction { State, Start, Verify, Close };
struct Streak15LifecycleInput {
    Streak15XpSource source;
    Streak15XpLease lease;
    std::string ticket,epoch;
    std::int64_t generation{},before{},observedAt{},reviewedAt{};
};
struct Streak15Lifecycle {
    Status status{Status::StorageError};
    std::string ticket,completion;
    std::int64_t startedAt{},closedAt{};
    bool startCreated{},closeCreated{};
};
struct StreakMilestonePage {
    Status status{Status::StorageError};
    std::int64_t calendarMonth{};
    std::vector<StreakMilestone> pending;
};
struct PlayerSummary {
    Status status{Status::StorageError};
    bool welcomeAcknowledged{};
    StarterClaim starter;
    CheckinState checkin{CheckinState::Unrequested};
    std::int64_t xpEarned{}, lifetimeCheckins{}, streak{};
    std::string pendingTodayReceipt; // Optional: exact key for the authenticated check-in panel.
};
struct TaskProgress {
    std::string definitionKey;
    std::int64_t revision{}, target{}, done{};
    Period period{};
    std::int64_t startsAt{}, endsAt{};
};
struct ProgressPage {
    Status status{Status::StorageError};
    std::vector<TaskProgress> tasks;
};

// Reserved XP-only batch contract for a future trusted Host XP observer.
// The legacy task fields must remain zero; commissions use actual Content pins.
struct VerifiedOrbXp {
    std::string player,orb;
    std::int64_t points{},observedAt{};
};
struct OrbXpBatch {
    Status status{Status::StorageError};
    std::size_t conflicting{};
};
struct VerifiedProgress {
    std::string player;
    std::int64_t xpGained{}; // XP actually received from the engine; spending is not a change.
    std::string definitionKey; // Empty for XP-only deltas.
    std::int64_t definitionRevision{}, target{}, units{}, cycle{};
    Period period{Period::Daily};
};
struct CommissionPin {
    std::string key;
    std::int64_t version{}, target{}, startsAt{}, endsAt{};
    Period period{};
};
bool validCommissionPin(const CommissionPin& pin, std::int64_t observedAt);
struct CommissionAward {
    std::int64_t coinMinor{},reputation{},xp{};
    bool operator==(const CommissionAward&) const=default;
};
// Supplied only by the bound module after checking the current Content release.
struct ActiveCommissionAuthority {
    CommissionPin pin;
    CommissionAward individualAward;
    std::int64_t publishedAt{};
    std::uint32_t eventKind{};
};
struct CommissionAllClear {
    Status status{Status::StorageError};
    std::string entitlementId;
    std::uint32_t proven{};
    bool created{};
    std::int64_t recordedAt{};
};
struct CommissionRewardClaim {
    Status status{Status::StorageError};
    std::string claimId;
    CommissionPin pin;
    CommissionAward award;
    std::int64_t preparedAt{};
};
enum class RewardProofState { NotRequired, Pending, Verified };
struct CommissionRewardStatus {
    std::string key;
    std::int64_t version{}, startsAt{};
    CommissionAward award;
    RewardProofState wallet{},experience{};
    bool finalized{};
    std::string claimId; // Private authenticated self-history selector, never payout authority.
};
struct CommissionRewardHistory { Status status{Status::StorageError}; std::vector<CommissionRewardStatus> rows; };
struct CommissionCoreOriginal {
    std::string claimId,scopeId,orderId,receiptId;
    std::int64_t version{},startsAt{},endsAt{},coinMinor{},reputation{},committedAt{};
};
struct CommissionClosure {
    Status status{Status::StorageError};
    bool found{},finalized{};
    std::string closeId;
    std::int64_t finalizedAt{};
    CommissionAward award;
};
enum class CommissionProof { HostileDefeat, MatureWheat, OverworldWalking, NaturalIron };
struct VerifiedWalkBatch {
    std::string id,world,player;
    CommissionPin pin;
    std::int64_t firstAt{},lastAt{},milliblocks{};
};
struct WalkRemaining {
    Status status{Status::Invalid};
    std::int64_t milliblocks{};
};
struct VerifiedNaturalIron {
    std::string world,player;
    std::int64_t observedAt{};
    std::int32_t x{},y{},z{};
    unsigned kind{};
    std::vector<CommissionPin> definitions;
};
struct VerifiedMatureWheat {
    std::string world,player;
    std::int64_t observedAt{};
    std::int32_t x{},y{},z{};
    std::vector<CommissionPin> definitions;
};
struct VerifiedCommissionKill {
    std::string factKey, player;
    std::int64_t observedAt{};
    // Captured synchronously from the active Content API while sampling the
    // authenticated Host fact; never provided by an engine command.
    std::vector<CommissionPin> definitions;
};
struct HistoricalMakeupMaterialLink {
    Status status{Status::Invalid};
    std::int64_t parcel{},time{};
    std::string admission;
    bool fresh{},missing{};
};
struct StreakBundleLifecycleInput {
    std::string_view player,world,origin,ticket,epoch,policyDigest,walletOrder,walletReceipt,xpAttempt,xpPermit,materialDigest;
    std::int64_t month{},triggerDay{},earnedAt{},generation{},beforeXp{},walletAt{},xpReviewedAt{};
    std::uint32_t tier{},originKind{},action{};
};
struct StreakBundleLifecycleProof {
    Status status{Status::Invalid};
    std::string ticket,completion,policyDigest;
    std::int64_t startedAt{},closedAt{};
    bool created{};
};

class Life final {
public:
    explicit Life(const std::string& dbPath);
    ~Life();
    Life(const Life&) = delete;
    Life& operator=(const Life&) = delete;
    // Host-only onboarding signal. Existing/migrated players pass created=false.
    Status recordVerifiedJoin(std::string_view player, bool created, std::int64_t now);
    Status acknowledgeWelcome(std::string_view player, std::int64_t now);
    // Zero asks for the original ID; a positive ID pins Commerce's original before pickup.
    StarterItemRoute bindStarterItem(std::string_view player,std::string_view receipt,std::string_view world,
                                     std::int64_t line,std::int64_t deliveryId,std::int64_t now);
    StarterSilverRoute starterSilverRoute(std::string_view player,std::string_view receipt,std::string_view world,
                                           StarterSilverAccess,std::int64_t now,
                                           std::string_view coreReceipt={},std::int64_t committedAt=0);
    StarterClaim starterStatus(std::string_view player, std::int64_t now) const;
    // No caller-supplied receipt, reward, eligibility flag, or settlement state.
    StarterClaim requestStarterClaim(std::string_view player, std::int64_t now);
    // Read-only account entitlement; neither a token nor a physical item receipt.
    StarterHandbook starterHandbook(std::string_view player,std::int64_t now) const;
    // Explicit linkage for a previously verified request. Never creates a starter claim.
    Status attachExistingStarterHandbook(std::string_view player,std::int64_t now);
    // Indexed, best-effort presentation read. No receipt, streak scan or writes.
    Status todayCheckin(std::string_view player, std::int64_t now, CheckinState& out) const;
    PlayerSummary summary(std::string_view player, std::int64_t now,bool includePendingReceipt=false) const;
    Status streakPackage(const ElStreakMaterialOriginal&,std::string_view requestedOrder,
                         std::string_view requestedDigest,std::int64_t now,
                         std::string& order,std::string& digest);
    StreakBundleLifecycleProof streakBundleLifecycle(const StreakBundleLifecycleInput&,std::int64_t now);
    StreakMaterialOriginal streakMaterialOriginal(std::string_view player,std::string_view world,
        std::int64_t month,std::uint32_t tier,std::int64_t now) const;
    StreakMilestonePage streakMilestones(std::string_view player,std::int64_t now) const;
    Streak15Original streak15Original(std::string_view player,std::string_view world,
                                      std::int64_t month,std::int64_t now) const;
    Streak15XpAttempt streak15Xp(const Streak15XpSource&,std::string_view epoch,std::int64_t generation,
                                 std::int64_t before,std::int64_t now,bool stage);
    Status pinStreak15Xp(const Streak15XpSource&,const Streak15XpLease&,std::int64_t now);
    Status observeStreak15Xp(const Streak15XpSource&,const Streak15XpLease&,std::int64_t after,std::int64_t now);
    Streak15XpAttempt streak15XpReviewTarget(std::string_view attempt,std::int64_t now) const;
    Status reviewStreak15Xp(std::string_view attempt,std::string_view reviewer,std::string_view trace,
                            std::string_view reload,std::int64_t saved,std::int64_t now);
    Status streakPackageXpReady(std::string_view player,std::string_view world,std::string_view origin,
        std::int64_t month,std::int64_t day,std::int64_t earnedAt,std::uint32_t tier,bool makeup,
        std::int64_t before,std::int64_t now) const;
    StreakPackageXpAttempt streakPackageXp(const StreakPackageXpSource&,std::string_view epoch,
        std::int64_t generation,std::int64_t before,std::int64_t now,bool stage);
    Status pinStreakPackageXp(const StreakPackageXpSource&,const Streak15XpLease&,std::int64_t now);
    Status observeStreakPackageXp(const StreakPackageXpSource&,const Streak15XpLease&,std::int64_t after,std::int64_t now);
    StreakPackageXpAttempt streakPackageXpReviewTarget(std::string_view attempt,std::int64_t now) const;
    Status reviewStreakPackageXp(std::string_view attempt,std::string_view reviewer,std::string_view trace,
        std::string_view reload,std::int64_t saved,std::int64_t now);
    Streak15Lifecycle streak15Lifecycle(const Streak15LifecycleInput&,std::int64_t now,Streak15LifecycleAction);
    Status equippedTitle(std::string_view player,honorary::Title& out) const;
    PaidTitleAppearance equippedPaidTitle(std::string_view player) const;
    Status equipPaidTitle(std::string_view player,std::uint32_t rank,std::string_view world,
                          std::string_view exactCoreOriginal);
    TitleWardrobe titleWardrobe(std::string_view player,std::int64_t now) const;
    Status equipTitle(std::string_view player,honorary::Title title,std::int64_t now);
    Checkin requestCheckin(std::string_view player, std::int64_t now);
    CheckinReceiptPage recentCheckinReceipts(std::string_view player,std::int64_t now) const;
    // An exact self-owned plan read; no authority, execution keys or payment evidence leave the domain.
    CheckinProofPlan checkinProofPlan(std::string_view player,std::string_view receipt) const;
    CheckinLedgerPlan prepareCheckinLedger(std::string_view player,std::string_view receipt,std::string_view world,
                                           std::int64_t now,CheckinLedgerAccess);
    Status recordCheckinLedger(std::string_view player,std::string_view receipt,std::string_view world,
                               const CheckinLedgerPlan&,std::string_view coreReceipt,std::int64_t completedAt);
    CheckinMaterialRoute checkinMaterialRoute(std::string_view player,std::string_view claim,std::string_view world,
        std::int64_t now,std::int64_t originalId=0,std::int64_t day=-1,std::string_view coreReceipt={},
        std::uint32_t itemCode=0,std::uint32_t count=0);
    OrdinaryClosurePlan ordinaryClosurePlan(std::string_view player,std::string_view claim,std::string_view world,
                                            std::int64_t now) const;
    OrdinaryClosurePlan finalizeOrdinaryCheckin(std::string_view player,std::string_view claim,std::string_view world,
        std::string_view provenCoreReceipt,const CheckinSavedMaterial* material,std::int64_t now);
    CommissionXpPlan commissionXpPlan(std::string_view player,std::string_view claim,
                                      std::string_view world,std::int64_t now) const;
    NativeCommissionXp beginCommissionXp(std::string_view player,std::string_view claim,std::string_view world,
        std::string_view orderId,std::string_view coreReceipt,std::int64_t version,std::int64_t amount,
        std::int64_t before,std::int64_t now);
    Status pinCommissionXpPermit(std::string_view attempt,std::string_view claim,std::string_view player,
        std::string_view world,std::string_view order,std::string_view coreReceipt,std::string_view permit,
        std::int64_t version,std::int64_t before,std::int64_t amount,std::int64_t issued,std::int64_t expires,std::int64_t now);
    Status observeCommissionXp(std::string_view attempt,std::int64_t exactAfter,std::int64_t now);
    NativeCommissionXp commissionXpReviewTarget(std::string_view attempt) const;
    Status reviewCommissionXp(std::string_view attempt,std::string_view reviewer,std::string_view traceHash,
                               std::string_view reloadHash,std::int64_t now);
    NativeCheckinXp beginCheckinXp(std::string_view player,std::string_view claim,std::string_view world,
                                   std::int64_t before,std::int64_t now);
    Status observeCheckinXp(std::string_view attempt,std::int64_t exactAfter,std::int64_t now);
    NativeCheckinXp checkinXpStatus(std::string_view player,std::string_view claim) const;
    NativeCheckinXp checkinXpReviewTarget(std::string_view attempt) const;
    Status reviewCheckinXp(std::string_view attempt,std::string_view reviewer,std::string_view traceHash,
                           std::string_view reloadHash,std::int64_t now);
    // Uses days in the server's current UTC+8/04:00 cycle; no deduction or reward.
    HistoricalMakeup reserveHistoricalMakeup(std::string_view player,std::string_view world,
        std::int64_t missedDay,std::int64_t executionDay,const MakeupReservationAuthority&,std::int64_t now);
    HistoricalMakeup historicalMakeup(std::string_view player,std::int64_t missedDay) const;
    HistoricalMakeupOriginal historicalMakeupOriginal(std::string_view player,std::string_view world,
        std::int64_t missedDay) const;
    HistoricalMakeupStart historicalMakeupStart(std::string_view player,std::string_view world,
        std::string_view reservation,std::int64_t missedDay,std::int64_t chargedDay,std::int64_t now,bool stage);
    // Trusted Host presents a fresh exact Core original READ for either
    // operation. A lookup never creates even when the fee already exists.
    HistoricalMakeupMaterialLink historicalMakeupMaterial(const eternal::sdk::MakeupMaterialOriginal&,
        std::int64_t parcel,std::string_view admission,std::int64_t now,std::uint32_t action);
    HistoricalMakeupDraw historicalMakeupDraw(std::string_view player,const HistoricalMakeupFeeProof&,
        std::int64_t now,bool freeze);
    HistoricalMakeupXpAttempt historicalMakeupXp(const HistoricalMakeupXpScope&,
        std::int64_t before,std::int64_t now,bool stage);
    Status pinHistoricalMakeupXp(const HistoricalMakeupXpScope&,std::string_view attempt,std::string_view permit,
        std::int64_t before,std::int64_t staged,std::int64_t issued,std::int64_t expires,std::int64_t now);
    Status observeHistoricalMakeupXp(std::string_view attempt,std::int64_t after,std::int64_t now);
    HistoricalMakeupXpAttempt historicalMakeupXpReviewTarget(std::string_view attempt) const;
    Status reviewHistoricalMakeupXp(std::string_view attempt,std::string_view reviewer,
        std::string_view traceHash,std::string_view reloadHash,std::int64_t savedXp,std::int64_t now);
    HistoricalMakeupClose historicalMakeupClose(std::string_view player,const HistoricalMakeupCloseInput&,
                                                 std::int64_t now,bool apply);
    Status canRequestMakeup(std::string_view player, unsigned daysAgo, std::int64_t now) const;
    // Only the Core-authenticated route supplies the actor and current, independently
    // derived capacity. Operand never supplies actor identity or reputation.
    FriendResult friendsAct(std::string_view player, std::string_view requestKey, FriendAction action,
                            std::string_view operand, unsigned capacity, std::int64_t now);
    FriendPage friends(std::string_view player) const;
    // Read the live symmetric privacy decision without sharing Life data.
    FriendStatus travelInvitationPolicy(std::string_view first, std::string_view second) const;
    FriendStatus friendDiscoveryAllowed(std::string_view requester,std::string_view target) const;
    // Only the game-thread trusted Host asks this for its already-verified live actors.
    FriendStatus presenceReady(std::string_view actor) const;
    FriendResult presenceMatch(std::string_view subject,std::string_view receiver) const;
    CommissionRewardClaim prepareCommissionReward(std::string_view world,std::string_view player,
        const CommissionPin&,const CommissionAward&,std::int64_t now,CommissionProof proof=CommissionProof::HostileDefeat);
    CommissionRewardClaim commissionRewardClaim(std::string_view world,std::string_view player,std::string_view claim) const;
    CommissionRewardHistory recentCommissionRewards(std::string_view world,std::string_view player,std::int64_t now) const;
    Status linkCommissionReward(std::string_view world,std::string_view player,const CommissionCoreOriginal&,std::int64_t now);
    CommissionClosure finalizeCommissionReward(std::string_view world,std::string_view player,std::string_view claim,
        const CommissionCoreOriginal* freshWalletProof,std::int64_t now);
    CommissionAllClear recordCommissionAllClear(std::string_view world,std::string_view player,Period,
        const std::array<ActiveCommissionAuthority,3>&,std::int64_t observedAt,std::int64_t (*clock)());
    ProgressPage currentTasks(std::string_view world,std::string_view player,std::int64_t now) const;
    // Worker commits a bounded verified batch, not one write per game action.
    // The same key + bytes replays; a changed payload is a permanent conflict.
    // Neither this method nor a progress threshold issues currency/items/XP.
    Status applyVerifiedBatch(std::string_view key, std::span<const VerifiedProgress> progress);
    OrbXpBatch applyOrbXp(std::string_view world,std::span<const VerifiedOrbXp> facts,std::int64_t now);
    Status applyMatureWheat(std::span<const VerifiedMatureWheat>);
    Status applyNaturalIron(std::span<const VerifiedNaturalIron>);
    Status applyWalking(std::span<const VerifiedWalkBatch>);
    WalkRemaining commissionWalkRemaining(std::string_view world,std::string_view player,const CommissionPin&);
    Status applyCommissionKills(std::span<const VerifiedCommissionKill> facts);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace eternal::life
