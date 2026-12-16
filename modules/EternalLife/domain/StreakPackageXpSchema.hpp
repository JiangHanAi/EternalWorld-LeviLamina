#pragma once
#include <string_view>
namespace eternal::life::detail {
inline constexpr std::string_view streakPackageXpSchema=R"SQL(-- Reserving or pinning a write is not delivery. An unknown original never retries.
CREATE TABLE lifeStreakPackageXpAttempts(
    attemptId TEXT PRIMARY KEY CHECK(length(attemptId)=32 AND attemptId NOT GLOB '*[^0-9a-f]*'
                                    AND attemptId<>'00000000000000000000000000000000'),
    player TEXT NOT NULL,
    calendarMonth INTEGER NOT NULL,
    tier INTEGER NOT NULL CHECK(tier IN (3,7,30)),
    world TEXT NOT NULL,
    originId TEXT NOT NULL,
    madeByMakeup INTEGER NOT NULL CHECK(madeByMakeup IN (0,1)),
    triggerDay INTEGER NOT NULL,
    earnedAt INTEGER NOT NULL,
    walletOrder TEXT NOT NULL UNIQUE,
    walletReceipt TEXT NOT NULL UNIQUE CHECK(walletOrder<>walletReceipt),
    walletAt INTEGER NOT NULL CHECK(walletAt>=earnedAt),
    coreEpoch TEXT NOT NULL CHECK(length(coreEpoch)=16 AND coreEpoch NOT GLOB '*[^0-9a-f]*'
                                  AND coreEpoch<>'0000000000000000'),
    sessionGeneration INTEGER NOT NULL CHECK(sessionGeneration>0),
    beforeXp INTEGER NOT NULL CHECK(beforeXp>=0 AND beforeXp<=1000000000-CASE tier WHEN 3 THEN 100 WHEN 7 THEN 250 WHEN 30 THEN 1000 END),
    stagedAt INTEGER NOT NULL CHECK(stagedAt BETWEEN walletAt AND 253402271999999),
    FOREIGN KEY(player,calendarMonth,tier) REFERENCES lifeStreakMilestoneEntitlements(player,calendarMonth,threshold),
    UNIQUE(player,calendarMonth,tier),
    CHECK(calendarMonth=CAST(strftime('%Y%m',stagedAt/1000,'unixepoch','+8 hours') AS INTEGER))
) STRICT;
CREATE TRIGGER life_streak_package_xp_start_exact BEFORE INSERT ON lifeStreakPackageXpAttempts
WHEN NOT EXISTS(SELECT 1 FROM lifeStreakMilestoneEntitlements t WHERE t.player=NEW.player
 AND t.calendarMonth=NEW.calendarMonth AND t.threshold=NEW.tier AND t.world=NEW.world
 AND t.triggerDay=NEW.triggerDay AND t.earnedAt=NEW.earnedAt
 AND t.xp=CASE NEW.tier WHEN 3 THEN 100 WHEN 7 THEN 250 WHEN 30 THEN 1000 END
 AND t.parcel=CASE NEW.tier WHEN 3 THEN 1 WHEN 7 THEN 2 WHEN 30 THEN 3 END
 AND ((NEW.madeByMakeup=0 AND t.ordinaryReceipt=NEW.originId AND t.makeupReservation IS NULL)
      OR (NEW.madeByMakeup=1 AND t.makeupReservation=NEW.originId AND t.ordinaryReceipt IS NULL)))
BEGIN SELECT RAISE(ABORT,'streak XP staging requires exact Life milestone original'); END;
CREATE TABLE lifeStreakPackageXpHandoffs(
    attemptId TEXT PRIMARY KEY REFERENCES lifeStreakPackageXpAttempts(attemptId),
    permitId TEXT NOT NULL UNIQUE,
    issuedAt INTEGER NOT NULL,
    expiresAt INTEGER NOT NULL CHECK(expiresAt-issuedAt=15000 AND expiresAt<=253402271999999),
    pinnedAt INTEGER NOT NULL CHECK(pinnedAt>=issuedAt AND pinnedAt<expiresAt)
) STRICT;
CREATE TRIGGER life_streak_package_xp_pin_exact BEFORE INSERT ON lifeStreakPackageXpHandoffs
WHEN NOT EXISTS(SELECT 1 FROM lifeStreakPackageXpAttempts a WHERE a.attemptId=NEW.attemptId
 AND NEW.issuedAt-a.stagedAt BETWEEN 0 AND 15000
 AND a.calendarMonth=CAST(strftime('%Y%m',(NEW.expiresAt-1)/1000,'unixepoch','+8 hours') AS INTEGER))
BEGIN SELECT RAISE(ABORT,'streak XP handoff requires original stage and current-month validity'); END;
CREATE TABLE lifeStreakPackageXpLive(
    attemptId TEXT PRIMARY KEY REFERENCES lifeStreakPackageXpHandoffs(attemptId),
    exactAfterXp INTEGER NOT NULL,
    observedAt INTEGER NOT NULL
) STRICT;
CREATE TRIGGER life_streak_package_xp_live_exact BEFORE INSERT ON lifeStreakPackageXpLive
WHEN NOT EXISTS(SELECT 1 FROM lifeStreakPackageXpAttempts a JOIN lifeStreakPackageXpHandoffs h USING(attemptId)
 WHERE a.attemptId=NEW.attemptId AND NEW.exactAfterXp=a.beforeXp+CASE a.tier WHEN 3 THEN 100 WHEN 7 THEN 250 WHEN 30 THEN 1000 END
 AND NEW.observedAt>=h.pinnedAt AND NEW.observedAt<h.expiresAt)
BEGIN SELECT RAISE(ABORT,'exact online streak XP must be observed within its one-shot lease'); END;
CREATE TABLE lifeStreakPackageXpReviews(
    attemptId TEXT PRIMARY KEY REFERENCES lifeStreakPackageXpLive(attemptId),
    reviewer TEXT NOT NULL,
    traceHash TEXT NOT NULL UNIQUE,
    reloadHash TEXT NOT NULL UNIQUE,
    savedXp INTEGER NOT NULL,
    reviewedAt INTEGER NOT NULL,
    CHECK(traceHash<>reloadHash)
) STRICT;
CREATE TRIGGER life_streak_package_xp_review_exact BEFORE INSERT ON lifeStreakPackageXpReviews
WHEN NOT EXISTS(SELECT 1 FROM lifeStreakPackageXpLive l WHERE l.attemptId=NEW.attemptId
 AND NEW.savedXp=l.exactAfterXp AND NEW.reviewedAt>l.observedAt)
BEGIN SELECT RAISE(ABORT,'streak XP review requires exact independent reloaded value'); END;
CREATE TRIGGER life_streak_package_xp_stage_fixed BEFORE UPDATE ON lifeStreakPackageXpAttempts
BEGIN SELECT RAISE(ABORT,'streak XP evidence is immutable'); END;
CREATE TRIGGER life_streak_package_xp_stage_retained BEFORE DELETE ON lifeStreakPackageXpAttempts
BEGIN SELECT RAISE(ABORT,'streak XP evidence must be retained'); END;
CREATE TRIGGER life_streak_package_xp_pin_fixed BEFORE UPDATE ON lifeStreakPackageXpHandoffs
BEGIN SELECT RAISE(ABORT,'streak XP evidence is immutable'); END;
CREATE TRIGGER life_streak_package_xp_pin_retained BEFORE DELETE ON lifeStreakPackageXpHandoffs
BEGIN SELECT RAISE(ABORT,'streak XP evidence must be retained'); END;
CREATE TRIGGER life_streak_package_xp_observe_fixed BEFORE UPDATE ON lifeStreakPackageXpLive
BEGIN SELECT RAISE(ABORT,'streak XP evidence is immutable'); END;
CREATE TRIGGER life_streak_package_xp_observe_retained BEFORE DELETE ON lifeStreakPackageXpLive
BEGIN SELECT RAISE(ABORT,'streak XP evidence must be retained'); END;
CREATE TRIGGER life_streak_package_xp_review_fixed BEFORE UPDATE ON lifeStreakPackageXpReviews
BEGIN SELECT RAISE(ABORT,'streak XP evidence is immutable'); END;
CREATE TRIGGER life_streak_package_xp_review_retained BEFORE DELETE ON lifeStreakPackageXpReviews
BEGIN SELECT RAISE(ABORT,'streak XP evidence must be retained'); END;
PRAGMA user_version=37;
)SQL";
}
