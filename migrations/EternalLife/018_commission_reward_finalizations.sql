
-- No wallet or XP writes. Exactly one private closure for an already
-- proved original; absent award legs have no synthetic evidence.
CREATE TABLE commission_reward_finalizations(
 claimId TEXT PRIMARY KEY REFERENCES commission_reward_claims(claimId),
 closeId TEXT NOT NULL UNIQUE CHECK(length(closeId)=32 AND closeId NOT GLOB '*[^0-9a-f]*'),
 walletScope TEXT CHECK(length(walletScope)=32),
 walletOrder TEXT UNIQUE REFERENCES commission_reward_core_receipts(orderId),
 walletReceipt TEXT UNIQUE REFERENCES commission_reward_core_receipts(receiptId),
 walletAt INTEGER,
 xpAttempt TEXT UNIQUE REFERENCES nativeCommissionXpReviews(attemptId),
 xpProtocol INTEGER,
 xpPermit TEXT UNIQUE CHECK(length(xpPermit)=32),
 xpTraceHash TEXT CHECK(length(xpTraceHash)=64),
 xpReloadHash TEXT CHECK(length(xpReloadHash)=64),
 xpReviewedAt INTEGER,
 finalizedAt INTEGER NOT NULL CHECK(finalizedAt>0),
 CHECK(walletReceipt IS NOT NULL OR xpAttempt IS NOT NULL),
 CHECK((walletScope IS NULL AND walletOrder IS NULL AND walletReceipt IS NULL AND walletAt IS NULL) OR
       (walletScope IS NOT NULL AND walletOrder IS NOT NULL AND walletReceipt IS NOT NULL AND walletAt IS NOT NULL
        AND walletAt BETWEEN 1 AND finalizedAt)),
 CHECK((xpAttempt IS NULL AND xpProtocol IS NULL AND xpPermit IS NULL AND xpTraceHash IS NULL
        AND xpReloadHash IS NULL AND xpReviewedAt IS NULL) OR
       (xpAttempt IS NOT NULL AND xpProtocol IS NOT NULL AND
        ((xpProtocol=1 AND xpPermit IS NULL AND walletReceipt IS NOT NULL) OR
         (xpProtocol=2 AND xpPermit IS NOT NULL)) AND
        xpTraceHash IS NOT NULL AND xpReloadHash IS NOT NULL AND xpTraceHash<>xpReloadHash AND
        xpReviewedAt IS NOT NULL AND xpReviewedAt BETWEEN 1 AND finalizedAt))
) STRICT;
CREATE TRIGGER commission_reward_finalization_fixed BEFORE UPDATE ON commission_reward_finalizations
BEGIN SELECT RAISE(ABORT,'commission reward finalization is immutable'); END;
CREATE TRIGGER commission_reward_finalization_retained BEFORE DELETE ON commission_reward_finalizations
BEGIN SELECT RAISE(ABORT,'commission reward finalization must be retained'); END;
PRAGMA user_version=18;
