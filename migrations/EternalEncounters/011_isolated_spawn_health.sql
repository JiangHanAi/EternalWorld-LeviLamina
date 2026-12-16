CREATE TABLE isolatedSpawnHealthPlans(
    roundKey TEXT PRIMARY KEY REFERENCES isolatedSpawnAttempts(roundKey),
    worldKey TEXT NOT NULL CHECK(length(worldKey)=32),
    storagePath TEXT NOT NULL CHECK(length(storagePath) BETWEEN 1 AND 4096),
    initialHp INTEGER NOT NULL CHECK(initialHp>=1),
    maximumHp INTEGER NOT NULL CHECK(maximumHp BETWEEN initialHp AND 16777216)
) STRICT;
CREATE TABLE isolatedSpawnHealthProofs(
    roundKey TEXT PRIMARY KEY REFERENCES isolatedRoundWorlds(roundKey),
    worldKey TEXT NOT NULL CHECK(length(worldKey)=32),
    entityId INTEGER NOT NULL CHECK(entityId<>0),
    runtimeId TEXT NOT NULL CHECK(length(runtimeId)=16 AND runtimeId<>'0000000000000000'),
    verifiedAt INTEGER NOT NULL CHECK(verifiedAt>0),
    actualHp INTEGER NOT NULL CHECK(actualHp>=1),
    actualMaximum INTEGER NOT NULL CHECK(actualMaximum BETWEEN actualHp AND 16777216),
    FOREIGN KEY(roundKey) REFERENCES isolatedSpawnHealthPlans(roundKey),
    UNIQUE(worldKey,entityId)
) STRICT;
CREATE TRIGGER isolated_health_plan_fixed BEFORE UPDATE ON isolatedSpawnHealthPlans
BEGIN SELECT RAISE(ABORT,'Isolated spawn health plan is immutable'); END;
CREATE TRIGGER isolated_health_plan_no_delete BEFORE DELETE ON isolatedSpawnHealthPlans
BEGIN SELECT RAISE(ABORT,'Isolated spawn health plan is immutable'); END;
CREATE TRIGGER isolated_health_proof_fixed BEFORE UPDATE ON isolatedSpawnHealthProofs
BEGIN SELECT RAISE(ABORT,'Isolated spawn health proof is immutable'); END;
CREATE TRIGGER isolated_health_proof_no_delete BEFORE DELETE ON isolatedSpawnHealthProofs
BEGIN SELECT RAISE(ABORT,'Isolated spawn health proof is immutable'); END;
PRAGMA user_version=11;
