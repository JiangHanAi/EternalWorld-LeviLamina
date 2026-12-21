-- A historical source never aliases an ordinary day's check-in or a free parcel.
CREATE TABLE native_makeup_materials(
    player TEXT NOT NULL,missed INTEGER NOT NULL CHECK(missed>=0),world TEXT NOT NULL,
    reservation TEXT NOT NULL UNIQUE,feeOrder TEXT NOT NULL UNIQUE,feeReceipt TEXT NOT NULL UNIQUE,
    charged INTEGER NOT NULL CHECK(charged>missed AND charged-missed<=7),
    feeAt INTEGER NOT NULL CHECK(feeAt>0),frozenAt INTEGER NOT NULL CHECK(frozenAt>=feeAt),
    code INTEGER NOT NULL CHECK(code BETWEEN 1 AND 9),quantity INTEGER NOT NULL CHECK(quantity BETWEEN 1 AND 16),
    seal TEXT NOT NULL UNIQUE CHECK(length(seal)=64),
    deliveryId INTEGER NOT NULL UNIQUE REFERENCES delivery_requests(id),
    PRIMARY KEY(player,missed)
) STRICT;
CREATE TABLE native_makeup_material_attempts(
    deliveryId INTEGER PRIMARY KEY REFERENCES native_makeup_materials(deliveryId),
    attempt INTEGER NOT NULL CHECK(attempt=1),
    admission TEXT NOT NULL UNIQUE CHECK(length(admission)=32 AND admission NOT GLOB '*[^0-9a-f]*'),
    admittedAt INTEGER NOT NULL CHECK(admittedAt>0),
    FOREIGN KEY(deliveryId,attempt) REFERENCES native_parcel_slot_plans(deliveryId,attempt)
) STRICT;
CREATE TABLE native_makeup_material_saved(
    deliveryId INTEGER PRIMARY KEY REFERENCES native_makeup_material_attempts(deliveryId),
    attempt INTEGER NOT NULL CHECK(attempt=1),
    observedAt INTEGER NOT NULL CHECK(observedAt>0),
    observation TEXT NOT NULL CHECK(observation IN ('memory','uncertain')),
    reviewedAt INTEGER NOT NULL CHECK(reviewedAt>=observedAt),
    seal TEXT NOT NULL UNIQUE CHECK(length(seal)=64),
    FOREIGN KEY(deliveryId,attempt) REFERENCES native_save_proof_bindings(deliveryId,attempt)
) STRICT;
CREATE TRIGGER native_makeup_material_fixed BEFORE UPDATE ON native_makeup_materials
BEGIN SELECT RAISE(ABORT,'historical makeup frozen parcel is immutable'); END;
CREATE TRIGGER native_makeup_material_retained BEFORE DELETE ON native_makeup_materials
BEGIN SELECT RAISE(ABORT,'historical makeup frozen parcel is retained'); END;
CREATE TRIGGER native_makeup_material_attempt_fixed BEFORE UPDATE ON native_makeup_material_attempts
BEGIN SELECT RAISE(ABORT,'historical makeup original handoff is immutable'); END;
CREATE TRIGGER native_makeup_material_attempt_retained BEFORE DELETE ON native_makeup_material_attempts
BEGIN SELECT RAISE(ABORT,'historical makeup original handoff is retained'); END;
CREATE TRIGGER native_makeup_material_saved_fixed BEFORE UPDATE ON native_makeup_material_saved
BEGIN SELECT RAISE(ABORT,'historical makeup saved evidence is immutable'); END;
CREATE TRIGGER native_makeup_material_saved_retained BEFORE DELETE ON native_makeup_material_saved
BEGIN SELECT RAISE(ABORT,'historical makeup saved evidence is retained'); END;
CREATE TRIGGER native_makeup_material_content_fixed BEFORE UPDATE OF playerUuid,item,nbt,source,createdAtMs ON delivery_requests
WHEN EXISTS(SELECT 1 FROM native_makeup_materials WHERE deliveryId=OLD.id)
BEGIN SELECT RAISE(ABORT,'historical makeup parcel payload is immutable'); END;
PRAGMA user_version=31;
