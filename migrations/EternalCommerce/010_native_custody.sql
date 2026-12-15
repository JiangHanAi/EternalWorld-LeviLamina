
CREATE TABLE native_custody_attempts(
    reference TEXT PRIMARY KEY,
    sellerUuid TEXT NOT NULL,
    item TEXT NOT NULL,
    nbt TEXT NOT NULL,
    displayName TEXT NOT NULL,
    slot INTEGER NOT NULL CHECK(slot BETWEEN 0 AND 8),
    startedAtMs INTEGER NOT NULL CHECK(startedAtMs>=0),
    state TEXT NOT NULL CHECK(state IN ('taking','held','not-taken','returned')),
    finishedAtMs INTEGER CHECK(finishedAtMs>=startedAtMs),
    CHECK((state='taking')=(finishedAtMs IS NULL))
) STRICT;
CREATE UNIQUE INDEX native_custody_single_pending ON native_custody_attempts(sellerUuid)
    WHERE state='taking';
CREATE TABLE native_custody_reviews(
    reference TEXT PRIMARY KEY REFERENCES native_custody_attempts(reference),
    reviewer TEXT NOT NULL,
    requestId TEXT NOT NULL,
    decision TEXT NOT NULL CHECK(decision IN ('taken','not-taken')),
    reviewedAtMs INTEGER NOT NULL CHECK(reviewedAtMs>=0),
    UNIQUE(reviewer,requestId)
) STRICT;
CREATE UNIQUE INDEX delivery_native_return ON delivery_requests(source)
    WHERE source GLOB 'custody-return:*';
CREATE INDEX delivery_by_player ON delivery_requests(playerUuid,status,id);
PRAGMA user_version=10;
