
-- New reviews bind a real external evidence reference once, to exactly one
-- native attempt. Do not backfill or reinterpret historical Owner decisions.
CREATE TABLE native_save_proof_bindings(
    evidenceRef TEXT PRIMARY KEY COLLATE NOCASE
        CHECK(length(evidenceRef) BETWEEN 3 AND 128),
    intakeReference TEXT UNIQUE REFERENCES native_custody_save_reviews(reference)
        DEFERRABLE INITIALLY DEFERRED,
    deliveryId INTEGER,
    attempt INTEGER,
    attemptHash TEXT NOT NULL CHECK(length(attemptHash)=64 AND attemptHash NOT GLOB '*[^0-9a-f]*'),
    CHECK((intakeReference IS NOT NULL AND deliveryId IS NULL AND attempt IS NULL)
          OR (intakeReference IS NULL AND deliveryId IS NOT NULL AND attempt IS NOT NULL AND attempt>0)),
    UNIQUE(deliveryId,attempt),
    FOREIGN KEY(deliveryId,attempt) REFERENCES native_parcel_save_reviews(deliveryId,attempt)
        DEFERRABLE INITIALLY DEFERRED
) STRICT;
-- Historical references may already be reused; non-unique indexes preserve
-- those rows but prohibit issuing a new binding with any of those references.
CREATE INDEX custody_save_reviews_evidence ON native_custody_save_reviews(evidenceRef COLLATE NOCASE);
CREATE INDEX parcel_save_reviews_evidence ON native_parcel_save_reviews(evidenceRef COLLATE NOCASE);
PRAGMA user_version=15;
