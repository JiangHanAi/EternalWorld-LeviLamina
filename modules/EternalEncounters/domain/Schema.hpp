#pragma once
#include <string_view>
namespace eternal::encounters::detail {
// Keep this embedded copy byte-identical to migrations/EternalEncounters/001_initial.sql.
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
}
