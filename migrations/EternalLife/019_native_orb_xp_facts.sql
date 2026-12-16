
-- Distinct progress evidence: persistent engine orb, in one verified world.
CREATE TABLE nativeOrbXpFacts(
    world TEXT NOT NULL CHECK(length(world)=32 AND world NOT GLOB '*[^0-9a-f]*'),
    orb TEXT NOT NULL CHECK(length(orb)=16 AND orb NOT GLOB '*[^0-9a-f]*'),
    player TEXT NOT NULL REFERENCES profiles(player),
    points INTEGER NOT NULL CHECK(points BETWEEN 1 AND 1000000),
    observedAt INTEGER NOT NULL CHECK(observedAt BETWEEN 259200000 AND 253402271999999),
    PRIMARY KEY(world,orb)
) STRICT;
CREATE TRIGGER native_orb_xp_fixed BEFORE UPDATE ON nativeOrbXpFacts
BEGIN SELECT RAISE(ABORT,'native XP fact is immutable'); END;
CREATE TRIGGER native_orb_xp_retained BEFORE DELETE ON nativeOrbXpFacts
BEGIN SELECT RAISE(ABORT,'native XP fact must be retained'); END;
PRAGMA user_version=19;
