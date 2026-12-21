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
