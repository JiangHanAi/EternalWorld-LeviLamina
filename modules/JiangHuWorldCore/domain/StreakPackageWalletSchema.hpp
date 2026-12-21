#pragma once
#include <string_view>

namespace eternal::core::detail {
inline constexpr std::string_view schemaV29 = R"SQL(
-- Reserved for a future sealed milestone closure; not a player mint route.
CREATE TABLE isolated_streak_package_wallet(
    playerUuid TEXT NOT NULL REFERENCES players(uuid),
    calendarMonth INTEGER NOT NULL CHECK(calendarMonth BETWEEN 197001 AND 999912 AND calendarMonth%100 BETWEEN 1 AND 12),
    tier INTEGER NOT NULL CHECK(tier IN (3,7,30)),
    world TEXT NOT NULL CHECK(length(world)=32 AND world NOT GLOB '*[^0-9a-f]*' AND world<>'00000000000000000000000000000000'),
    originId TEXT NOT NULL CHECK(length(originId)=32 AND originId NOT GLOB '*[^0-9a-f]*' AND originId<>'00000000000000000000000000000000'),
    originKind INTEGER NOT NULL CHECK(originKind IN (1,2)),
    triggerDay INTEGER NOT NULL CHECK(triggerDay>=0 AND triggerDay<=(earnedAt+14400000)/86400000),
    earnedAt INTEGER NOT NULL CHECK(earnedAt BETWEEN 259200000 AND 253402271999999),
    committedAt INTEGER NOT NULL CHECK(committedAt>=earnedAt AND committedAt<=253402271999999),
    coinMinor INTEGER NOT NULL CHECK(coinMinor=CASE WHEN originKind=2 THEN 0
         ELSE CASE tier WHEN 3 THEN 10000 WHEN 7 THEN 30000 WHEN 30 THEN 120000 END END),
    reputation INTEGER NOT NULL CHECK(reputation=CASE tier WHEN 3 THEN 0 WHEN 7 THEN 20 WHEN 30 THEN 100 END),
    coinAfter INTEGER NOT NULL CHECK(coinAfter>=coinMinor),
    reputationAfter INTEGER NOT NULL CHECK(reputationAfter>=reputation),
    orderId TEXT NOT NULL UNIQUE CHECK(length(orderId)=32 AND orderId NOT GLOB '*[^0-9a-f]*'),
    transactionId TEXT NOT NULL UNIQUE REFERENCES transactions(transactionId),
    coinEntryId INTEGER UNIQUE REFERENCES entries(id),
    reputationEntryId INTEGER UNIQUE REFERENCES entries(id),
    PRIMARY KEY(playerUuid,calendarMonth,tier),
    UNIQUE(originKind,originId,tier),
    CHECK((coinEntryId IS NULL)=(coinMinor=0)),
    CHECK((reputationEntryId IS NULL)=(reputation=0)),
    CHECK(coinEntryId IS NULL OR reputationEntryId IS NULL OR coinEntryId<>reputationEntryId),
    CHECK(calendarMonth=CAST(strftime('%Y%m',earnedAt/1000,'unixepoch','+8 hours') AS INTEGER)),
    CHECK(calendarMonth=CAST(strftime('%Y%m',committedAt/1000,'unixepoch','+8 hours') AS INTEGER))
) STRICT;
CREATE INDEX isolated_streak_package_wallet_scope ON isolated_streak_package_wallet(world,calendarMonth);
CREATE TRIGGER isolated_streak_package_wallet_original BEFORE INSERT ON isolated_streak_package_wallet
WHEN EXISTS(SELECT 1 FROM isolated_streak_package_wallet
 WHERE (playerUuid=NEW.playerUuid AND calendarMonth=NEW.calendarMonth AND tier=NEW.tier)
    OR (originKind=NEW.originKind AND originId=NEW.originId AND
        (tier=NEW.tier OR playerUuid<>NEW.playerUuid OR world<>NEW.world OR calendarMonth<>NEW.calendarMonth
         OR triggerDay<>NEW.triggerDay OR earnedAt<>NEW.earnedAt))
    OR orderId=NEW.orderId OR transactionId=NEW.transactionId
    OR coinEntryId=NEW.coinEntryId OR reputationEntryId=NEW.reputationEntryId)
BEGIN SELECT RAISE(ABORT,'streak package wallet original is already pinned'); END;
CREATE TRIGGER isolated_streak_package_wallet_fixed BEFORE UPDATE ON isolated_streak_package_wallet
BEGIN SELECT RAISE(ABORT,'streak package wallet original is immutable'); END;
CREATE TRIGGER isolated_streak_package_wallet_retained BEFORE DELETE ON isolated_streak_package_wallet
BEGIN SELECT RAISE(ABORT,'streak package wallet original is retained'); END;
PRAGMA user_version=29;
)SQL";
} // namespace eternal::core::detail
