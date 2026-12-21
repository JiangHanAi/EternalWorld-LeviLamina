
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
