
-- This is a one-time native execution permit, not an XP or currency receipt.
CREATE TABLE isolated_commission_xp_permits(
    playerUuid TEXT NOT NULL REFERENCES players(uuid),
    scopeId TEXT NOT NULL CHECK(length(scopeId)=32),
    originId TEXT NOT NULL CHECK(length(originId)=32),
    authorizationId TEXT NOT NULL CHECK(length(authorizationId)=32),
    worldId TEXT NOT NULL CHECK(length(worldId)=32),
    definitionKey TEXT NOT NULL CHECK(length(definitionKey) BETWEEN 1 AND 64),
    definitionRevision INTEGER NOT NULL CHECK(definitionRevision>0),
    scopeStart INTEGER NOT NULL CHECK(scopeStart>0),
    scopeEnd INTEGER NOT NULL CHECK(scopeEnd>scopeStart),
    xpAmount INTEGER NOT NULL CHECK(xpAmount BETWEEN 1 AND 1000000),
    beforeXp INTEGER NOT NULL CHECK(beforeXp BETWEEN 0 AND 1000000000),
    coinMinor INTEGER NOT NULL CHECK(coinMinor BETWEEN 0 AND 1000000),
    reputation INTEGER NOT NULL CHECK(reputation BETWEEN 0 AND 10000),
    currencyTx TEXT UNIQUE REFERENCES isolated_authorized_rewards(transactionId),
    permitId TEXT NOT NULL UNIQUE CHECK(length(permitId)=32),
    issuedAt INTEGER NOT NULL CHECK(issuedAt>=scopeStart),
    expiresAt INTEGER NOT NULL CHECK(expiresAt>issuedAt AND expiresAt<=scopeEnd AND expiresAt-issuedAt<=15000),
    seal TEXT NOT NULL UNIQUE CHECK(length(seal)=64 AND seal NOT GLOB '*[^0-9a-f]*'),
    PRIMARY KEY(playerUuid,scopeId),
    UNIQUE(playerUuid,originId),
    UNIQUE(playerUuid,authorizationId),
    CHECK((coinMinor=0 AND reputation=0)=(currencyTx IS NULL))
) STRICT;
CREATE INDEX isolated_commission_xp_permit_budget ON isolated_commission_xp_permits(worldId,definitionKey,scopeStart);
CREATE TRIGGER isolated_commission_xp_permit_immutable BEFORE UPDATE ON isolated_commission_xp_permits
BEGIN SELECT RAISE(ABORT,'commission XP permit is immutable'); END;
CREATE TRIGGER isolated_commission_xp_permit_retained BEFORE DELETE ON isolated_commission_xp_permits
BEGIN SELECT RAISE(ABORT,'commission XP permit must be retained'); END;
PRAGMA user_version=9;
