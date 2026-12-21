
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
