#pragma once
#include <string_view>

namespace eternal::core::detail {
inline constexpr std::string_view schemaV20 = R"SQL(
-- Independent fixed prepay for one exact server-drawn Overworld destination.
CREATE TABLE world_roam_holds(
    id INTEGER PRIMARY KEY,
    orderId TEXT NOT NULL UNIQUE CHECK(length(orderId)=32 AND orderId NOT GLOB '*[^0-9a-f]*'
                                       AND orderId<>'00000000000000000000000000000000'),
    playerUuid TEXT NOT NULL REFERENCES players(uuid),
    worldId TEXT NOT NULL CHECK(length(worldId)=32 AND worldId NOT GLOB '*[^0-9a-f]*'
                                AND worldId<>'00000000000000000000000000000000'),
    drawId TEXT NOT NULL CHECK(length(drawId)=32 AND drawId NOT GLOB '*[^0-9a-f]*'
                                AND drawId<>'00000000000000000000000000000000'),
    anchorX INTEGER NOT NULL CHECK(anchorX BETWEEN -1048573 AND 1048573),
    anchorZ INTEGER NOT NULL CHECK(anchorZ BETWEEN -1048573 AND 1048573),
    x INTEGER NOT NULL CHECK(x BETWEEN -1048573 AND 1048573),
    y INTEGER NOT NULL CHECK(y BETWEEN -2048 AND 2047),
    z INTEGER NOT NULL CHECK(z BETWEEN -1048573 AND 1048573),
    epoch TEXT NOT NULL CHECK(length(epoch)=32 AND epoch NOT GLOB '*[^0-9a-f]*'
                              AND epoch<>'00000000000000000000000000000000'),
    session INTEGER NOT NULL CHECK(session>0),
    state INTEGER NOT NULL CHECK(state BETWEEN 1 AND 4),
    holdTx TEXT NOT NULL UNIQUE REFERENCES transactions(transactionId),
    releaseTx TEXT UNIQUE REFERENCES transactions(transactionId),
    attemptId TEXT UNIQUE CHECK(length(attemptId)=32 AND attemptId NOT GLOB '*[^0-9a-f]*'
                                AND attemptId<>'00000000000000000000000000000000'),
    arrivalId TEXT UNIQUE CHECK(length(arrivalId)=32 AND arrivalId NOT GLOB '*[^0-9a-f]*'
                                AND arrivalId<>'00000000000000000000000000000000'),
    openedAt INTEGER NOT NULL CHECK(openedAt>0),
    changedAt INTEGER NOT NULL CHECK(changedAt>=openedAt),
    openedTick INTEGER NOT NULL CHECK(openedTick>=0),
    changedTick INTEGER NOT NULL CHECK(changedTick>=openedTick),
    CHECK((x-anchorX)*(x-anchorX)+(z-anchorZ)*(z-anchorZ) BETWEEN 250000 AND 36000000),
    CHECK((state=1 AND attemptId IS NULL AND arrivalId IS NULL AND releaseTx IS NULL) OR
          (state=2 AND attemptId IS NOT NULL AND arrivalId IS NULL AND releaseTx IS NULL) OR
          (state=3 AND attemptId IS NOT NULL AND arrivalId IS NOT NULL AND releaseTx IS NULL) OR
          (state=4 AND attemptId IS NULL AND arrivalId IS NULL AND releaseTx IS NOT NULL))
) STRICT;
CREATE UNIQUE INDEX world_roam_one_open_per_player ON world_roam_holds(playerUuid)
WHERE state IN (1,2);
CREATE UNIQUE INDEX world_roam_one_native_draw ON world_roam_holds(drawId);
CREATE INDEX world_roam_recent_paid_by_player ON world_roam_holds(playerUuid,id DESC)
WHERE state=3;
CREATE TRIGGER world_roam_hold_fixed BEFORE UPDATE ON world_roam_holds
WHEN OLD.id IS NOT NEW.id OR OLD.orderId IS NOT NEW.orderId OR OLD.playerUuid IS NOT NEW.playerUuid OR
     OLD.worldId IS NOT NEW.worldId OR OLD.drawId IS NOT NEW.drawId OR OLD.anchorX IS NOT NEW.anchorX OR OLD.anchorZ IS NOT NEW.anchorZ OR
     OLD.x IS NOT NEW.x OR OLD.y IS NOT NEW.y OR OLD.z IS NOT NEW.z OR OLD.epoch IS NOT NEW.epoch OR
     OLD.session IS NOT NEW.session OR OLD.holdTx IS NOT NEW.holdTx OR
     OLD.openedAt IS NOT NEW.openedAt OR OLD.openedTick IS NOT NEW.openedTick OR
     OLD.changedAt>NEW.changedAt OR OLD.changedTick>NEW.changedTick OR
     NOT ((OLD.state=1 AND NEW.state IN (2,4)) OR
          (OLD.state=2 AND NEW.state=3 AND OLD.attemptId=NEW.attemptId))
BEGIN SELECT RAISE(ABORT,'only exact world roam hold transitions are permitted'); END;
CREATE TRIGGER world_roam_hold_retained BEFORE DELETE ON world_roam_holds
BEGIN SELECT RAISE(ABORT,'world roam hold receipts are retained'); END;
PRAGMA user_version=20;
)SQL";
} // namespace eternal::core::detail
