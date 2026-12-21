#pragma once
#include <string_view>

namespace eternal::core::detail {
inline constexpr std::string_view schemaV22 = R"SQL(
-- Independent fixed prepay for the authenticated inviter, exact accepted pair and landing.
CREATE TABLE world_pair_holds(
    id INTEGER PRIMARY KEY,
    orderId TEXT NOT NULL UNIQUE CHECK(length(orderId)=32 AND orderId NOT GLOB '*[^0-9a-f]*'
                                       AND orderId<>'00000000000000000000000000000000'),
    playerUuid TEXT NOT NULL REFERENCES players(uuid),
    worldId TEXT NOT NULL CHECK(length(worldId)=32 AND worldId NOT GLOB '*[^0-9a-f]*'
                                AND worldId<>'00000000000000000000000000000000'),
    invitationId TEXT NOT NULL CHECK(length(invitationId)=32 AND invitationId NOT GLOB '*[^0-9a-f]*'
                                AND invitationId<>'00000000000000000000000000000000'),
    peerId TEXT NOT NULL CHECK(length(peerId)=32 AND peerId NOT GLOB '*[^0-9a-f]*'
                                AND peerId<>'00000000000000000000000000000000'),
    peerSession INTEGER NOT NULL CHECK(peerSession>0),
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
    CHECK((state=1 AND attemptId IS NULL AND arrivalId IS NULL AND releaseTx IS NULL) OR
          (state=2 AND attemptId IS NOT NULL AND arrivalId IS NULL AND releaseTx IS NULL) OR
          (state=3 AND attemptId IS NOT NULL AND arrivalId IS NOT NULL AND releaseTx IS NULL) OR
          (state=4 AND attemptId IS NULL AND arrivalId IS NULL AND releaseTx IS NOT NULL))
) STRICT;
CREATE UNIQUE INDEX world_pair_one_open_per_player ON world_pair_holds(playerUuid)
WHERE state IN (1,2);
CREATE UNIQUE INDEX world_pair_one_original_invitation ON world_pair_holds(invitationId);
CREATE TRIGGER world_pair_hold_fixed BEFORE UPDATE ON world_pair_holds
WHEN OLD.id IS NOT NEW.id OR OLD.orderId IS NOT NEW.orderId OR OLD.playerUuid IS NOT NEW.playerUuid OR
     OLD.worldId IS NOT NEW.worldId OR OLD.invitationId IS NOT NEW.invitationId OR OLD.peerId IS NOT NEW.peerId OR OLD.peerSession IS NOT NEW.peerSession OR
     OLD.x IS NOT NEW.x OR OLD.y IS NOT NEW.y OR OLD.z IS NOT NEW.z OR OLD.epoch IS NOT NEW.epoch OR
     OLD.session IS NOT NEW.session OR OLD.holdTx IS NOT NEW.holdTx OR
     OLD.openedAt IS NOT NEW.openedAt OR OLD.openedTick IS NOT NEW.openedTick OR
     OLD.changedAt>NEW.changedAt OR OLD.changedTick>NEW.changedTick OR
     NOT ((OLD.state=1 AND NEW.state IN (2,4)) OR
          (OLD.state=2 AND NEW.state=3 AND OLD.attemptId=NEW.attemptId))
BEGIN SELECT RAISE(ABORT,'only exact world pair hold transitions are permitted'); END;
CREATE TRIGGER world_pair_hold_retained BEFORE DELETE ON world_pair_holds
BEGIN SELECT RAISE(ABORT,'world pair hold receipts are retained'); END;
PRAGMA user_version=22;
)SQL";
} // namespace eternal::core::detail
