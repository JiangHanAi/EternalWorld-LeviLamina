
-- Rebuild to allow a real XP-only claim without a manufactured currency row.
-- Preserve all legacy attempts and audit evidence, including pending unknowns.
CREATE TABLE nativeCommissionXpV2(
    attemptId TEXT PRIMARY KEY CHECK(length(attemptId)=32),
    claimId TEXT NOT NULL UNIQUE REFERENCES commission_reward_claims(claimId),
    world TEXT NOT NULL CHECK(length(world)=32),
    player TEXT NOT NULL CHECK(length(player)=32),
    version INTEGER NOT NULL CHECK(version>0),
    coreOrder TEXT CHECK(length(coreOrder)=32),
    coreReceipt TEXT UNIQUE REFERENCES commission_reward_core_receipts(receiptId),
    xp INTEGER NOT NULL CHECK(xp BETWEEN 1 AND 1000000),
    beforeXp INTEGER NOT NULL CHECK(beforeXp BETWEEN 0 AND 1000000000),
    startedAt INTEGER NOT NULL CHECK(startedAt>0),
    exactLiveAt INTEGER CHECK(exactLiveAt>=startedAt),
    protocol INTEGER NOT NULL CHECK(protocol IN (1,2)),
    permitId TEXT UNIQUE CHECK(length(permitId)=32 AND permitId NOT GLOB '*[^0-9a-f]*'
                               AND permitId<>'00000000000000000000000000000000'),
    permitIssuedAt INTEGER,
    permitExpiresAt INTEGER,
    CHECK((coreOrder IS NULL)=(coreReceipt IS NULL)),
    CHECK(protocol=2 OR (coreReceipt IS NOT NULL AND permitId IS NULL)),
    CHECK((permitId IS NULL AND permitIssuedAt IS NULL AND permitExpiresAt IS NULL AND
           (protocol=1 OR exactLiveAt IS NULL)) OR
          (protocol=2 AND permitId IS NOT NULL AND permitIssuedAt IS NOT NULL AND
           permitExpiresAt IS NOT NULL AND permitIssuedAt>=startedAt AND permitExpiresAt>permitIssuedAt AND
           (exactLiveAt IS NULL OR exactLiveAt BETWEEN permitIssuedAt AND permitExpiresAt)))
) STRICT;
CREATE TABLE nativeCommissionXpReviewsV2(
    attemptId TEXT PRIMARY KEY REFERENCES nativeCommissionXpV2(attemptId),
    reviewer TEXT NOT NULL CHECK(length(reviewer)=32),
    traceHash TEXT NOT NULL UNIQUE CHECK(length(traceHash)=64),
    reloadHash TEXT NOT NULL UNIQUE CHECK(length(reloadHash)=64),
    reviewedAt INTEGER NOT NULL CHECK(reviewedAt>0),
    CHECK(traceHash<>reloadHash)
) STRICT;
INSERT INTO nativeCommissionXpV2
 SELECT attemptId,claimId,world,player,version,coreOrder,coreReceipt,xp,beforeXp,startedAt,exactLiveAt,
       1,NULL,NULL,NULL FROM nativeCommissionXp;
INSERT INTO nativeCommissionXpReviewsV2 SELECT * FROM nativeCommissionXpReviews;
DROP TRIGGER native_commission_xp_review_fixed;
DROP TRIGGER native_commission_xp_review_retained;
DROP TRIGGER native_commission_xp_pinned;
DROP TRIGGER native_commission_xp_retained;
DROP TABLE nativeCommissionXpReviews;
DROP TABLE nativeCommissionXp;
ALTER TABLE nativeCommissionXpV2 RENAME TO nativeCommissionXp;
ALTER TABLE nativeCommissionXpReviewsV2 RENAME TO nativeCommissionXpReviews;

CREATE TRIGGER native_commission_xp_permit_only BEFORE INSERT ON nativeCommissionXp
WHEN NEW.protocol<>2 OR NEW.permitId IS NOT NULL OR NEW.exactLiveAt IS NOT NULL
BEGIN SELECT RAISE(ABORT,'new commission XP intent must precede Core admission'); END;
CREATE TRIGGER native_commission_xp_pinned BEFORE UPDATE ON nativeCommissionXp
WHEN NEW.attemptId<>OLD.attemptId OR NEW.claimId<>OLD.claimId OR NEW.world<>OLD.world OR
     NEW.player<>OLD.player OR NEW.version<>OLD.version OR NEW.coreOrder IS NOT OLD.coreOrder OR
     NEW.coreReceipt IS NOT OLD.coreReceipt OR NEW.xp<>OLD.xp OR NEW.beforeXp<>OLD.beforeXp OR
     NEW.startedAt<>OLD.startedAt OR NEW.protocol<>OLD.protocol OR OLD.protocol<>2 OR
     (OLD.permitId IS NOT NULL AND (NEW.permitId IS NOT OLD.permitId OR
       NEW.permitIssuedAt IS NOT OLD.permitIssuedAt OR NEW.permitExpiresAt IS NOT OLD.permitExpiresAt)) OR
     (OLD.exactLiveAt IS NOT NULL AND NEW.exactLiveAt IS NOT OLD.exactLiveAt) OR
     (OLD.permitId IS NULL AND NEW.exactLiveAt IS NOT NULL)
BEGIN SELECT RAISE(ABORT,'commission XP intent and permit are immutable'); END;
CREATE TRIGGER native_commission_xp_retained BEFORE DELETE ON nativeCommissionXp
BEGIN SELECT RAISE(ABORT,'native commission XP attempt must be retained'); END;
CREATE TRIGGER native_commission_xp_review_fixed BEFORE UPDATE ON nativeCommissionXpReviews
BEGIN SELECT RAISE(ABORT,'native commission XP review is immutable'); END;
CREATE TRIGGER native_commission_xp_review_retained BEFORE DELETE ON nativeCommissionXpReviews
BEGIN SELECT RAISE(ABORT,'native commission XP review must be retained'); END;

-- Block new permits for natural cycles that could have previously run the
-- pre-permit engine path, even if an independent restore lost that old row.
CREATE TABLE commissionXpPermitActivation(
    singleton INTEGER PRIMARY KEY CHECK(singleton=1),
    activatedAt INTEGER NOT NULL CHECK(activatedAt BETWEEN 259200000 AND 253402271999999)
) STRICT;
INSERT INTO commissionXpPermitActivation VALUES(1,CAST(unixepoch('subsec')*1000 AS INTEGER));
CREATE TRIGGER commission_xp_activation_fixed BEFORE UPDATE ON commissionXpPermitActivation
BEGIN SELECT RAISE(ABORT,'commission XP activation is immutable'); END;
CREATE TRIGGER commission_xp_activation_retained BEFORE DELETE ON commissionXpPermitActivation
BEGIN SELECT RAISE(ABORT,'commission XP activation must be retained'); END;
PRAGMA user_version=17;
