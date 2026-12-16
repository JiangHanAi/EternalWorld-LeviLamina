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
