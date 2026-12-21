CREATE TABLE native_streak_packages(
    player TEXT NOT NULL, calendarMonth INTEGER NOT NULL, tier INTEGER NOT NULL CHECK(tier IN (3,7)),
    world TEXT NOT NULL, origin TEXT NOT NULL, originKind INTEGER NOT NULL CHECK(originKind IN (1,2)),
    triggerDay INTEGER NOT NULL, earnedAt INTEGER NOT NULL,
    orderId TEXT NOT NULL UNIQUE, policyDigest TEXT NOT NULL, preparedAt INTEGER NOT NULL,
    lineCount INTEGER NOT NULL CHECK(lineCount BETWEEN 1 AND 4), PRIMARY KEY(player,calendarMonth,tier)
) STRICT;
CREATE TABLE native_streak_package_lines(
    orderId TEXT NOT NULL REFERENCES native_streak_packages(orderId),
    line INTEGER NOT NULL CHECK(line BETWEEN 0 AND 3),
    deliveryId INTEGER NOT NULL UNIQUE REFERENCES delivery_requests(id),
    quantity INTEGER NOT NULL CHECK(quantity BETWEEN 1 AND 64),
    slot INTEGER NOT NULL CHECK(slot BETWEEN 0 AND 35),
    afterHash TEXT NOT NULL CHECK(length(afterHash)=64),
    PRIMARY KEY(orderId,line), UNIQUE(orderId,slot)
) STRICT;
CREATE TRIGGER native_streak_package_no_rewrite BEFORE UPDATE ON native_streak_packages
BEGIN SELECT RAISE(ABORT,'Immutable original streak package'); END;
CREATE TRIGGER native_streak_package_no_delete BEFORE DELETE ON native_streak_packages
BEGIN SELECT RAISE(ABORT,'Retained original streak package'); END;
CREATE TRIGGER native_streak_package_line_no_rewrite BEFORE UPDATE ON native_streak_package_lines
BEGIN SELECT RAISE(ABORT,'Immutable original streak package line'); END;
CREATE TRIGGER native_streak_package_line_no_delete BEFORE DELETE ON native_streak_package_lines
BEGIN SELECT RAISE(ABORT,'Retained original streak package line'); END;
PRAGMA user_version=32;
