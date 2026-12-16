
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
