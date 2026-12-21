
-- Closure is a proof snapshot, not a reward trigger. No legacy row is adopted.
CREATE TABLE checkinOrdinaryFinalizations(
    player TEXT NOT NULL,
    day INTEGER NOT NULL,
    claimReceipt TEXT NOT NULL UNIQUE REFERENCES checkinClaims(receipt),
    coreReceipt TEXT NOT NULL UNIQUE REFERENCES checkinCoreLedger(coreReceipt),
    xpAttempt TEXT NOT NULL UNIQUE REFERENCES nativeCheckinXpReviews(attemptId),
    materialId INTEGER UNIQUE,
    materialAttempt INTEGER,
    materialSlot INTEGER,
    materialBeforeHash TEXT,
    materialAfterHash TEXT,
    materialProofHash TEXT UNIQUE,
    materialReviewedAt INTEGER,
    finalizedAt INTEGER NOT NULL CHECK(finalizedAt>0),
    PRIMARY KEY(player,day),
    FOREIGN KEY(player,day) REFERENCES checkinCoreLedger(player,day),
    CHECK((materialId IS NULL AND materialAttempt IS NULL AND materialSlot IS NULL AND
           materialBeforeHash IS NULL AND materialAfterHash IS NULL AND materialProofHash IS NULL AND
           materialReviewedAt IS NULL) OR
          (materialId IS NOT NULL AND materialId>0 AND materialAttempt IS NOT NULL AND materialAttempt>0 AND
           materialSlot IS NOT NULL AND materialSlot BETWEEN 0 AND 35 AND
           materialBeforeHash IS NOT NULL AND length(materialBeforeHash)=64 AND materialAfterHash IS NOT NULL AND
           length(materialAfterHash)=64 AND materialBeforeHash<>materialAfterHash AND
           materialProofHash IS NOT NULL AND length(materialProofHash)=64 AND
           materialReviewedAt IS NOT NULL AND materialReviewedAt BETWEEN 1 AND finalizedAt))
) STRICT;
CREATE TRIGGER ordinary_finalization_fixed BEFORE UPDATE ON checkinOrdinaryFinalizations
BEGIN SELECT RAISE(ABORT,'ordinary check-in finalization is immutable'); END;
CREATE INDEX checkin_settled_player_day ON checkins(player,day) WHERE settledAt IS NOT NULL;
-- Finalizations point to this exact independent XP audit. Do not permit
-- any later edit or deletion of the audit behind an already issued receipt.
CREATE TRIGGER native_checkin_xp_review_fixed BEFORE UPDATE ON nativeCheckinXpReviews
BEGIN SELECT RAISE(ABORT,'native check-in XP review is immutable'); END;
CREATE TRIGGER native_checkin_xp_review_retained BEFORE DELETE ON nativeCheckinXpReviews
BEGIN SELECT RAISE(ABORT,'native check-in XP review must be retained'); END;
PRAGMA user_version=14;
