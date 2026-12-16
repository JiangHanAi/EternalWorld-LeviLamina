
-- Owner approves an exact immutable liquidation assessment, not a debit or reward.
CREATE TABLE makeup_economy_reviews(
    reviewId INTEGER PRIMARY KEY AUTOINCREMENT,
    worldId TEXT NOT NULL CHECK(length(worldId)=32 AND worldId NOT GLOB '*[^0-9a-f]*'),
    firstDay INTEGER NOT NULL CHECK(firstDay>=0),
    endDay INTEGER NOT NULL CHECK(endDay>firstDay AND endDay-firstDay<=31),
    scopeDigest TEXT NOT NULL CHECK(length(scopeDigest)=64 AND scopeDigest NOT GLOB '*[^0-9a-f]*'),
    systemSnapshot TEXT NOT NULL CHECK(length(systemSnapshot)=64 AND systemSnapshot NOT GLOB '*[^0-9a-f]*'),
    assessmentHash TEXT NOT NULL CHECK(length(assessmentHash)=64 AND assessmentHash NOT GLOB '*[^0-9a-f]*'),
    expectedUpperNumerator INTEGER NOT NULL CHECK(expectedUpperNumerator BETWEEN 127500 AND 149999),
    canonicalPlan TEXT NOT NULL CHECK(length(canonicalPlan) BETWEEN 1 AND 4096),
    decision TEXT NOT NULL CHECK(decision IN ('approve','revoke')),
    reviewer TEXT NOT NULL,
    requestId TEXT NOT NULL,
    evidenceRef TEXT NOT NULL CHECK(length(evidenceRef) BETWEEN 3 AND 128),
    reviewedAtMs INTEGER NOT NULL CHECK(reviewedAtMs>0),
    UNIQUE(reviewer,requestId)
) STRICT;
CREATE INDEX makeup_economy_review_world ON makeup_economy_reviews(worldId,reviewId DESC);
CREATE TRIGGER makeup_economy_review_fixed BEFORE UPDATE ON makeup_economy_reviews
BEGIN SELECT RAISE(ABORT,'makeup economy review is immutable'); END;
CREATE TRIGGER makeup_economy_review_retained BEFORE DELETE ON makeup_economy_reviews
BEGIN SELECT RAISE(ABORT,'makeup economy review is retained'); END;
PRAGMA user_version=28;
