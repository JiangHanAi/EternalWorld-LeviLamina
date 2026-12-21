#pragma once
#include <string_view>
namespace eternal::life::detail {
inline constexpr std::string_view streakBundleLifecycleSchema=R"SQL(
CREATE TABLE lifeStreakBundleStarts(
    player TEXT NOT NULL, calendarMonth INTEGER NOT NULL, tier INTEGER NOT NULL CHECK(tier IN(3,7)),
    world TEXT NOT NULL, origin TEXT NOT NULL, originKind INTEGER NOT NULL CHECK(originKind IN(1,2)),
    triggerDay INTEGER NOT NULL, earnedAt INTEGER NOT NULL,
    ticket TEXT NOT NULL UNIQUE, coreEpoch TEXT NOT NULL, generation INTEGER NOT NULL CHECK(generation>0),
    policyDigest TEXT NOT NULL CHECK(length(policyDigest)=64 AND policyDigest NOT GLOB '*[^0-9a-f]*'),
    beforeXp INTEGER NOT NULL CHECK(beforeXp BETWEEN 0 AND 1000000000-CASE tier WHEN 3 THEN 100 ELSE 250 END),
    startedAt INTEGER NOT NULL CHECK(startedAt>=earnedAt),
    PRIMARY KEY(player,calendarMonth,tier),
    FOREIGN KEY(player,calendarMonth,tier) REFERENCES lifeStreakMilestoneEntitlements(player,calendarMonth,threshold),
    CHECK(calendarMonth=CAST(strftime('%Y%m',startedAt/1000,'unixepoch','+8 hours') AS INTEGER))
) STRICT;
CREATE TRIGGER life_streak_bundle_start_original BEFORE INSERT ON lifeStreakBundleStarts
WHEN NOT EXISTS(SELECT 1 FROM lifeStreakMilestoneEntitlements e WHERE e.player=NEW.player
 AND e.calendarMonth=NEW.calendarMonth AND e.threshold=NEW.tier AND e.world=NEW.world
 AND e.triggerDay=NEW.triggerDay AND e.earnedAt=NEW.earnedAt
 AND ((NEW.originKind=1 AND e.ordinaryReceipt=NEW.origin AND e.makeupReservation IS NULL)
   OR (NEW.originKind=2 AND e.makeupReservation=NEW.origin AND e.ordinaryReceipt IS NULL)))
BEGIN SELECT RAISE(ABORT,'bundle start requires exact actual Life milestone original'); END;
CREATE TABLE lifeStreakBundleClosures(
    player TEXT NOT NULL, calendarMonth INTEGER NOT NULL, tier INTEGER NOT NULL CHECK(tier IN(3,7)),
    completion TEXT NOT NULL UNIQUE, ticket TEXT NOT NULL UNIQUE REFERENCES lifeStreakBundleStarts(ticket),
    walletOrder TEXT NOT NULL UNIQUE, walletReceipt TEXT NOT NULL UNIQUE CHECK(walletOrder<>walletReceipt),
    xpAttempt TEXT NOT NULL UNIQUE REFERENCES lifeStreakPackageXpReviews(attemptId),
    xpPermit TEXT NOT NULL UNIQUE REFERENCES lifeStreakPackageXpHandoffs(permitId),
    materialDigest TEXT NOT NULL UNIQUE CHECK(length(materialDigest)=64 AND materialDigest NOT GLOB '*[^0-9a-f]*'),
    closedAt INTEGER NOT NULL,
    PRIMARY KEY(player,calendarMonth,tier),
    FOREIGN KEY(player,calendarMonth,tier) REFERENCES lifeStreakBundleStarts(player,calendarMonth,tier)
) STRICT;
CREATE TRIGGER life_streak_bundle_close_original BEFORE INSERT ON lifeStreakBundleClosures
WHEN NOT EXISTS(SELECT 1 FROM lifeStreakBundleStarts s
 JOIN lifeStreakPackageAdmissions m USING(player,calendarMonth,tier)
 JOIN lifeStreakPackageXpAttempts a USING(player,calendarMonth,tier)
 JOIN lifeStreakPackageXpReviews r ON r.attemptId=a.attemptId
 JOIN lifeStreakPackageXpHandoffs h ON h.attemptId=a.attemptId
 WHERE s.player=NEW.player AND s.calendarMonth=NEW.calendarMonth AND s.tier=NEW.tier
 AND s.ticket=NEW.ticket AND m.orderId=s.ticket AND m.policyDigest=s.policyDigest
 AND m.world=s.world AND m.origin=s.origin AND a.world=s.world AND a.originId=s.origin
 AND a.walletOrder=NEW.walletOrder AND a.walletReceipt=NEW.walletReceipt
 AND a.attemptId=NEW.xpAttempt AND h.permitId=NEW.xpPermit AND r.reviewedAt<=NEW.closedAt)
BEGIN SELECT RAISE(ABORT,'bundle close requires exact original native proofs'); END;
CREATE TRIGGER life_streak_bundle_start_fixed BEFORE UPDATE ON lifeStreakBundleStarts
BEGIN SELECT RAISE(ABORT,'immutable bundle start'); END;
CREATE TRIGGER life_streak_bundle_start_retained BEFORE DELETE ON lifeStreakBundleStarts
BEGIN SELECT RAISE(ABORT,'retained bundle start'); END;
CREATE TRIGGER life_streak_bundle_close_fixed BEFORE UPDATE ON lifeStreakBundleClosures
BEGIN SELECT RAISE(ABORT,'immutable bundle close'); END;
CREATE TRIGGER life_streak_bundle_close_retained BEFORE DELETE ON lifeStreakBundleClosures
BEGIN SELECT RAISE(ABORT,'retained bundle close'); END;
PRAGMA user_version=38;
)SQL";
}
