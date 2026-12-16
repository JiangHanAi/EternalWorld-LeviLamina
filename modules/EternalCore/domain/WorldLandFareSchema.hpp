#pragma once
#include <string_view>

namespace eternal::core::detail {
inline constexpr std::string_view schemaV25=R"SQL(
-- Wallet leg of one exact World land-expansion original. No role or arbitrary debit.
CREATE TABLE world_land_expansion_holds(
    id INTEGER PRIMARY KEY,
    orderId TEXT NOT NULL UNIQUE CHECK(length(orderId)=32 AND orderId NOT GLOB '*[^0-9a-f]*'
                                       AND orderId<>'00000000000000000000000000000000'),
    playerUuid TEXT NOT NULL REFERENCES players(uuid),
    worldId TEXT NOT NULL CHECK(length(worldId)=32 AND worldId NOT GLOB '*[^0-9a-f]*'
                                AND worldId<>'00000000000000000000000000000000'),
    sourceId TEXT NOT NULL CHECK(length(sourceId)=32 AND sourceId NOT GLOB '*[^0-9a-f]*'
                                 AND sourceId<>'00000000000000000000000000000000'),
    baseRevision TEXT NOT NULL CHECK(length(baseRevision)=32 AND baseRevision NOT GLOB '*[^0-9a-f]*'
                                     AND baseRevision<>'00000000000000000000000000000000'),
    land INTEGER NOT NULL CHECK(land>0),
    centerX INTEGER NOT NULL CHECK(centerX BETWEEN -1048573 AND 1048573),
    centerZ INTEGER NOT NULL CHECK(centerZ BETWEEN -1048573 AND 1048573),
    oldWidth INTEGER NOT NULL,
    newWidth INTEGER NOT NULL,
    repMin INTEGER NOT NULL,
    price INTEGER NOT NULL,
    epoch TEXT NOT NULL CHECK(length(epoch)=32 AND epoch NOT GLOB '*[^0-9a-f]*'
                              AND epoch<>'00000000000000000000000000000000'),
    session INTEGER NOT NULL CHECK(session>0),
    state INTEGER NOT NULL CHECK(state IN (1,2,3,4,5)),
    holdTx TEXT UNIQUE REFERENCES transactions(transactionId),
    releaseTx TEXT UNIQUE REFERENCES transactions(transactionId),
    attemptId TEXT UNIQUE CHECK(length(attemptId)=32 AND attemptId NOT GLOB '*[^0-9a-f]*'
                                AND attemptId<>'00000000000000000000000000000000'),
    worldReceipt TEXT UNIQUE CHECK(worldReceipt=orderId),
    finalKey TEXT UNIQUE CHECK(length(finalKey)=32 AND finalKey NOT GLOB '*[^0-9a-f]*'
                               AND finalKey<>'00000000000000000000000000000000'),
    openedAt INTEGER NOT NULL CHECK(openedAt>0),
    changedAt INTEGER NOT NULL CHECK(changedAt>=openedAt),
    CHECK((oldWidth=32 AND newWidth=48 AND repMin=100 AND price=80000) OR
          (oldWidth=48 AND newWidth=64 AND repMin=300 AND price=200000) OR
          (oldWidth=64 AND newWidth=96 AND repMin=800 AND price=500000)),
    CHECK((state=1 AND holdTx IS NOT NULL AND releaseTx IS NULL AND attemptId IS NULL AND worldReceipt IS NULL AND finalKey IS NULL) OR
          (state=2 AND holdTx IS NOT NULL AND releaseTx IS NULL AND attemptId IS NOT NULL AND worldReceipt IS NULL AND finalKey IS NULL) OR
          (state=3 AND holdTx IS NOT NULL AND releaseTx IS NULL AND attemptId IS NOT NULL AND worldReceipt IS NOT NULL AND finalKey IS NOT NULL) OR
          (state=4 AND holdTx IS NOT NULL AND releaseTx IS NOT NULL AND attemptId IS NULL AND worldReceipt IS NULL AND finalKey IS NOT NULL) OR
          (state=5 AND holdTx IS NULL AND releaseTx IS NULL AND attemptId IS NULL AND worldReceipt IS NULL AND finalKey IS NOT NULL))
) STRICT;
CREATE UNIQUE INDEX world_land_one_open_per_owner ON world_land_expansion_holds(playerUuid) WHERE state IN (1,2);
CREATE UNIQUE INDEX world_land_one_consumed_revision ON world_land_expansion_holds(worldId,land,baseRevision) WHERE state IN (1,2,3);
CREATE TRIGGER world_land_immutable_terms BEFORE UPDATE ON world_land_expansion_holds
WHEN OLD.id IS NOT NEW.id OR OLD.orderId IS NOT NEW.orderId OR OLD.playerUuid IS NOT NEW.playerUuid OR
     OLD.worldId IS NOT NEW.worldId OR OLD.sourceId IS NOT NEW.sourceId OR OLD.baseRevision IS NOT NEW.baseRevision OR
     OLD.land IS NOT NEW.land OR OLD.centerX IS NOT NEW.centerX OR OLD.centerZ IS NOT NEW.centerZ OR
     OLD.oldWidth IS NOT NEW.oldWidth OR OLD.newWidth IS NOT NEW.newWidth OR OLD.repMin IS NOT NEW.repMin OR
     OLD.price IS NOT NEW.price OR OLD.epoch IS NOT NEW.epoch OR OLD.session IS NOT NEW.session OR
     OLD.holdTx IS NOT NEW.holdTx OR OLD.openedAt IS NOT NEW.openedAt OR OLD.changedAt>NEW.changedAt OR
     NOT ((OLD.state=1 AND NEW.state IN (2,4)) OR
          (OLD.state=2 AND NEW.state=3 AND OLD.attemptId=NEW.attemptId))
BEGIN SELECT RAISE(ABORT,'invalid exact land escrow transition'); END;
CREATE TRIGGER world_land_retain_original BEFORE DELETE ON world_land_expansion_holds
BEGIN SELECT RAISE(ABORT,'exact land escrow originals are retained'); END;
PRAGMA user_version=25;
)SQL";
} // namespace eternal::core::detail
