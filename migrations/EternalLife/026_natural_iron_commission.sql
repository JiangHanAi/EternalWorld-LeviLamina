-- The same world coordinate cannot be reborn as a second original,
-- even after an operator restores a save with the same identity.
CREATE TABLE commission_iron_originals(
 world TEXT NOT NULL CHECK(length(world)=32),
 x INTEGER NOT NULL CHECK(x BETWEEN -30000000 AND 30000000),
 y INTEGER NOT NULL CHECK(y BETWEEN -2048 AND 2047),
 z INTEGER NOT NULL CHECK(z BETWEEN -30000000 AND 30000000),
 player TEXT NOT NULL REFERENCES profiles(player),
 observedAt INTEGER NOT NULL CHECK(observedAt BETWEEN 259200000 AND 253402271999999),
 oreKind INTEGER NOT NULL CHECK(oreKind IN (1,2)),
 PRIMARY KEY(world,x,y,z),
 UNIQUE(world,x,y,z,player)
) STRICT;
CREATE TABLE commission_iron_proofs(
 world TEXT NOT NULL,player TEXT NOT NULL,key TEXT NOT NULL,period INTEGER NOT NULL,startsAt INTEGER NOT NULL,
 x INTEGER NOT NULL,y INTEGER NOT NULL,z INTEGER NOT NULL,
 PRIMARY KEY(world,player,key,period,startsAt,x,y,z),
 FOREIGN KEY(world,x,y,z,player) REFERENCES commission_iron_originals(world,x,y,z,player),
 FOREIGN KEY(world,player,key,period,startsAt) REFERENCES commission_runs(world,player,key,period,startsAt)
) STRICT;
CREATE TRIGGER commission_iron_original_fixed BEFORE UPDATE ON commission_iron_originals
BEGIN SELECT RAISE(ABORT,'natural iron original is immutable'); END;
CREATE TRIGGER commission_iron_original_retained BEFORE DELETE ON commission_iron_originals
BEGIN SELECT RAISE(ABORT,'natural iron original must be retained'); END;
CREATE TRIGGER commission_iron_proof_fixed BEFORE UPDATE ON commission_iron_proofs
BEGIN SELECT RAISE(ABORT,'natural iron run evidence is immutable'); END;
CREATE TRIGGER commission_iron_proof_retained BEFORE DELETE ON commission_iron_proofs
BEGIN SELECT RAISE(ABORT,'natural iron run evidence must be retained'); END;
PRAGMA user_version=26;
