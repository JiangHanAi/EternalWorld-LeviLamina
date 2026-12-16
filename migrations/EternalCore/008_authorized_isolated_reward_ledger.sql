
-- Native validation only: exact coin/reputation settlement for one prepared
-- original. Independent natural scope prevents duplication after a restore.
CREATE TABLE isolated_authorized_rewards(
    purpose INTEGER NOT NULL CHECK(purpose IN (1,2)),
    playerUuid TEXT NOT NULL REFERENCES players(uuid),
    scopeId TEXT NOT NULL CHECK(length(scopeId)=32),
    originId TEXT NOT NULL CHECK(length(originId)=32),
    authorizationId TEXT NOT NULL CHECK(length(authorizationId)=32),
    worldId TEXT NOT NULL CHECK(length(worldId)=32),
    definitionKey TEXT NOT NULL CHECK(length(definitionKey) BETWEEN 1 AND 64),
    definitionRevision INTEGER NOT NULL CHECK(definitionRevision>0),
    scopeStart INTEGER NOT NULL,
    scopeEnd INTEGER NOT NULL,
    coinMinor INTEGER NOT NULL CHECK(coinMinor BETWEEN 0 AND 1000000),
    reputation INTEGER NOT NULL CHECK(reputation BETWEEN 0 AND 10000),
    orderId TEXT NOT NULL UNIQUE CHECK(length(orderId)=32),
    transactionId TEXT NOT NULL UNIQUE REFERENCES transactions(transactionId),
    coinEntryId INTEGER UNIQUE REFERENCES entries(id),
    reputationEntryId INTEGER UNIQUE REFERENCES entries(id),
    completedAt INTEGER NOT NULL CHECK(completedAt>0),
    PRIMARY KEY(purpose,playerUuid,scopeId),
    UNIQUE(purpose,playerUuid,originId),
    UNIQUE(purpose,playerUuid,authorizationId),
    CHECK((purpose=1 AND scopeStart>0 AND scopeEnd>scopeStart) OR
          (purpose=2 AND scopeStart=0 AND scopeEnd=0)),
    CHECK((coinMinor=0)=(coinEntryId IS NULL)),
    CHECK((reputation=0)=(reputationEntryId IS NULL)),
    CHECK(coinMinor>0 OR reputation>0)
) STRICT;
CREATE INDEX isolated_authorized_rewards_policy ON isolated_authorized_rewards(
    purpose,worldId,definitionKey,definitionRevision,scopeStart,scopeEnd
);
CREATE TRIGGER isolated_authorized_rewards_fixed BEFORE UPDATE ON isolated_authorized_rewards
BEGIN SELECT RAISE(ABORT,'isolated reward proof is immutable'); END;
CREATE TRIGGER isolated_authorized_rewards_retained BEFORE DELETE ON isolated_authorized_rewards
BEGIN SELECT RAISE(ABORT,'isolated reward proof is retained'); END;
PRAGMA user_version=8;
