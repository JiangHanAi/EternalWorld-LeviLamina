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
