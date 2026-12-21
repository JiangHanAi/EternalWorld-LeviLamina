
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
