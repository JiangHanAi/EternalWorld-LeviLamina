#pragma once
#include <string_view>
namespace eternal::core::detail {
inline constexpr std::string_view schemaV30=R"SQL(-- This row burns the only native write permission, not a payout or save proof.
CREATE TABLE isolated_streak_package_xp_permits(
    permitId TEXT PRIMARY KEY CHECK(length(permitId)=32 AND permitId NOT GLOB '*[^0-9a-f]*'
                                    AND permitId<>'00000000000000000000000000000000'),
    playerUuid TEXT NOT NULL,
    calendarMonth INTEGER NOT NULL,
    tier INTEGER NOT NULL CHECK(tier IN (3,7,30)),
    walletTransactionId TEXT NOT NULL UNIQUE REFERENCES isolated_streak_package_wallet(transactionId),
    attemptId TEXT NOT NULL UNIQUE CHECK(length(attemptId)=32 AND attemptId NOT GLOB '*[^0-9a-f]*'
                                         AND attemptId<>'00000000000000000000000000000000'),
    coreEpoch TEXT NOT NULL CHECK(length(coreEpoch)=16 AND coreEpoch NOT GLOB '*[^0-9a-f]*'
                                  AND coreEpoch<>'0000000000000000'),
    sessionGeneration INTEGER NOT NULL CHECK(sessionGeneration>0),
    beforeXp INTEGER NOT NULL CHECK(beforeXp>=0 AND beforeXp<=1000000000-amount),
    stagedAt INTEGER NOT NULL CHECK(stagedAt BETWEEN 259200000 AND 253402271999999),
    issuedAt INTEGER NOT NULL CHECK(issuedAt-stagedAt BETWEEN 0 AND 15000),
    expiresAt INTEGER NOT NULL CHECK(expiresAt-issuedAt=15000 AND expiresAt<=253402271999999),
    amount INTEGER NOT NULL CHECK(amount=CASE tier WHEN 3 THEN 100 WHEN 7 THEN 250 WHEN 30 THEN 1000 END),
    seal TEXT NOT NULL CHECK(length(seal)=64 AND seal NOT GLOB '*[^0-9a-f]*'),
    FOREIGN KEY(playerUuid,calendarMonth,tier) REFERENCES isolated_streak_package_wallet(playerUuid,calendarMonth,tier),
    UNIQUE(playerUuid,calendarMonth,tier),
    CHECK(calendarMonth=CAST(strftime('%Y%m',stagedAt/1000,'unixepoch','+8 hours') AS INTEGER)),
    CHECK(calendarMonth=CAST(strftime('%Y%m',(expiresAt-1)/1000,'unixepoch','+8 hours') AS INTEGER))
) STRICT;
CREATE TRIGGER isolated_streak_package_xp_exact BEFORE INSERT ON isolated_streak_package_xp_permits
WHEN NOT EXISTS(SELECT 1 FROM isolated_streak_package_wallet w WHERE w.playerUuid=NEW.playerUuid
 AND w.calendarMonth=NEW.calendarMonth AND w.tier=NEW.tier AND w.transactionId=NEW.walletTransactionId
 AND w.committedAt<=NEW.stagedAt AND NEW.amount=CASE w.tier WHEN 3 THEN 100 WHEN 7 THEN 250 WHEN 30 THEN 1000 END)
BEGIN SELECT RAISE(ABORT,'streak XP requires its exact original wallet transaction'); END;
CREATE TRIGGER isolated_streak_package_xp_fixed BEFORE UPDATE ON isolated_streak_package_xp_permits
BEGIN SELECT RAISE(ABORT,'streak XP permit is immutable'); END;
CREATE TRIGGER isolated_streak_package_xp_retained BEFORE DELETE ON isolated_streak_package_xp_permits
BEGIN SELECT RAISE(ABORT,'streak XP permit must be retained'); END;
PRAGMA user_version=30;
)SQL";
}
