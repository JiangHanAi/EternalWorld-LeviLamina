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
