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
