#pragma once
#include <string_view>
namespace eternal::encounters::detail {
// Keep this embedded copy byte-identical to migrations/JiangHuWorldEncounters/001_initial.sql.
inline constexpr std::string_view initialSchema = R"sql(
CREATE TABLE bossTemplates(
    templateKey TEXT NOT NULL,revision INTEGER NOT NULL CHECK(revision>0),
    entityType TEXT NOT NULL,mode INTEGER NOT NULL CHECK(mode IN (1,2)),
    minDamage INTEGER NOT NULL CHECK(minDamage>0),
    minShare INTEGER NOT NULL CHECK(minShare BETWEEN 0 AND 1000),
    cooldown INTEGER NOT NULL CHECK(cooldown>=0),
    claimWindow INTEGER NOT NULL CHECK(claimWindow>0),
    maxClaims INTEGER NOT NULL CHECK(maxClaims>0),
    coinMinor INTEGER NOT NULL CHECK(coinMinor>=0),
    reputation INTEGER NOT NULL CHECK(reputation>=0),
    itemKey TEXT NOT NULL,itemCount INTEGER NOT NULL CHECK(itemCount>=0),
    UNIQUE(templateKey,revision)
) STRICT;
CREATE TABLE rounds(
    roundKey TEXT PRIMARY KEY,
    spawnKey TEXT NOT NULL UNIQUE,
    templateKey TEXT NOT NULL,revision INTEGER NOT NULL,
    startedAt INTEGER NOT NULL,endedAt INTEGER,
    state INTEGER NOT NULL CHECK(state IN (0,1,2)),
    terminalKey TEXT UNIQUE, fatalHit TEXT,
    totalDamage INTEGER NOT NULL DEFAULT 0 CHECK(totalDamage>=0),
    CHECK((state=0 AND endedAt IS NULL AND terminalKey IS NULL AND fatalHit IS NULL) OR
          (state=1 AND endedAt>=startedAt AND terminalKey IS NOT NULL AND fatalHit IS NOT NULL) OR
          (state=2 AND endedAt>=startedAt AND terminalKey IS NOT NULL AND fatalHit IS NULL)),
    FOREIGN KEY(templateKey,revision) REFERENCES bossTemplates(templateKey,revision)
) STRICT;
CREATE INDEX active_rounds ON rounds(roundKey) WHERE state=0;
CREATE TABLE hits(
    eventKey TEXT PRIMARY KEY,roundKey TEXT NOT NULL REFERENCES rounds(roundKey),
    player TEXT NOT NULL,observedAt INTEGER NOT NULL,
    damage INTEGER NOT NULL CHECK(damage>0),
    source INTEGER NOT NULL CHECK(source IN (1,2))
) STRICT;
CREATE INDEX hits_round_clock ON hits(roundKey,observedAt DESC);
CREATE TABLE participants(
    roundKey TEXT NOT NULL REFERENCES rounds(roundKey),player TEXT NOT NULL,
    damage INTEGER NOT NULL CHECK(damage>0),
    PRIMARY KEY(roundKey,player)
) STRICT;
CREATE TABLE rewardRequests(
    roundKey TEXT NOT NULL REFERENCES rounds(roundKey),
    player TEXT NOT NULL,templateKey TEXT NOT NULL,
    queuedAt INTEGER NOT NULL,
    coinMinor INTEGER NOT NULL CHECK(coinMinor>=0),
    reputation INTEGER NOT NULL CHECK(reputation>=0),
    itemKey TEXT NOT NULL,itemCount INTEGER NOT NULL CHECK(itemCount>=0),
    state TEXT NOT NULL CHECK(state='pending_authorization'),
    PRIMARY KEY(roundKey,player)
) STRICT;
CREATE INDEX reward_player_template_time ON rewardRequests(player,templateKey,queuedAt DESC);
PRAGMA application_id=1163349061;
PRAGMA user_version=1;
)sql";
inline constexpr std::string_view isolatedSpawnSchema = R"sql(
CREATE TABLE isolatedSpawnAttempts(
    roundKey TEXT PRIMARY KEY,
    spawnKey TEXT NOT NULL UNIQUE,
    templateKey TEXT NOT NULL,
    revision INTEGER NOT NULL CHECK(revision>0),
    entityType TEXT NOT NULL,
    reservedAt INTEGER NOT NULL CHECK(reservedAt>0),
    FOREIGN KEY(templateKey,revision) REFERENCES bossTemplates(templateKey,revision)
) STRICT;
PRAGMA user_version=2;
)sql";
inline constexpr std::string_view operatorAbortSchema = R"sql(
CREATE TABLE operatorAborts(
    roundKey TEXT PRIMARY KEY REFERENCES rounds(roundKey),
    spawnKey TEXT NOT NULL,
    terminalKey TEXT NOT NULL UNIQUE,
    observedAt INTEGER NOT NULL CHECK(observedAt>0)
) STRICT;
PRAGMA user_version=3;
)sql";
inline constexpr std::string_view rewardConsentSchema = R"sql(
CREATE TABLE rewardClaimRefs(
    roundKey TEXT NOT NULL, player TEXT NOT NULL,
    claimRef TEXT NOT NULL UNIQUE CHECK(length(claimRef)=32 AND claimRef<>'00000000000000000000000000000000'),
    PRIMARY KEY(roundKey,player),
    FOREIGN KEY(roundKey,player) REFERENCES rewardRequests(roundKey,player)
) STRICT;
INSERT INTO rewardClaimRefs(roundKey,player,claimRef)
    SELECT roundKey,player,lower(hex(randomblob(16))) FROM rewardRequests;
CREATE TABLE rewardConsent(
    roundKey TEXT NOT NULL, player TEXT NOT NULL,
    requestKey TEXT NOT NULL CHECK(length(requestKey)=32),
    confirmedAt INTEGER NOT NULL CHECK(confirmedAt>0),
    PRIMARY KEY(roundKey,player),
    UNIQUE(player,requestKey),
    FOREIGN KEY(roundKey,player) REFERENCES rewardClaimRefs(roundKey,player)
) STRICT;
CREATE TABLE rewardConsentActions(
    player TEXT NOT NULL, requestKey TEXT NOT NULL CHECK(length(requestKey)=32),
    roundKey TEXT NOT NULL,
    PRIMARY KEY(player,requestKey),
    FOREIGN KEY(roundKey,player) REFERENCES rewardConsent(roundKey,player)
) STRICT;
PRAGMA user_version=4;
)sql";
inline constexpr std::string_view rewardAuthorizationSchema = R"sql(
CREATE TABLE rewardPlans(
    planKey TEXT PRIMARY KEY CHECK(length(planKey)=32 AND planKey<>'00000000000000000000000000000000'),
    roundKey TEXT NOT NULL, player TEXT NOT NULL,
    claimRef TEXT NOT NULL REFERENCES rewardClaimRefs(claimRef),
    spawnKey TEXT NOT NULL, terminalKey TEXT NOT NULL, fatalHit TEXT NOT NULL,
    templateKey TEXT NOT NULL, revision INTEGER NOT NULL CHECK(revision>0),
    coinMinor INTEGER NOT NULL CHECK(coinMinor>=0), reputation INTEGER NOT NULL CHECK(reputation>=0),
    itemKey TEXT NOT NULL, itemCount INTEGER NOT NULL CHECK(itemCount>=0),
    consentKey TEXT NOT NULL, confirmedAt INTEGER NOT NULL CHECK(confirmedAt>0),
    reviewer TEXT NOT NULL, reviewedAt INTEGER NOT NULL CHECK(reviewedAt>=confirmedAt),
    UNIQUE(roundKey,player), UNIQUE(planKey,reviewer),
    FOREIGN KEY(roundKey,player) REFERENCES rewardConsent(roundKey,player),
    FOREIGN KEY(templateKey,revision) REFERENCES bossTemplates(templateKey,revision)
) STRICT;
CREATE TABLE rewardDecisions(
    planKey TEXT NOT NULL, reviewer TEXT NOT NULL,
    decision INTEGER NOT NULL CHECK(decision IN (1,2)),
    requestKey TEXT NOT NULL CHECK(length(requestKey)=32),
    decidedAt INTEGER NOT NULL CHECK(decidedAt>0),
    roleRevision INTEGER NOT NULL CHECK(roleRevision>0),
    PRIMARY KEY(planKey,decision), UNIQUE(reviewer,requestKey),
    FOREIGN KEY(planKey,reviewer) REFERENCES rewardPlans(planKey,reviewer)
) STRICT;
CREATE TRIGGER protect_reward_plan_update BEFORE UPDATE ON rewardPlans
BEGIN SELECT RAISE(ABORT,'Reward plan is immutable'); END;
CREATE TRIGGER protect_reward_plan_delete BEFORE DELETE ON rewardPlans
BEGIN SELECT RAISE(ABORT,'Reward plan is immutable'); END;
CREATE TRIGGER protect_reward_decision_update BEFORE UPDATE ON rewardDecisions
BEGIN SELECT RAISE(ABORT,'Reward decision is immutable'); END;
CREATE TRIGGER protect_reward_decision_delete BEFORE DELETE ON rewardDecisions
BEGIN SELECT RAISE(ABORT,'Reward decision is immutable'); END;
PRAGMA user_version=5;
)sql";
inline constexpr std::string_view scopedRoundSchema=R"sql(
CREATE TABLE isolatedRoundWorlds(
    roundKey TEXT PRIMARY KEY REFERENCES rounds(roundKey),
    worldKey TEXT NOT NULL CHECK(length(worldKey)=32 AND worldKey<>'00000000000000000000000000000000'),
    storagePath TEXT NOT NULL CHECK(length(storagePath) BETWEEN 1 AND 4096)
) STRICT;
CREATE TABLE isolatedRoundClosures(
    roundKey TEXT PRIMARY KEY REFERENCES isolatedRoundWorlds(roundKey),
    spawnKey TEXT NOT NULL,
    terminalKey TEXT NOT NULL UNIQUE,
    closedAt INTEGER NOT NULL CHECK(closedAt>0)
) STRICT;
CREATE TRIGGER immutable_round_world_update BEFORE UPDATE ON isolatedRoundWorlds
BEGIN SELECT RAISE(ABORT,'Isolated save binding is immutable'); END;
CREATE TRIGGER immutable_round_world_delete BEFORE DELETE ON isolatedRoundWorlds
BEGIN SELECT RAISE(ABORT,'Isolated save binding is immutable'); END;
CREATE TRIGGER immutable_round_closure_update BEFORE UPDATE ON isolatedRoundClosures
BEGIN SELECT RAISE(ABORT,'Isolated round closure is immutable'); END;
CREATE TRIGGER immutable_round_closure_delete BEFORE DELETE ON isolatedRoundClosures
BEGIN SELECT RAISE(ABORT,'Isolated round closure is immutable'); END;
PRAGMA user_version=6;
)sql";
inline constexpr std::string_view commissionHandoffSchema=R"sql(
CREATE TABLE encounterCommissionHandoffs(
    roundKey TEXT PRIMARY KEY REFERENCES isolatedRoundWorlds(roundKey),
    worldKey TEXT NOT NULL CHECK(length(worldKey)=32),
    victimKey TEXT NOT NULL CHECK(length(victimKey)=16 AND victimKey<>'0000000000000000'),
    killer TEXT NOT NULL CHECK(length(killer)=32),
    defeatedAt INTEGER NOT NULL CHECK(defeatedAt>0),
    pins TEXT NOT NULL CHECK(length(pins) BETWEEN 1 AND 8192),
    UNIQUE(worldKey,victimKey)
) STRICT;
CREATE TRIGGER immutable_encounter_commission_update BEFORE UPDATE ON encounterCommissionHandoffs
BEGIN SELECT RAISE(ABORT,'Encounter commission handoff is immutable'); END;
CREATE TRIGGER immutable_encounter_commission_delete BEFORE DELETE ON encounterCommissionHandoffs
BEGIN SELECT RAISE(ABORT,'Encounter commission handoff is immutable'); END;
PRAGMA user_version=7;
)sql";
inline constexpr std::string_view rewardPreparationSchema=R"sql(
CREATE TABLE rewardPreparations(
    orderKey TEXT PRIMARY KEY CHECK(length(orderKey)=32 AND orderKey<>'00000000000000000000000000000000'),
    planKey TEXT NOT NULL UNIQUE REFERENCES rewardPlans(planKey),
    roundKey TEXT NOT NULL REFERENCES isolatedRoundWorlds(roundKey),
    worldKey TEXT NOT NULL CHECK(length(worldKey)=32),
    player TEXT NOT NULL,
    approvalKey TEXT NOT NULL CHECK(length(approvalKey)=32),
    approvalRoleRevision INTEGER NOT NULL CHECK(approvalRoleRevision>0),
    requestKey TEXT NOT NULL CHECK(length(requestKey)=32),
    preparedAt INTEGER NOT NULL CHECK(preparedAt>0),
    coinMinor INTEGER NOT NULL CHECK(coinMinor>=0),
    reputation INTEGER NOT NULL CHECK(reputation>=0),
    CHECK(coinMinor>0 OR reputation>0),
    UNIQUE(player,requestKey),
    FOREIGN KEY(roundKey,player) REFERENCES rewardConsent(roundKey,player)
) STRICT;
CREATE TRIGGER guard_reward_preparation BEFORE INSERT ON rewardPreparations
BEGIN
    SELECT RAISE(ABORT,'No matching original approved isolated reward')
    WHERE NOT EXISTS(
        SELECT 1 FROM rewardPlans p
        JOIN rewardDecisions a ON a.planKey=p.planKey AND a.decision=1
        JOIN isolatedRoundWorlds w ON w.roundKey=p.roundKey
        WHERE p.planKey=NEW.planKey AND p.roundKey=NEW.roundKey AND w.worldKey=NEW.worldKey
          AND p.player=NEW.player AND a.requestKey=NEW.approvalKey
          AND a.roleRevision=NEW.approvalRoleRevision AND a.decidedAt<=NEW.preparedAt
          AND p.coinMinor=NEW.coinMinor AND p.reputation=NEW.reputation AND p.itemKey='' AND p.itemCount=0
          AND NOT EXISTS (SELECT 1 FROM rewardDecisions r WHERE r.planKey=p.planKey AND r.decision=2)
    );
END;
CREATE TRIGGER immutable_reward_preparation_update BEFORE UPDATE ON rewardPreparations
BEGIN SELECT RAISE(ABORT,'Reward preparation is immutable'); END;
CREATE TRIGGER immutable_reward_preparation_delete BEFORE DELETE ON rewardPreparations
BEGIN SELECT RAISE(ABORT,'Reward preparation is immutable'); END;
PRAGMA user_version=8;
)sql";
inline constexpr std::string_view rewardPayoutSchema=R"sql(
CREATE TABLE rewardDispatchLocks(
    orderKey TEXT PRIMARY KEY REFERENCES rewardPreparations(orderKey),
    lockedAt INTEGER NOT NULL CHECK(lockedAt>0)
) STRICT;
CREATE TABLE rewardDispatchReceipts(
    orderKey TEXT PRIMARY KEY REFERENCES rewardDispatchLocks(orderKey),
    coreOrder TEXT NOT NULL UNIQUE CHECK(length(coreOrder)=32),
    coreReceipt TEXT NOT NULL UNIQUE CHECK(length(coreReceipt)=32),
    postedAt INTEGER NOT NULL CHECK(postedAt>0),
    coinMinor INTEGER NOT NULL CHECK(coinMinor>=0),
    reputation INTEGER NOT NULL CHECK(reputation>=0),
    CHECK(coinMinor>0 OR reputation>0)
) STRICT;
CREATE TRIGGER guard_reward_dispatch BEFORE INSERT ON rewardDispatchLocks
BEGIN
    SELECT RAISE(ABORT,'Original approval cannot be dispatched')
    WHERE NOT EXISTS(
        SELECT 1 FROM rewardPreparations p JOIN rewardDecisions d ON d.planKey=p.planKey
        WHERE p.orderKey=NEW.orderKey AND p.preparedAt<=NEW.lockedAt AND
              d.decision=1 AND d.requestKey=p.approvalKey AND
              NOT EXISTS(SELECT 1 FROM rewardDecisions r WHERE r.planKey=p.planKey AND r.decision=2)
    );
END;
CREATE TRIGGER guard_reward_revoke_after_dispatch BEFORE INSERT ON rewardDecisions
WHEN NEW.decision=2
BEGIN
    SELECT RAISE(ABORT,'A locked original dispatch cannot be revoked')
    WHERE EXISTS(
        SELECT 1 FROM rewardPreparations p JOIN rewardDispatchLocks l USING(orderKey)
        WHERE p.planKey=NEW.planKey
    );
END;
CREATE TRIGGER immutable_reward_dispatch_update BEFORE UPDATE ON rewardDispatchLocks
BEGIN SELECT RAISE(ABORT,'Reward dispatch lock is immutable'); END;
CREATE TRIGGER immutable_reward_dispatch_delete BEFORE DELETE ON rewardDispatchLocks
BEGIN SELECT RAISE(ABORT,'Reward dispatch lock is immutable'); END;
CREATE TRIGGER immutable_reward_receipt_update BEFORE UPDATE ON rewardDispatchReceipts
BEGIN SELECT RAISE(ABORT,'Original Core receipt is immutable'); END;
CREATE TRIGGER immutable_reward_receipt_delete BEFORE DELETE ON rewardDispatchReceipts
BEGIN SELECT RAISE(ABORT,'Original Core receipt is immutable'); END;
PRAGMA user_version=9;
)sql";
inline constexpr std::string_view rewardItemSchema=R"sql(
CREATE TABLE rewardItemPreparations(
    orderKey TEXT PRIMARY KEY CHECK(length(orderKey)=32 AND orderKey<>'00000000000000000000000000000000'),
    planKey TEXT NOT NULL UNIQUE REFERENCES rewardPlans(planKey),
    roundKey TEXT NOT NULL REFERENCES isolatedRoundWorlds(roundKey),
    worldKey TEXT NOT NULL CHECK(length(worldKey)=32),
    player TEXT NOT NULL,
    approvalKey TEXT NOT NULL CHECK(length(approvalKey)=32),
    requestKey TEXT NOT NULL CHECK(length(requestKey)=32),
    preparedAt INTEGER NOT NULL CHECK(preparedAt>0),
    itemKey TEXT NOT NULL,quantity INTEGER NOT NULL CHECK(quantity BETWEEN 1 AND 64),
    UNIQUE(roundKey,player), UNIQUE(player,requestKey),
    FOREIGN KEY(roundKey,player) REFERENCES rewardConsent(roundKey,player)
) STRICT;
CREATE TABLE rewardItemParcelLinks(
    orderKey TEXT PRIMARY KEY REFERENCES rewardItemPreparations(orderKey),
    deliveryId INTEGER NOT NULL UNIQUE CHECK(deliveryId>0)
) STRICT;
CREATE TABLE rewardItemDispatchLocks(
    orderKey TEXT PRIMARY KEY REFERENCES rewardItemParcelLinks(orderKey),
    lockedAt INTEGER NOT NULL CHECK(lockedAt>0)
) STRICT;
CREATE TABLE rewardItemSavedProofs(
    orderKey TEXT PRIMARY KEY REFERENCES rewardItemDispatchLocks(orderKey),
    attempt INTEGER NOT NULL CHECK(attempt=1),
    slot INTEGER NOT NULL CHECK(slot BETWEEN 0 AND 35),
    reviewedAt INTEGER NOT NULL CHECK(reviewedAt>0),
    beforeHash TEXT NOT NULL CHECK(length(beforeHash)=64),
    afterHash TEXT NOT NULL CHECK(length(afterHash)=64 AND afterHash<>beforeHash),
    proofDigest TEXT NOT NULL UNIQUE CHECK(length(proofDigest)=64)
) STRICT;
DROP TRIGGER guard_reward_preparation;
CREATE TRIGGER guard_reward_preparation BEFORE INSERT ON rewardPreparations
BEGIN
    SELECT RAISE(ABORT,'No matching original approved isolated reward')
    WHERE NOT EXISTS(
        SELECT 1 FROM rewardPlans p JOIN rewardDecisions a ON a.planKey=p.planKey AND a.decision=1
        JOIN isolatedRoundWorlds w ON w.roundKey=p.roundKey
        WHERE p.planKey=NEW.planKey AND p.roundKey=NEW.roundKey AND w.worldKey=NEW.worldKey
          AND p.player=NEW.player AND a.requestKey=NEW.approvalKey
          AND a.roleRevision=NEW.approvalRoleRevision AND a.decidedAt<=NEW.preparedAt
          AND p.coinMinor=NEW.coinMinor AND p.reputation=NEW.reputation
          AND ((p.itemKey='' AND p.itemCount=0) OR EXISTS(
              SELECT 1 FROM rewardItemPreparations i WHERE i.planKey=p.planKey AND i.orderKey=NEW.orderKey
                AND i.roundKey=p.roundKey AND i.player=p.player AND i.worldKey=w.worldKey
                AND i.approvalKey=a.requestKey AND i.itemKey=p.itemKey AND i.quantity=p.itemCount))
          AND NOT EXISTS(SELECT 1 FROM rewardDecisions r WHERE r.planKey=p.planKey AND r.decision=2)
    );
END;
CREATE TRIGGER guard_reward_item_revoke BEFORE INSERT ON rewardDecisions
WHEN NEW.decision=2
BEGIN
    SELECT RAISE(ABORT,'A locked original item dispatch cannot be revoked')
    WHERE EXISTS(SELECT 1 FROM rewardItemPreparations i JOIN rewardItemDispatchLocks l USING(orderKey)
                 WHERE i.planKey=NEW.planKey);
END;
CREATE TRIGGER guard_mixed_wallet_parcel BEFORE INSERT ON rewardDispatchLocks
WHEN EXISTS(SELECT 1 FROM rewardItemPreparations i WHERE i.orderKey=NEW.orderKey)
BEGIN
    SELECT RAISE(ABORT,'Original mixed reward parcel is not reserved')
    WHERE NOT EXISTS(SELECT 1 FROM rewardItemParcelLinks d WHERE d.orderKey=NEW.orderKey);
END;
CREATE TRIGGER guard_reward_item_dispatch BEFORE INSERT ON rewardItemDispatchLocks
BEGIN
    SELECT RAISE(ABORT,'Original item dispatch or wallet proof is not authorized')
    WHERE NOT EXISTS(
        SELECT 1 FROM rewardItemPreparations i JOIN rewardPlans p USING(planKey)
        JOIN rewardDecisions a ON a.planKey=p.planKey AND a.decision=1 AND a.requestKey=i.approvalKey
        WHERE i.orderKey=NEW.orderKey AND i.preparedAt<=NEW.lockedAt
          AND NOT EXISTS(SELECT 1 FROM rewardDecisions r WHERE r.planKey=p.planKey AND r.decision=2)
          AND ((p.coinMinor=0 AND p.reputation=0) OR EXISTS(
              SELECT 1 FROM rewardDispatchReceipts r WHERE r.orderKey=i.orderKey
                AND r.coinMinor=p.coinMinor AND r.reputation=p.reputation))
    );
END;
CREATE TRIGGER immutable_reward_item_preparation BEFORE UPDATE ON rewardItemPreparations
BEGIN SELECT RAISE(ABORT,'Item preparation is immutable'); END;
CREATE TRIGGER immutable_reward_item_preparation_delete BEFORE DELETE ON rewardItemPreparations
BEGIN SELECT RAISE(ABORT,'Item preparation is immutable'); END;
CREATE TRIGGER immutable_reward_item_link BEFORE UPDATE ON rewardItemParcelLinks
BEGIN SELECT RAISE(ABORT,'Original item parcel is immutable'); END;
CREATE TRIGGER immutable_reward_item_link_delete BEFORE DELETE ON rewardItemParcelLinks
BEGIN SELECT RAISE(ABORT,'Original item parcel is immutable'); END;
CREATE TRIGGER immutable_reward_item_lock BEFORE UPDATE ON rewardItemDispatchLocks
BEGIN SELECT RAISE(ABORT,'Item dispatch lock is immutable'); END;
CREATE TRIGGER immutable_reward_item_lock_delete BEFORE DELETE ON rewardItemDispatchLocks
BEGIN SELECT RAISE(ABORT,'Item dispatch lock is immutable'); END;
CREATE TRIGGER immutable_reward_item_proof BEFORE UPDATE ON rewardItemSavedProofs
BEGIN SELECT RAISE(ABORT,'Item saved proof is immutable'); END;
CREATE TRIGGER immutable_reward_item_proof_delete BEFORE DELETE ON rewardItemSavedProofs
BEGIN SELECT RAISE(ABORT,'Item saved proof is immutable'); END;
PRAGMA user_version=10;
)sql";
inline constexpr std::string_view spawnHealthSchema=R"sql(
CREATE TABLE isolatedSpawnHealthPlans(
    roundKey TEXT PRIMARY KEY REFERENCES isolatedSpawnAttempts(roundKey),
    worldKey TEXT NOT NULL CHECK(length(worldKey)=32),
    storagePath TEXT NOT NULL CHECK(length(storagePath) BETWEEN 1 AND 4096),
    initialHp INTEGER NOT NULL CHECK(initialHp>=1),
    maximumHp INTEGER NOT NULL CHECK(maximumHp BETWEEN initialHp AND 16777216)
) STRICT;
CREATE TABLE isolatedSpawnHealthProofs(
    roundKey TEXT PRIMARY KEY REFERENCES isolatedRoundWorlds(roundKey),
    worldKey TEXT NOT NULL CHECK(length(worldKey)=32),
    entityId INTEGER NOT NULL CHECK(entityId<>0),
    runtimeId TEXT NOT NULL CHECK(length(runtimeId)=16 AND runtimeId<>'0000000000000000'),
    verifiedAt INTEGER NOT NULL CHECK(verifiedAt>0),
    actualHp INTEGER NOT NULL CHECK(actualHp>=1),
    actualMaximum INTEGER NOT NULL CHECK(actualMaximum BETWEEN actualHp AND 16777216),
    FOREIGN KEY(roundKey) REFERENCES isolatedSpawnHealthPlans(roundKey),
    UNIQUE(worldKey,entityId)
) STRICT;
CREATE TRIGGER isolated_health_plan_fixed BEFORE UPDATE ON isolatedSpawnHealthPlans
BEGIN SELECT RAISE(ABORT,'Isolated spawn health plan is immutable'); END;
CREATE TRIGGER isolated_health_plan_no_delete BEFORE DELETE ON isolatedSpawnHealthPlans
BEGIN SELECT RAISE(ABORT,'Isolated spawn health plan is immutable'); END;
CREATE TRIGGER isolated_health_proof_fixed BEFORE UPDATE ON isolatedSpawnHealthProofs
BEGIN SELECT RAISE(ABORT,'Isolated spawn health proof is immutable'); END;
CREATE TRIGGER isolated_health_proof_no_delete BEFORE DELETE ON isolatedSpawnHealthProofs
BEGIN SELECT RAISE(ABORT,'Isolated spawn health proof is immutable'); END;
PRAGMA user_version=11;
)sql";
inline constexpr std::string_view spawnShapeSchema=R"sql(
CREATE TABLE isolatedSpawnShapePlans(
    roundKey TEXT PRIMARY KEY REFERENCES isolatedSpawnHealthPlans(roundKey),
    widthSixteenths INTEGER NOT NULL CHECK(widthSixteenths BETWEEN 1 AND 256),
    heightSixteenths INTEGER NOT NULL CHECK(heightSixteenths BETWEEN 1 AND 256)
) STRICT;
CREATE TABLE isolatedSpawnShapeProofs(
    roundKey TEXT PRIMARY KEY REFERENCES isolatedSpawnHealthProofs(roundKey),
    widthSixteenths INTEGER NOT NULL CHECK(widthSixteenths BETWEEN 1 AND 256),
    heightSixteenths INTEGER NOT NULL CHECK(heightSixteenths BETWEEN 1 AND 256),
    FOREIGN KEY(roundKey) REFERENCES isolatedSpawnShapePlans(roundKey)
) STRICT;
CREATE TRIGGER isolated_shape_plan_fixed BEFORE UPDATE ON isolatedSpawnShapePlans
BEGIN SELECT RAISE(ABORT,'Isolated spawn shape plan is immutable'); END;
CREATE TRIGGER isolated_shape_plan_no_delete BEFORE DELETE ON isolatedSpawnShapePlans
BEGIN SELECT RAISE(ABORT,'Isolated spawn shape plan is immutable'); END;
CREATE TRIGGER isolated_shape_proof_fixed BEFORE UPDATE ON isolatedSpawnShapeProofs
BEGIN SELECT RAISE(ABORT,'Isolated spawn shape proof is immutable'); END;
CREATE TRIGGER isolated_shape_proof_no_delete BEFORE DELETE ON isolatedSpawnShapeProofs
BEGIN SELECT RAISE(ABORT,'Isolated spawn shape proof is immutable'); END;
PRAGMA user_version=12;
)sql";
}
