
CREATE TABLE system_market_reviews(
    reviewId INTEGER PRIMARY KEY AUTOINCREMENT,
    snapshotHash TEXT NOT NULL CHECK(length(snapshotHash)=64),
    decision TEXT NOT NULL CHECK(decision IN ('approve','revoke')),
    evidenceRef TEXT NOT NULL CHECK(length(evidenceRef) BETWEEN 3 AND 128),
    reviewer TEXT NOT NULL,
    requestId TEXT NOT NULL,
    reviewedAtMs INTEGER NOT NULL CHECK(reviewedAtMs>=0),
    UNIQUE(reviewer,requestId)
) STRICT;
-- Existing paid parcels and historical orders remain intact; old unapproved
-- quotes cannot start or resume a wallet mutation until reconciled.
ALTER TABLE system_market_orders ADD COLUMN approvalId INTEGER REFERENCES system_market_reviews(reviewId);
CREATE INDEX system_market_approved_quotes ON system_market_orders(buyer,approvalId,expiresAtMs)
    WHERE deliveryId IS NULL;
PRAGMA user_version=14;
