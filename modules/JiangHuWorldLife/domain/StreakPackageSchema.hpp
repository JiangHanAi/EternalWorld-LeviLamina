#pragma once
#include <string_view>
namespace eternal::life::detail {
inline constexpr std::string_view streakPackageSchema=R"SQL(
CREATE TABLE lifeStreakPackageAdmissions(
    player TEXT NOT NULL, calendarMonth INTEGER NOT NULL, tier INTEGER NOT NULL CHECK(tier IN (3,7)),
    world TEXT NOT NULL, origin TEXT NOT NULL, originKind INTEGER NOT NULL CHECK(originKind IN (1,2)),
    triggerDay INTEGER NOT NULL, earnedAt INTEGER NOT NULL, orderId TEXT NOT NULL UNIQUE,
    policyDigest TEXT NOT NULL CHECK(length(policyDigest)=64),
    PRIMARY KEY(player,calendarMonth,tier),
    FOREIGN KEY(player,calendarMonth,tier) REFERENCES lifeStreakMilestoneEntitlements(player,calendarMonth,threshold)
) STRICT;
CREATE TRIGGER life_streak_package_no_rewrite BEFORE UPDATE ON lifeStreakPackageAdmissions
BEGIN SELECT RAISE(ABORT,'Immutable original streak package admission'); END;
CREATE TRIGGER life_streak_package_no_delete BEFORE DELETE ON lifeStreakPackageAdmissions
BEGIN SELECT RAISE(ABORT,'Retained original streak package admission'); END;
PRAGMA user_version=36;
)SQL";
}
