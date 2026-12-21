#pragma once
#include <string_view>
namespace eternal::life::detail {
inline constexpr std::string_view historicalMakeupXpSchema=R"SQL(
-- Historical XP only. Four immutable states; a reserved/unknown attempt cannot be repeated.
CREATE TABLE historicalMakeupXpAttempts(
    player TEXT NOT NULL,
    missedDay INTEGER NOT NULL,
    world TEXT NOT NULL,
    reservation TEXT NOT NULL,
    feeOrder TEXT NOT NULL,
    feeReceipt TEXT NOT NULL UNIQUE,
    attemptId TEXT PRIMARY KEY CHECK(length(attemptId)=32 AND attemptId NOT GLOB '*[^0-9a-f]*'
        AND attemptId<>'00000000000000000000000000000000'),
    amount INTEGER NOT NULL CHECK(amount BETWEEN 60 AND 120),
    beforeXp INTEGER NOT NULL CHECK(beforeXp BETWEEN 0 AND 1000000000-amount),
    stagedAt INTEGER NOT NULL CHECK(stagedAt BETWEEN 259200000 AND 253402271999999),
    UNIQUE(player,missedDay),
    FOREIGN KEY(player,missedDay) REFERENCES historicalMakeupDraws(player,missedDay)
) STRICT;
CREATE TRIGGER historical_makeup_xp_attempt_exact BEFORE INSERT ON historicalMakeupXpAttempts
WHEN NOT EXISTS(SELECT 1 FROM historicalMakeupDraws d WHERE d.player=NEW.player AND d.missedDay=NEW.missedDay
  AND d.world=NEW.world AND d.reservationId=NEW.reservation AND d.feeOrder=NEW.feeOrder
  AND d.feeReceipt=NEW.feeReceipt AND d.planVersion=1 AND d.xp=NEW.amount AND d.frozenAt<=NEW.stagedAt)
 OR EXISTS (SELECT 1 FROM checkins s WHERE s.player=NEW.player AND s.day=NEW.missedDay)
BEGIN SELECT RAISE(ABORT,'historical XP requires the exact frozen paid draw'); END;
CREATE TABLE historicalMakeupXpHandoffs(
    attemptId TEXT PRIMARY KEY REFERENCES historicalMakeupXpAttempts(attemptId),
    permitId TEXT NOT NULL UNIQUE CHECK(length(permitId)=32 AND permitId NOT GLOB '*[^0-9a-f]*'
        AND permitId<>'00000000000000000000000000000000'),
    issuedAt INTEGER NOT NULL CHECK(issuedAt>=259200000),
    pinnedAt INTEGER NOT NULL CHECK(pinnedAt>=issuedAt AND pinnedAt<expiresAt),
    expiresAt INTEGER NOT NULL CHECK(expiresAt=issuedAt+15000 AND expiresAt<=253402271999999)
) STRICT;
CREATE TRIGGER historical_makeup_xp_handoff_exact BEFORE INSERT ON historicalMakeupXpHandoffs
WHEN NOT EXISTS(SELECT 1 FROM historicalMakeupXpAttempts a WHERE a.attemptId=NEW.attemptId
  AND NEW.issuedAt>=a.stagedAt AND NEW.issuedAt-a.stagedAt<=15000)
BEGIN SELECT RAISE(ABORT,'historical XP permit is outside the exact original stage'); END;
CREATE TABLE historicalMakeupXpLive(
    attemptId TEXT PRIMARY KEY REFERENCES historicalMakeupXpHandoffs(attemptId),
    exactAfter INTEGER NOT NULL CHECK(exactAfter BETWEEN 60 AND 1000000000),
    observedAt INTEGER NOT NULL
) STRICT;
CREATE TRIGGER historical_makeup_xp_live_exact BEFORE INSERT ON historicalMakeupXpLive
WHEN NOT EXISTS(SELECT 1 FROM historicalMakeupXpAttempts a JOIN historicalMakeupXpHandoffs h USING(attemptId)
 WHERE a.attemptId=NEW.attemptId AND NEW.exactAfter=a.beforeXp+a.amount
   AND NEW.observedAt BETWEEN h.pinnedAt AND h.expiresAt)
BEGIN SELECT RAISE(ABORT,'historical XP live observation does not match'); END;
CREATE TABLE historicalMakeupXpReviews(
    attemptId TEXT PRIMARY KEY REFERENCES historicalMakeupXpLive(attemptId),
    reviewer TEXT NOT NULL CHECK(length(reviewer)=32 AND reviewer NOT GLOB '*[^0-9a-f]*'),
    traceHash TEXT NOT NULL UNIQUE CHECK(length(traceHash)=64 AND traceHash NOT GLOB '*[^0-9a-f]*'),
    reloadHash TEXT NOT NULL UNIQUE CHECK(length(reloadHash)=64 AND reloadHash NOT GLOB '*[^0-9a-f]*'),
    savedXp INTEGER NOT NULL CHECK(savedXp BETWEEN 60 AND 1000000000),
    reviewedAt INTEGER NOT NULL CHECK(reviewedAt BETWEEN 259200000 AND 253402271999999),
    CHECK(traceHash<>reloadHash)
) STRICT;
CREATE TRIGGER historical_makeup_xp_review_exact BEFORE INSERT ON historicalMakeupXpReviews
WHEN NOT EXISTS(SELECT 1 FROM historicalMakeupXpLive l
 WHERE l.attemptId=NEW.attemptId AND NEW.reviewedAt>l.observedAt AND NEW.savedXp=l.exactAfter)
BEGIN SELECT RAISE(ABORT,'historical XP independent saved proof does not match'); END;
CREATE TRIGGER historical_makeup_xp_attempt_fixed BEFORE UPDATE ON historicalMakeupXpAttempts
BEGIN SELECT RAISE(ABORT,'historical XP stage is immutable'); END;
CREATE TRIGGER historical_makeup_xp_attempt_retained BEFORE DELETE ON historicalMakeupXpAttempts
BEGIN SELECT RAISE(ABORT,'historical XP stage is retained'); END;
CREATE TRIGGER historical_makeup_xp_handoff_fixed BEFORE UPDATE ON historicalMakeupXpHandoffs
BEGIN SELECT RAISE(ABORT,'historical XP handoff is immutable'); END;
CREATE TRIGGER historical_makeup_xp_handoff_retained BEFORE DELETE ON historicalMakeupXpHandoffs
BEGIN SELECT RAISE(ABORT,'historical XP handoff is retained'); END;
CREATE TRIGGER historical_makeup_xp_live_fixed BEFORE UPDATE ON historicalMakeupXpLive
BEGIN SELECT RAISE(ABORT,'historical XP observation is immutable'); END;
CREATE TRIGGER historical_makeup_xp_live_retained BEFORE DELETE ON historicalMakeupXpLive
BEGIN SELECT RAISE(ABORT,'historical XP observation is retained'); END;
CREATE TRIGGER historical_makeup_xp_review_fixed BEFORE UPDATE ON historicalMakeupXpReviews
BEGIN SELECT RAISE(ABORT,'historical XP review is immutable'); END;
CREATE TRIGGER historical_makeup_xp_review_retained BEFORE DELETE ON historicalMakeupXpReviews
BEGIN SELECT RAISE(ABORT,'historical XP review is retained'); END;
PRAGMA user_version=28;
)SQL";
}
