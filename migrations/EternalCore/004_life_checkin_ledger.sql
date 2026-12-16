
CREATE TABLE life_checkin_ledger(
    playerUuid TEXT NOT NULL REFERENCES players(uuid),
    serviceDay INTEGER NOT NULL CHECK(serviceDay>=0),
    worldInstance TEXT NOT NULL CHECK(length(worldInstance)=32 AND worldInstance NOT GLOB '*[^0-9a-f]*'
                                      AND worldInstance<>'00000000000000000000000000000000'),
    claimId TEXT NOT NULL UNIQUE CHECK(length(claimId)=32 AND claimId NOT GLOB '*[^0-9a-f]*'
                                      AND claimId<>'00000000000000000000000000000000'),
    planVersion INTEGER NOT NULL CHECK(planVersion=1),
    baseCoinMinor INTEGER NOT NULL CHECK(baseCoinMinor BETWEEN 8000 AND 16000 AND baseCoinMinor%100=0),
    extraCoinMinor INTEGER NOT NULL CHECK(extraCoinMinor=0 OR
                                     (extraCoinMinor BETWEEN 5000 AND 10000 AND extraCoinMinor%100=0)),
    reputation INTEGER NOT NULL CHECK(reputation=10),
    transactionId TEXT NOT NULL UNIQUE REFERENCES transactions(transactionId),
    coinEntryId INTEGER NOT NULL UNIQUE REFERENCES entries(id),
    reputationEntryId INTEGER NOT NULL UNIQUE REFERENCES entries(id),
    committedAt INTEGER NOT NULL CHECK(committedAt>0),
    PRIMARY KEY(playerUuid,serviceDay),
    CHECK(coinEntryId<>reputationEntryId)
) STRICT;
PRAGMA user_version=4;
