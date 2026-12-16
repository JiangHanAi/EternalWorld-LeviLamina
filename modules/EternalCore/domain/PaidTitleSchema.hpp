#pragma once
#include <string_view>
namespace eternal::core::detail {
inline constexpr std::string_view schemaV17=R"SQL(
-- One actual coin journal-backed lifetime product per account and ranked title.
CREATE TABLE life_paid_titles(
    playerUuid TEXT NOT NULL REFERENCES players(uuid),
    rank INTEGER NOT NULL CHECK(rank BETWEEN 1 AND 6),
    worldId TEXT NOT NULL CHECK(length(worldId)=32 AND worldId NOT GLOB '*[^0-9a-f]*'
                                 AND worldId<>'00000000000000000000000000000000'),
    orderId TEXT NOT NULL UNIQUE CHECK(length(orderId)=32 AND orderId NOT GLOB '*[^0-9a-f]*'),
    transactionId TEXT NOT NULL UNIQUE REFERENCES transactions(transactionId),
    entryId INTEGER NOT NULL UNIQUE REFERENCES entries(id),
    termsHash TEXT NOT NULL CHECK(length(termsHash)=64 AND termsHash NOT GLOB '*[^0-9a-f]*'),
    reputationAtPurchase INTEGER NOT NULL CHECK(reputationAtPurchase>=
        CASE rank WHEN 1 THEN 100 WHEN 2 THEN 300 WHEN 3 THEN 800 WHEN 4 THEN 1500 WHEN 5 THEN 3000 ELSE 5000 END),
    coinAfter INTEGER NOT NULL CHECK(coinAfter>=0),
    committedAt INTEGER NOT NULL CHECK(committedAt BETWEEN 259200000 AND 253402271999999),
    PRIMARY KEY(playerUuid,rank)
) STRICT;
CREATE TRIGGER life_paid_title_fixed BEFORE UPDATE ON life_paid_titles
BEGIN SELECT RAISE(ABORT,'paid title original is immutable'); END;
CREATE TRIGGER life_paid_title_retained BEFORE DELETE ON life_paid_titles
BEGIN SELECT RAISE(ABORT,'paid title original must be retained'); END;
PRAGMA user_version=17;
)SQL";
}
