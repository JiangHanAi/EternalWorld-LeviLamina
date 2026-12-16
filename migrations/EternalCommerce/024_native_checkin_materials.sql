
-- A separate trusted origin: never adopt an unlinked generic delivery row.
CREATE TABLE native_checkin_materials(
    playerUuid TEXT NOT NULL CHECK(length(playerUuid)=32),
    day INTEGER NOT NULL CHECK(day>=0),
    worldId TEXT NOT NULL CHECK(length(worldId)=32),
    claimId TEXT NOT NULL UNIQUE CHECK(length(claimId)=32),
    coreReceipt TEXT NOT NULL UNIQUE CHECK(length(coreReceipt)=32),
    itemCode INTEGER NOT NULL CHECK(itemCode BETWEEN 1 AND 7),
    quantity INTEGER NOT NULL CHECK(quantity BETWEEN 1 AND 16),
    deliveryId INTEGER NOT NULL UNIQUE REFERENCES delivery_requests(id),
    PRIMARY KEY(playerUuid,day)
) STRICT;
CREATE TRIGGER native_checkin_material_fixed BEFORE UPDATE ON native_checkin_materials
BEGIN SELECT RAISE(ABORT,'check-in material origin is immutable'); END;
CREATE TRIGGER native_checkin_delivery_fixed BEFORE UPDATE OF playerUuid,item,nbt,source,createdAtMs ON delivery_requests
WHEN EXISTS(SELECT 1 FROM native_checkin_materials WHERE deliveryId=OLD.id)
BEGIN SELECT RAISE(ABORT,'check-in delivery content is immutable'); END;
PRAGMA user_version=24;
