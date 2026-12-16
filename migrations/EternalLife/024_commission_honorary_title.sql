
-- Preserve original permanent entitlements and equipped choices, expanding
-- the only accepted IDs by one independently proved commission title.
CREATE TABLE lifeHonoraryTitleEntitlementsV24(
    player TEXT NOT NULL REFERENCES profiles(player),
    title INTEGER NOT NULL CHECK(title IN (1,2,3)),
    unlockedAt INTEGER NOT NULL CHECK(unlockedAt BETWEEN 259200000 AND 253402271999999),
    PRIMARY KEY(player,title)
) STRICT;
CREATE TABLE lifeHonoraryTitleEquipmentV24(
    player TEXT PRIMARY KEY,
    title INTEGER NOT NULL CHECK(title IN (1,2,3)),
    FOREIGN KEY(player,title) REFERENCES lifeHonoraryTitleEntitlementsV24(player,title)
) STRICT;
INSERT INTO lifeHonoraryTitleEntitlementsV24(player,title,unlockedAt)
 SELECT player,title,unlockedAt FROM lifeHonoraryTitleEntitlements;
INSERT INTO lifeHonoraryTitleEquipmentV24(player,title)
 SELECT player,title FROM lifeHonoraryTitleEquipment;
DROP TABLE lifeHonoraryTitleEquipment;
DROP TRIGGER life_honorary_title_entitlement_fixed;
DROP TRIGGER life_honorary_title_entitlement_retained;
DROP TABLE lifeHonoraryTitleEntitlements;
ALTER TABLE lifeHonoraryTitleEntitlementsV24 RENAME TO lifeHonoraryTitleEntitlements;
ALTER TABLE lifeHonoraryTitleEquipmentV24 RENAME TO lifeHonoraryTitleEquipment;
CREATE TRIGGER life_honorary_title_entitlement_fixed BEFORE UPDATE ON lifeHonoraryTitleEntitlements
BEGIN SELECT RAISE(ABORT,'Life honorary title entitlement is immutable'); END;
CREATE TRIGGER life_honorary_title_entitlement_retained BEFORE DELETE ON lifeHonoraryTitleEntitlements
BEGIN SELECT RAISE(ABORT,'Life honorary title entitlement must be retained'); END;
CREATE INDEX commission_reward_claims_player_original ON commission_reward_claims(player,claimId);
PRAGMA user_version=24;
