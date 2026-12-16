
-- Link the original Commerce parcel; this is not a delivered flag.
CREATE TABLE checkinMaterialRoutes(
    player TEXT NOT NULL,
    day INTEGER NOT NULL,
    originalId INTEGER NOT NULL UNIQUE CHECK(originalId>0),
    PRIMARY KEY(player,day),
    FOREIGN KEY(player,day) REFERENCES checkinCoreLedger(player,day)
) STRICT;
CREATE TRIGGER checkin_material_original_fixed BEFORE UPDATE ON checkinMaterialRoutes
BEGIN SELECT RAISE(ABORT,'check-in parcel origin is immutable'); END;
PRAGMA user_version=13;
