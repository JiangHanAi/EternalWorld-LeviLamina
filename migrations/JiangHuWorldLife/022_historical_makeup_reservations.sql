
-- Historical reservation only. It never inserts checkins, draws rewards,
-- mutates the wallet, or implies an approved payment capability.
CREATE TABLE historicalMakeupRequests(
    player TEXT NOT NULL REFERENCES profiles(player),
    missedDay INTEGER NOT NULL CHECK(missedDay>=0),
    reservationId TEXT NOT NULL UNIQUE CHECK(length(reservationId)=32
        AND reservationId NOT GLOB '*[^0-9a-f]*' AND reservationId<>'00000000000000000000000000000000'),
    world TEXT NOT NULL CHECK(length(world)=32 AND world NOT GLOB '*[^0-9a-f]*'
        AND world<>'00000000000000000000000000000000'),
    reservedAt INTEGER NOT NULL CHECK(reservedAt BETWEEN 259200000 AND 253402271999999),
    executionDay INTEGER NOT NULL CHECK(executionDay-missedDay BETWEEN 1 AND 7),
    calendarMonth INTEGER NOT NULL CHECK(calendarMonth BETWEEN 197001 AND 999912),
    feeMinor INTEGER NOT NULL CHECK(feeMinor=15000),
    planVersion INTEGER NOT NULL CHECK(planVersion=1),
    commerceReviewId INTEGER NOT NULL CHECK(commerceReviewId>0),
    commerceApprovedAt INTEGER NOT NULL CHECK(commerceApprovedAt>0 AND commerceApprovedAt<=reservedAt),
    approvalFirstDay INTEGER NOT NULL CHECK(approvalFirstDay>=0 AND approvalFirstDay<=executionDay),
    approvalEndDay INTEGER NOT NULL CHECK(approvalEndDay>executionDay AND approvalEndDay-approvalFirstDay<=31),
    scopeDigest TEXT NOT NULL CHECK(length(scopeDigest)=64 AND scopeDigest NOT GLOB '*[^0-9a-f]*'),
    systemSnapshot TEXT NOT NULL CHECK(length(systemSnapshot)=64 AND systemSnapshot NOT GLOB '*[^0-9a-f]*'),
    assessmentHash TEXT NOT NULL CHECK(length(assessmentHash)=64 AND assessmentHash NOT GLOB '*[^0-9a-f]*'),
    expectedUpperNumerator INTEGER NOT NULL CHECK(expectedUpperNumerator BETWEEN 127500 AND 149999),
    PRIMARY KEY(player,missedDay)
) STRICT;
CREATE TRIGGER historical_makeup_request_fixed BEFORE UPDATE ON historicalMakeupRequests
BEGIN SELECT RAISE(ABORT,'historic makeup request is immutable'); END;
CREATE TRIGGER historical_makeup_request_retained BEFORE DELETE ON historicalMakeupRequests
BEGIN SELECT RAISE(ABORT,'historic makeup request must be retained'); END;
PRAGMA user_version=22;
