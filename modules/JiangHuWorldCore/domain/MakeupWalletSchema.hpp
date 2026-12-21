#pragma once
#include <string_view>

namespace eternal::core::detail {
inline constexpr std::string_view schemaV18 = R"SQL(
-- Two exact reward legs only, not historical attendance or the whole kit.
CREATE TABLE life_makeup_wallet(
    playerUuid TEXT NOT NULL REFERENCES players(uuid),
    missedDay INTEGER NOT NULL CHECK(missedDay BETWEEN 0 AND 2932896),
    reservationId TEXT NOT NULL UNIQUE REFERENCES life_makeup_fees(reservationId),
    feeTransactionId TEXT NOT NULL UNIQUE REFERENCES life_makeup_fees(transactionId),
    orderId TEXT NOT NULL UNIQUE CHECK(length(orderId)=32 AND orderId NOT GLOB '*[^0-9a-f]*'),
    transactionId TEXT NOT NULL UNIQUE REFERENCES transactions(transactionId) CHECK(transactionId<>feeTransactionId),
    coinEntryId INTEGER NOT NULL UNIQUE REFERENCES entries(id),
    reputationEntryId INTEGER NOT NULL UNIQUE REFERENCES entries(id) CHECK(reputationEntryId<>coinEntryId),
    termsHash TEXT NOT NULL CHECK(length(termsHash)=64 AND termsHash NOT GLOB '*[^0-9a-f]*'),
    coinMinor INTEGER NOT NULL CHECK(coinMinor BETWEEN 8000 AND 26000 AND coinMinor%100=0),
    reputation INTEGER NOT NULL CHECK(reputation=10),
    coinAfter INTEGER NOT NULL CHECK(coinAfter>=coinMinor),
    reputationAfter INTEGER NOT NULL CHECK(reputationAfter>=reputation),
    sourceFrozenAt INTEGER NOT NULL CHECK(sourceFrozenAt>0),
    committedAt INTEGER NOT NULL CHECK(committedAt>=sourceFrozenAt AND committedAt<=253402271999999),
    PRIMARY KEY(playerUuid,missedDay),
    FOREIGN KEY(playerUuid,missedDay) REFERENCES life_makeup_fees(playerUuid,missedDay)
) STRICT;
CREATE TRIGGER life_makeup_wallet_fixed BEFORE UPDATE ON life_makeup_wallet
BEGIN SELECT RAISE(ABORT,'historical makeup wallet proof is immutable'); END;
CREATE TRIGGER life_makeup_wallet_retained BEFORE DELETE ON life_makeup_wallet
BEGIN SELECT RAISE(ABORT,'historical makeup wallet proof is retained'); END;
PRAGMA user_version=18;
)SQL";
}
