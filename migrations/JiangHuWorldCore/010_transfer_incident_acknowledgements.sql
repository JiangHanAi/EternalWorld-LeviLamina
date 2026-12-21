
-- A signed operator receipt is a workflow record, not a sanction.
CREATE TABLE transfer_frequency_acknowledgements(
    incidentId INTEGER PRIMARY KEY REFERENCES transfer_frequency_incidents(id),
    operatorUuid TEXT NOT NULL REFERENCES players(uuid),
    requestId TEXT NOT NULL CHECK(length(requestId)=32 AND requestId NOT GLOB '*[^0-9a-f]*'
                                  AND requestId<>'00000000000000000000000000000000'),
    identityVersion INTEGER NOT NULL CHECK(identityVersion>0),
    permissionRevision INTEGER NOT NULL CHECK(permissionRevision>0),
    reason TEXT NOT NULL CHECK(length(CAST(reason AS BLOB)) BETWEEN 1 AND 256),
    acknowledgedAt INTEGER NOT NULL CHECK(acknowledgedAt>0),
    UNIQUE(operatorUuid,requestId)
) STRICT;
CREATE TRIGGER transfer_frequency_acknowledgement_fixed BEFORE UPDATE ON transfer_frequency_acknowledgements
BEGIN SELECT RAISE(ABORT,'transfer incident acknowledgement is immutable'); END;
CREATE TRIGGER transfer_frequency_acknowledgement_retained BEFORE DELETE ON transfer_frequency_acknowledgements
BEGIN SELECT RAISE(ABORT,'transfer incident acknowledgement is retained'); END;
PRAGMA user_version=10;
