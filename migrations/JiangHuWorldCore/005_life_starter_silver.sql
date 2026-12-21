
-- World and claim identify the authoritative original; the player PK prevents
-- another first-join credit after a different world or a Life claim restore.
CREATE TABLE life_starter_silver(
    playerUuid TEXT PRIMARY KEY REFERENCES players(uuid),
    worldInstance TEXT NOT NULL CHECK(length(worldInstance)=32 AND worldInstance NOT GLOB '*[^0-9a-f]*'
                                      AND worldInstance<>'00000000000000000000000000000000'),
    claimId TEXT NOT NULL UNIQUE CHECK(length(claimId)=32 AND claimId NOT GLOB '*[^0-9a-f]*'
                                      AND claimId<>'00000000000000000000000000000000'),
    transactionId TEXT NOT NULL UNIQUE REFERENCES transactions(transactionId),
    entryId INTEGER NOT NULL UNIQUE REFERENCES entries(id),
    committedAt INTEGER NOT NULL CHECK(committedAt>0)
) STRICT;
CREATE INDEX entries_transaction ON entries(transactionId);
PRAGMA user_version=5;
