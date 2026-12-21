
CREATE TABLE checkinClaims(
    player TEXT NOT NULL,
    day INTEGER NOT NULL CHECK(day>=0),
    planVersion INTEGER NOT NULL CHECK(planVersion=1),
    receipt TEXT NOT NULL UNIQUE CHECK(length(receipt)=32 AND receipt NOT GLOB '*[^0-9a-f]*'
                                   AND receipt<>'00000000000000000000000000000000'),
    requestedAt INTEGER NOT NULL CHECK(requestedAt>=0),
    submittedAt INTEGER NOT NULL CHECK(submittedAt>=requestedAt),
    coinMinor INTEGER NOT NULL CHECK(coinMinor BETWEEN 8000 AND 16000),
    xp INTEGER NOT NULL CHECK(xp BETWEEN 60 AND 120),
    reputation INTEGER NOT NULL CHECK(reputation=10),
    item TEXT NOT NULL CHECK(length(item)<=64),
    itemCount INTEGER NOT NULL CHECK(itemCount>0),
    extraCoinMinor INTEGER NOT NULL CHECK(extraCoinMinor>=0),
    CHECK((length(item)>0 AND extraCoinMinor=0) OR
          (item='' AND itemCount=1 AND extraCoinMinor BETWEEN 5000 AND 10000)),
    PRIMARY KEY(player,day),
    FOREIGN KEY(player,day) REFERENCES checkins(player,day)
) STRICT;
CREATE TRIGGER checkin_claim_frozen_source
BEFORE UPDATE OF player,day,requestedAt,coinMinor,xp,reputation,item,itemCount,extraCoinMinor ON checkins
WHEN EXISTS(SELECT 1 FROM checkinClaims WHERE player=OLD.player AND day=OLD.day)
BEGIN
    SELECT RAISE(ABORT,'check-in plan is bound to its claim');
END;
PRAGMA user_version=6;
