#pragma once
#include <string_view>

namespace eternal::life::detail {
inline constexpr std::string_view streakMilestoneSchema=R"SQL(
-- View only original proof closures; stale ordinary settled flags and
-- incomplete historical draws, wallets, XP or inventory plans are not dates.
CREATE VIEW lifeMilestoneDayProofs AS
 SELECT f.player,f.day AS serviceDay,l.world,f.finalizedAt AS closedAt,
        f.claimReceipt AS ordinaryReceipt,NULL AS makeupReservation
 FROM checkinOrdinaryFinalizations f
 JOIN checkins c ON c.player=f.player AND c.day=f.day AND c.settledAt=f.finalizedAt
 JOIN checkinCoreLedger l ON l.player=f.player AND l.day=f.day AND l.coreReceipt=f.coreReceipt
 UNION ALL
 SELECT m.player,m.missedDay,m.world,m.completedAt,NULL,m.reservation
 FROM historicalMakeupFinalizations m;
CREATE TABLE lifeStreakMilestoneEntitlements(
    player TEXT NOT NULL REFERENCES profiles(player),
    calendarMonth INTEGER NOT NULL CHECK(calendarMonth BETWEEN 197001 AND 999912),
    threshold INTEGER NOT NULL CHECK(threshold IN (3,7,15,30)),
    world TEXT NOT NULL CHECK(length(world)=32 AND world NOT GLOB '*[^0-9a-f]*'
        AND world<>'00000000000000000000000000000000'),
    triggerDay INTEGER NOT NULL CHECK(triggerDay BETWEEN 0 AND 2932896),
    ordinaryReceipt TEXT REFERENCES checkinOrdinaryFinalizations(claimReceipt),
    makeupReservation TEXT REFERENCES historicalMakeupFinalizations(reservation),
    earnedAt INTEGER NOT NULL CHECK(earnedAt BETWEEN 259200000 AND 253402271999999),
    leftDays INTEGER NOT NULL CHECK(leftDays BETWEEN 0 AND threshold-1),
    rightDays INTEGER NOT NULL CHECK(rightDays BETWEEN 0 AND threshold-1),
    coinMinor INTEGER NOT NULL,
    xp INTEGER NOT NULL,
    reputation INTEGER NOT NULL,
    parcel INTEGER NOT NULL,
    PRIMARY KEY(player,calendarMonth,threshold),
    CHECK((ordinaryReceipt IS NULL)<>(makeupReservation IS NULL)),
    CHECK(calendarMonth=CAST(strftime('%Y%m',earnedAt/1000,'unixepoch','+8 hours') AS INTEGER)),
    CHECK(triggerDay<=(earnedAt+14400000)/86400000),
    CHECK(leftDays+rightDays+1>=threshold),
    CHECK(coinMinor=CASE WHEN makeupReservation IS NOT NULL THEN 0
                         ELSE CASE threshold WHEN 3 THEN 10000 WHEN 7 THEN 30000
                                            WHEN 15 THEN 60000 WHEN 30 THEN 120000 END END),
    CHECK((threshold=3 AND xp=100 AND reputation=0 AND parcel=1) OR
          (threshold=7 AND xp=250 AND reputation=20 AND parcel=2) OR
          (threshold=15 AND xp=500 AND reputation=50 AND parcel=0) OR
          (threshold=30 AND xp=1000 AND reputation=100 AND parcel=3))
) STRICT;
CREATE TRIGGER life_streak_milestone_exact BEFORE INSERT ON lifeStreakMilestoneEntitlements
WHEN NOT EXISTS(
 SELECT 1 FROM lifeMilestoneDayProofs p WHERE p.player=NEW.player AND p.world=NEW.world
    AND p.serviceDay=NEW.triggerDay AND p.closedAt=NEW.earnedAt
    AND p.ordinaryReceipt IS NEW.ordinaryReceipt AND p.makeupReservation IS NEW.makeupReservation
)
BEGIN SELECT RAISE(ABORT,'milestone requires the actual new original closure'); END;
CREATE TABLE lifeStreakMilestoneEvidence(
    player TEXT NOT NULL,
    calendarMonth INTEGER NOT NULL,
    threshold INTEGER NOT NULL,
    serviceDay INTEGER NOT NULL,
    closedAt INTEGER NOT NULL,
    ordinaryReceipt TEXT REFERENCES checkinOrdinaryFinalizations(claimReceipt),
    makeupReservation TEXT REFERENCES historicalMakeupFinalizations(reservation),
    PRIMARY KEY(player,calendarMonth,threshold,serviceDay),
    FOREIGN KEY(player,calendarMonth,threshold)
        REFERENCES lifeStreakMilestoneEntitlements(player,calendarMonth,threshold),
    CHECK((ordinaryReceipt IS NULL)<>(makeupReservation IS NULL))
) STRICT;
CREATE TRIGGER life_streak_milestone_evidence_exact BEFORE INSERT ON lifeStreakMilestoneEvidence
WHEN NOT EXISTS(
 SELECT 1 FROM lifeStreakMilestoneEntitlements t JOIN lifeMilestoneDayProofs p
 ON p.player=t.player AND p.world=t.world
 WHERE t.player=NEW.player AND t.calendarMonth=NEW.calendarMonth AND t.threshold=NEW.threshold
 AND p.serviceDay=NEW.serviceDay AND p.closedAt=NEW.closedAt AND p.closedAt<=t.earnedAt
 AND p.serviceDay BETWEEN t.triggerDay-t.leftDays AND t.triggerDay+t.rightDays
 AND p.ordinaryReceipt IS NEW.ordinaryReceipt AND p.makeupReservation IS NEW.makeupReservation
)
BEGIN SELECT RAISE(ABORT,'milestone service day evidence must match its original closed source'); END;
CREATE TRIGGER life_streak_milestone_fixed BEFORE UPDATE ON lifeStreakMilestoneEntitlements
BEGIN SELECT RAISE(ABORT,'streak milestone is immutable'); END;
CREATE TRIGGER life_streak_milestone_retained BEFORE DELETE ON lifeStreakMilestoneEntitlements
BEGIN SELECT RAISE(ABORT,'streak milestone must be retained'); END;
CREATE TRIGGER life_streak_milestone_evidence_fixed BEFORE UPDATE ON lifeStreakMilestoneEvidence
BEGIN SELECT RAISE(ABORT,'streak milestone evidence is immutable'); END;
CREATE TRIGGER life_streak_milestone_evidence_retained BEFORE DELETE ON lifeStreakMilestoneEvidence
BEGIN SELECT RAISE(ABORT,'streak milestone evidence must be retained'); END;
PRAGMA user_version=32;
)SQL";
}
