#pragma once
#include <string_view>

namespace eternal::core::detail {
inline constexpr std::string_view schemaV14 = R"SQL(
-- Fixed §23 historical check-in fee; only the exact Core ledger is a proof.
CREATE TABLE life_makeup_fees(
    playerUuid TEXT NOT NULL REFERENCES players(uuid),
    missedDay INTEGER NOT NULL CHECK(missedDay BETWEEN 0 AND 2932896),
    worldId TEXT NOT NULL CHECK(length(worldId)=32 AND worldId NOT GLOB '*[^0-9a-f]*'),
    reservationId TEXT NOT NULL UNIQUE CHECK(length(reservationId)=32 AND reservationId NOT GLOB '*[^0-9a-f]*'),
    orderId TEXT NOT NULL UNIQUE CHECK(length(orderId)=32 AND orderId NOT GLOB '*[^0-9a-f]*'),
    transactionId TEXT NOT NULL UNIQUE REFERENCES transactions(transactionId),
    entryId INTEGER NOT NULL UNIQUE REFERENCES entries(id),
    termsHash TEXT NOT NULL CHECK(length(termsHash)=64 AND termsHash NOT GLOB '*[^0-9a-f]*'),
    chargedDay INTEGER NOT NULL CHECK(chargedDay-missedDay BETWEEN 1 AND 7),
    committedAt INTEGER NOT NULL CHECK(committedAt>=259200000 AND committedAt<=253402271999999),
    coinAfter INTEGER NOT NULL CHECK(coinAfter>=0),
    PRIMARY KEY(playerUuid,missedDay),
    CHECK(chargedDay=(committedAt+14400000)/86400000)
) STRICT;
CREATE TRIGGER life_makeup_fee_fixed BEFORE UPDATE ON life_makeup_fees
BEGIN SELECT RAISE(ABORT,'historical makeup fee proof is immutable'); END;
CREATE TRIGGER life_makeup_fee_retained BEFORE DELETE ON life_makeup_fees
BEGIN SELECT RAISE(ABORT,'historical makeup fee proof is retained'); END;
PRAGMA user_version=14;
)SQL";
}
