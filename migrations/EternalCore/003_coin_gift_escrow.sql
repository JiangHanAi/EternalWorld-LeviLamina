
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
