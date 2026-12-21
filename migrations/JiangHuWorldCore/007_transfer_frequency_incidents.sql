
-- Keep ledger lookup per sender bounded; only committed successful transfers
-- can cause an isolated incident. Existing transfers are not backfilled.
CREATE INDEX transfer_incident_sender_time ON transactions(actorUuid,createdAt DESC)
WHERE operation='transfer' AND status='committed' AND resultCode=0;
CREATE TABLE transfer_frequency_incidents(
    id INTEGER PRIMARY KEY,
    transactionId TEXT NOT NULL UNIQUE REFERENCES transactions(transactionId),
    fromExclusive INTEGER NOT NULL CHECK(fromExclusive>=0),
    crossedAt INTEGER NOT NULL CHECK(crossedAt-fromExclusive=300000),
    committedCount INTEGER NOT NULL CHECK(committedCount=11)
) STRICT;
CREATE TRIGGER transfer_frequency_incidents_no_update BEFORE UPDATE ON transfer_frequency_incidents
BEGIN SELECT RAISE(ABORT,'transfer frequency incident is immutable'); END;
CREATE TRIGGER transfer_frequency_incidents_no_delete BEFORE DELETE ON transfer_frequency_incidents
BEGIN SELECT RAISE(ABORT,'transfer frequency incident is retained'); END;
CREATE TABLE transfer_frequency_console_cursor(
    id INTEGER PRIMARY KEY CHECK(id=1),
    reservedThrough INTEGER NOT NULL CHECK(reservedThrough>=0)
) STRICT;
INSERT INTO transfer_frequency_console_cursor VALUES(1,0);
PRAGMA user_version=7;
