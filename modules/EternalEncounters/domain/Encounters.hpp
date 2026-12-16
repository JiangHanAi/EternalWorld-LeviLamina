#pragma once
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace eternal::encounters {
enum class Result { Ok, Invalid, Conflict, Denied, NotFound, Limit, StorageError };
enum class Mode { FinalHit=1, DamageShare=2 };
enum class DamageSource { Direct=1, OwnedProjectile=2 };
enum class TerminalState { Killed=1, Aborted=2 };
enum class AuditState { ReservedUnbound=1, Active=2, Killed=3, Aborted=4, OperatorAborted=5, OperatorClosedUnmonitored=6 };
enum class RewardDecision { None=0, Approved=1, Revoked=2 };
enum class PreparationState { None=0, Unposted=1, Voided=2, Locked=3, Posted=4 };
struct EncounterAudit {
    Result status{Result::StorageError};
    AuditState state{};
    std::int64_t reservedAt{},startedAt{},endedAt{},revision{};
    std::string entityType;
};
struct Reward {
    std::int64_t coinMinor{}, reputation{};
    std::string itemKey;
    std::int64_t itemCount{};
    bool operator==(const Reward&) const = default;
};
struct Template {
    std::string key;
    std::int64_t revision{};
    std::string entityType;
    Mode mode{};
    std::int64_t minDamage{}, minShare{}, cooldownMs{}, claimWindowMs{}, maxClaims{};
    Reward reward;
    bool operator==(const Template&) const = default;
};
struct Spawn {
    std::string_view roundKey, spawnKey, templateKey, entityType;
    std::int64_t templateRevision{}, observedAt{};
};
struct SaveBinding {
    std::string_view worldKey,storagePath;
};
struct SpawnHealthPlan {
    std::int64_t initial{},maximum{};
    bool operator==(const SpawnHealthPlan&) const = default;
};
struct SpawnHealthProof {
    SpawnHealthPlan actual;
    std::int64_t entity{};
    std::string_view runtime;
};
struct SpawnHealthAudit {
    Result status{Result::StorageError};
    SpawnHealthPlan requested;
    std::int64_t verifiedAt{};
};
struct SpawnShapePlan {
    std::int64_t widthSixteenths{},heightSixteenths{};
    bool operator==(const SpawnShapePlan&) const = default;
};
struct SpawnShapeAudit {
    Result status{Result::StorageError};
    SpawnShapePlan requested;
    std::int64_t verifiedAt{};
};
struct Hit {
    std::string_view eventKey, player;
    std::int64_t observedAt{}, damage{};
    DamageSource source{};
};
struct Terminal {
    std::string_view eventKey, fatalHit;
    std::int64_t observedAt{};
    TerminalState state{};
};
struct CommissionHandoff {
    std::string world,victim,killer,pins;
    std::int64_t defeatedAt{};
    bool operator==(const CommissionHandoff&) const = default;
};
// Minimal projection for the authenticated player's own pending listing.
inline constexpr unsigned pendingRewardLimit=8;
struct PendingRewardView {
    std::int64_t queuedAt{},templateRevision{},damageMilli{};
    Mode mode{};
    std::int64_t coinMinor{},reputation{},itemCount{};
    std::string claimRef; // Opaque caller-scoped selector, not a round ID.
    std::int64_t confirmedAt{};
    RewardDecision decision{};
    PreparationState preparation{};
    PreparationState itemPreparation{};
};
struct RewardConsent {
    Result status{Result::StorageError};
    std::int64_t confirmedAt{};
    bool replayed{};
};
struct PendingRewards {
    Result status{Result::StorageError};
    std::int64_t total{};
    std::vector<PendingRewardView> latest;
};
// Operator-facing projection; deliberately excludes the claimant and combat facts.
struct RewardReview {
    Result status{Result::StorageError};
    std::string planKey,templateKey;
    std::int64_t revision{},decidedAt{};
    Reward reward;
    RewardDecision decision{};
};
struct RewardPreparation {
    Result status{Result::StorageError};
    std::string orderKey; // Internal Encounters order reference, never a Core receipt.
    std::int64_t preparedAt{};
    PreparationState state{};
};
struct RewardDispatchSelection {
    std::string_view player,claimRef,round;
    SaveBinding save;
};
struct RewardLedgerReceipt {
    std::string orderKey,receiptKey;
    std::int64_t postedAt{},coinMinor{},reputation{};
    bool operator==(const RewardLedgerReceipt&) const = default;
};
struct RewardDispatch {
    Result status{Result::StorageError};
    PreparationState state{};
    std::string orderKey,planKey,templateKey;
    std::int64_t revision{},coinMinor{},reputation{},lockedAt{};
    RewardLedgerReceipt receipt;
    bool requiresItem{};
};
struct RewardItemProof {
    std::int64_t attempt{},slot{},reviewedAt{};
    std::string beforeHash,afterHash,digest;
    bool operator==(const RewardItemProof&) const = default;
};
struct RewardItemDispatch {
    Result status{Result::StorageError};
    PreparationState state{};
    std::string orderKey,planKey,approvalKey,templateKey,itemKey,coreReceipt;
    std::int64_t revision{},quantity{},deliveryId{},lockedAt{},preparedAt{};
    bool requiresWallet{};
    RewardItemProof proof;
};

class Encounters final {
public:
    Encounters(const std::string& filename,std::span<const Template> activeTemplates);
    ~Encounters();
    Encounters(const Encounters&)=delete;
    Encounters& operator=(const Encounters&)=delete;
    // Only the trusted Host verification bridge may invoke these writes. A
    // game-thread hook must assemble observations; an ordered worker flushes
    // batches and only then applies the corresponding terminal observation.
    // A fresh reservation returns OK exactly once. On unknown result NEVER
    // repeat the engine effect. Only a verified live entity can bind a lease.
    Result reserveIsolatedSpawn(const Spawn&,const SaveBinding* verifiedSave=nullptr,const SpawnHealthPlan* health=nullptr,
                                const SpawnShapePlan* shape=nullptr);
    Result spawn(const Spawn&,bool reservedIsolatedSpawn=false,const SaveBinding* verifiedSave=nullptr,
                 const SpawnHealthProof* health=nullptr,const SpawnShapePlan* observedShape=nullptr);
    SpawnHealthAudit auditSpawnHealth(std::string_view roundKey) const;
    SpawnShapeAudit auditSpawnShape(std::string_view roundKey) const;
    Result hits(std::string_view roundKey, std::span<const Hit>);
    // expectedOperatorSpawn is reserved for the verified Host console flow.
    // It cannot close an unbound reservation or act as an ordinary abort.
    Result finish(std::string_view roundKey,const Terminal&,std::string_view expectedOperatorSpawn={},
                  const CommissionHandoff* handoff=nullptr);
    Result readCommissionHandoff(std::string_view roundKey,const SaveBinding&,CommissionHandoff&) const;
    // Console/Host only, after proving no local live monitor and the same private
    // save. This retires the original record without inferring any engine outcome.
    Result closeUnmonitored(const Spawn& selection,const SaveBinding&,std::string_view terminalKey);
    EncounterAudit audit(std::string_view roundKey) const;
    PendingRewards pending(std::string_view player) const;
    RewardConsent confirmReward(std::string_view authenticatedPlayer,std::string_view claimRef,
                                std::string_view requestKey,std::int64_t now);
    // Caller must first prove the current Core-configured Owner on this invocation.
    RewardReview reviewReward(std::string_view owner,std::string_view claimRef,std::int64_t now);
    RewardReview decideReward(std::string_view owner,std::string_view planKey,std::string_view requestKey,
                              RewardDecision,std::int64_t roleRevision,std::int64_t now);
    // Owner approval remains revocable. Preparing an order is not obtaining
    // a settlement lease, issuing permission, or calling the Core wallet.
    RewardPreparation prepareReward(std::string_view authenticatedPlayer,std::string_view claimRef,
                                    std::string_view requestKey,std::int64_t now);
    RewardDispatch inspectDispatch(const RewardDispatchSelection&) const;
    RewardDispatch lockDispatch(const RewardDispatchSelection&,std::string_view expectedOrder,std::int64_t now);
    RewardDispatch linkDispatch(const RewardDispatchSelection&,std::string_view expectedOrder,
                                const RewardLedgerReceipt&);
    RewardItemDispatch itemDispatch(const RewardDispatchSelection&,std::string_view expectedOrder={},
                                    std::int64_t deliveryId=0,std::int64_t lockAt=0,const RewardItemProof* proof=nullptr);
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace eternal::encounters
