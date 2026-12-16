CREATE TABLE isolatedSpawnShapePlans(
    roundKey TEXT PRIMARY KEY REFERENCES isolatedSpawnHealthPlans(roundKey),
    widthSixteenths INTEGER NOT NULL CHECK(widthSixteenths BETWEEN 1 AND 256),
    heightSixteenths INTEGER NOT NULL CHECK(heightSixteenths BETWEEN 1 AND 256)
) STRICT;
CREATE TABLE isolatedSpawnShapeProofs(
    roundKey TEXT PRIMARY KEY REFERENCES isolatedSpawnHealthProofs(roundKey),
    widthSixteenths INTEGER NOT NULL CHECK(widthSixteenths BETWEEN 1 AND 256),
    heightSixteenths INTEGER NOT NULL CHECK(heightSixteenths BETWEEN 1 AND 256),
    FOREIGN KEY(roundKey) REFERENCES isolatedSpawnShapePlans(roundKey)
) STRICT;
CREATE TRIGGER isolated_shape_plan_fixed BEFORE UPDATE ON isolatedSpawnShapePlans
BEGIN SELECT RAISE(ABORT,'Isolated spawn shape plan is immutable'); END;
CREATE TRIGGER isolated_shape_plan_no_delete BEFORE DELETE ON isolatedSpawnShapePlans
BEGIN SELECT RAISE(ABORT,'Isolated spawn shape plan is immutable'); END;
CREATE TRIGGER isolated_shape_proof_fixed BEFORE UPDATE ON isolatedSpawnShapeProofs
BEGIN SELECT RAISE(ABORT,'Isolated spawn shape proof is immutable'); END;
CREATE TRIGGER isolated_shape_proof_no_delete BEFORE DELETE ON isolatedSpawnShapeProofs
BEGIN SELECT RAISE(ABORT,'Isolated spawn shape proof is immutable'); END;
PRAGMA user_version=12;
