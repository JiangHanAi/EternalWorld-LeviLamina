#pragma once
#include <string_view>
namespace eternal::core::detail {
inline constexpr std::string_view schemaV21=R"SQL(
-- Dedicated fixed cosmetic purchases; this schema never grants effects alone.
CREATE TABLE fenghuaPurchases(
    playerUuid TEXT NOT NULL REFERENCES players(uuid),
    style INTEGER NOT NULL CHECK(style BETWEEN 1 AND 6),
    tier INTEGER NOT NULL CHECK(tier BETWEEN 1 AND 5),
    world TEXT NOT NULL CHECK(length(world)=32 AND world NOT GLOB '*[^0-9a-f]*'
                              AND world<>'00000000000000000000000000000000'),
    orderId TEXT NOT NULL UNIQUE CHECK(length(orderId)=32 AND orderId NOT GLOB '*[^0-9a-f]*'),
    transactionId TEXT NOT NULL UNIQUE REFERENCES transactions(transactionId),
    entryId INTEGER NOT NULL UNIQUE REFERENCES entries(id),
    coinAfter INTEGER NOT NULL CHECK(coinAfter>=0),
    committedAt INTEGER NOT NULL CHECK(committedAt BETWEEN 259200000 AND 253402271999999),
    PRIMARY KEY(playerUuid,style,tier)
) STRICT;
CREATE TABLE fenghuaActive(
    playerUuid TEXT PRIMARY KEY,
    style INTEGER NOT NULL,
    tier INTEGER NOT NULL,
    FOREIGN KEY(playerUuid,style,tier) REFERENCES fenghuaPurchases(playerUuid,style,tier)
) STRICT;
CREATE TRIGGER fenghua_purchase_next BEFORE INSERT ON fenghuaPurchases
WHEN NEW.tier>1 AND NOT EXISTS(SELECT 1 FROM fenghuaPurchases
  WHERE playerUuid=NEW.playerUuid AND style=NEW.style AND tier=NEW.tier-1 AND world=NEW.world
        AND committedAt<=NEW.committedAt)
BEGIN SELECT RAISE(ABORT,'cosmetic upgrade requires exact preceding tier'); END;
CREATE TRIGGER fenghua_purchase_fixed BEFORE UPDATE ON fenghuaPurchases
BEGIN SELECT RAISE(ABORT,'cosmetic purchase original is immutable'); END;
CREATE TRIGGER fenghua_purchase_retained BEFORE DELETE ON fenghuaPurchases
BEGIN SELECT RAISE(ABORT,'cosmetic purchase original must be retained'); END;
PRAGMA user_version=21;
)SQL";
}
