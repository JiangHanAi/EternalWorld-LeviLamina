#pragma once
#include <string_view>
namespace eternal::core::detail {
inline constexpr std::string_view schemaV19=R"SQL(
-- One native XP admission for an exact paid historical day, no wallet entry.
CREATE TABLE life_makeup_xp_permits(
    playerUuid TEXT NOT NULL REFERENCES players(uuid),
    missedDay INTEGER NOT NULL CHECK(missedDay>=0),
    worldId TEXT NOT NULL CHECK(length(worldId)=32),
    reservationId TEXT NOT NULL UNIQUE CHECK(length(reservationId)=32),
    feeOrder TEXT NOT NULL UNIQUE CHECK(length(feeOrder)=32),
    feeTransaction TEXT NOT NULL UNIQUE REFERENCES transactions(transactionId),
    frozenAt INTEGER NOT NULL CHECK(frozenAt>=259200000),
    attemptId TEXT NOT NULL UNIQUE CHECK(length(attemptId)=32),
    permitId TEXT NOT NULL UNIQUE CHECK(length(permitId)=32),
    amount INTEGER NOT NULL CHECK(amount BETWEEN 60 AND 120),
    beforeXp INTEGER NOT NULL CHECK(beforeXp BETWEEN 0 AND 1000000000-amount),
    stagedAt INTEGER NOT NULL CHECK(stagedAt>=frozenAt),
    issuedAt INTEGER NOT NULL CHECK(issuedAt>=stagedAt AND issuedAt-stagedAt<=15000),
    expiresAt INTEGER NOT NULL CHECK(expiresAt=issuedAt+15000 AND expiresAt<=253402271999999),
    termsHash TEXT NOT NULL CHECK(length(termsHash)=64),
    PRIMARY KEY(playerUuid,missedDay),
    FOREIGN KEY(playerUuid,missedDay) REFERENCES life_makeup_fees(playerUuid,missedDay)
) STRICT;
CREATE TRIGGER life_makeup_xp_permit_exact BEFORE INSERT ON life_makeup_xp_permits
WHEN NOT EXISTS(SELECT 1 FROM life_makeup_fees f WHERE f.playerUuid=NEW.playerUuid AND f.missedDay=NEW.missedDay
  AND f.worldId=NEW.worldId AND f.reservationId=NEW.reservationId AND f.orderId=NEW.feeOrder
  AND f.transactionId=NEW.feeTransaction AND f.committedAt<=NEW.frozenAt)
BEGIN SELECT RAISE(ABORT,'historical XP permit requires exact committed fee'); END;
CREATE TRIGGER life_makeup_xp_permit_fixed BEFORE UPDATE ON life_makeup_xp_permits
BEGIN SELECT RAISE(ABORT,'historical XP permit is immutable'); END;
CREATE TRIGGER life_makeup_xp_permit_retained BEFORE DELETE ON life_makeup_xp_permits
BEGIN SELECT RAISE(ABORT,'historical XP permit is retained'); END;
PRAGMA user_version=19;
)SQL";
}
