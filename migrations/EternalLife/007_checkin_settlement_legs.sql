
CREATE TABLE checkinSettlementLegs(
    player TEXT NOT NULL,
    day INTEGER NOT NULL,
    kind INTEGER NOT NULL CHECK(kind IN (1,2,3)),
    intentKey TEXT NOT NULL UNIQUE CHECK(substr(intentKey,1,16)='life.checkin.v1/' AND
       substr(intentKey,17,32) NOT GLOB '*[^0-9a-f]*' AND
       substr(intentKey,17,32)<>'00000000000000000000000000000000' AND
       substr(intentKey,49)=CASE kind WHEN 1 THEN '/ledger' WHEN 2 THEN '/xp' ELSE '/item' END),
    coinMinor INTEGER NOT NULL,
    reputation INTEGER NOT NULL,
    xp INTEGER NOT NULL,
    item TEXT NOT NULL,
    itemCount INTEGER NOT NULL,
    PRIMARY KEY(player,day,kind),
    FOREIGN KEY(player,day) REFERENCES checkinClaims(player,day),
    CHECK((kind=1 AND coinMinor BETWEEN 8000 AND 26000 AND reputation=10 AND xp=0 AND item='' AND itemCount=0) OR
          (kind=2 AND coinMinor=0 AND reputation=0 AND xp BETWEEN 60 AND 120 AND item='' AND itemCount=0) OR
          (kind=3 AND coinMinor=0 AND reputation=0 AND xp=0 AND length(item) BETWEEN 1 AND 64 AND itemCount BETWEEN 1 AND 16))
) STRICT;
-- This private projection has no granted or settled state; it only encodes the
-- durable destination, payload and retry key of an existing, exact Life claim.
CREATE VIEW checkinSettlementPlanV1 AS
WITH kinds(kind) AS (VALUES(1),(2),(3))
SELECT c.player,c.day,k.kind,
       'life.checkin.v1/'||c.receipt||CASE k.kind WHEN 1 THEN '/ledger' WHEN 2 THEN '/xp' ELSE '/item' END AS intentKey,
       CASE WHEN k.kind=1 THEN c.coinMinor+c.extraCoinMinor ELSE 0 END AS coinMinor,
       CASE WHEN k.kind=1 THEN c.reputation ELSE 0 END AS reputation,
       CASE WHEN k.kind=2 THEN c.xp ELSE 0 END AS xp,
       CASE WHEN k.kind=3 THEN c.item ELSE '' END AS item,
       CASE WHEN k.kind=3 THEN c.itemCount ELSE 0 END AS itemCount
FROM checkinClaims c JOIN checkins s ON s.player=c.player AND s.day=c.day
CROSS JOIN kinds k
WHERE s.settledAt IS NULL AND c.planVersion=1
  AND c.requestedAt=s.requestedAt AND (c.requestedAt+14400000)/86400000=c.day
  AND c.coinMinor=s.coinMinor AND c.reputation=s.reputation AND c.xp=s.xp
  AND c.item=s.item AND c.itemCount=s.itemCount AND c.extraCoinMinor=s.extraCoinMinor
  AND (k.kind<>3 OR c.item<>'');
INSERT INTO checkinSettlementLegs(player,day,kind,intentKey,coinMinor,reputation,xp,item,itemCount)
SELECT player,day,kind,intentKey,coinMinor,reputation,xp,item,itemCount FROM checkinSettlementPlanV1;
CREATE TRIGGER checkin_prepare_settlement_legs AFTER INSERT ON checkinClaims
BEGIN
    INSERT INTO checkinSettlementLegs(player,day,kind,intentKey,coinMinor,reputation,xp,item,itemCount)
    SELECT player,day,kind,intentKey,coinMinor,reputation,xp,item,itemCount
    FROM checkinSettlementPlanV1 WHERE player=NEW.player AND day=NEW.day;
    SELECT CASE WHEN
        (SELECT count(*) FROM checkinSettlementLegs WHERE player=NEW.player AND day=NEW.day)
           <> CASE WHEN NEW.item='' THEN 2 ELSE 3 END
        THEN RAISE(ABORT,'check-in settlement plan cannot be pinned') END;
END;
CREATE TRIGGER checkin_settlement_source_immutable BEFORE UPDATE ON checkinClaims
WHEN EXISTS(SELECT 1 FROM checkinSettlementLegs WHERE player=OLD.player AND day=OLD.day)
BEGIN
    SELECT RAISE(ABORT,'check-in claim is bound to its settlement plan');
END;
CREATE TRIGGER checkin_settlement_intent_immutable BEFORE UPDATE ON checkinSettlementLegs
BEGIN
    SELECT RAISE(ABORT,'check-in settlement intent is immutable');
END;
PRAGMA user_version=7;
