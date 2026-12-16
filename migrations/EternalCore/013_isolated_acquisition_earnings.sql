-- Canonical single-stack isolated acquisition credit; source IDs do not alias one another by order restore.
CREATE TABLE isolated_acquisition_earnings(
    legacyKey TEXT PRIMARY KEY CHECK(length(legacyKey)=32),
    quote TEXT NOT NULL UNIQUE CHECK(length(quote)=32),
    custody TEXT NOT NULL UNIQUE CHECK(length(custody)=32),
    approval TEXT NOT NULL UNIQUE CHECK(length(approval)=32),
    playerUuid TEXT NOT NULL REFERENCES players(uuid),
    attempt TEXT NOT NULL UNIQUE CHECK(length(attempt)=32),
    transactionId TEXT NOT NULL UNIQUE REFERENCES transactions(transactionId),
    entryId INTEGER NOT NULL UNIQUE REFERENCES entries(id),
    stagedAt INTEGER NOT NULL CHECK(stagedAt>0),
    completedAt INTEGER NOT NULL CHECK(completedAt>=stagedAt)
) STRICT;
CREATE INDEX acquisition_legacy_original ON transactions(idempotencyKey)
WHERE moduleId='commerce' AND operation='adjust_asset';
CREATE TRIGGER isolated_acquisition_earnings_fixed BEFORE UPDATE ON isolated_acquisition_earnings
BEGIN SELECT RAISE(ABORT,'acquisition Core receipt is immutable'); END;
CREATE TRIGGER isolated_acquisition_earnings_retained BEFORE DELETE ON isolated_acquisition_earnings
BEGIN SELECT RAISE(ABORT,'acquisition Core receipt is retained'); END;
PRAGMA user_version=13;
