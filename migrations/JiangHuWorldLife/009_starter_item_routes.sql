
-- A route is not a grant. Pin the first eligible world before asking Commerce.
CREATE UNIQUE INDEX starter_claim_owner_receipt ON starterClaims(player,receipt);
CREATE TABLE starterItemRoutes(
    player TEXT PRIMARY KEY,
    receipt TEXT NOT NULL UNIQUE,
    world TEXT NOT NULL CHECK(length(world)=32 AND world NOT GLOB '*[^0-9a-f]*'
                              AND world<>'00000000000000000000000000000000'),
    boundAt INTEGER NOT NULL CHECK(boundAt>=0),
    FOREIGN KEY(player,receipt) REFERENCES starterClaims(player,receipt)
) STRICT;
CREATE TABLE starterItemLinks(
    player TEXT NOT NULL REFERENCES starterItemRoutes(player),
    line INTEGER NOT NULL CHECK(line BETWEEN 1 AND 4),
    deliveryId INTEGER NOT NULL UNIQUE CHECK(deliveryId>0),
    PRIMARY KEY(player,line)
) STRICT;
CREATE TRIGGER starter_route_fixed BEFORE UPDATE ON starterItemRoutes
BEGIN SELECT RAISE(ABORT,'starter world is immutable'); END;
CREATE TRIGGER starter_link_fixed BEFORE UPDATE ON starterItemLinks
BEGIN SELECT RAISE(ABORT,'starter parcel is immutable'); END;
PRAGMA user_version=9;
