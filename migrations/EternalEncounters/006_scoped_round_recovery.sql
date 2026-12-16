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
