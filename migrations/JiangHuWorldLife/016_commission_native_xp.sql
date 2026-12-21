
-- Distinct from ordinary check-in. A claim admits exactly one engine write.
-- XP-only contracts remain pending; there is no fabricated zero ledger order.
CREATE TABLE nativeCommissionXp(
    attemptId TEXT PRIMARY KEY CHECK(length(attemptId)=32),
    claimId TEXT NOT NULL UNIQUE REFERENCES commission_reward_claims(claimId),
    world TEXT NOT NULL CHECK(length(world)=32),
    player TEXT NOT NULL CHECK(length(player)=32),
    version INTEGER NOT NULL CHECK(version>0),
    coreOrder TEXT NOT NULL CHECK(length(coreOrder)=32),
    coreReceipt TEXT NOT NULL UNIQUE REFERENCES commission_reward_core_receipts(receiptId),
    xp INTEGER NOT NULL CHECK(xp BETWEEN 1 AND 1000000),
    beforeXp INTEGER NOT NULL CHECK(beforeXp BETWEEN 0 AND 1000000000),
    startedAt INTEGER NOT NULL CHECK(startedAt>0),
    exactLiveAt INTEGER CHECK(exactLiveAt>=startedAt)
) STRICT;
CREATE TRIGGER native_commission_xp_pinned BEFORE UPDATE ON nativeCommissionXp
WHEN NEW.attemptId<>OLD.attemptId OR NEW.claimId<>OLD.claimId OR NEW.world<>OLD.world OR
     NEW.player<>OLD.player OR NEW.version<>OLD.version OR NEW.coreOrder IS NOT OLD.coreOrder OR
     NEW.coreReceipt IS NOT OLD.coreReceipt OR NEW.xp<>OLD.xp OR NEW.beforeXp<>OLD.beforeXp OR
     NEW.startedAt<>OLD.startedAt OR OLD.exactLiveAt IS NOT NULL
BEGIN SELECT RAISE(ABORT,'native commission XP attempt is immutable'); END;
CREATE TABLE nativeCommissionXpReviews(
    attemptId TEXT PRIMARY KEY REFERENCES nativeCommissionXp(attemptId),
    reviewer TEXT NOT NULL CHECK(length(reviewer)=32),
    traceHash TEXT NOT NULL UNIQUE CHECK(length(traceHash)=64),
    reloadHash TEXT NOT NULL UNIQUE CHECK(length(reloadHash)=64),
    reviewedAt INTEGER NOT NULL CHECK(reviewedAt>0),
    CHECK(traceHash<>reloadHash)
) STRICT;
CREATE TRIGGER native_commission_xp_retained BEFORE DELETE ON nativeCommissionXp
BEGIN SELECT RAISE(ABORT,'native commission XP attempt must be retained'); END;
CREATE TRIGGER native_commission_xp_review_fixed BEFORE UPDATE ON nativeCommissionXpReviews
BEGIN SELECT RAISE(ABORT,'native commission XP review is immutable'); END;
CREATE TRIGGER native_commission_xp_review_retained BEFORE DELETE ON nativeCommissionXpReviews
BEGIN SELECT RAISE(ABORT,'native commission XP review must be retained'); END;
PRAGMA user_version=16;
