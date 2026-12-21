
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
