
-- A single original-order journal admits either paid recovery or rejected
-- closure, never both. Preexisting rows continue to mean paid recovery.
ALTER TABLE system_market_recoveries ADD COLUMN rejectedReason TEXT
    CHECK(rejectedReason IS NULL OR
          (rejectedReason IN ('denied','limit','not-found','insufficient-funds')
           AND recoveredAtMs IS NULL AND parcelId IS NULL));
ALTER TABLE system_market_recoveries ADD COLUMN rejectedClosedAtMs INTEGER
    CHECK(rejectedClosedAtMs IS NULL OR
          (rejectedReason IS NOT NULL AND approvedAtMs IS NOT NULL AND rejectedClosedAtMs>=approvedAtMs));
PRAGMA user_version=17;
