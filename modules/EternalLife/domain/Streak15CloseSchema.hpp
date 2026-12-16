#pragma once
#include <string_view>

namespace eternal::life::detail {
inline constexpr std::string_view streak15CloseSchema=R"SQL(
-- A permanent before-mutation fence, never an authorization to resume.
CREATE TABLE lifeStreak15Starts(
    player TEXT NOT NULL,
    calendarMonth INTEGER NOT NULL,
    tier INTEGER NOT NULL CHECK(tier=15),
    world TEXT NOT NULL,
    originId TEXT NOT NULL,
    originKind INTEGER NOT NULL CHECK(originKind IN (1,2)),
    triggerDay INTEGER NOT NULL,
    earnedAt INTEGER NOT NULL,
    ticket TEXT NOT NULL UNIQUE,
    coreEpoch TEXT NOT NULL,
    sessionGeneration INTEGER NOT NULL CHECK(sessionGeneration>0),
    beforeXp INTEGER NOT NULL CHECK(beforeXp BETWEEN 0 AND 999999500),
    startedAt INTEGER NOT NULL CHECK(startedAt BETWEEN earnedAt AND 253402271999999),
    PRIMARY KEY(player,calendarMonth,tier),
    UNIQUE(originKind,originId),
    FOREIGN KEY(player,calendarMonth,tier) REFERENCES lifeStreakMilestoneEntitlements(player,calendarMonth,threshold),
    CHECK(calendarMonth=CAST(strftime('%Y%m',startedAt/1000,'unixepoch','+8 hours') AS INTEGER))
) STRICT;
CREATE TRIGGER life_streak15_start_exact BEFORE INSERT ON lifeStreak15Starts
WHEN NOT EXISTS(SELECT 1 FROM lifeStreakMilestoneEntitlements t WHERE t.player=NEW.player
 AND t.calendarMonth=NEW.calendarMonth AND t.threshold=NEW.tier AND t.world=NEW.world
 AND t.triggerDay=NEW.triggerDay AND t.earnedAt=NEW.earnedAt AND t.xp=500 AND t.parcel=0
 AND ((NEW.originKind=1 AND t.ordinaryReceipt=NEW.originId AND t.makeupReservation IS NULL)
  OR (NEW.originKind=2 AND t.makeupReservation=NEW.originId AND t.ordinaryReceipt IS NULL)))
BEGIN SELECT RAISE(ABORT,'streak15 start must pin its verified original'); END;
CREATE TABLE lifeStreak15Closures(
    completionId TEXT PRIMARY KEY,
    player TEXT NOT NULL,
    calendarMonth INTEGER NOT NULL,
    tier INTEGER NOT NULL CHECK(tier=15),
    world TEXT NOT NULL,
    originId TEXT NOT NULL,
    walletOrder TEXT NOT NULL UNIQUE,
    walletReceipt TEXT NOT NULL UNIQUE,
    xpAttempt TEXT NOT NULL UNIQUE REFERENCES lifeStreak15XpReviews(attemptId),
    xpPermit TEXT NOT NULL UNIQUE REFERENCES lifeStreak15XpHandoffs(permitId),
    traceHash TEXT NOT NULL,
    reloadHash TEXT NOT NULL,
    closedAt INTEGER NOT NULL,
    UNIQUE(player,calendarMonth,tier),
    FOREIGN KEY(player,calendarMonth,tier) REFERENCES lifeStreakMilestoneEntitlements(player,calendarMonth,threshold)
) STRICT;
CREATE TRIGGER life_streak15_close_exact BEFORE INSERT ON lifeStreak15Closures
WHEN NOT EXISTS(SELECT 1 FROM lifeStreak15XpAttempts a JOIN lifeStreak15XpHandoffs h USING(attemptId)
 JOIN lifeStreak15XpReviews r USING(attemptId) WHERE a.attemptId=NEW.xpAttempt AND a.player=NEW.player
 AND a.calendarMonth=NEW.calendarMonth AND a.tier=NEW.tier AND a.world=NEW.world AND a.originId=NEW.originId
 AND a.walletOrder=NEW.walletOrder AND a.walletReceipt=NEW.walletReceipt AND h.permitId=NEW.xpPermit
 AND r.traceHash=NEW.traceHash AND r.reloadHash=NEW.reloadHash AND r.reviewedAt<=NEW.closedAt)
BEGIN SELECT RAISE(ABORT,'streak15 close must seal its independently verified original XP and wallet'); END;
CREATE TRIGGER life_streak15_start_fixed BEFORE UPDATE ON lifeStreak15Starts
BEGIN SELECT RAISE(ABORT,'streak15 attempt/closure is immutable'); END;
CREATE TRIGGER life_streak15_start_retained BEFORE DELETE ON lifeStreak15Starts
BEGIN SELECT RAISE(ABORT,'streak15 attempt/closure must be retained'); END;
CREATE TRIGGER life_streak15_close_fixed BEFORE UPDATE ON lifeStreak15Closures
BEGIN SELECT RAISE(ABORT,'streak15 attempt/closure is immutable'); END;
CREATE TRIGGER life_streak15_close_retained BEFORE DELETE ON lifeStreak15Closures
BEGIN SELECT RAISE(ABORT,'streak15 attempt/closure must be retained'); END;
PRAGMA user_version=35;
)SQL";
}
