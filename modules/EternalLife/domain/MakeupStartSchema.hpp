#pragma once
#include <string_view>
namespace eternal::life::detail {
inline constexpr std::string_view historicalMakeupStartSchema=R"SQL(
-- A confirmation fences one possible debit, not that a fee really posted.
CREATE TABLE historicalMakeupStarts(
    player TEXT NOT NULL,
    missedDay INTEGER NOT NULL CHECK(missedDay>=0),
    world TEXT NOT NULL,
    reservationId TEXT NOT NULL UNIQUE,
    startId TEXT NOT NULL UNIQUE CHECK(length(startId)=32 AND startId NOT GLOB '*[^0-9a-f]*'
        AND startId<>'00000000000000000000000000000000'),
    stagedAt INTEGER NOT NULL CHECK(stagedAt BETWEEN 259200000 AND 253402271999999),
    chargedDay INTEGER NOT NULL CHECK(chargedDay-missedDay BETWEEN 1 AND 7 AND chargedDay=(stagedAt+14400000)/86400000),
    feeMinor INTEGER NOT NULL CHECK(feeMinor=15000),
    PRIMARY KEY(player,missedDay),
    FOREIGN KEY(player,missedDay) REFERENCES historicalMakeupRequests(player,missedDay)
) STRICT;
CREATE TRIGGER historical_makeup_start_exact BEFORE INSERT ON historicalMakeupStarts
WHEN NOT EXISTS(SELECT 1 FROM historicalMakeupRequests r WHERE r.player=NEW.player AND r.missedDay=NEW.missedDay
   AND r.world=NEW.world AND r.reservationId=NEW.reservationId AND r.feeMinor=NEW.feeMinor AND r.planVersion=1
   AND r.reservedAt<=NEW.stagedAt AND r.executionDay<=NEW.chargedDay AND NEW.chargedDay<r.approvalEndDay)
 OR EXISTS(SELECT 1 FROM checkins c WHERE c.player=NEW.player AND c.day=NEW.missedDay)
BEGIN SELECT RAISE(ABORT,'historical makeup confirmation conflicts with original day'); END;
CREATE TRIGGER historical_makeup_start_fixed BEFORE UPDATE ON historicalMakeupStarts
BEGIN SELECT RAISE(ABORT,'historical makeup confirmation is immutable'); END;
CREATE TRIGGER historical_makeup_start_retained BEFORE DELETE ON historicalMakeupStarts
BEGIN SELECT RAISE(ABORT,'historical makeup confirmation is retained'); END;
PRAGMA user_version=31;
)SQL";
}
