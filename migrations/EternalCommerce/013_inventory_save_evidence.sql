
ALTER TABLE native_custody_attempts ADD COLUMN saveObservation TEXT NOT NULL DEFAULT 'unknown'
    CHECK(saveObservation IN ('unknown','memory-applied'));
CREATE TABLE native_custody_save_reviews(
    reference TEXT PRIMARY KEY REFERENCES native_custody_attempts(reference),
    reviewer TEXT NOT NULL,
    requestId TEXT NOT NULL,
    decision TEXT NOT NULL CHECK(decision IN ('taken','not-taken')),
    evidenceRef TEXT NOT NULL CHECK(length(evidenceRef) BETWEEN 3 AND 128),
    reviewedAtMs INTEGER NOT NULL CHECK(reviewedAtMs>=0),
    UNIQUE(reviewer,requestId)
) STRICT;
CREATE TABLE native_parcel_save_reviews(
    deliveryId INTEGER NOT NULL REFERENCES delivery_requests(id),
    attempt INTEGER NOT NULL CHECK(attempt>0),
    reviewer TEXT NOT NULL,
    requestId TEXT NOT NULL,
    decision TEXT NOT NULL CHECK(decision IN ('delivered','not-delivered')),
    evidenceRef TEXT NOT NULL CHECK(length(evidenceRef) BETWEEN 3 AND 128),
    reviewedAtMs INTEGER NOT NULL CHECK(reviewedAtMs>=0),
    PRIMARY KEY(deliveryId,attempt),
    UNIQUE(reviewer,requestId)
) STRICT;
-- Historical in-memory success is not proof of a durable save. Keep it out of
-- the retry queue and require review of the original attempt after upgrade.
UPDATE delivery_requests
SET status='reconciling',lastError='Legacy inventory attempt lacks save evidence'
WHERE status IN ('pending','delivered') AND attemptCount>0 AND (
    ((source GLOB 'consignment:*' OR source GLOB 'custody-return:native:*') AND nbt GLOB 'bds-le1:*')
    OR (source GLOB 'market:*' AND nbt GLOB 'market-v1:*'));
PRAGMA user_version=13;
