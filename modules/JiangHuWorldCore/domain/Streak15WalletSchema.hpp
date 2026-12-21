#pragma once
#include <string_view>

namespace eternal::core::detail {
inline constexpr std::string_view schemaV23=R"SQL(
-- Closed-scope wallet for the 15-day no-material streak only.
CREATE TABLE isolated_streak15_wallet(
    playerUuid TEXT NOT NULL REFERENCES players(uuid),
    calendarMonth INTEGER NOT NULL CHECK(calendarMonth BETWEEN 197001 AND 999912 AND calendarMonth%100 BETWEEN 1 AND 12),
    tier INTEGER NOT NULL CHECK(tier=15),
    world TEXT NOT NULL CHECK(length(world)=32 AND world NOT GLOB '*[^0-9a-f]*'
        AND world<>'00000000000000000000000000000000'),
    originId TEXT NOT NULL CHECK(length(originId)=32 AND originId NOT GLOB '*[^0-9a-f]*'
        AND originId<>'00000000000000000000000000000000'),
    originKind INTEGER NOT NULL CHECK(originKind IN (1,2)),
    triggerDay INTEGER NOT NULL CHECK(triggerDay BETWEEN 0 AND 2932896),
    earnedAt INTEGER NOT NULL CHECK(earnedAt BETWEEN 259200000 AND 253402271999999),
    committedAt INTEGER NOT NULL CHECK(committedAt BETWEEN earnedAt AND 253402271999999),
    coinMinor INTEGER NOT NULL,
    reputation INTEGER NOT NULL CHECK(reputation=50),
    promisedXp INTEGER NOT NULL CHECK(promisedXp=500),
    coinAfter INTEGER NOT NULL CHECK(coinAfter>=0),
    reputationAfter INTEGER NOT NULL CHECK(reputationAfter>=50),
    orderId TEXT NOT NULL UNIQUE,
    transactionId TEXT NOT NULL UNIQUE REFERENCES transactions(transactionId),
    coinEntryId INTEGER UNIQUE REFERENCES entries(id),
    reputationEntryId INTEGER NOT NULL UNIQUE REFERENCES entries(id),
    PRIMARY KEY(playerUuid,calendarMonth,tier),
    UNIQUE(originKind,originId),
    CHECK(calendarMonth=CAST(strftime('%Y%m',earnedAt/1000,'unixepoch','+8 hours') AS INTEGER)),
    CHECK(calendarMonth=CAST(strftime('%Y%m',committedAt/1000,'unixepoch','+8 hours') AS INTEGER)),
    CHECK(triggerDay<=(earnedAt+14400000)/86400000),
    CHECK((originKind=1 AND coinMinor=60000 AND coinEntryId IS NOT NULL AND coinAfter>=60000) OR
          (originKind=2 AND coinMinor=0 AND coinEntryId IS NULL))
) STRICT;
CREATE INDEX isolated_streak15_wallet_scope ON isolated_streak15_wallet(world,calendarMonth,tier);
CREATE TRIGGER isolated_streak15_wallet_fixed BEFORE UPDATE ON isolated_streak15_wallet
BEGIN SELECT RAISE(ABORT,'15-day streak wallet original is immutable'); END;
CREATE TRIGGER isolated_streak15_wallet_retained BEFORE DELETE ON isolated_streak15_wallet
BEGIN SELECT RAISE(ABORT,'15-day streak wallet original must be retained'); END;
PRAGMA user_version=23;
)SQL";
}
