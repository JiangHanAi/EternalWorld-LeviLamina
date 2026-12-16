#pragma once
#include "WorldHomeHoldSchema.hpp"
#include "WorldDeathFareSchema.hpp"
#include "WorldRoamFareSchema.hpp"
#include "MakeupFeeSchema.hpp"
#include "TransferGiftFundingHoldSchema.hpp"
#include "PaidTitleSchema.hpp"
#include "MakeupWalletSchema.hpp"
#include "MakeupXpPermitSchema.hpp"
#include "FenghuaSchema.hpp"
#include "WorldRemoteFareSchema.hpp"
#include <string_view>
#include "RapidGainSchema.hpp"
#include "WorldPairFareSchema.hpp"
#include "Streak15WalletSchema.hpp"
#include "WorldLandFareSchema.hpp"
#include "Streak15XpPermitSchema.hpp"
#include "NativeAssetAuditSchema.hpp"
#include "StreakPackageWalletSchema.hpp"
#include "StreakPackageXpPermitSchema.hpp"

namespace eternal::core::detail {
inline constexpr int schemaVersion = 30;
inline constexpr std::string_view schemaV1 = R"SQL(
CREATE TABLE metadata(key TEXT PRIMARY KEY,value TEXT NOT NULL) STRICT;
CREATE TABLE schema_migration(version INTEGER PRIMARY KEY,checksum TEXT NOT NULL,appliedAt INTEGER NOT NULL) STRICT;
CREATE TABLE players(uuid TEXT PRIMARY KEY,xuid TEXT NOT NULL UNIQUE) STRICT;
CREATE TABLE accounts(uuid TEXT NOT NULL REFERENCES players(uuid),asset TEXT NOT NULL CHECK(asset IN ('coin','reputation')),balance INTEGER NOT NULL DEFAULT 0 CHECK(balance>=0),PRIMARY KEY(uuid,asset)) STRICT;
CREATE TABLE roles(uuid TEXT NOT NULL REFERENCES players(uuid),role TEXT NOT NULL CHECK(role IN ('build','economy','law','content','resources','operations')),PRIMARY KEY(uuid,role)) STRICT;
CREATE TABLE transactions(transactionId TEXT PRIMARY KEY,executorScope TEXT NOT NULL CHECK(executorScope='core.domain.v1'),idempotencyKey TEXT NOT NULL,status TEXT NOT NULL CHECK(status IN ('committed')),createdAt INTEGER NOT NULL,updatedAt INTEGER NOT NULL,payload TEXT NOT NULL,requestHash TEXT NOT NULL,operation TEXT NOT NULL,actorUuid TEXT NOT NULL REFERENCES players(uuid),retryCount INTEGER NOT NULL DEFAULT 0 CHECK(retryCount>=0),UNIQUE(executorScope,actorUuid,idempotencyKey)) STRICT;
CREATE TABLE entries(id INTEGER PRIMARY KEY,transactionId TEXT NOT NULL REFERENCES transactions(transactionId),uuid TEXT NOT NULL REFERENCES players(uuid),asset TEXT NOT NULL CHECK(asset IN ('coin','reputation')),delta INTEGER NOT NULL,balanceAfter INTEGER NOT NULL CHECK(balanceAfter>=0)) STRICT;
CREATE TABLE receipts(transactionId TEXT PRIMARY KEY REFERENCES transactions(transactionId),requestHash TEXT NOT NULL,payload TEXT NOT NULL) STRICT;
CREATE TABLE audit(id INTEGER PRIMARY KEY,transactionId TEXT NOT NULL REFERENCES transactions(transactionId),actorUuid TEXT NOT NULL REFERENCES players(uuid),operation TEXT NOT NULL,reason TEXT NOT NULL,requestHash TEXT NOT NULL,createdAt INTEGER NOT NULL) STRICT;
CREATE TABLE outbox(id INTEGER PRIMARY KEY,transactionId TEXT NOT NULL REFERENCES transactions(transactionId),targetUuid TEXT NOT NULL REFERENCES players(uuid),eventType TEXT NOT NULL,payload TEXT NOT NULL,acknowledged INTEGER NOT NULL DEFAULT 0 CHECK(acknowledged IN (0,1)),createdAt INTEGER NOT NULL,acknowledgedAt INTEGER) STRICT;
CREATE INDEX outbox_pending ON outbox(acknowledged,id);
CREATE TABLE pending_receipt(transactionId TEXT PRIMARY KEY REFERENCES transactions(transactionId),status TEXT NOT NULL CHECK(status='pending_projection'),payload TEXT NOT NULL,createdAt INTEGER NOT NULL,updatedAt INTEGER NOT NULL,retryCount INTEGER NOT NULL DEFAULT 0 CHECK(retryCount>=0)) STRICT;
PRAGMA user_version=1;
)SQL";
inline constexpr std::string_view schemaV2 = R"SQL(
ALTER TABLE players ADD COLUMN playerId TEXT NOT NULL DEFAULT '';
ALTER TABLE players ADD COLUMN displayName TEXT NOT NULL DEFAULT '';
ALTER TABLE players ADD COLUMN firstSeen INTEGER NOT NULL DEFAULT 0;
ALTER TABLE players ADD COLUMN lastSeen INTEGER NOT NULL DEFAULT 0;
ALTER TABLE players ADD COLUMN identityVersion INTEGER NOT NULL DEFAULT 1 CHECK(identityVersion>0);
ALTER TABLE players ADD COLUMN permissionRevision INTEGER NOT NULL DEFAULT 1 CHECK(permissionRevision>0);
UPDATE players SET playerId='player_'||replace(uuid,'-',''),firstSeen=CAST(strftime('%s','now') AS INTEGER)*1000,lastSeen=CAST(strftime('%s','now') AS INTEGER)*1000;
CREATE UNIQUE INDEX player_id_unique ON players(playerId);
ALTER TABLE accounts ADD COLUMN revision INTEGER NOT NULL DEFAULT 0 CHECK(revision>=0);
UPDATE accounts SET revision=(SELECT count(*) FROM entries WHERE entries.uuid=accounts.uuid AND entries.asset=accounts.asset);
CREATE TABLE roles_v2(uuid TEXT NOT NULL REFERENCES players(uuid),role TEXT NOT NULL CHECK(role IN ('build','economy','law','content','resources','operations','admin','content_manager','economy_manager','builder','moderator')),PRIMARY KEY(uuid,role)) STRICT;
INSERT INTO roles_v2 SELECT uuid,role FROM roles;
DROP TABLE roles;
ALTER TABLE roles_v2 RENAME TO roles;
CREATE TABLE transactions_v2(transactionId TEXT PRIMARY KEY,executorScope TEXT NOT NULL CHECK(executorScope='core.domain.v1' OR (executorScope LIKE 'core.module.%' AND length(executorScope)=76)),idempotencyKey TEXT NOT NULL,status TEXT NOT NULL CHECK(status IN ('committed','rejected')),createdAt INTEGER NOT NULL,updatedAt INTEGER NOT NULL,payload TEXT NOT NULL,requestHash TEXT NOT NULL,operation TEXT NOT NULL,actorUuid TEXT NOT NULL REFERENCES players(uuid),retryCount INTEGER NOT NULL DEFAULT 0 CHECK(retryCount>=0),resultCode INTEGER NOT NULL DEFAULT 0,moduleId TEXT NOT NULL DEFAULT 'core',requestId TEXT NOT NULL DEFAULT '',permissionRevision INTEGER NOT NULL DEFAULT 0 CHECK(permissionRevision>=0),UNIQUE(executorScope,actorUuid,idempotencyKey)) STRICT;
INSERT INTO transactions_v2(transactionId,executorScope,idempotencyKey,status,createdAt,updatedAt,payload,requestHash,operation,actorUuid,retryCount) SELECT transactionId,executorScope,idempotencyKey,status,createdAt,updatedAt,payload,requestHash,operation,actorUuid,retryCount FROM transactions;
DROP TABLE transactions;
ALTER TABLE transactions_v2 RENAME TO transactions;
CREATE TABLE audit_v2(id INTEGER PRIMARY KEY,transactionId TEXT REFERENCES transactions(transactionId),actorUuid TEXT REFERENCES players(uuid),operation TEXT NOT NULL,reason TEXT NOT NULL,requestHash TEXT NOT NULL,createdAt INTEGER NOT NULL,moduleId TEXT NOT NULL DEFAULT 'core',targetUuid TEXT NOT NULL DEFAULT '',resultCode INTEGER NOT NULL DEFAULT 0,requestId TEXT NOT NULL DEFAULT '',permissionRevision INTEGER NOT NULL DEFAULT 0 CHECK(permissionRevision>=0)) STRICT;
INSERT INTO audit_v2(id,transactionId,actorUuid,operation,reason,requestHash,createdAt) SELECT id,transactionId,actorUuid,operation,reason,requestHash,createdAt FROM audit;
DROP TABLE audit;
ALTER TABLE audit_v2 RENAME TO audit;
CREATE TABLE denial_audit_budget(actorKey TEXT NOT NULL,moduleId TEXT NOT NULL,operation TEXT NOT NULL,day INTEGER NOT NULL,totalCount INTEGER NOT NULL CHECK(totalCount>0),detailedCount INTEGER NOT NULL CHECK(detailedCount>=0 AND detailedCount<=64),PRIMARY KEY(actorKey,moduleId,operation,day)) STRICT;
CREATE TABLE outbox_consumers(consumerId TEXT PRIMARY KEY,createdAt INTEGER NOT NULL) STRICT;
CREATE TABLE outbox_delivery(consumerId TEXT NOT NULL REFERENCES outbox_consumers(consumerId),eventId INTEGER NOT NULL REFERENCES outbox(id),status TEXT NOT NULL DEFAULT 'pending' CHECK(status IN ('pending','retry','offline','acknowledged')),retryCount INTEGER NOT NULL DEFAULT 0 CHECK(retryCount>=0),nextAttemptAt INTEGER NOT NULL DEFAULT 0,lastError TEXT NOT NULL DEFAULT '',acknowledgedAt INTEGER,PRIMARY KEY(consumerId,eventId)) STRICT;
CREATE INDEX outbox_delivery_pending ON outbox_delivery(consumerId,status,nextAttemptAt,eventId);
PRAGMA user_version=2;
)SQL";
inline constexpr std::string_view schemaV3 = R"SQL(
-- System expiry/refund acts on an existing escrow, not as an Owner or player.
CREATE TABLE transactions_v3(
    transactionId TEXT PRIMARY KEY,
    executorScope TEXT NOT NULL CHECK(executorScope='core.domain.v1' OR (executorScope LIKE 'core.module.%' AND length(executorScope)=76)),
    idempotencyKey TEXT NOT NULL,
    status TEXT NOT NULL CHECK(status IN ('committed','rejected')),
    createdAt INTEGER NOT NULL,updatedAt INTEGER NOT NULL,
    payload TEXT NOT NULL,requestHash TEXT NOT NULL,operation TEXT NOT NULL,
    actorUuid TEXT REFERENCES players(uuid),
    retryCount INTEGER NOT NULL DEFAULT 0 CHECK(retryCount>=0),
    resultCode INTEGER NOT NULL DEFAULT 0,moduleId TEXT NOT NULL DEFAULT 'core',
    requestId TEXT NOT NULL DEFAULT '',permissionRevision INTEGER NOT NULL DEFAULT 0 CHECK(permissionRevision>=0),
    CHECK((actorUuid IS NULL)=(operation='gift_refund')),
    UNIQUE(executorScope,actorUuid,idempotencyKey)
) STRICT;
INSERT INTO transactions_v3 SELECT * FROM transactions;
DROP TABLE transactions;
ALTER TABLE transactions_v3 RENAME TO transactions;
CREATE UNIQUE INDEX system_gift_refund_once ON transactions(executorScope,idempotencyKey) WHERE actorUuid IS NULL;

CREATE TABLE coin_gift_escrow(
    giftId TEXT PRIMARY KEY REFERENCES transactions(transactionId),
    sender TEXT NOT NULL REFERENCES players(uuid),
    shareMinor INTEGER NOT NULL CHECK(shareMinor>=1000),
    slots INTEGER NOT NULL CHECK(slots BETWEEN 3 AND 20),
    remaining INTEGER NOT NULL CHECK(remaining BETWEEN 0 AND slots),
    expiresAt INTEGER NOT NULL,
    closedBy TEXT UNIQUE REFERENCES transactions(transactionId),
    CHECK(shareMinor*slots<=300000),
    CHECK(closedBy IS NULL OR remaining=0)
) STRICT;
CREATE INDEX gift_due ON coin_gift_escrow(expiresAt,giftId) WHERE remaining>0 AND closedBy IS NULL;
CREATE TABLE coin_gift_claims(
    giftId TEXT NOT NULL REFERENCES coin_gift_escrow(giftId),
    recipient TEXT NOT NULL REFERENCES players(uuid),
    transactionId TEXT NOT NULL UNIQUE REFERENCES transactions(transactionId),
    PRIMARY KEY(giftId,recipient)
) STRICT;
PRAGMA user_version=3;
)SQL";
inline constexpr std::string_view schemaV4 = R"SQL(
CREATE TABLE life_checkin_ledger(
    playerUuid TEXT NOT NULL REFERENCES players(uuid),
    serviceDay INTEGER NOT NULL CHECK(serviceDay>=0),
    worldInstance TEXT NOT NULL CHECK(length(worldInstance)=32 AND worldInstance NOT GLOB '*[^0-9a-f]*'
                                      AND worldInstance<>'00000000000000000000000000000000'),
    claimId TEXT NOT NULL UNIQUE CHECK(length(claimId)=32 AND claimId NOT GLOB '*[^0-9a-f]*'
                                      AND claimId<>'00000000000000000000000000000000'),
    planVersion INTEGER NOT NULL CHECK(planVersion=1),
    baseCoinMinor INTEGER NOT NULL CHECK(baseCoinMinor BETWEEN 8000 AND 16000 AND baseCoinMinor%100=0),
    extraCoinMinor INTEGER NOT NULL CHECK(extraCoinMinor=0 OR
                                     (extraCoinMinor BETWEEN 5000 AND 10000 AND extraCoinMinor%100=0)),
    reputation INTEGER NOT NULL CHECK(reputation=10),
    transactionId TEXT NOT NULL UNIQUE REFERENCES transactions(transactionId),
    coinEntryId INTEGER NOT NULL UNIQUE REFERENCES entries(id),
    reputationEntryId INTEGER NOT NULL UNIQUE REFERENCES entries(id),
    committedAt INTEGER NOT NULL CHECK(committedAt>0),
    PRIMARY KEY(playerUuid,serviceDay),
    CHECK(coinEntryId<>reputationEntryId)
) STRICT;
PRAGMA user_version=4;
)SQL";
inline constexpr std::string_view schemaV5 = R"SQL(
-- World and claim identify the authoritative original; the player PK prevents
-- another first-join credit after a different world or a Life claim restore.
CREATE TABLE life_starter_silver(
    playerUuid TEXT PRIMARY KEY REFERENCES players(uuid),
    worldInstance TEXT NOT NULL CHECK(length(worldInstance)=32 AND worldInstance NOT GLOB '*[^0-9a-f]*'
                                      AND worldInstance<>'00000000000000000000000000000000'),
    claimId TEXT NOT NULL UNIQUE CHECK(length(claimId)=32 AND claimId NOT GLOB '*[^0-9a-f]*'
                                      AND claimId<>'00000000000000000000000000000000'),
    transactionId TEXT NOT NULL UNIQUE REFERENCES transactions(transactionId),
    entryId INTEGER NOT NULL UNIQUE REFERENCES entries(id),
    committedAt INTEGER NOT NULL CHECK(committedAt>0)
) STRICT;
CREATE INDEX entries_transaction ON entries(transactionId);
PRAGMA user_version=5;
)SQL";
inline constexpr std::string_view schemaV6 = R"SQL(
-- No history is inferred. Only the real player creation path inserts a fact,
-- in the same transaction that establishes the stable identity and accounts.
CREATE TABLE life_first_join_origin(
    playerUuid TEXT PRIMARY KEY REFERENCES players(uuid),
    firstSeen INTEGER NOT NULL CHECK(firstSeen BETWEEN 259200000 AND 253402271999999)
) STRICT;
CREATE TRIGGER life_first_join_origin_immutable BEFORE UPDATE ON life_first_join_origin
BEGIN SELECT RAISE(ABORT,'first join origin is immutable'); END;
PRAGMA user_version=6;
)SQL";
inline constexpr std::string_view schemaV7 = R"SQL(
-- Keep ledger lookup per sender bounded; only committed successful transfers
-- can cause an isolated incident. Existing transfers are not backfilled.
CREATE INDEX transfer_incident_sender_time ON transactions(actorUuid,createdAt DESC)
WHERE operation='transfer' AND status='committed' AND resultCode=0;
CREATE TABLE transfer_frequency_incidents(
    id INTEGER PRIMARY KEY,
    transactionId TEXT NOT NULL UNIQUE REFERENCES transactions(transactionId),
    fromExclusive INTEGER NOT NULL CHECK(fromExclusive>=0),
    crossedAt INTEGER NOT NULL CHECK(crossedAt-fromExclusive=300000),
    committedCount INTEGER NOT NULL CHECK(committedCount=11)
) STRICT;
CREATE TRIGGER transfer_frequency_incidents_no_update BEFORE UPDATE ON transfer_frequency_incidents
BEGIN SELECT RAISE(ABORT,'transfer frequency incident is immutable'); END;
CREATE TRIGGER transfer_frequency_incidents_no_delete BEFORE DELETE ON transfer_frequency_incidents
BEGIN SELECT RAISE(ABORT,'transfer frequency incident is retained'); END;
CREATE TABLE transfer_frequency_console_cursor(
    id INTEGER PRIMARY KEY CHECK(id=1),
    reservedThrough INTEGER NOT NULL CHECK(reservedThrough>=0)
) STRICT;
INSERT INTO transfer_frequency_console_cursor VALUES(1,0);
PRAGMA user_version=7;
)SQL";
inline constexpr std::string_view schemaV8 = R"SQL(
-- Native validation only: exact coin/reputation settlement for one prepared
-- original. Independent natural scope prevents duplication after a restore.
CREATE TABLE isolated_authorized_rewards(
    purpose INTEGER NOT NULL CHECK(purpose IN (1,2)),
    playerUuid TEXT NOT NULL REFERENCES players(uuid),
    scopeId TEXT NOT NULL CHECK(length(scopeId)=32),
    originId TEXT NOT NULL CHECK(length(originId)=32),
    authorizationId TEXT NOT NULL CHECK(length(authorizationId)=32),
    worldId TEXT NOT NULL CHECK(length(worldId)=32),
    definitionKey TEXT NOT NULL CHECK(length(definitionKey) BETWEEN 1 AND 64),
    definitionRevision INTEGER NOT NULL CHECK(definitionRevision>0),
    scopeStart INTEGER NOT NULL,
    scopeEnd INTEGER NOT NULL,
    coinMinor INTEGER NOT NULL CHECK(coinMinor BETWEEN 0 AND 1000000),
    reputation INTEGER NOT NULL CHECK(reputation BETWEEN 0 AND 10000),
    orderId TEXT NOT NULL UNIQUE CHECK(length(orderId)=32),
    transactionId TEXT NOT NULL UNIQUE REFERENCES transactions(transactionId),
    coinEntryId INTEGER UNIQUE REFERENCES entries(id),
    reputationEntryId INTEGER UNIQUE REFERENCES entries(id),
    completedAt INTEGER NOT NULL CHECK(completedAt>0),
    PRIMARY KEY(purpose,playerUuid,scopeId),
    UNIQUE(purpose,playerUuid,originId),
    UNIQUE(purpose,playerUuid,authorizationId),
    CHECK((purpose=1 AND scopeStart>0 AND scopeEnd>scopeStart) OR
          (purpose=2 AND scopeStart=0 AND scopeEnd=0)),
    CHECK((coinMinor=0)=(coinEntryId IS NULL)),
    CHECK((reputation=0)=(reputationEntryId IS NULL)),
    CHECK(coinMinor>0 OR reputation>0)
) STRICT;
CREATE INDEX isolated_authorized_rewards_policy ON isolated_authorized_rewards(
    purpose,worldId,definitionKey,definitionRevision,scopeStart,scopeEnd
);
CREATE TRIGGER isolated_authorized_rewards_fixed BEFORE UPDATE ON isolated_authorized_rewards
BEGIN SELECT RAISE(ABORT,'isolated reward proof is immutable'); END;
CREATE TRIGGER isolated_authorized_rewards_retained BEFORE DELETE ON isolated_authorized_rewards
BEGIN SELECT RAISE(ABORT,'isolated reward proof is retained'); END;
PRAGMA user_version=8;
)SQL";
inline constexpr std::string_view schemaV9 = R"SQL(
-- This is a one-time native execution permit, not an XP or currency receipt.
CREATE TABLE isolated_commission_xp_permits(
    playerUuid TEXT NOT NULL REFERENCES players(uuid),
    scopeId TEXT NOT NULL CHECK(length(scopeId)=32),
    originId TEXT NOT NULL CHECK(length(originId)=32),
    authorizationId TEXT NOT NULL CHECK(length(authorizationId)=32),
    worldId TEXT NOT NULL CHECK(length(worldId)=32),
    definitionKey TEXT NOT NULL CHECK(length(definitionKey) BETWEEN 1 AND 64),
    definitionRevision INTEGER NOT NULL CHECK(definitionRevision>0),
    scopeStart INTEGER NOT NULL CHECK(scopeStart>0),
    scopeEnd INTEGER NOT NULL CHECK(scopeEnd>scopeStart),
    xpAmount INTEGER NOT NULL CHECK(xpAmount BETWEEN 1 AND 1000000),
    beforeXp INTEGER NOT NULL CHECK(beforeXp BETWEEN 0 AND 1000000000),
    coinMinor INTEGER NOT NULL CHECK(coinMinor BETWEEN 0 AND 1000000),
    reputation INTEGER NOT NULL CHECK(reputation BETWEEN 0 AND 10000),
    currencyTx TEXT UNIQUE REFERENCES isolated_authorized_rewards(transactionId),
    permitId TEXT NOT NULL UNIQUE CHECK(length(permitId)=32),
    issuedAt INTEGER NOT NULL CHECK(issuedAt>=scopeStart),
    expiresAt INTEGER NOT NULL CHECK(expiresAt>issuedAt AND expiresAt<=scopeEnd AND expiresAt-issuedAt<=15000),
    seal TEXT NOT NULL UNIQUE CHECK(length(seal)=64 AND seal NOT GLOB '*[^0-9a-f]*'),
    PRIMARY KEY(playerUuid,scopeId),
    UNIQUE(playerUuid,originId),
    UNIQUE(playerUuid,authorizationId),
    CHECK((coinMinor=0 AND reputation=0)=(currencyTx IS NULL))
) STRICT;
CREATE INDEX isolated_commission_xp_permit_budget ON isolated_commission_xp_permits(worldId,definitionKey,scopeStart);
CREATE TRIGGER isolated_commission_xp_permit_immutable BEFORE UPDATE ON isolated_commission_xp_permits
BEGIN SELECT RAISE(ABORT,'commission XP permit is immutable'); END;
CREATE TRIGGER isolated_commission_xp_permit_retained BEFORE DELETE ON isolated_commission_xp_permits
BEGIN SELECT RAISE(ABORT,'commission XP permit must be retained'); END;
PRAGMA user_version=9;
)SQL";
inline constexpr std::string_view schemaV10 = R"SQL(
-- A signed operator receipt is a workflow record, not a sanction.
CREATE TABLE transfer_frequency_acknowledgements(
    incidentId INTEGER PRIMARY KEY REFERENCES transfer_frequency_incidents(id),
    operatorUuid TEXT NOT NULL REFERENCES players(uuid),
    requestId TEXT NOT NULL CHECK(length(requestId)=32 AND requestId NOT GLOB '*[^0-9a-f]*'
                                  AND requestId<>'00000000000000000000000000000000'),
    identityVersion INTEGER NOT NULL CHECK(identityVersion>0),
    permissionRevision INTEGER NOT NULL CHECK(permissionRevision>0),
    reason TEXT NOT NULL CHECK(length(CAST(reason AS BLOB)) BETWEEN 1 AND 256),
    acknowledgedAt INTEGER NOT NULL CHECK(acknowledgedAt>0),
    UNIQUE(operatorUuid,requestId)
) STRICT;
CREATE TRIGGER transfer_frequency_acknowledgement_fixed BEFORE UPDATE ON transfer_frequency_acknowledgements
BEGIN SELECT RAISE(ABORT,'transfer incident acknowledgement is immutable'); END;
CREATE TRIGGER transfer_frequency_acknowledgement_retained BEFORE DELETE ON transfer_frequency_acknowledgements
BEGIN SELECT RAISE(ABORT,'transfer incident acknowledgement is retained'); END;
PRAGMA user_version=10;
)SQL";
inline constexpr std::string_view schemaV11 = R"SQL(
-- Narrow trial: the qualifying incident may pause only new outgoing transfers.
CREATE TABLE transfer_frequency_holds(
    incidentId INTEGER PRIMARY KEY REFERENCES transfer_frequency_incidents(id),
    senderUuid TEXT NOT NULL REFERENCES players(uuid),
    startsAt INTEGER NOT NULL CHECK(startsAt>0),
    expiresAt INTEGER NOT NULL CHECK(expiresAt-startsAt BETWEEN 1 AND 4294967295)
) STRICT;
-- Disposable, indexed active projection. The two surrounding history tables
-- are authoritative; this projection must change in the same transaction.
CREATE TABLE transfer_frequency_active_holds(
    senderUuid TEXT PRIMARY KEY REFERENCES players(uuid),
    incidentId INTEGER NOT NULL UNIQUE REFERENCES transfer_frequency_holds(incidentId),
    expiresAt INTEGER NOT NULL CHECK(expiresAt>0)
) STRICT;
CREATE INDEX transfer_frequency_expiry ON transfer_frequency_active_holds(expiresAt,incidentId);
CREATE TABLE transfer_frequency_hold_ends(
    incidentId INTEGER PRIMARY KEY REFERENCES transfer_frequency_holds(incidentId),
    action TEXT NOT NULL CHECK(action IN ('released','expired')),
    effectiveAt INTEGER NOT NULL CHECK(effectiveAt>0),
    recordedAt INTEGER NOT NULL CHECK(recordedAt>=effectiveAt),
    operatorUuid TEXT REFERENCES players(uuid),
    requestId TEXT,
    identityVersion INTEGER,
    permissionRevision INTEGER,
    reason TEXT,
    UNIQUE(operatorUuid,requestId),
    CHECK((action='expired' AND operatorUuid IS NULL AND requestId IS NULL AND identityVersion IS NULL
       AND permissionRevision IS NULL AND reason IS NULL) OR
       (action='released' AND effectiveAt=recordedAt AND operatorUuid IS NOT NULL AND
        requestId IS NOT NULL AND length(requestId)=32 AND requestId NOT GLOB '*[^0-9a-f]*' AND
        requestId<>'00000000000000000000000000000000' AND identityVersion IS NOT NULL AND identityVersion>0 AND
        permissionRevision IS NOT NULL AND permissionRevision>0 AND
        reason IS NOT NULL AND length(CAST(reason AS BLOB)) BETWEEN 1 AND 256))
) STRICT;
CREATE TRIGGER transfer_frequency_hold_fixed BEFORE UPDATE ON transfer_frequency_holds
BEGIN SELECT RAISE(ABORT,'transfer hold is immutable'); END;
CREATE TRIGGER transfer_frequency_hold_retained BEFORE DELETE ON transfer_frequency_holds
BEGIN SELECT RAISE(ABORT,'transfer hold is retained'); END;
CREATE TRIGGER transfer_frequency_hold_end_fixed BEFORE UPDATE ON transfer_frequency_hold_ends
BEGIN SELECT RAISE(ABORT,'transfer hold ending is immutable'); END;
CREATE TRIGGER transfer_frequency_hold_end_retained BEFORE DELETE ON transfer_frequency_hold_ends
BEGIN SELECT RAISE(ABORT,'transfer hold ending is retained'); END;
PRAGMA user_version=11;
)SQL";
inline constexpr std::string_view schemaV13 = R"SQL(
-- Canonical single-stack isolated acquisition credit; source IDs do not alias one another by order restore.
CREATE TABLE isolated_acquisition_earnings(
    legacyKey TEXT PRIMARY KEY CHECK(length(legacyKey)=32),
    quote TEXT NOT NULL UNIQUE CHECK(length(quote)=32),
    custody TEXT NOT NULL UNIQUE CHECK(length(custody)=32),
    approval TEXT NOT NULL UNIQUE CHECK(length(approval)=32),
    playerUuid TEXT NOT NULL REFERENCES players(uuid),
    attempt TEXT NOT NULL UNIQUE CHECK(length(attempt)=32),
    transactionId TEXT NOT NULL UNIQUE REFERENCES transactions(transactionId),
    entryId INTEGER NOT NULL UNIQUE REFERENCES entries(id),
    stagedAt INTEGER NOT NULL CHECK(stagedAt>0),
    completedAt INTEGER NOT NULL CHECK(completedAt>=stagedAt)
) STRICT;
CREATE INDEX acquisition_legacy_original ON transactions(idempotencyKey)
WHERE moduleId='commerce' AND operation='adjust_asset';
CREATE TRIGGER isolated_acquisition_earnings_fixed BEFORE UPDATE ON isolated_acquisition_earnings
BEGIN SELECT RAISE(ABORT,'acquisition Core receipt is immutable'); END;
CREATE TRIGGER isolated_acquisition_earnings_retained BEFORE DELETE ON isolated_acquisition_earnings
BEGIN SELECT RAISE(ABORT,'acquisition Core receipt is retained'); END;
PRAGMA user_version=13;
)SQL";
} // namespace eternal::core::detail
