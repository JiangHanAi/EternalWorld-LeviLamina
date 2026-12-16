
-- Journals the only native attempt for an exact ordinary claim. No retry on
-- a crash, unknown outcome, matching live balance, or recopy of either store.
CREATE TABLE nativeCheckinXp(
    attemptId TEXT PRIMARY KEY CHECK(length(attemptId)=32),
    player TEXT NOT NULL,
    day INTEGER NOT NULL,
    world TEXT NOT NULL CHECK(length(world)=32),
    claimReceipt TEXT NOT NULL UNIQUE REFERENCES checkinClaims(receipt),
    coreReceipt TEXT NOT NULL UNIQUE REFERENCES checkinCoreLedger(coreReceipt),
    xp INTEGER NOT NULL CHECK(xp BETWEEN 60 AND 120),
    beforeXp INTEGER NOT NULL CHECK(beforeXp BETWEEN 0 AND 1000000000),
    startedAt INTEGER NOT NULL CHECK(startedAt>0),
    exactLiveAt INTEGER CHECK(exactLiveAt>=startedAt),
    UNIQUE(player,day),
    FOREIGN KEY(player,day) REFERENCES checkinCoreLedger(player,day)
) STRICT;
CREATE TRIGGER native_checkin_xp_pinned BEFORE UPDATE ON nativeCheckinXp
WHEN NEW.attemptId<>OLD.attemptId OR NEW.player<>OLD.player OR NEW.day<>OLD.day OR
     NEW.world<>OLD.world OR NEW.claimReceipt<>OLD.claimReceipt OR NEW.coreReceipt<>OLD.coreReceipt OR
     NEW.xp<>OLD.xp OR NEW.beforeXp<>OLD.beforeXp OR NEW.startedAt<>OLD.startedAt OR OLD.exactLiveAt IS NOT NULL
BEGIN SELECT RAISE(ABORT,'native check-in XP attempt is immutable'); END;
CREATE TABLE nativeCheckinXpReviews(
    attemptId TEXT PRIMARY KEY REFERENCES nativeCheckinXp(attemptId),
    reviewer TEXT NOT NULL CHECK(length(reviewer)=32),
    traceHash TEXT NOT NULL UNIQUE CHECK(length(traceHash)=64),
    reloadHash TEXT NOT NULL UNIQUE CHECK(length(reloadHash)=64),
    reviewedAt INTEGER NOT NULL CHECK(reviewedAt>0),
    CHECK(traceHash<>reloadHash)
) STRICT;
PRAGMA user_version=12;
