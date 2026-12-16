#pragma once
#include <string_view>

namespace eternal::commerce::detail {
inline constexpr int schemaVersion = 32;
inline constexpr std::string_view schemaV1 = R"SQL(
CREATE TABLE metadata(key TEXT PRIMARY KEY,value TEXT NOT NULL) STRICT;
CREATE TABLE schema_migration(version INTEGER PRIMARY KEY,checksum TEXT NOT NULL,appliedAt INTEGER NOT NULL) STRICT;
CREATE TABLE gifts(id INTEGER PRIMARY KEY,creatorUuid TEXT NOT NULL,shareMinor INTEGER NOT NULL CHECK(shareMinor>=1000),recipients INTEGER NOT NULL CHECK(recipients>=3 AND recipients<=20),totalMinor INTEGER NOT NULL CHECK(totalMinor>0),feeMinor INTEGER NOT NULL CHECK(feeMinor>=0),expiresAtMs INTEGER NOT NULL,status TEXT NOT NULL DEFAULT 'open' CHECK(status IN ('open','settled','expired')),createdAtMs INTEGER NOT NULL) STRICT;
CREATE TABLE gift_participants(giftId INTEGER NOT NULL REFERENCES gifts(id),playerUuid TEXT NOT NULL,shareMinor INTEGER NOT NULL CHECK(shareMinor>=1000),claimedAtMs INTEGER NOT NULL,PRIMARY KEY(giftId,playerUuid)) STRICT;
CREATE INDEX gifts_open ON gifts(status,expiresAtMs);
PRAGMA user_version=1;
)SQL";
inline constexpr std::string_view schemaV2 = R"SQL(
CREATE TABLE transfer_allowance(playerUuid TEXT NOT NULL,day INTEGER NOT NULL,exemptUsedMinor INTEGER NOT NULL DEFAULT 0 CHECK(exemptUsedMinor>=0),PRIMARY KEY(playerUuid,day)) STRICT;
CREATE TABLE transfers(id INTEGER PRIMARY KEY,senderUuid TEXT NOT NULL,amountMinor INTEGER NOT NULL CHECK(amountMinor>0),taxFreeMinor INTEGER NOT NULL CHECK(taxFreeMinor>=0),taxableMinor INTEGER NOT NULL CHECK(taxableMinor>=0),taxMinor INTEGER NOT NULL CHECK(taxMinor>=0),netMinor INTEGER NOT NULL CHECK(netMinor>=0),idempotencyKey TEXT NOT NULL,day INTEGER NOT NULL,createdAtMs INTEGER NOT NULL,UNIQUE(senderUuid,idempotencyKey)) STRICT;
PRAGMA user_version=2;
)SQL";
inline constexpr std::string_view schemaV3 = R"SQL(
CREATE TABLE consignments(id INTEGER PRIMARY KEY,sellerUuid TEXT NOT NULL,item TEXT NOT NULL,nbt TEXT NOT NULL,displayName TEXT NOT NULL,priceMinor INTEGER NOT NULL CHECK(priceMinor>0),listedAtMs INTEGER NOT NULL,expiresAtMs INTEGER NOT NULL,status TEXT NOT NULL DEFAULT 'listed' CHECK(status IN ('listed','sold','returned','cancelled')),buyerUuid TEXT,soldAtMs INTEGER) STRICT;
CREATE INDEX consignments_status ON consignments(status,expiresAtMs);
PRAGMA user_version=3;
)SQL";
inline constexpr std::string_view schemaV4 = R"SQL(
CREATE TABLE acquisition_quota(playerUuid TEXT NOT NULL,day INTEGER NOT NULL,usedMinor INTEGER NOT NULL DEFAULT 0 CHECK(usedMinor>=0),PRIMARY KEY(playerUuid,day)) STRICT;
CREATE TABLE acquisitions(id INTEGER PRIMARY KEY,requesterUuid TEXT NOT NULL,item TEXT NOT NULL,amountMinor INTEGER NOT NULL CHECK(amountMinor>0),idempotencyKey TEXT NOT NULL,day INTEGER NOT NULL,status TEXT NOT NULL DEFAULT 'open' CHECK(status IN ('open','fulfilled','cancelled')),createdAtMs INTEGER NOT NULL,UNIQUE(requesterUuid,idempotencyKey)) STRICT;
PRAGMA user_version=4;
)SQL";
inline constexpr std::string_view schemaV5 = R"SQL(
CREATE TABLE delivery_requests(id INTEGER PRIMARY KEY,playerUuid TEXT NOT NULL,item TEXT NOT NULL,nbt TEXT NOT NULL,source TEXT NOT NULL,status TEXT NOT NULL DEFAULT 'pending' CHECK(status IN ('pending','delivering','delivered','reconciling')),attemptCount INTEGER NOT NULL DEFAULT 0 CHECK(attemptCount>=0),createdAtMs INTEGER NOT NULL,updatedAtMs INTEGER NOT NULL,lastError TEXT NOT NULL DEFAULT '') STRICT;
CREATE INDEX delivery_pending ON delivery_requests(status,updatedAtMs);
PRAGMA user_version=5;
)SQL";
inline constexpr std::string_view schemaV6 = R"SQL(
CREATE TABLE settlements(actor TEXT NOT NULL,requestId TEXT NOT NULL,resource TEXT NOT NULL,payloadHash TEXT NOT NULL,createdAtMs INTEGER NOT NULL,committed INTEGER NOT NULL DEFAULT 0 CHECK(committed IN (0,1)),PRIMARY KEY(actor,requestId)) STRICT;
CREATE UNIQUE INDEX settlement_pending ON settlements(resource) WHERE committed=0;
PRAGMA user_version=6;
)SQL";
inline constexpr std::string_view schemaV7 = R"SQL(
CREATE TABLE acquisition_details(acquisitionId INTEGER PRIMARY KEY REFERENCES acquisitions(id),category TEXT NOT NULL CHECK(category IN ('crop','wood_stone','iron_ingot','mob_drops')),quantity INTEGER NOT NULL CHECK(quantity>0 AND quantity<=320)) STRICT;
PRAGMA user_version=7;
)SQL";
inline constexpr std::string_view schemaV8 = R"SQL(
CREATE TABLE gift_receipts(
    id INTEGER PRIMARY KEY,
    giftId INTEGER NOT NULL REFERENCES gifts(id),
    kind TEXT NOT NULL CHECK(kind IN ('fund','claim','pay','refund')),
    actor TEXT NOT NULL,
    requestId TEXT NOT NULL,
    target TEXT NOT NULL,
    amountMinor INTEGER NOT NULL CHECK(amountMinor>0),
    CHECK(kind IN ('pay','refund') OR actor=target),
    UNIQUE(actor,requestId),
    UNIQUE(giftId,kind,target),
    FOREIGN KEY(actor,requestId) REFERENCES settlements(actor,requestId)
) STRICT;
CREATE UNIQUE INDEX gift_once ON gift_receipts(giftId,kind) WHERE kind IN ('fund','refund');
PRAGMA user_version=8;
)SQL";
inline constexpr std::string_view schemaV9 = R"SQL(
CREATE TABLE commerce_events(
    eventId INTEGER PRIMARY KEY CHECK(eventId>0),
    receiptId TEXT NOT NULL CHECK(length(receiptId)=32),
    recordedAtMs INTEGER NOT NULL CHECK(recordedAtMs>=0)
) STRICT;
CREATE TABLE consignment_custody(
    reference TEXT PRIMARY KEY,
    sellerUuid TEXT NOT NULL,
    item TEXT NOT NULL,
    nbt TEXT NOT NULL,
    displayName TEXT NOT NULL,
    receivedAtMs INTEGER NOT NULL CHECK(receivedAtMs>=0),
    listingRequest TEXT,
    consignmentId INTEGER UNIQUE REFERENCES consignments(id),
    UNIQUE(sellerUuid,listingRequest),
    CHECK((listingRequest IS NULL)=(consignmentId IS NULL))
) STRICT;
CREATE UNIQUE INDEX delivery_consignment ON delivery_requests(source)
    WHERE source GLOB 'consignment:*';
CREATE TABLE delivery_reviews(
    deliveryId INTEGER NOT NULL REFERENCES delivery_requests(id),
    attempt INTEGER NOT NULL CHECK(attempt>0),
    reviewer TEXT NOT NULL,
    requestId TEXT NOT NULL,
    decision TEXT NOT NULL CHECK(decision IN ('delivered','not-delivered')),
    reviewedAtMs INTEGER NOT NULL CHECK(reviewedAtMs>=0),
    PRIMARY KEY(deliveryId,attempt),
    UNIQUE(reviewer,requestId)
) STRICT;
-- Pre-009 entries from asset notifications or unverified listings are evidence,
-- not proof of inventory custody. Never put them on an automatic issue queue.
UPDATE delivery_requests SET status='reconciling',lastError='Unverified pre-009 origin'
    WHERE (source IN ('consignment','outbox') OR source GLOB 'outbox:*')
    AND status IN ('pending','delivering');
PRAGMA user_version=9;
)SQL";
inline constexpr std::string_view schemaV10 = R"SQL(
CREATE TABLE native_custody_attempts(
    reference TEXT PRIMARY KEY,
    sellerUuid TEXT NOT NULL,
    item TEXT NOT NULL,
    nbt TEXT NOT NULL,
    displayName TEXT NOT NULL,
    slot INTEGER NOT NULL CHECK(slot BETWEEN 0 AND 8),
    startedAtMs INTEGER NOT NULL CHECK(startedAtMs>=0),
    state TEXT NOT NULL CHECK(state IN ('taking','held','not-taken','returned')),
    finishedAtMs INTEGER CHECK(finishedAtMs>=startedAtMs),
    CHECK((state='taking')=(finishedAtMs IS NULL))
) STRICT;
CREATE UNIQUE INDEX native_custody_single_pending ON native_custody_attempts(sellerUuid)
    WHERE state='taking';
CREATE TABLE native_custody_reviews(
    reference TEXT PRIMARY KEY REFERENCES native_custody_attempts(reference),
    reviewer TEXT NOT NULL,
    requestId TEXT NOT NULL,
    decision TEXT NOT NULL CHECK(decision IN ('taken','not-taken')),
    reviewedAtMs INTEGER NOT NULL CHECK(reviewedAtMs>=0),
    UNIQUE(reviewer,requestId)
) STRICT;
CREATE UNIQUE INDEX delivery_native_return ON delivery_requests(source)
    WHERE source GLOB 'custody-return:*';
CREATE INDEX delivery_by_player ON delivery_requests(playerUuid,status,id);
PRAGMA user_version=10;
)SQL";
inline constexpr std::string_view schemaV11 = R"SQL(
CREATE TABLE system_market_orders(
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    buyer TEXT NOT NULL,
    item TEXT NOT NULL,
    quantity INTEGER NOT NULL CHECK(quantity BETWEEN 1 AND 64),
    totalMinor INTEGER NOT NULL CHECK(totalMinor>0),
    createdAtMs INTEGER NOT NULL CHECK(createdAtMs>=0),
    expiresAtMs INTEGER NOT NULL CHECK(expiresAtMs>createdAtMs),
    deliveryId INTEGER UNIQUE REFERENCES delivery_requests(id)
) STRICT;
CREATE INDEX system_market_quote_limit ON system_market_orders(buyer,expiresAtMs)
    WHERE deliveryId IS NULL;
CREATE UNIQUE INDEX delivery_system_market ON delivery_requests(source)
    WHERE source GLOB 'market:*';
PRAGMA user_version=11;
)SQL";
inline constexpr std::string_view schemaV12 = R"SQL(
ALTER TABLE native_custody_attempts ADD COLUMN stackCount INTEGER NOT NULL DEFAULT 0
    CHECK(stackCount BETWEEN 0 AND 64);
CREATE TABLE acquisition_custody(
    reference TEXT PRIMARY KEY REFERENCES native_custody_attempts(reference),
    acquisitionId INTEGER NOT NULL REFERENCES acquisitions(id),
    attachedAtMs INTEGER NOT NULL CHECK(attachedAtMs>=0)
) STRICT;
CREATE INDEX acquisition_custody_parent ON acquisition_custody(acquisitionId);
PRAGMA user_version=12;
)SQL";
inline constexpr std::string_view schemaV13 = R"SQL(
ALTER TABLE native_custody_attempts ADD COLUMN saveObservation TEXT NOT NULL DEFAULT 'unknown'
    CHECK(saveObservation IN ('unknown','memory-applied'));
CREATE TABLE native_custody_save_reviews(
    reference TEXT PRIMARY KEY REFERENCES native_custody_attempts(reference),
    reviewer TEXT NOT NULL,
    requestId TEXT NOT NULL,
    decision TEXT NOT NULL CHECK(decision IN ('taken','not-taken')),
    evidenceRef TEXT NOT NULL CHECK(length(evidenceRef) BETWEEN 3 AND 128),
    reviewedAtMs INTEGER NOT NULL CHECK(reviewedAtMs>=0),
    UNIQUE(reviewer,requestId)
) STRICT;
CREATE TABLE native_parcel_save_reviews(
    deliveryId INTEGER NOT NULL REFERENCES delivery_requests(id),
    attempt INTEGER NOT NULL CHECK(attempt>0),
    reviewer TEXT NOT NULL,
    requestId TEXT NOT NULL,
    decision TEXT NOT NULL CHECK(decision IN ('delivered','not-delivered')),
    evidenceRef TEXT NOT NULL CHECK(length(evidenceRef) BETWEEN 3 AND 128),
    reviewedAtMs INTEGER NOT NULL CHECK(reviewedAtMs>=0),
    PRIMARY KEY(deliveryId,attempt),
    UNIQUE(reviewer,requestId)
) STRICT;
-- Historical in-memory success is not proof of a durable save. Keep it out of
-- the retry queue and require review of the original attempt after upgrade.
UPDATE delivery_requests
SET status='reconciling',lastError='Legacy inventory attempt lacks save evidence'
WHERE status IN ('pending','delivered') AND attemptCount>0 AND (
    ((source GLOB 'consignment:*' OR source GLOB 'custody-return:native:*') AND nbt GLOB 'bds-le1:*')
    OR (source GLOB 'market:*' AND nbt GLOB 'market-v1:*'));
PRAGMA user_version=13;
)SQL";
inline constexpr std::string_view schemaV14 = R"SQL(
CREATE TABLE system_market_reviews(
    reviewId INTEGER PRIMARY KEY AUTOINCREMENT,
    snapshotHash TEXT NOT NULL CHECK(length(snapshotHash)=64),
    decision TEXT NOT NULL CHECK(decision IN ('approve','revoke')),
    evidenceRef TEXT NOT NULL CHECK(length(evidenceRef) BETWEEN 3 AND 128),
    reviewer TEXT NOT NULL,
    requestId TEXT NOT NULL,
    reviewedAtMs INTEGER NOT NULL CHECK(reviewedAtMs>=0),
    UNIQUE(reviewer,requestId)
) STRICT;
-- Existing paid parcels and historical orders remain intact; old unapproved
-- quotes cannot start or resume a wallet mutation until reconciled.
ALTER TABLE system_market_orders ADD COLUMN approvalId INTEGER REFERENCES system_market_reviews(reviewId);
CREATE INDEX system_market_approved_quotes ON system_market_orders(buyer,approvalId,expiresAtMs)
    WHERE deliveryId IS NULL;
PRAGMA user_version=14;
)SQL";
inline constexpr std::string_view schemaV15 = R"SQL(
-- New reviews bind a real external evidence reference once, to exactly one
-- native attempt. Do not backfill or reinterpret historical Owner decisions.
CREATE TABLE native_save_proof_bindings(
    evidenceRef TEXT PRIMARY KEY COLLATE NOCASE
        CHECK(length(evidenceRef) BETWEEN 3 AND 128),
    intakeReference TEXT UNIQUE REFERENCES native_custody_save_reviews(reference)
        DEFERRABLE INITIALLY DEFERRED,
    deliveryId INTEGER,
    attempt INTEGER,
    attemptHash TEXT NOT NULL CHECK(length(attemptHash)=64 AND attemptHash NOT GLOB '*[^0-9a-f]*'),
    CHECK((intakeReference IS NOT NULL AND deliveryId IS NULL AND attempt IS NULL)
          OR (intakeReference IS NULL AND deliveryId IS NOT NULL AND attempt IS NOT NULL AND attempt>0)),
    UNIQUE(deliveryId,attempt),
    FOREIGN KEY(deliveryId,attempt) REFERENCES native_parcel_save_reviews(deliveryId,attempt)
        DEFERRABLE INITIALLY DEFERRED
) STRICT;
-- Historical references may already be reused; non-unique indexes preserve
-- those rows but prohibit issuing a new binding with any of those references.
CREATE INDEX custody_save_reviews_evidence ON native_custody_save_reviews(evidenceRef COLLATE NOCASE);
CREATE INDEX parcel_save_reviews_evidence ON native_parcel_save_reviews(evidenceRef COLLATE NOCASE);
PRAGMA user_version=15;
)SQL";
inline constexpr std::string_view schemaV16 = R"SQL(
-- Only a Core-proven buyer can stage this original order; the Owner's
-- confirmation is tied to the same receipt, not a new price or payment.
CREATE TABLE system_market_recoveries(
    orderId INTEGER PRIMARY KEY REFERENCES system_market_orders(id),
    receiptId TEXT NOT NULL UNIQUE CHECK(length(receiptId)=32 AND receiptId NOT GLOB '*[^0-9a-f]*'),
    requestedAtMs INTEGER NOT NULL CHECK(requestedAtMs>=0),
    reviewer TEXT,
    approvalRequestId TEXT,
    approvedAtMs INTEGER CHECK(approvedAtMs>=requestedAtMs),
    parcelId INTEGER UNIQUE REFERENCES delivery_requests(id),
    recoveredAtMs INTEGER CHECK(recoveredAtMs>=approvedAtMs),
    CHECK((approvedAtMs IS NULL)=(reviewer IS NULL) AND (approvedAtMs IS NULL)=(approvalRequestId IS NULL)),
    CHECK((parcelId IS NULL)=(recoveredAtMs IS NULL)),
    CHECK(parcelId IS NULL OR approvedAtMs IS NOT NULL),
    UNIQUE(reviewer,approvalRequestId)
) STRICT;
PRAGMA user_version=16;
)SQL";
inline constexpr std::string_view schemaV17 = R"SQL(
-- A single original-order journal admits either paid recovery or rejected
-- closure, never both. Preexisting rows continue to mean paid recovery.
ALTER TABLE system_market_recoveries ADD COLUMN rejectedReason TEXT
    CHECK(rejectedReason IS NULL OR
          (rejectedReason IN ('denied','limit','not-found','insufficient-funds')
           AND recoveredAtMs IS NULL AND parcelId IS NULL));
ALTER TABLE system_market_recoveries ADD COLUMN rejectedClosedAtMs INTEGER
    CHECK(rejectedClosedAtMs IS NULL OR
          (rejectedReason IS NOT NULL AND approvedAtMs IS NOT NULL AND rejectedClosedAtMs>=approvedAtMs));
PRAGMA user_version=17;
)SQL";
inline constexpr std::string_view schemaV18 = R"SQL(
-- No backfill: a fulfilled historical row alone is not proof of a Core receipt.
CREATE TABLE acquisition_credit_proofs(
    acquisitionId INTEGER PRIMARY KEY REFERENCES acquisitions(id),
    actor TEXT NOT NULL,
    settlementKey TEXT NOT NULL CHECK(length(settlementKey)=32 AND settlementKey NOT GLOB '*[^0-9a-f]*'),
    receiptId TEXT NOT NULL UNIQUE CHECK(length(receiptId)=32 AND receiptId NOT GLOB '*[^0-9a-f]*'),
    originalRequestId TEXT NOT NULL CHECK(length(originalRequestId)=32 AND originalRequestId NOT GLOB '*[^0-9a-f]*'),
    completedAtMs INTEGER NOT NULL CHECK(completedAtMs>0),
    FOREIGN KEY(actor,settlementKey) REFERENCES settlements(actor,requestId)
) STRICT;
PRAGMA user_version=18;
)SQL";
inline constexpr std::string_view schemaV19 = R"SQL(
-- Expected slot contents, captured before the live write. These are local
-- corroboration data only, not a persisted BDS save acknowledgement.
CREATE TABLE native_parcel_slot_plans(
    deliveryId INTEGER NOT NULL REFERENCES delivery_requests(id),
    attempt INTEGER NOT NULL CHECK(attempt>0),
    slot INTEGER NOT NULL CHECK(slot BETWEEN 0 AND 35),
    beforeHash TEXT NOT NULL CHECK(length(beforeHash)=64 AND beforeHash NOT GLOB '*[^0-9a-f]*'),
    afterHash TEXT NOT NULL CHECK(length(afterHash)=64 AND afterHash NOT GLOB '*[^0-9a-f]*'),
    CHECK(beforeHash<>afterHash),
    PRIMARY KEY(deliveryId,attempt)
) STRICT;
PRAGMA user_version=19;
)SQL";
inline constexpr std::string_view schemaV20 = R"SQL(
-- Only these explicit links authorize starter parcels. Never adopt a legacy source string.
CREATE TABLE native_starter_routes(
    playerUuid TEXT PRIMARY KEY CHECK(length(playerUuid)=32),
    claimId TEXT NOT NULL UNIQUE CHECK(length(claimId)=32),
    worldId TEXT NOT NULL CHECK(length(worldId)=32)
) STRICT;
CREATE TABLE native_starter_parcels(
    playerUuid TEXT NOT NULL REFERENCES native_starter_routes(playerUuid),
    line INTEGER NOT NULL CHECK(line BETWEEN 1 AND 4),
    deliveryId INTEGER NOT NULL UNIQUE REFERENCES delivery_requests(id),
    PRIMARY KEY(playerUuid,line)
) STRICT;
CREATE TRIGGER native_starter_route_fixed BEFORE UPDATE ON native_starter_routes
BEGIN SELECT RAISE(ABORT,'starter route is immutable'); END;
CREATE TRIGGER native_starter_parcel_fixed BEFORE UPDATE ON native_starter_parcels
BEGIN SELECT RAISE(ABORT,'starter delivery link is immutable'); END;
CREATE TRIGGER native_starter_delivery_fixed BEFORE UPDATE OF playerUuid,item,nbt,source,createdAtMs ON delivery_requests
WHEN EXISTS(SELECT 1 FROM native_starter_parcels WHERE deliveryId=OLD.id)
BEGIN SELECT RAISE(ABORT,'starter parcel content is immutable'); END;
PRAGMA user_version=20;
)SQL";
inline constexpr std::string_view schemaV21 = R"SQL(
-- A deposit consumes one whole hotbar stack. Older rows have no recorded
-- plan: never manufacture a pre-mutation observation during an upgrade.
ALTER TABLE native_custody_attempts ADD COLUMN beforeHash TEXT
    CHECK(beforeHash IS NULL OR (length(beforeHash)=64 AND beforeHash NOT GLOB '*[^0-9a-f]*'));
ALTER TABLE native_custody_attempts ADD COLUMN afterHash TEXT
    CHECK((beforeHash IS NULL AND afterHash IS NULL) OR
          (beforeHash IS NOT NULL AND afterHash IS NOT NULL AND length(afterHash)=64
           AND afterHash NOT GLOB '*[^0-9a-f]*' AND beforeHash<>afterHash));
CREATE TRIGGER native_intake_plan_required BEFORE INSERT ON native_custody_attempts
WHEN NEW.beforeHash IS NULL OR NEW.afterHash IS NULL OR NEW.stackCount=0
BEGIN SELECT RAISE(ABORT,'missing native intake slot plan'); END;
CREATE TRIGGER native_intake_plan_fixed BEFORE UPDATE OF
    reference,sellerUuid,item,nbt,displayName,slot,startedAtMs,stackCount,beforeHash,afterHash
    ON native_custody_attempts
BEGIN SELECT RAISE(ABORT,'native intake slot plan is immutable'); END;
PRAGMA user_version=21;
)SQL";
inline constexpr std::string_view schemaV22 = R"SQL(
-- Record the exact zero-credit refusal of the original guarded custody approval.
-- Retain the original pending settlement row; it must never replay as success.
CREATE TABLE acquisition_rejection_proofs(
    acquisitionId INTEGER PRIMARY KEY REFERENCES acquisitions(id),
    actor TEXT NOT NULL,
    settlementKey TEXT NOT NULL CHECK(length(settlementKey)=32 AND settlementKey NOT GLOB '*[^0-9a-f]*'),
    receiptId TEXT NOT NULL UNIQUE CHECK(length(receiptId)=32 AND receiptId NOT GLOB '*[^0-9a-f]*'),
    originalRequestId TEXT NOT NULL CHECK(length(originalRequestId)=32 AND originalRequestId NOT GLOB '*[^0-9a-f]*'),
    completedAtMs INTEGER NOT NULL CHECK(completedAtMs>0),
    closedAtMs INTEGER NOT NULL CHECK(closedAtMs>=completedAtMs),
    FOREIGN KEY(actor,settlementKey) REFERENCES settlements(actor,requestId)
) STRICT;
CREATE TRIGGER acquisition_rejection_proof_fixed BEFORE UPDATE ON acquisition_rejection_proofs
BEGIN SELECT RAISE(ABORT,'acquisition rejection proof is immutable'); END;
PRAGMA user_version=22;
)SQL";
inline constexpr std::string_view schemaV23 = R"SQL(
-- A committed original Core debit is never replayed to recreate a parcel.
CREATE TABLE consignment_purchase_recoveries(
    consignmentId INTEGER PRIMARY KEY REFERENCES consignments(id),
    buyer TEXT NOT NULL,
    settlementKey TEXT NOT NULL CHECK(length(settlementKey)=32 AND settlementKey NOT GLOB '*[^0-9a-f]*'),
    receiptId TEXT NOT NULL UNIQUE CHECK(length(receiptId)=32 AND receiptId NOT GLOB '*[^0-9a-f]*'),
    deliveryId INTEGER NOT NULL UNIQUE REFERENCES delivery_requests(id),
    completedAtMs INTEGER NOT NULL CHECK(completedAtMs>0),
    recoveredAtMs INTEGER NOT NULL CHECK(recoveredAtMs>=completedAtMs),
    FOREIGN KEY(buyer,settlementKey) REFERENCES settlements(actor,requestId)
) STRICT;
CREATE TRIGGER consignment_purchase_recovery_fixed BEFORE UPDATE ON consignment_purchase_recoveries
BEGIN SELECT RAISE(ABORT,'consignment recovery is immutable'); END;
PRAGMA user_version=23;
)SQL";
inline constexpr std::string_view schemaV24 = R"SQL(
-- A separate trusted origin: never adopt an unlinked generic delivery row.
CREATE TABLE native_checkin_materials(
    playerUuid TEXT NOT NULL CHECK(length(playerUuid)=32),
    day INTEGER NOT NULL CHECK(day>=0),
    worldId TEXT NOT NULL CHECK(length(worldId)=32),
    claimId TEXT NOT NULL UNIQUE CHECK(length(claimId)=32),
    coreReceipt TEXT NOT NULL UNIQUE CHECK(length(coreReceipt)=32),
    itemCode INTEGER NOT NULL CHECK(itemCode BETWEEN 1 AND 7),
    quantity INTEGER NOT NULL CHECK(quantity BETWEEN 1 AND 16),
    deliveryId INTEGER NOT NULL UNIQUE REFERENCES delivery_requests(id),
    PRIMARY KEY(playerUuid,day)
) STRICT;
CREATE TRIGGER native_checkin_material_fixed BEFORE UPDATE ON native_checkin_materials
BEGIN SELECT RAISE(ABORT,'check-in material origin is immutable'); END;
CREATE TRIGGER native_checkin_delivery_fixed BEFORE UPDATE OF playerUuid,item,nbt,source,createdAtMs ON delivery_requests
WHEN EXISTS(SELECT 1 FROM native_checkin_materials WHERE deliveryId=OLD.id)
BEGIN SELECT RAISE(ABORT,'check-in delivery content is immutable'); END;
PRAGMA user_version=24;
)SQL";
inline constexpr std::string_view schemaV25 = R"SQL(
-- Pin the original observation before a final independent Owner review
-- overwrites the delivery timestamp. Do not reinterpret legacy delivered rows.
CREATE TABLE native_checkin_material_saved_proofs(
    deliveryId INTEGER PRIMARY KEY REFERENCES native_checkin_materials(deliveryId),
    attempt INTEGER NOT NULL CHECK(attempt>0),
    observedAtMs INTEGER NOT NULL CHECK(observedAtMs>0),
    observation TEXT NOT NULL CHECK(observation IN ('memory','uncertain')),
    reviewedAtMs INTEGER NOT NULL CHECK(reviewedAtMs>=observedAtMs),
    proofDigest TEXT NOT NULL UNIQUE CHECK(length(proofDigest)=64 AND proofDigest NOT GLOB '*[^0-9a-f]*'),
    FOREIGN KEY(deliveryId,attempt) REFERENCES native_parcel_slot_plans(deliveryId,attempt),
    FOREIGN KEY(deliveryId,attempt) REFERENCES native_save_proof_bindings(deliveryId,attempt)
) STRICT;
CREATE TRIGGER native_checkin_material_saved_proof_fixed BEFORE UPDATE ON native_checkin_material_saved_proofs
BEGIN SELECT RAISE(ABORT,'check-in saved material proof is immutable'); END;
PRAGMA user_version=25;
)SQL";
inline constexpr std::string_view schemaV26 = R"SQL(
-- Preserve existing original IDs and 025's foreign-key targets. The host
-- migration runner disables foreign keys inside this rebuild and checks all
-- references before committing; do not rename the old table first.
DROP TRIGGER native_checkin_delivery_fixed;
CREATE TABLE native_checkin_materials_v26(
    playerUuid TEXT NOT NULL CHECK(length(playerUuid)=32),
    day INTEGER NOT NULL CHECK(day>=0),
    worldId TEXT NOT NULL CHECK(length(worldId)=32),
    claimId TEXT NOT NULL UNIQUE CHECK(length(claimId)=32),
    coreReceipt TEXT NOT NULL UNIQUE CHECK(length(coreReceipt)=32),
    itemCode INTEGER NOT NULL CHECK(itemCode BETWEEN 1 AND 9),
    quantity INTEGER NOT NULL CHECK(quantity BETWEEN 1 AND 16),
    deliveryId INTEGER NOT NULL UNIQUE REFERENCES delivery_requests(id),
    CHECK(itemCode<=7 OR quantity=1),
    PRIMARY KEY(playerUuid,day)
) STRICT;
INSERT INTO native_checkin_materials_v26(playerUuid,day,worldId,claimId,coreReceipt,itemCode,quantity,deliveryId)
SELECT playerUuid,day,worldId,claimId,coreReceipt,itemCode,quantity,deliveryId FROM native_checkin_materials;
DROP TABLE native_checkin_materials;
ALTER TABLE native_checkin_materials_v26 RENAME TO native_checkin_materials;
CREATE TRIGGER native_checkin_material_fixed BEFORE UPDATE ON native_checkin_materials
BEGIN SELECT RAISE(ABORT,'check-in material origin is immutable'); END;
CREATE TRIGGER native_checkin_delivery_fixed BEFORE UPDATE OF playerUuid,item,nbt,source,createdAtMs ON delivery_requests
WHEN EXISTS(SELECT 1 FROM native_checkin_materials WHERE deliveryId=OLD.id)
BEGIN SELECT RAISE(ABORT,'check-in delivery content is immutable'); END;
PRAGMA user_version=26;
)SQL";
inline constexpr std::string_view schemaV27 = R"SQL(
-- A round has at most one original reward parcel for each claimant.
CREATE TABLE native_encounter_items(
    playerUuid TEXT NOT NULL CHECK(length(playerUuid)=32),
    roundId TEXT NOT NULL CHECK(length(roundId)=32),
    worldId TEXT NOT NULL CHECK(length(worldId)=32),
    planId TEXT NOT NULL CHECK(length(planId)=32),
    preparationId TEXT NOT NULL CHECK(length(preparationId)=32),
    approvalId TEXT NOT NULL CHECK(length(approvalId)=32),
    templateKey TEXT NOT NULL CHECK(length(templateKey) BETWEEN 1 AND 64),
    revision INTEGER NOT NULL CHECK(revision>0),
    item TEXT NOT NULL CHECK(length(item) BETWEEN 1 AND 64),
    quantity INTEGER NOT NULL CHECK(quantity BETWEEN 1 AND 64),
    requiresWallet INTEGER NOT NULL CHECK(requiresWallet IN (0,1)),
    deliveryId INTEGER NOT NULL UNIQUE REFERENCES delivery_requests(id),
    PRIMARY KEY(playerUuid,roundId)
) STRICT;
CREATE TABLE native_encounter_item_wallet(
    deliveryId INTEGER PRIMARY KEY REFERENCES native_encounter_items(deliveryId),
    coreReceipt TEXT NOT NULL UNIQUE CHECK(length(coreReceipt)=32 AND coreReceipt NOT GLOB '*[^0-9a-f]*'
                                          AND coreReceipt<>'00000000000000000000000000000000')
) STRICT;
CREATE TABLE native_encounter_item_saved_proofs(
    deliveryId INTEGER PRIMARY KEY REFERENCES native_encounter_items(deliveryId),
    attempt INTEGER NOT NULL CHECK(attempt>0),
    observedAtMs INTEGER NOT NULL CHECK(observedAtMs>0),
    observation TEXT NOT NULL CHECK(observation IN ('memory','uncertain')),
    reviewedAtMs INTEGER NOT NULL CHECK(reviewedAtMs>=observedAtMs),
    proofDigest TEXT NOT NULL UNIQUE CHECK(length(proofDigest)=64 AND proofDigest NOT GLOB '*[^0-9a-f]*'),
    FOREIGN KEY(deliveryId,attempt) REFERENCES native_parcel_slot_plans(deliveryId,attempt),
    FOREIGN KEY(deliveryId,attempt) REFERENCES native_save_proof_bindings(deliveryId,attempt)
) STRICT;
CREATE TRIGGER native_encounter_origin_fixed BEFORE UPDATE ON native_encounter_items
BEGIN SELECT RAISE(ABORT,'encounter item origin is immutable'); END;
CREATE TRIGGER native_encounter_origin_retained BEFORE DELETE ON native_encounter_items
BEGIN SELECT RAISE(ABORT,'encounter item origin is retained'); END;
CREATE TRIGGER native_encounter_wallet_fixed BEFORE UPDATE ON native_encounter_item_wallet
BEGIN SELECT RAISE(ABORT,'encounter item wallet binding is immutable'); END;
CREATE TRIGGER native_encounter_wallet_retained BEFORE DELETE ON native_encounter_item_wallet
BEGIN SELECT RAISE(ABORT,'encounter item wallet binding is retained'); END;
CREATE TRIGGER native_encounter_item_saved_fixed BEFORE UPDATE ON native_encounter_item_saved_proofs
BEGIN SELECT RAISE(ABORT,'encounter saved item proof is immutable'); END;
CREATE TRIGGER native_encounter_item_saved_retained BEFORE DELETE ON native_encounter_item_saved_proofs
BEGIN SELECT RAISE(ABORT,'encounter saved item proof is retained'); END;
CREATE TRIGGER native_encounter_delivery_fixed BEFORE UPDATE OF playerUuid,item,nbt,source,createdAtMs ON delivery_requests
WHEN EXISTS(SELECT 1 FROM native_encounter_items WHERE deliveryId=OLD.id)
BEGIN SELECT RAISE(ABORT,'encounter delivery content is immutable'); END;
PRAGMA user_version=27;
)SQL";
inline constexpr std::string_view schemaV28 = R"SQL(
-- Owner approves an exact immutable liquidation assessment, not a debit or reward.
CREATE TABLE makeup_economy_reviews(
    reviewId INTEGER PRIMARY KEY AUTOINCREMENT,
    worldId TEXT NOT NULL CHECK(length(worldId)=32 AND worldId NOT GLOB '*[^0-9a-f]*'),
    firstDay INTEGER NOT NULL CHECK(firstDay>=0),
    endDay INTEGER NOT NULL CHECK(endDay>firstDay AND endDay-firstDay<=31),
    scopeDigest TEXT NOT NULL CHECK(length(scopeDigest)=64 AND scopeDigest NOT GLOB '*[^0-9a-f]*'),
    systemSnapshot TEXT NOT NULL CHECK(length(systemSnapshot)=64 AND systemSnapshot NOT GLOB '*[^0-9a-f]*'),
    assessmentHash TEXT NOT NULL CHECK(length(assessmentHash)=64 AND assessmentHash NOT GLOB '*[^0-9a-f]*'),
    expectedUpperNumerator INTEGER NOT NULL CHECK(expectedUpperNumerator BETWEEN 127500 AND 149999),
    canonicalPlan TEXT NOT NULL CHECK(length(canonicalPlan) BETWEEN 1 AND 4096),
    decision TEXT NOT NULL CHECK(decision IN ('approve','revoke')),
    reviewer TEXT NOT NULL,
    requestId TEXT NOT NULL,
    evidenceRef TEXT NOT NULL CHECK(length(evidenceRef) BETWEEN 3 AND 128),
    reviewedAtMs INTEGER NOT NULL CHECK(reviewedAtMs>0),
    UNIQUE(reviewer,requestId)
) STRICT;
CREATE INDEX makeup_economy_review_world ON makeup_economy_reviews(worldId,reviewId DESC);
CREATE TRIGGER makeup_economy_review_fixed BEFORE UPDATE ON makeup_economy_reviews
BEGIN SELECT RAISE(ABORT,'makeup economy review is immutable'); END;
CREATE TRIGGER makeup_economy_review_retained BEFORE DELETE ON makeup_economy_reviews
BEGIN SELECT RAISE(ABORT,'makeup economy review is retained'); END;
PRAGMA user_version=28;
)SQL";
inline constexpr std::string_view schemaV29 = R"SQL(
-- A separate single-stack acquisition path; no legacy receipt is inferred.
CREATE TABLE acquisition_payout_intake_worlds(
    reference TEXT PRIMARY KEY REFERENCES native_custody_attempts(reference),
    world TEXT NOT NULL CHECK(length(world)=32 AND world NOT GLOB '*[^0-9a-f]*' AND
                              world<>'00000000000000000000000000000000')
) STRICT;
CREATE TRIGGER acquisition_payout_intake_world_fixed BEFORE UPDATE ON acquisition_payout_intake_worlds
BEGIN SELECT RAISE(ABORT,'acquisition source save is fixed'); END;
CREATE TRIGGER acquisition_payout_intake_world_retained BEFORE DELETE ON acquisition_payout_intake_worlds
BEGIN SELECT RAISE(ABORT,'acquisition source save is retained'); END;
CREATE TABLE acquisition_payout_approvals(
    orderId INTEGER PRIMARY KEY REFERENCES acquisition_details(acquisitionId),
    worldId TEXT NOT NULL CHECK(length(worldId)=32),
    seller TEXT NOT NULL CHECK(length(seller)=32),
    quote TEXT NOT NULL UNIQUE CHECK(length(quote)=32),
    custody TEXT NOT NULL UNIQUE REFERENCES native_custody_attempts(reference),
    approval TEXT NOT NULL UNIQUE CHECK(length(approval)=32),
    item TEXT NOT NULL,
    quantity INTEGER NOT NULL CHECK(quantity BETWEEN 1 AND 64),
    amount INTEGER NOT NULL CHECK(amount BETWEEN 1 AND 28000),
    quotedAt INTEGER NOT NULL CHECK(quotedAt>0),
    approvedAt INTEGER NOT NULL CHECK(approvedAt>=quotedAt),
    reviewer TEXT NOT NULL CHECK(length(reviewer)=32),
    assessment TEXT NOT NULL CHECK(length(assessment)=64),
    seal TEXT NOT NULL UNIQUE CHECK(length(seal)=64)
) STRICT;
CREATE TABLE acquisition_payout_attempts(
    orderId INTEGER PRIMARY KEY REFERENCES acquisition_payout_approvals(orderId),
    attempt TEXT NOT NULL UNIQUE CHECK(length(attempt)=32),
    stagedAt INTEGER NOT NULL CHECK(stagedAt>0)
) STRICT;
CREATE TABLE acquisition_payout_receipts(
    orderId INTEGER PRIMARY KEY REFERENCES acquisition_payout_attempts(orderId),
    receipt TEXT NOT NULL UNIQUE CHECK(length(receipt)=32),
    completedAt INTEGER NOT NULL CHECK(completedAt>0)
) STRICT;
CREATE TRIGGER acquisition_payout_approval_fixed BEFORE UPDATE ON acquisition_payout_approvals
BEGIN SELECT RAISE(ABORT,'acquisition approval is fixed'); END;
CREATE TRIGGER acquisition_payout_approval_retained BEFORE DELETE ON acquisition_payout_approvals
BEGIN SELECT RAISE(ABORT,'acquisition approval is retained'); END;
CREATE TRIGGER acquisition_payout_attempt_fixed BEFORE UPDATE ON acquisition_payout_attempts
BEGIN SELECT RAISE(ABORT,'acquisition attempt is fixed'); END;
CREATE TRIGGER acquisition_payout_attempt_retained BEFORE DELETE ON acquisition_payout_attempts
BEGIN SELECT RAISE(ABORT,'acquisition attempt is retained'); END;
CREATE TRIGGER acquisition_payout_receipt_fixed BEFORE UPDATE ON acquisition_payout_receipts
BEGIN SELECT RAISE(ABORT,'acquisition receipt is fixed'); END;
CREATE TRIGGER acquisition_payout_receipt_retained BEFORE DELETE ON acquisition_payout_receipts
BEGIN SELECT RAISE(ABORT,'acquisition receipt is retained'); END;
PRAGMA user_version=29;
)SQL";
inline constexpr std::string_view schemaV30 = R"SQL(
-- Any original buyer-side settlement takes precedence over an expiry return.
CREATE INDEX settlements_resource_history ON settlements(resource,committed);
PRAGMA user_version=30;
)SQL";
inline constexpr std::string_view schemaV31=R"SQL(
-- A historical source never aliases an ordinary day's check-in or a free parcel.
CREATE TABLE native_makeup_materials(
    player TEXT NOT NULL,missed INTEGER NOT NULL CHECK(missed>=0),world TEXT NOT NULL,
    reservation TEXT NOT NULL UNIQUE,feeOrder TEXT NOT NULL UNIQUE,feeReceipt TEXT NOT NULL UNIQUE,
    charged INTEGER NOT NULL CHECK(charged>missed AND charged-missed<=7),
    feeAt INTEGER NOT NULL CHECK(feeAt>0),frozenAt INTEGER NOT NULL CHECK(frozenAt>=feeAt),
    code INTEGER NOT NULL CHECK(code BETWEEN 1 AND 9),quantity INTEGER NOT NULL CHECK(quantity BETWEEN 1 AND 16),
    seal TEXT NOT NULL UNIQUE CHECK(length(seal)=64),
    deliveryId INTEGER NOT NULL UNIQUE REFERENCES delivery_requests(id),
    PRIMARY KEY(player,missed)
) STRICT;
CREATE TABLE native_makeup_material_attempts(
    deliveryId INTEGER PRIMARY KEY REFERENCES native_makeup_materials(deliveryId),
    attempt INTEGER NOT NULL CHECK(attempt=1),
    admission TEXT NOT NULL UNIQUE CHECK(length(admission)=32 AND admission NOT GLOB '*[^0-9a-f]*'),
    admittedAt INTEGER NOT NULL CHECK(admittedAt>0),
    FOREIGN KEY(deliveryId,attempt) REFERENCES native_parcel_slot_plans(deliveryId,attempt)
) STRICT;
CREATE TABLE native_makeup_material_saved(
    deliveryId INTEGER PRIMARY KEY REFERENCES native_makeup_material_attempts(deliveryId),
    attempt INTEGER NOT NULL CHECK(attempt=1),
    observedAt INTEGER NOT NULL CHECK(observedAt>0),
    observation TEXT NOT NULL CHECK(observation IN ('memory','uncertain')),
    reviewedAt INTEGER NOT NULL CHECK(reviewedAt>=observedAt),
    seal TEXT NOT NULL UNIQUE CHECK(length(seal)=64),
    FOREIGN KEY(deliveryId,attempt) REFERENCES native_save_proof_bindings(deliveryId,attempt)
) STRICT;
CREATE TRIGGER native_makeup_material_fixed BEFORE UPDATE ON native_makeup_materials
BEGIN SELECT RAISE(ABORT,'historical makeup frozen parcel is immutable'); END;
CREATE TRIGGER native_makeup_material_retained BEFORE DELETE ON native_makeup_materials
BEGIN SELECT RAISE(ABORT,'historical makeup frozen parcel is retained'); END;
CREATE TRIGGER native_makeup_material_attempt_fixed BEFORE UPDATE ON native_makeup_material_attempts
BEGIN SELECT RAISE(ABORT,'historical makeup original handoff is immutable'); END;
CREATE TRIGGER native_makeup_material_attempt_retained BEFORE DELETE ON native_makeup_material_attempts
BEGIN SELECT RAISE(ABORT,'historical makeup original handoff is retained'); END;
CREATE TRIGGER native_makeup_material_saved_fixed BEFORE UPDATE ON native_makeup_material_saved
BEGIN SELECT RAISE(ABORT,'historical makeup saved evidence is immutable'); END;
CREATE TRIGGER native_makeup_material_saved_retained BEFORE DELETE ON native_makeup_material_saved
BEGIN SELECT RAISE(ABORT,'historical makeup saved evidence is retained'); END;
CREATE TRIGGER native_makeup_material_content_fixed BEFORE UPDATE OF playerUuid,item,nbt,source,createdAtMs ON delivery_requests
WHEN EXISTS(SELECT 1 FROM native_makeup_materials WHERE deliveryId=OLD.id)
BEGIN SELECT RAISE(ABORT,'historical makeup parcel payload is immutable'); END;
PRAGMA user_version=31;
)SQL";
inline constexpr std::string_view schemaV32=R"SQL(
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
)SQL";
} // namespace eternal::commerce::detail
