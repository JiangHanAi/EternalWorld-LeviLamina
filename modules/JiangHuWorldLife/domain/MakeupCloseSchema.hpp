#pragma once
#include <string_view>

namespace eternal::life::detail {
inline constexpr std::string_view historicalMakeupCloseSchema=R"SQL(
-- Closing a historical day does not alter ordinary checkins or write an asset.
CREATE TABLE historicalMakeupFinalizations(
    player TEXT NOT NULL,missedDay INTEGER NOT NULL,
    world TEXT NOT NULL,reservation TEXT NOT NULL UNIQUE,feeReceipt TEXT NOT NULL UNIQUE,
    walletReceipt TEXT NOT NULL UNIQUE CHECK(length(walletReceipt)=32 AND walletReceipt NOT GLOB '*[^0-9a-f]*'
                                      AND walletReceipt<>'00000000000000000000000000000000' AND walletReceipt<>feeReceipt),
    walletAt INTEGER NOT NULL,coinMinor INTEGER NOT NULL,reputation INTEGER NOT NULL,
    xpAttempt TEXT NOT NULL UNIQUE REFERENCES historicalMakeupXpReviews(attemptId),
    xpAt INTEGER NOT NULL,xp INTEGER NOT NULL,
    materialId INTEGER UNIQUE CHECK(materialId>0),
    materialAdmission TEXT UNIQUE REFERENCES historicalMakeupMaterialAdmissions(admission),
    materialAt INTEGER,
    materialDigest TEXT NOT NULL UNIQUE CHECK(length(materialDigest)=64 AND materialDigest NOT GLOB '*[^0-9a-f]*'
                                         AND materialDigest<>'0000000000000000000000000000000000000000000000000000000000000000'),
    completedAt INTEGER NOT NULL CHECK(completedAt BETWEEN 259200000 AND 253402271999999),
    PRIMARY KEY(player,missedDay),
    FOREIGN KEY(player,missedDay) REFERENCES historicalMakeupDraws(player,missedDay),
    CHECK((materialId IS NULL AND materialAdmission IS NULL AND materialAt IS NULL)
       OR (materialId IS NOT NULL AND materialAdmission IS NOT NULL AND materialAt IS NOT NULL)),
    CHECK(completedAt>=walletAt AND completedAt>=xpAt AND (materialAt IS NULL OR completedAt>=materialAt))
) STRICT;
CREATE TRIGGER historical_makeup_finalization_exact BEFORE INSERT ON historicalMakeupFinalizations
WHEN NOT EXISTS(
 SELECT 1 FROM historicalMakeupDraws d JOIN historicalMakeupXpAttempts x USING(player,missedDay)
 JOIN historicalMakeupXpReviews r ON r.attemptId=x.attemptId
 JOIN historicalMakeupMaterialLinks m USING(player,missedDay)
 LEFT JOIN historicalMakeupMaterialAdmissions a USING(player,missedDay)
 WHERE d.player=NEW.player AND d.missedDay=NEW.missedDay AND d.world=NEW.world
 AND d.reservationId=NEW.reservation AND d.feeReceipt=NEW.feeReceipt AND d.planVersion=1
 AND d.frozenAt<=NEW.walletAt AND d.baseCoinMinor+d.extraCoinMinor=NEW.coinMinor AND d.reputation=NEW.reputation
 AND x.attemptId=NEW.xpAttempt AND x.amount=d.xp AND NEW.xp=d.xp AND r.reviewedAt=NEW.xpAt
 AND ((d.item='' AND m.originalId IS NULL AND a.admission IS NULL AND NEW.materialId IS NULL)
   OR (d.item<>'' AND m.originalId=NEW.materialId AND a.admission=NEW.materialAdmission AND a.admittedAt<NEW.materialAt)))
 OR EXISTS(SELECT 1 FROM checkins s WHERE s.player=NEW.player AND s.day=NEW.missedDay)
BEGIN SELECT RAISE(ABORT,'historical makeup closure requires every original proof'); END;
CREATE TRIGGER historical_makeup_finalization_fixed BEFORE UPDATE ON historicalMakeupFinalizations
BEGIN SELECT RAISE(ABORT,'historical makeup finalization is immutable'); END;
CREATE TRIGGER historical_makeup_finalization_retained BEFORE DELETE ON historicalMakeupFinalizations
BEGIN SELECT RAISE(ABORT,'historical makeup finalization is retained'); END;
PRAGMA user_version=30;
)SQL";
}
