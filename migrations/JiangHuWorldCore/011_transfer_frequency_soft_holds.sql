
-- Narrow trial: the qualifying incident may pause only new outgoing transfers.
CREATE TABLE transfer_frequency_holds(
    incidentId INTEGER PRIMARY KEY REFERENCES transfer_frequency_incidents(id),
    senderUuid TEXT NOT NULL REFERENCES players(uuid),
    startsAt INTEGER NOT NULL CHECK(startsAt>0),
    expiresAt INTEGER NOT NULL CHECK(expiresAt-startsAt BETWEEN 1 AND 4294967295)
) STRICT;
-- Disposable, indexed active projection. The two surrounding history tables
-- are authoritative; this projection must change in the same transaction.
CREATE TABLE transfer_frequency_active_holds(
    senderUuid TEXT PRIMARY KEY REFERENCES players(uuid),
    incidentId INTEGER NOT NULL UNIQUE REFERENCES transfer_frequency_holds(incidentId),
    expiresAt INTEGER NOT NULL CHECK(expiresAt>0)
) STRICT;
CREATE INDEX transfer_frequency_expiry ON transfer_frequency_active_holds(expiresAt,incidentId);
CREATE TABLE transfer_frequency_hold_ends(
    incidentId INTEGER PRIMARY KEY REFERENCES transfer_frequency_holds(incidentId),
    action TEXT NOT NULL CHECK(action IN ('released','expired')),
    effectiveAt INTEGER NOT NULL CHECK(effectiveAt>0),
    recordedAt INTEGER NOT NULL CHECK(recordedAt>=effectiveAt),
    operatorUuid TEXT REFERENCES players(uuid),
    requestId TEXT,
    identityVersion INTEGER,
    permissionRevision INTEGER,
    reason TEXT,
    UNIQUE(operatorUuid,requestId),
    CHECK((action='expired' AND operatorUuid IS NULL AND requestId IS NULL AND identityVersion IS NULL
       AND permissionRevision IS NULL AND reason IS NULL) OR
       (action='released' AND effectiveAt=recordedAt AND operatorUuid IS NOT NULL AND
        requestId IS NOT NULL AND length(requestId)=32 AND requestId NOT GLOB '*[^0-9a-f]*' AND
        requestId<>'00000000000000000000000000000000' AND identityVersion IS NOT NULL AND identityVersion>0 AND
        permissionRevision IS NOT NULL AND permissionRevision>0 AND
        reason IS NOT NULL AND length(CAST(reason AS BLOB)) BETWEEN 1 AND 256))
) STRICT;
CREATE TRIGGER transfer_frequency_hold_fixed BEFORE UPDATE ON transfer_frequency_holds
BEGIN SELECT RAISE(ABORT,'transfer hold is immutable'); END;
CREATE TRIGGER transfer_frequency_hold_retained BEFORE DELETE ON transfer_frequency_holds
BEGIN SELECT RAISE(ABORT,'transfer hold is retained'); END;
CREATE TRIGGER transfer_frequency_hold_end_fixed BEFORE UPDATE ON transfer_frequency_hold_ends
BEGIN SELECT RAISE(ABORT,'transfer hold ending is immutable'); END;
CREATE TRIGGER transfer_frequency_hold_end_retained BEFORE DELETE ON transfer_frequency_hold_ends
BEGIN SELECT RAISE(ABORT,'transfer hold ending is retained'); END;
PRAGMA user_version=11;
