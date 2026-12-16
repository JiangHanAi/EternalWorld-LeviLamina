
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
