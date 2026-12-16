
-- Pin the original observation before a final independent Owner review
-- overwrites the delivery timestamp. Do not reinterpret legacy delivered rows.
CREATE TABLE native_checkin_material_saved_proofs(
    deliveryId INTEGER PRIMARY KEY REFERENCES native_checkin_materials(deliveryId),
    attempt INTEGER NOT NULL CHECK(attempt>0),
    observedAtMs INTEGER NOT NULL CHECK(observedAtMs>0),
    observation TEXT NOT NULL CHECK(observation IN ('memory','uncertain')),
    reviewedAtMs INTEGER NOT NULL CHECK(reviewedAtMs>=observedAtMs),
    proofDigest TEXT NOT NULL UNIQUE CHECK(length(proofDigest)=64 AND proofDigest NOT GLOB '*[^0-9a-f]*'),
    FOREIGN KEY(deliveryId,attempt) REFERENCES native_parcel_slot_plans(deliveryId,attempt),
    FOREIGN KEY(deliveryId,attempt) REFERENCES native_save_proof_bindings(deliveryId,attempt)
) STRICT;
CREATE TRIGGER native_checkin_material_saved_proof_fixed BEFORE UPDATE ON native_checkin_material_saved_proofs
BEGIN SELECT RAISE(ABORT,'check-in saved material proof is immutable'); END;
PRAGMA user_version=25;
