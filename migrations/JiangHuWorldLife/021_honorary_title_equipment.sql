
-- Proof-backed Life honorary titles only; no asset or native XP writes.
CREATE TABLE lifeHonoraryTitleEntitlements(
    player TEXT NOT NULL REFERENCES profiles(player),
    title INTEGER NOT NULL CHECK(title IN (1,2)),
    unlockedAt INTEGER NOT NULL CHECK(unlockedAt BETWEEN 259200000 AND 253402271999999),
    PRIMARY KEY(player,title)
) STRICT;
CREATE TABLE lifeHonoraryTitleEquipment(
    player TEXT PRIMARY KEY,
    title INTEGER NOT NULL CHECK(title IN (1,2)),
    FOREIGN KEY(player,title) REFERENCES lifeHonoraryTitleEntitlements(player,title)
) STRICT;
CREATE TRIGGER life_honorary_title_entitlement_fixed BEFORE UPDATE ON lifeHonoraryTitleEntitlements
BEGIN SELECT RAISE(ABORT,'Life honorary title entitlement is immutable'); END;
CREATE TRIGGER life_honorary_title_entitlement_retained BEFORE DELETE ON lifeHonoraryTitleEntitlements
BEGIN SELECT RAISE(ABORT,'Life honorary title entitlement must be retained'); END;
PRAGMA user_version=21;
