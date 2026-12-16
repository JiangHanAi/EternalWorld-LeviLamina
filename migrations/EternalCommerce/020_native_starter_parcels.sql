
-- Only these explicit links authorize starter parcels. Never adopt a legacy source string.
CREATE TABLE native_starter_routes(
    playerUuid TEXT PRIMARY KEY CHECK(length(playerUuid)=32),
    claimId TEXT NOT NULL UNIQUE CHECK(length(claimId)=32),
    worldId TEXT NOT NULL CHECK(length(worldId)=32)
) STRICT;
CREATE TABLE native_starter_parcels(
    playerUuid TEXT NOT NULL REFERENCES native_starter_routes(playerUuid),
    line INTEGER NOT NULL CHECK(line BETWEEN 1 AND 4),
    deliveryId INTEGER NOT NULL UNIQUE REFERENCES delivery_requests(id),
    PRIMARY KEY(playerUuid,line)
) STRICT;
CREATE TRIGGER native_starter_route_fixed BEFORE UPDATE ON native_starter_routes
BEGIN SELECT RAISE(ABORT,'starter route is immutable'); END;
CREATE TRIGGER native_starter_parcel_fixed BEFORE UPDATE ON native_starter_parcels
BEGIN SELECT RAISE(ABORT,'starter delivery link is immutable'); END;
CREATE TRIGGER native_starter_delivery_fixed BEFORE UPDATE OF playerUuid,item,nbt,source,createdAtMs ON delivery_requests
WHEN EXISTS(SELECT 1 FROM native_starter_parcels WHERE deliveryId=OLD.id)
BEGIN SELECT RAISE(ABORT,'starter parcel content is immutable'); END;
PRAGMA user_version=20;
