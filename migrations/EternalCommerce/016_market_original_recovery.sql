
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
