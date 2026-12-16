
-- Preserve existing original IDs and 025's foreign-key targets. The host
-- migration runner disables foreign keys inside this rebuild and checks all
-- references before committing; do not rename the old table first.
DROP TRIGGER native_checkin_delivery_fixed;
CREATE TABLE native_checkin_materials_v26(
    playerUuid TEXT NOT NULL CHECK(length(playerUuid)=32),
    day INTEGER NOT NULL CHECK(day>=0),
    worldId TEXT NOT NULL CHECK(length(worldId)=32),
    claimId TEXT NOT NULL UNIQUE CHECK(length(claimId)=32),
    coreReceipt TEXT NOT NULL UNIQUE CHECK(length(coreReceipt)=32),
    itemCode INTEGER NOT NULL CHECK(itemCode BETWEEN 1 AND 9),
    quantity INTEGER NOT NULL CHECK(quantity BETWEEN 1 AND 16),
    deliveryId INTEGER NOT NULL UNIQUE REFERENCES delivery_requests(id),
    CHECK(itemCode<=7 OR quantity=1),
    PRIMARY KEY(playerUuid,day)
) STRICT;
INSERT INTO native_checkin_materials_v26(playerUuid,day,worldId,claimId,coreReceipt,itemCode,quantity,deliveryId)
SELECT playerUuid,day,worldId,claimId,coreReceipt,itemCode,quantity,deliveryId FROM native_checkin_materials;
DROP TABLE native_checkin_materials;
ALTER TABLE native_checkin_materials_v26 RENAME TO native_checkin_materials;
CREATE TRIGGER native_checkin_material_fixed BEFORE UPDATE ON native_checkin_materials
BEGIN SELECT RAISE(ABORT,'check-in material origin is immutable'); END;
CREATE TRIGGER native_checkin_delivery_fixed BEFORE UPDATE OF playerUuid,item,nbt,source,createdAtMs ON delivery_requests
WHEN EXISTS(SELECT 1 FROM native_checkin_materials WHERE deliveryId=OLD.id)
BEGIN SELECT RAISE(ABORT,'check-in delivery content is immutable'); END;
PRAGMA user_version=26;
