#pragma once
#include "EternalSDK/World/remote_landmarks.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace eternal::core {

inline constexpr std::int64_t giftMinShareMinor = 1000;
inline constexpr std::int64_t giftMaxTotalMinor = 300000;
inline constexpr unsigned giftMinSlots = 3, giftMaxSlots = 20;
inline constexpr std::int64_t giftFeePermille = 20, giftLifetimeMs = 300000;

inline std::string marketOrderKey(std::int64_t orderId) {
    return "market-order:"+std::to_string(orderId);
}

enum class Asset { Coin, Reputation };
enum class Role {
    Build,
    Economy,
    Law,
    Content,
    Resources,
    Operations,
    Owner,
    Admin,
    ContentManager,
    EconomyManager,
    Builder,
    Moderator,
    Player
};
enum class Permission {
    IdentityRead,
    PermissionRead,
    RoleManage,
    MoneyRead,
    MoneyAdjust,
    MoneyTransfer,
    ReputationRead,
    ReputationAdjust,
    AuditRead,
    ContentManage,
    WorldBuild,
    Moderation,
    OperationsManage,
    ResourcesManage
};
enum class Status {
    Ok,
    Busy,
    Invalid,
    Overflow,
    PermissionDenied,
    Conflict,
    NotFound,
    InsufficientFunds,
    StorageError
};
enum class FaultPoint { AfterDebit, BeforeCommit, AfterCommit, DuringMigration };
using FaultHook = std::function<void(FaultPoint)>;

// Construct ONLY from authenticated server join/origin data in the native adapter.
// Never populate these fields from chat, packets, command arguments or a source name.
// XUID must be a nonzero canonical decimal uint64 value.
struct VerifiedIdentity {
    std::string uuid;
    std::string xuid;
    std::string displayName{};
};

class Actor {
  public:
    const std::string &uuid() const noexcept { return uuid_; }
    const std::string &xuid() const noexcept { return xuid_; }
    const std::string &playerId() const noexcept { return playerId_; }
    std::uint64_t identityVersion() const noexcept { return identityVersion_; }

  private:
    Actor(std::string uuid, std::string xuid, std::string playerId, std::uint64_t version);
    std::string uuid_;
    std::string xuid_;
    std::string playerId_;
    std::uint64_t identityVersion_{};
    friend class Core;
};

struct IdentityResult {
    Status status{Status::Invalid};
    std::optional<Actor> actor;
    bool created{};
    std::string error;
};

struct BalanceResult {
    Status status{Status::Invalid};
    std::int64_t amount{};
    std::string error;
    std::uint64_t revision{};
    std::uint64_t ledgerRevision{};
};

// Bank read models remain internal to Core. Never project the account key,
// raw journal IDs, peer information, reasons or receipt payloads into Commerce.
inline constexpr unsigned bankPageSize = 10;
struct CoinLeaders {
    Status status{Status::Invalid};
    std::vector<std::string> names;
};
struct ReputationLeaders {
    Status status{Status::Invalid};
    std::optional<std::int64_t> ownRank;
    std::vector<std::string> names;
};
struct CoinEntry {
    std::int64_t timeMs{}, delta{}, balanceAfter{};
};
struct CoinLedger {
    Status status{Status::Invalid};
    std::vector<CoinEntry> rows;
};

// Internal risk projection, not a cross-module account-reading capability.
inline constexpr std::int64_t transferAlertWindowMs=300000;
inline constexpr std::int64_t transferAlertThreshold=10;
inline constexpr unsigned transferAlertPageSize=8;
inline constexpr std::int64_t rapidGainThresholdMinor=5000000;
struct RapidGainIncident {
    std::int64_t id{},triggerWallMs{},fromExclusiveMs{},throughInclusiveMs{},priorMinor{},triggerMinor{};
    std::string playerId,source;
};
struct RapidGainPage {
    Status status{Status::Invalid};
    std::vector<RapidGainIncident> incidents;
    std::int64_t nextBefore{};
    bool warming{};
};

struct TransferFrequencyAlert {
    std::string playerId;
    std::int64_t committedTransfers{};
};
struct TransferFrequencyPage {
    Status status{Status::Invalid};
    std::int64_t fromExclusive{}, throughInclusive{};
    std::vector<TransferFrequencyAlert> alerts;
    bool more{};
};

struct TransferFrequencyIncident {
    std::int64_t id{}, fromExclusive{}, crossedAt{};
    std::string playerId;
    std::int64_t acknowledgedAt{}; // No operator identity or internal reason in this projection.
    std::int64_t holdStartedAt{},holdExpiresAt{},holdEndedAt{};
    bool holdActive{},giftFundingScoped{},giftFundingHoldActive{};
};
struct TransferIncidentAcknowledgement {
    Status status{Status::Invalid};
    std::int64_t incidentId{}, acknowledgedAt{};
    bool replayed{};
};
struct TransferHoldRelease {
    Status status{Status::Invalid};
    std::int64_t incidentId{},endedAt{};
    bool replayed{},expired{},giftFundingScoped{};
};

struct TransferIncidentPage {
    Status status{Status::Invalid};
    std::vector<TransferFrequencyIncident> incidents;
    std::int64_t nextBefore{};
};

struct AuthorizedRewardSpec {
    std::uint32_t purpose{};
    std::string world,definition;
    std::int64_t revision{},coinMinor{},reputation{},scopeStart{},scopeEnd{};
    bool operator==(const AuthorizedRewardSpec&) const = default;
};
struct AuthorizedRewardIntent {
    AuthorizedRewardSpec spec;
    std::string origin,authorization,scope;
};
struct AuthorizedRewardPolicy {
    AuthorizedRewardSpec spec;
    std::int64_t validFrom{},validUntil{},maxAwards{};
};
struct AuthorizedRewardProof {
    Status status{Status::Invalid};
    std::string scope,order,transactionId;
    std::int64_t completedAt{};
    bool replayed{};
};

struct CommissionXpPermitSpec {
    std::string world,definition;
    std::int64_t revision{},scopeStart{},scopeEnd{},xpAmount{},coinMinor{},reputation{};
    bool operator==(const CommissionXpPermitSpec&) const = default;
};
struct CommissionXpPermitIntent {
    CommissionXpPermitSpec spec;
    std::string origin,authorization,currencyReceipt;
    std::int64_t beforeXp{};
};
struct CommissionXpPermitPolicy {
    CommissionXpPermitSpec spec;
    std::int64_t validFrom{},validUntil{},maxPermits{};
};
struct CommissionXpPermitProof {
    Status status{Status::Invalid};
    std::string permitId;
    std::int64_t issuedAt{},expiresAt{};
    bool fresh{};
};

inline constexpr std::int64_t worldHomeFeeMinor=500;
inline constexpr std::int64_t worldHomeHeldWindowMs=15000;
enum class WorldHomeAction : std::uint32_t { Read=1, Hold, Begin, Capture, Release };
enum class WorldHomeState : std::uint32_t { Held=1, Begun, Captured, Released };
struct WorldHomeIntent {
    std::string order,world,revision,epoch,attempt,arrival;
    std::uint64_t session{};
    std::uint32_t slot{};
    std::int32_t x{},y{},z{};
};
struct WorldHomeProof {
    Status status{Status::Invalid};
    WorldHomeState state{};
    std::string holdTx,releaseTx,attempt,arrival;
    std::int64_t openedAt{},changedAt{};
    bool fresh{}; // Only a fresh durable Begin allows the one native call.
};

inline constexpr std::int64_t worldDeathFareMinor=15000;
inline constexpr std::uint64_t worldDeathCooldownMs=300000,worldDeathActionWindowMs=15000;
enum class WorldDeathFareAction : std::uint32_t { Read=1, Hold, Begin, Capture, Release };
enum class WorldDeathFareState : std::uint32_t { Held=1, Begun, Captured, Released };
struct WorldDeathFareIntent {
    std::string order,world,death,epoch,attempt,arrival;
    std::uint64_t session{},tick{},epochStart{};
    std::int64_t diedAt{};
    std::int32_t x{},y{},z{};
};
struct WorldDeathFareProof {
    Status status{Status::Invalid};
    WorldDeathFareState state{};
    std::string holdTx,releaseTx,attempt,arrival;
    std::int64_t openedAt{},changedAt{};
    bool fresh{},coolingDown{};
};

inline constexpr std::int64_t worldRoamFareMinor=6000;
inline constexpr std::uint64_t worldRoamCooldownMs=300000,worldRoamActionWindowMs=15000;
enum class WorldRoamFareAction : std::uint32_t { Read=1, Hold, Begin, Capture, Release };
enum class WorldRoamFareState : std::uint32_t { Held=1, Begun, Captured, Released };
struct WorldRoamFareIntent {
    std::string order,world,draw,epoch,attempt,arrival;
    std::uint64_t session{},tick{},epochStart{};
    std::int32_t anchorX{},anchorZ{},x{},y{},z{};
};
struct WorldRoamFareProof {
    Status status{Status::Invalid};
    WorldRoamFareState state{};
    std::string holdTx,releaseTx,attempt,arrival;
    std::int64_t openedAt{},changedAt{};
    bool fresh{},coolingDown{};
};
enum class WorldRemoteAction : std::uint32_t { Read=1,Hold,Begin,Capture,Release };
struct WorldRemoteIntent {
    std::string order,world,epoch,attempt,arrival;
    std::uint64_t session{},tick{};
    eternal::sdk::RemoteLandmarkRule rule;
};
struct WorldRemoteProof {
    Status status{Status::Invalid};
    std::uint32_t state{};
    bool fresh{};
    eternal::sdk::RemoteLandmarkRule rule;
    std::string hold,refund,attempt,arrival;
    std::int64_t openedAt{},changedAt{};
};

inline constexpr std::int64_t worldPairFareMinor=500;
inline constexpr std::uint64_t worldPairActionWindowMs=15000;
enum class WorldPairFareAction : std::uint32_t { Read=1, Hold, Begin, Capture, Release };
enum class WorldPairFareState : std::uint32_t { Held=1, Begun, Captured, Released };
struct WorldPairFareIntent {
    std::string order,world,invite,peer,epoch,attempt,arrival;
    std::uint64_t session{},peerSession{},tick{};
    std::int32_t x{},y{},z{};
};
struct WorldPairFareProof {
    Status status{Status::Invalid};
    WorldPairFareState state{};
    std::string holdTx,releaseTx,attempt,arrival;
    std::int64_t openedAt{},changedAt{};
    bool fresh{};
};

enum class WorldLandFareAction : std::uint32_t { Read=1, Hold, Begin, Capture, CloseBeforeAttempt };
enum class WorldLandFareState : std::uint32_t { Held=1, Begun, Captured, Released, Void };
struct WorldLandFareIntent {
    std::string order,world,first,revision,epoch,attempt,worldReceipt;
    std::uint64_t session{};
    std::int64_t land{};
    std::int32_t centerX{},centerZ{};
    std::uint32_t oldWidth{},newWidth{};
};
struct WorldLandFareProof {
    Status status{Status::Invalid};
    WorldLandFareState state{};
    std::string holdTx,releaseTx,attempt,worldReceipt,finalKey;
    std::int64_t price{},openedAt{},changedAt{};
    bool fresh{};
};

struct Result {
    Status status{Status::Invalid};
    // Exact durable JSON receipt; identical on every successful replay.
    std::string receipt;
    bool replayed{};
    std::string error;
};

// Private frozen ordinary Life check-in ledger leg. The caller is the
// isolated Host bridge, not an arbitrary module or a command argument.
struct LifeCheckinLedgerIntent {
    std::string worldInstance,claimId;
    std::int64_t serviceDay{},baseCoinMinor{},extraCoinMinor{},reputation{};
    std::uint32_t planVersion{};
};
struct LifeCheckinLedgerProof {
    Status status{Status::Invalid};
    std::string transactionId;
    std::int64_t committedAt{};
    bool replayed{};
};

enum class FenghuaAction { Read, Buy, Equip, Off, Active };
struct FenghuaProof {
    Status status{Status::NotFound};
    std::uint32_t style{},tier{};
    std::string order,transaction;
    std::int64_t committedAt{};
    bool replayed{};
};

struct PaidTitleProof {
    Status status{Status::NotFound};
    std::string order,transaction;
    std::int64_t committedAt{};
    bool replayed{};
};

struct MakeupFeeIntent {
    std::string world,reservation,scopeDigest,systemSnapshot,assessmentHash;
    std::int64_t missedDay{},reservedAt{},reservedDay{},approvalId{},approvedAt{},firstDay{},endDay{},expectedUpper{};
    std::uint32_t planVersion{};
};
struct MakeupFeeAdmission { std::int64_t day{},verifiedAt{}; };
struct MakeupFeeProof {
    Status status{Status::Invalid};
    std::string order,transaction;
    std::int64_t chargedDay{},balanceAfter{},committedAt{};
    bool replayed{};
    bool ready{};
};
struct Streak15WalletIntent {
    std::string world,origin;
    std::int64_t calendarMonth{},triggerDay{},earnedAt{};
    bool makeup{};
};
struct Streak15WalletPolicy {
    std::string world;
    std::int64_t calendarMonth{},maxAwards{};
};
struct Streak15ReadyProof {Status status{Status::Invalid};std::int64_t checkedAt{};};
struct Streak15WalletProof {
    Status status{Status::Invalid};
    std::string order,transaction;
    std::int64_t committedAt{},coinAfter{},reputationAfter{};
    bool replayed{};
};
// Private Core domain primitive for an already revalidated Life032
// entitlement. Do not expose as a command or publish a standalone payout API.
struct StreakPackageWalletIntent {
    std::string world,origin;
    std::int64_t calendarMonth{},triggerDay{},earnedAt{};
    std::uint32_t tier{};
    bool makeup{};
};
struct StreakPackageWalletPolicy {
    std::string world,player; // Exact Core player key without player_ prefix.
    std::int64_t calendarMonth{},maxAwards{};
};
struct StreakPackageWalletProof {
    Status status{Status::Invalid};
    std::string order,transactionId;
    std::int64_t committedAt{},coinMinor{},reputation{},coinAfter{},reputationAfter{};
    bool replayed{},ready{};
};
struct StreakPackageXpPolicy {
    StreakPackageWalletPolicy wallet;
    std::uint32_t tier{}; // Separate, independently approved one-tier authority.
};
struct StreakPackageXpPermitIntent {
    StreakPackageWalletIntent original;
    std::string walletOrder,walletTransaction,attempt,epoch;
    std::int64_t walletAt{},coinAfter{},reputationAfter{},generation{},before{},stagedAt{};
};
struct Streak15XpPermitIntent {
    Streak15WalletIntent original;
    std::string walletOrder,walletTransaction,attempt,epoch;
    std::int64_t walletAt{},coinAfter{},reputationAfter{},generation{},before{},stagedAt{};
};
struct Streak15XpPermitProof {
    Status status{Status::Invalid};
    std::string permit;
    std::int64_t issuedAt{},expiresAt{};
    bool fresh{};
};
struct MakeupWalletIntent {
    MakeupFeeIntent fee;
    std::string feeOrder,feeTransaction,item;
    std::int64_t chargedDay{},feeCommittedAt{},feeBalanceAfter{},drawFrozenAt{};
    std::int64_t baseCoinMinor{},extraCoinMinor{},xp{},reputation{},itemCount{};
};
struct MakeupWalletProof {
    Status status{Status::Invalid};
    std::string order,transaction;
    std::int64_t sourceFrozenAt{},committedAt{},coinMinor{},reputation{},coinAfter{},reputationAfter{};
    bool replayed{};
};
struct MakeupXpPermitIntent {
    MakeupFeeIntent fee;
    std::string feeOrder,feeReceipt,attempt;
    std::int64_t chargedDay{},feeCommittedAt{},frozenAt{},stagedAt{},before{},xp{};
};
struct MakeupXpPermitProof {
    Status status{Status::Invalid};
    std::string permit;
    std::int64_t issuedAt{},expiresAt{};
    bool fresh{};
};
struct StarterSilverIntent {
    std::string worldInstance,claimId;
};
struct StarterSilverProof {
    Status status{Status::Invalid};
    std::string transactionId;
    std::int64_t committedAt{};
    bool replayed{};
};

struct OutboxEvent {
    std::int64_t id{};
    std::string txId;
    std::string targetUuid;
    std::string type;
    std::string payload;
    std::uint64_t retryCount{};
    std::int64_t nextAttemptAt{};
    std::string lastError;
    std::string deliveryStatus;
    std::int64_t createdAt{};
    std::string requestId{};
};

struct PlayerSnapshot {
    std::string playerId, uuid, xuid, displayName;
    std::int64_t firstSeen{}, lastSeen{};
    std::uint64_t identityVersion{}, permissionRevision{};
};
struct FirstJoinOrigin {
    Status status{Status::NotFound};
    std::int64_t firstSeen{};
};
struct PlayerResult {
    Status status{Status::Invalid};
    std::optional<PlayerSnapshot> player;
    std::string error;
};
// Attribution is trusted runtime context, never an authorization grant.
struct DomainRequestMetadata {
    std::string moduleId{"core"};
    std::string action;
    std::string requestId;
    std::uint64_t permissionRevision{};
    // Sorted canonical request JSON built by Core runtime from parsed DTO values.
    // Excludes capability tokens, request IDs and idempotency keys. Empty retains
    // legacy internal encoding. This field never authorizes an operation.
    std::string canonicalRequestPayload{};
};
enum class NativeAssetAuditOrigin { None, ManualCommand, ConfirmedDiagnostic };
struct NativeAssetAuditRow {
    std::int64_t id{},committedAt{},beforeMinor{},deltaMinor{},afterMinor{},identityRevision{},permissionRevision{};
    std::string actor,target,role,action,asset,source,reason,reasonHash,requestId,requestHash,transactionId;
};
struct NativeAssetAuditPage {
    Status status{Status::Invalid};
    std::vector<NativeAssetAuditRow> rows;
    std::int64_t nextBefore{};
};
struct DenialRecord {
    std::optional<std::string> actorUuid;
    std::string moduleId, action, targetUuid, reason, requestId, transactionId;
    Status result{Status::PermissionDenied};
    std::uint64_t permissionRevision{};
};
struct Diagnostics {
    std::int64_t players{}, roles{}, transactions{}, ledgerEntries{}, audit{}, receipts{}, outbox{},
        pendingDeliveries{};
    bool ledgerConsistent{}, receiptsConsistent{};
};
struct DiagnosticResult {
    Status status{Status::Invalid};
    Diagnostics value;
    std::string error;
};

struct AcquisitionEarningTerms {
    std::string world,seller,quote,custody,approval,item,seal;
    std::int64_t order{},quantity{},amount{},quotedAt{},approvedAt{};
    bool operator==(const AcquisitionEarningTerms&) const = default;
};
struct AcquisitionEarningPolicy {
    AcquisitionEarningTerms terms;
    std::int64_t cutoff{};
};
struct AcquisitionEarningProof {
    Status status{Status::Invalid};
    std::string transactionId,attempt;
    std::int64_t stagedAt{},completedAt{};
};

class Core {
  public:
    // Throws on an unusable DB, unsupported schema, or different persisted owner.
    // FaultHook is for deterministic tests only; production uses the default.
    explicit Core(std::string dbPath, std::string ownerXuid, FaultHook fault = {},
                  bool isolatedTransferIncidents = false,
                  std::uint32_t isolatedTransferHoldMs = 0,
                  bool isolatedGiftFundingHold = false,bool isolatedRapidGain = false);
    ~Core();
    Core(const Core &) = delete;
    Core &operator=(const Core &) = delete;

    // Server-only registration primitive. Player commands have no create endpoint.
    IdentityResult ensurePlayer(const VerifiedIdentity &identity);
    // Read only the committed creation fact for this authenticated immutable identity.
    FirstJoinOrigin firstJoinOrigin(const Actor&) const;
    // Private server-only lookup after authenticating an existing session. No writes.
    IdentityResult restoreActor(std::string_view playerIdOrUuid) const;
    PlayerResult player(std::string_view playerIdOrUuid) const;
    // Display-only selector: duplicated names return Conflict and grant no identity.
    PlayerResult findPlayerByDisplayName(std::string_view displayName) const;
    DiagnosticResult selfcheck() const;
    std::optional<std::uint64_t> permissionRevision(std::string_view uuid) const;
    CoinLeaders coinLeaders() const;
    ReputationLeaders reputationLeaders(const Actor &actor) const;
    CoinLedger coinLedger(const Actor &actor) const;
    // Internal to the trusted native bridge. nullptr is only for its verified
    // dedicated console origin. Non-null subjects are checked against Core roles.
    TransferFrequencyPage transferFrequencyAlerts(const Actor *operatorActor) const;
    TransferIncidentPage transferFrequencyHistory(const Actor *operatorActor,std::int64_t before) const;
    TransferIncidentAcknowledgement acknowledgeTransferIncident(const Actor& operatorActor,
        std::int64_t incidentId,std::string_view requestId,std::string_view reason);
    TransferHoldRelease releaseTransferHold(const Actor& operatorActor,std::int64_t incidentId,
                                             std::string_view requestId,std::string_view reason);
    Status expireTransferHolds(unsigned limit);
    // Trusted opt-in runtime tick only. Reserve a bounded console notice
    // batch before attempting anonymous emission; no replay after restart.
    std::optional<unsigned> reserveTransferIncidentNotices();
    RapidGainPage rapidGainHistory(const Actor& operatorActor,std::int64_t before) const;
    std::optional<unsigned> reserveRapidGainNotices();
    BalanceResult balance(std::string_view uuid, Asset asset = Asset::Coin) const;
    // A fully authenticated pre-join account is not yet a player session.
    // Read the current staff membership only. This never creates a player.
    bool maintenanceStaff(std::string_view trustedXuid) const;
    bool hasRole(const Actor &actor, Role role) const;
    // Action capability only. Runtime must additionally enforce self/target scopes.
    bool hasPermission(const Actor &actor, Permission permission) const;

    // Default keys retain core.domain.v1 + actor UUID for legacy replay. Verified
    // runtime module metadata derives a separate fixed scope per registered module.
    // Request reasons and keys must contain valid UTF-8 without ASCII control bytes.
    Result setRole(const Actor &owner, std::string_view targetUuid, Role role, bool enabled,
                   std::string_view reason, std::string_view idempotencyKey,
                   const DomainRequestMetadata &metadata = {});
    Result ownerGrant(const Actor &owner, std::string_view targetUuid, Asset asset,
                      std::int64_t amount, std::string_view reason, std::string_view idempotencyKey,
                      const DomainRequestMetadata &metadata = {});
    Result adjustAsset(const Actor &actor, std::string_view targetUuid, Asset asset,
                       std::int64_t delta, std::string_view reason, std::string_view idempotencyKey,
                       const DomainRequestMetadata &metadata = {},
                       NativeAssetAuditOrigin origin = NativeAssetAuditOrigin::None);
    NativeAssetAuditPage nativeAssetAudit(const Actor& owner,std::int64_t before) const;
    // Coin transfer works for registered offline targets. Reputation is not transferable.
    Result transfer(const Actor &caller, std::string_view targetUuid, std::int64_t amount,
                    std::string_view reason, std::string_view idempotencyKey,
                    const DomainRequestMetadata &metadata = {}, std::int64_t taxMinor = 0);
    // Runtime's exact player-confirmed Commerce market purchase, debit-only.
    // Item/quantity belong to the receipt; Commerce owns catalog and delivery.
    // Exact native isolated private non-primary home path only. No role,
    // amount, arbitrary credit target, or generic wallet action is accepted.
    WorldHomeProof worldHomeHold(const Actor&,WorldHomeAction,const WorldHomeIntent&);
    WorldDeathFareProof worldDeathFare(const Actor&,WorldDeathFareAction,const WorldDeathFareIntent&);
    std::pair<Status,WorldDeathFareIntent> worldDeathFareJournal(const Actor&,std::string_view world,
                                                                std::string_view order) const;
    WorldRoamFareProof worldRoamFare(const Actor&,WorldRoamFareAction,const WorldRoamFareIntent&);
    WorldRemoteProof worldRemoteFare(const Actor&,WorldRemoteAction,const WorldRemoteIntent&);
    std::pair<Status,std::string> latestWorldRemoteFare(const Actor&,std::string_view world) const;
    std::pair<Status,WorldRoamFareIntent> worldRoamFareJournal(const Actor&,std::string_view world,
                                                                std::string_view order) const;
    WorldPairFareProof worldPairFare(const Actor&,WorldPairFareAction,const WorldPairFareIntent&);
    std::pair<Status,WorldPairFareIntent> worldPairFareJournal(const Actor&,std::string_view world,
                                                                std::string_view order) const;
    // Journal lookup by the authenticated owner: one active row, or exact code.
    std::pair<Status,WorldHomeIntent> worldHomeJournal(const Actor&,std::string_view world,std::string_view order) const;
    // Staged Host-only cross-store expansion, not a public or role-based wallet action.
    WorldLandFareProof worldLandFare(const Actor&,WorldLandFareAction,const WorldLandFareIntent&);
    std::pair<Status,WorldLandFareIntent> worldLandFareJournal(const Actor&,std::string_view world,
                                                              std::string_view order) const;
    Result marketDebit(const Actor &buyer, std::int64_t orderId, std::int64_t totalMinor,
                       const DomainRequestMetadata &metadata);
    // Indexed read of the existing actor/order key; never calls mutation/replay.
    // Canonical request must match the original market transaction byte for byte.
    Result consignmentBuyReceipt(const Actor& buyer,std::string_view originalRequest) const;
    Result marketDebitReceipt(const Actor &buyer,std::int64_t orderId,
                              std::string_view canonicalRequest) const;
    // Read an exact original Commerce credit, or its durable zero-entry
    // overflow refusal. Runtime derives the key and selected proof mode from
    // the current authenticated invocation, never from arbitrary ABI inputs.
    AuthorizedRewardProof authorizedReward(const Actor&,const AuthorizedRewardIntent&,
                                            const AuthorizedRewardPolicy*,bool settle);
    static bool validAuthorizedRewardPolicy(const AuthorizedRewardPolicy&);
    CommissionXpPermitProof commissionXpPermit(const Actor&,const CommissionXpPermitIntent&,
                                               const CommissionXpPermitPolicy*,bool admit);
    static bool validCommissionXpPermitPolicy(const CommissionXpPermitPolicy&);
    static bool validAcquisitionEarningPolicy(const AcquisitionEarningPolicy&);
    AcquisitionEarningProof acquisitionEarning(const Actor&,const AcquisitionEarningTerms&,
        std::string_view attempt,std::int64_t stagedAt,const AcquisitionEarningPolicy*,bool begin);
    Result acquisitionCreditReceipt(const Actor& approver,std::string_view orderKey,
                                    std::string_view sellerUuid,std::int64_t amount,
                                    std::string_view canonicalRequest,bool rejected=false) const;
    // Host-only isolated validation ledger; a single exact durable credit per
    // authenticated player and UTC+8 04:00 service day, regardless of save.
    LifeCheckinLedgerProof readLifeCheckinLedger(const Actor&,const LifeCheckinLedgerIntent&) const;
    LifeCheckinLedgerProof settleLifeCheckinLedger(const Actor&,const LifeCheckinLedgerIntent&);
    // Isolated Host only. The domain, not the caller, fixes the award at 300 liang.
    StarterSilverProof readStarterSilver(const Actor&,const StarterSilverIntent&) const;
    // A day-specific self debit only; admission is present only after the
    // native Host independently revalidates this exact Commerce approval.
    FenghuaProof fenghua(const Actor&,std::string_view world,std::uint32_t style,std::uint32_t tier,FenghuaAction);
    PaidTitleProof paidTitle(const Actor&,std::string_view world,std::uint32_t rank,bool buy);
    MakeupFeeProof makeupFee(const Actor&,const MakeupFeeIntent&,std::optional<MakeupFeeAdmission> admission,
        bool preflight=false);
    // Exact original fee + immutable v1 draw only; never generic wallet or XP.
    MakeupWalletProof makeupWallet(const Actor&,const MakeupWalletIntent&,bool settle);
    static bool validStreakPackageWalletPolicy(const StreakPackageWalletPolicy&);
    StreakPackageWalletProof streakPackageWallet(const Actor&,const StreakPackageWalletIntent&,
                                                 const StreakPackageWalletPolicy&,bool settle,bool check=false);
    static bool validStreak15WalletPolicy(const Streak15WalletPolicy&);
    Streak15WalletProof streak15Wallet(const Actor&,const Streak15WalletIntent&,const Streak15WalletPolicy&,bool settle);
    Streak15ReadyProof streak15Ready(const Actor&,const Streak15WalletIntent&,const Streak15WalletPolicy&,std::int64_t before);
    Streak15ReadyProof streakPackageXpReady(const Actor&,const StreakPackageWalletIntent&,
                                            const StreakPackageXpPolicy&,std::int64_t before);
    Streak15XpPermitProof streakPackageXpPermit(const Actor&,const StreakPackageXpPermitIntent&,
                                               const StreakPackageXpPolicy&,bool admit);
    Streak15XpPermitProof streak15XpPermit(const Actor&,const Streak15XpPermitIntent&,const Streak15WalletPolicy&,bool admit);
    // One exact historical native XP handoff. No asset changes, no retry after any permit.
    MakeupXpPermitProof makeupXpPermit(const Actor&,const MakeupXpPermitIntent&,bool admit);
    StarterSilverProof settleStarterSilver(const Actor&,const StarterSilverIntent&);
    // Only Runtime's validated Commerce invocation may call the player operations.
    // No caller-supplied debit target, claim beneficiary, payout or expiry amount.
    Result fundGift(const Actor &sender, std::int64_t shareMinor, unsigned slots,
                   std::string_view key, std::uint64_t roleRevision);
    Result claimGift(const Actor &recipient, std::string_view giftId,
                    std::string_view key, std::uint64_t roleRevision);
    // Read only the already-credited claim belonging to the authenticated recipient.
    Result readGiftClaim(const Actor& recipient,std::string_view giftId) const;
    // Trusted native tick only. Does not require the sender online.
    Status expireGifts(unsigned limit);
    Result receipt(const Actor &actor, std::string_view idempotencyKey,
                   const DomainRequestMetadata &metadata = {}) const;
    Result receiptById(const Actor &actor, std::string_view transactionId,
                       const DomainRequestMetadata &metadata = {}) const;
    // Bounded detailed denial audit plus durable aggregation; unauthenticated actors
    // are represented as NULL, not a invented player identity.
    Status auditDenied(const DenialRecord &record);
    Result recordRejectedRequest(const Actor &actor, std::string_view targetUuid,
                                 std::string_view operation,
                                 std::string_view canonicalRequestPayload, std::string_view reason,
                                 std::string_view idempotencyKey, Status result,
                                 const DomainRequestMetadata &metadata = {});

    // Trusted server projection worker only: set projections to authoritative values,
    // then acknowledge. Neither method changes authoritative account balances.
    std::vector<OutboxEvent> pendingOutbox(std::size_t limit = 100) const;
    // Trusted runtime reads retained history by persistent cursor, then filters
    // authenticated target scopes. Reading does not acknowledge delivery.
    std::vector<OutboxEvent> eventsAfter(std::int64_t afterEventId, std::size_t limit = 100) const;
    Status acknowledgeOutbox(std::int64_t eventId);
    Status registerConsumer(std::string_view consumerId);
    // At-least-once projection. Read current Core balances, or reject stale event IDs;
    // acknowledgements deduplicate by (consumer,event). No physical item delivery.
    std::vector<OutboxEvent> outboxFor(std::string_view consumerId, std::size_t limit = 100) const;
    // Enriched at-least-once projection for operator-approved SDK consumers only. Same
    // delivery scope as outboxFor, but also exposes createdAt and request attribution.
    // outboxFor keeps its legacy metadata semantics unchanged.
    std::vector<OutboxEvent> consumerEvents(std::string_view consumerId, std::size_t limit = 100) const;
    Status recordOutboxAttempt(std::string_view consumerId, std::int64_t eventId,
                               std::string_view error, std::int64_t retryAfterMs,
                               bool targetOffline = false);
    Status acknowledgeOutbox(std::string_view consumerId, std::int64_t eventId);
    // SQLite online backup of this Native DB; destination must not exist.
    Status backup(std::string_view destination) const;

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

const char *name(Status status) noexcept;
const char *name(Asset asset) noexcept;
const char *name(Role role) noexcept;
const char *name(Permission permission) noexcept;

} // namespace eternal::core
