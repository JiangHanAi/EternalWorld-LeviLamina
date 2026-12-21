
-- The combined starter world binding lives in starterItemRoutes, even when
-- the first operation is silver. This table records only the original credit.
CREATE TABLE starterSilverLinks(
    player TEXT PRIMARY KEY REFERENCES starterItemRoutes(player),
    coreReceipt TEXT NOT NULL UNIQUE CHECK(length(coreReceipt)=32 AND coreReceipt NOT GLOB '*[^0-9a-f]*'
                                           AND coreReceipt<>'00000000000000000000000000000000'),
    committedAt INTEGER NOT NULL CHECK(committedAt>0)
) STRICT;
CREATE TRIGGER starter_silver_link_fixed BEFORE UPDATE ON starterSilverLinks
BEGIN SELECT RAISE(ABORT,'starter silver receipt is immutable'); END;
PRAGMA user_version=10;
