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
