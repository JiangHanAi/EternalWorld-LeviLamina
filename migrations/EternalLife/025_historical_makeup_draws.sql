-- Private source-only draw; one exact Core fee cannot fund another original.
CREATE TABLE historicalMakeupDraws(
    player TEXT NOT NULL,
    missedDay INTEGER NOT NULL CHECK(missedDay>=0),
    world TEXT NOT NULL,
    reservationId TEXT NOT NULL UNIQUE,
    feeOrder TEXT NOT NULL UNIQUE CHECK(length(feeOrder)=32 AND feeOrder NOT GLOB '*[^0-9a-f]*'
        AND feeOrder<>'00000000000000000000000000000000'),
    feeReceipt TEXT NOT NULL UNIQUE CHECK(length(feeReceipt)=32 AND feeReceipt NOT GLOB '*[^0-9a-f]*'
        AND feeReceipt<>'00000000000000000000000000000000'),
    chargedDay INTEGER NOT NULL CHECK(chargedDay-missedDay BETWEEN 1 AND 7),
    feeCommittedAt INTEGER NOT NULL CHECK(feeCommittedAt BETWEEN 259200000 AND 253402271999999
        AND chargedDay=(feeCommittedAt+14400000)/86400000),
    frozenAt INTEGER NOT NULL CHECK(frozenAt BETWEEN feeCommittedAt AND 253402271999999),
    planVersion INTEGER NOT NULL CHECK(planVersion=1),
    baseCoinMinor INTEGER NOT NULL CHECK(baseCoinMinor BETWEEN 8000 AND 16000 AND baseCoinMinor%100=0),
    xp INTEGER NOT NULL CHECK(xp BETWEEN 60 AND 120),
    reputation INTEGER NOT NULL CHECK(reputation=10),
    item TEXT NOT NULL CHECK(length(item)<=31),
    itemCount INTEGER NOT NULL,
    extraCoinMinor INTEGER NOT NULL,
    CHECK((item='' AND itemCount=0 AND extraCoinMinor BETWEEN 5000 AND 10000 AND extraCoinMinor%100=0)
       OR (item<>'' AND itemCount BETWEEN 1 AND 16 AND extraCoinMinor=0)),
    PRIMARY KEY(player,missedDay),
    FOREIGN KEY(player,missedDay) REFERENCES historicalMakeupRequests(player,missedDay)
) STRICT;
CREATE TRIGGER historical_makeup_draw_original BEFORE INSERT ON historicalMakeupDraws
WHEN NOT EXISTS (SELECT 1 FROM historicalMakeupRequests r
    WHERE r.player=NEW.player AND r.missedDay=NEW.missedDay AND r.world=NEW.world
      AND r.reservationId=NEW.reservationId AND r.planVersion=NEW.planVersion AND r.feeMinor=15000
      AND r.reservedAt<=NEW.feeCommittedAt AND r.executionDay<=NEW.chargedDay
      AND NEW.chargedDay>=r.approvalFirstDay AND NEW.chargedDay<r.approvalEndDay)
 OR EXISTS (SELECT 1 FROM checkins s WHERE s.player=NEW.player AND s.day=NEW.missedDay)
BEGIN SELECT RAISE(ABORT,'historical makeup draw lacks the exact private original'); END;
CREATE TRIGGER historical_makeup_draw_fixed BEFORE UPDATE ON historicalMakeupDraws
BEGIN SELECT RAISE(ABORT,'historical makeup draw is immutable'); END;
CREATE TRIGGER historical_makeup_draw_retained BEFORE DELETE ON historicalMakeupDraws
BEGIN SELECT RAISE(ABORT,'historical makeup draw must be retained'); END;
PRAGMA user_version=25;
