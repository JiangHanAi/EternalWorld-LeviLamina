#pragma once
#include <string_view>
namespace eternal::core::detail {
inline constexpr std::string_view schemaV28=R"SQL(
-- An independently approved remote landmark; free, roaming and home journals are untouched.
CREATE TABLE world_remote_landmark_holds(
 orderId TEXT PRIMARY KEY CHECK(length(orderId)=32), playerUuid TEXT NOT NULL REFERENCES players(uuid),
 worldId TEXT NOT NULL CHECK(length(worldId)=32), key TEXT NOT NULL CHECK(length(key) BETWEEN 1 AND 32),
 revision INTEGER NOT NULL CHECK(revision>0), minor INTEGER NOT NULL CHECK(minor BETWEEN 1 AND 1000000000),
 x INTEGER NOT NULL CHECK(x BETWEEN -1048573 AND 1048573), y INTEGER NOT NULL CHECK(y BETWEEN -2048 AND 2047),
 z INTEGER NOT NULL CHECK(z BETWEEN -1048573 AND 1048573), epoch TEXT NOT NULL CHECK(length(epoch)=32),
 session INTEGER NOT NULL CHECK(session>0), state INTEGER NOT NULL CHECK(state BETWEEN 1 AND 4),
 holdTx TEXT NOT NULL UNIQUE REFERENCES transactions(transactionId), releaseTx TEXT UNIQUE REFERENCES transactions(transactionId),
 attempt TEXT UNIQUE CHECK(length(attempt)=32), arrival TEXT UNIQUE CHECK(length(arrival)=32),
 openedAt INTEGER NOT NULL CHECK(openedAt>0), changedAt INTEGER NOT NULL CHECK(changedAt>=openedAt),
 openedTick INTEGER NOT NULL CHECK(openedTick>=0), changedTick INTEGER NOT NULL CHECK(changedTick>=openedTick),
 CHECK((state=1 AND attempt IS NULL AND arrival IS NULL AND releaseTx IS NULL) OR
 (state=2 AND attempt IS NOT NULL AND arrival IS NULL AND releaseTx IS NULL) OR
 (state=3 AND attempt IS NOT NULL AND arrival IS NOT NULL AND releaseTx IS NULL) OR
 (state=4 AND attempt IS NULL AND arrival IS NULL AND releaseTx IS NOT NULL))
) STRICT;
CREATE UNIQUE INDEX world_remote_one_open ON world_remote_landmark_holds(playerUuid) WHERE state IN (1,2);
CREATE TRIGGER world_remote_hold_fixed BEFORE UPDATE ON world_remote_landmark_holds
WHEN OLD.orderId IS NOT NEW.orderId OR OLD.playerUuid IS NOT NEW.playerUuid OR OLD.worldId IS NOT NEW.worldId OR
 OLD.key IS NOT NEW.key OR OLD.revision IS NOT NEW.revision OR OLD.minor IS NOT NEW.minor OR OLD.x IS NOT NEW.x OR
 OLD.y IS NOT NEW.y OR OLD.z IS NOT NEW.z OR OLD.epoch IS NOT NEW.epoch OR OLD.session IS NOT NEW.session OR
 OLD.holdTx IS NOT NEW.holdTx OR OLD.openedAt IS NOT NEW.openedAt OR OLD.openedTick IS NOT NEW.openedTick OR
 NEW.changedTick<OLD.changedTick OR NEW.changedAt<OLD.changedAt OR
 NOT ((OLD.state=1 AND NEW.state IN (2,4)) OR (OLD.state=2 AND NEW.state=3 AND NEW.attempt=OLD.attempt))
BEGIN SELECT RAISE(ABORT,'invalid original remote landmark transition'); END;
CREATE TRIGGER world_remote_hold_retained BEFORE DELETE ON world_remote_landmark_holds
BEGIN SELECT RAISE(ABORT,'original remote landmark journal is retained'); END;
PRAGMA user_version=28;
)SQL";
}
