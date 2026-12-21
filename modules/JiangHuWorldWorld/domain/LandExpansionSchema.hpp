#pragma once
namespace eternal::world {
inline constexpr char expansionSchema[]=R"SQL(
-- Durable exact World leg of a staged cross-store land expansion.
ALTER TABLE lands ADD COLUMN expansionRevision TEXT
  CHECK(expansionRevision IS NULL OR
      (length(expansionRevision)=32 AND expansionRevision NOT GLOB '*[^0-9a-f]*'
       AND expansionRevision<>'00000000000000000000000000000000'));
CREATE TABLE land_expansion_orders(
    orderId TEXT PRIMARY KEY CHECK(length(orderId)=32 AND orderId NOT GLOB '*[^0-9a-f]*'
                                   AND orderId<>'00000000000000000000000000000000'),
    land INTEGER NOT NULL REFERENCES lands(id),
    owner TEXT NOT NULL REFERENCES known_players(player),
    world TEXT NOT NULL CHECK(length(world)=32 AND world NOT GLOB '*[^0-9a-f]*'
                                AND world<>'00000000000000000000000000000000'),
    dimension INTEGER NOT NULL CHECK(dimension=0),
    firstSource TEXT NOT NULL REFERENCES native_events(event),
    baseRevision TEXT NOT NULL CHECK(length(baseRevision)=32 AND baseRevision NOT GLOB '*[^0-9a-f]*'
                                     AND baseRevision<>'00000000000000000000000000000000'),
    centerX INTEGER NOT NULL CHECK(centerX BETWEEN -1048573 AND 1048573),
    centerZ INTEGER NOT NULL CHECK(centerZ BETWEEN -1048573 AND 1048573),
    oldWidth INTEGER NOT NULL,
    newWidth INTEGER NOT NULL,
    reqRep INTEGER NOT NULL,
    priceMinor INTEGER NOT NULL,
    state INTEGER NOT NULL CHECK(state IN (1,2,3,4,5)),
    walletHold TEXT UNIQUE CHECK(length(walletHold)=32 AND walletHold NOT GLOB '*[^0-9a-f]*'
                                 AND walletHold<>'00000000000000000000000000000000'),
    walletAttempt TEXT UNIQUE CHECK(length(walletAttempt)=32 AND walletAttempt NOT GLOB '*[^0-9a-f]*'
                                    AND walletAttempt<>'00000000000000000000000000000000'),
    cancelProof TEXT UNIQUE CHECK(length(cancelProof)=32 AND cancelProof NOT GLOB '*[^0-9a-f]*'
                                  AND cancelProof<>'00000000000000000000000000000000'),
    captureProof TEXT UNIQUE CHECK(length(captureProof)=32 AND captureProof NOT GLOB '*[^0-9a-f]*'
                                   AND captureProof<>'00000000000000000000000000000000'),
    createdAt INTEGER NOT NULL CHECK(createdAt>0),
    updatedAt INTEGER NOT NULL CHECK(updatedAt>=createdAt),
    CHECK((oldWidth=32 AND newWidth=48 AND reqRep=100 AND priceMinor=80000) OR
          (oldWidth=48 AND newWidth=64 AND reqRep=300 AND priceMinor=200000) OR
          (oldWidth=64 AND newWidth=96 AND reqRep=800 AND priceMinor=500000)),
    CHECK((state=1 AND walletHold IS NULL AND walletAttempt IS NULL AND cancelProof IS NULL AND captureProof IS NULL) OR
          (state IN (2,3) AND walletHold IS NOT NULL AND walletAttempt IS NOT NULL AND cancelProof IS NULL AND captureProof IS NULL) OR
          (state=4 AND walletHold IS NULL AND walletAttempt IS NULL AND cancelProof IS NOT NULL AND captureProof IS NULL) OR
          (state=5 AND walletHold IS NOT NULL AND walletAttempt IS NOT NULL AND cancelProof IS NULL AND captureProof IS NOT NULL))
) STRICT;
CREATE UNIQUE INDEX land_expansion_one_pending_land ON land_expansion_orders(land) WHERE state IN (1,2,3);
CREATE UNIQUE INDEX land_expansion_one_pending_owner ON land_expansion_orders(owner) WHERE state IN (1,2,3);
CREATE INDEX land_expansion_zone ON land_expansion_orders(world,dimension,state);
CREATE TRIGGER land_expansion_terms_immutable BEFORE UPDATE ON land_expansion_orders
WHEN OLD.orderId IS NOT NEW.orderId OR OLD.land IS NOT NEW.land OR OLD.owner IS NOT NEW.owner OR
     OLD.world IS NOT NEW.world OR OLD.dimension IS NOT NEW.dimension OR OLD.firstSource IS NOT NEW.firstSource OR
     OLD.baseRevision IS NOT NEW.baseRevision OR OLD.centerX IS NOT NEW.centerX OR OLD.centerZ IS NOT NEW.centerZ OR
     OLD.oldWidth IS NOT NEW.oldWidth OR OLD.newWidth IS NOT NEW.newWidth OR OLD.reqRep IS NOT NEW.reqRep OR
     OLD.priceMinor IS NOT NEW.priceMinor OR OLD.createdAt IS NOT NEW.createdAt OR OLD.updatedAt>NEW.updatedAt OR
     NOT ((OLD.state=1 AND NEW.state IN (2,4)) OR
          (OLD.state IN (2,3) AND NEW.state=CASE OLD.state WHEN 2 THEN 3 ELSE 5 END AND
           OLD.walletHold=NEW.walletHold AND OLD.walletAttempt=NEW.walletAttempt))
BEGIN SELECT RAISE(ABORT,'invalid land-expansion order transition'); END;
CREATE TRIGGER land_expansion_keep_original BEFORE DELETE ON land_expansion_orders
BEGIN SELECT RAISE(ABORT,'land-expansion originals are permanent'); END;
CREATE TRIGGER land_expansion_reserved_new_land BEFORE INSERT ON lands
WHEN EXISTS (SELECT 1 FROM land_expansion_orders a WHERE a.state IN (1,2,3) AND a.world=NEW.world
 AND a.dimension=NEW.dimension AND a.centerX-a.newWidth/2<NEW.x0+NEW.width
 AND a.centerX+a.newWidth/2>NEW.x0 AND a.centerZ-a.newWidth/2<NEW.z0+NEW.width AND a.centerZ+a.newWidth/2>NEW.z0)
BEGIN SELECT RAISE(ABORT,'geometry reserved by an exact expansion original'); END;
CREATE TRIGGER land_expansion_exact_shape BEFORE UPDATE OF world,dimension,owner,source,x0,z0,width,expansionRevision ON lands
WHEN NOT EXISTS (SELECT 1 FROM land_expansion_orders a WHERE a.state=2 AND a.land=OLD.id
 AND a.owner=OLD.owner AND NEW.owner=OLD.owner AND a.world=OLD.world AND NEW.world=OLD.world
 AND a.dimension=OLD.dimension AND NEW.dimension=OLD.dimension AND a.firstSource=OLD.source AND NEW.source=OLD.source
 AND a.baseRevision=coalesce(OLD.expansionRevision,OLD.source) AND NEW.expansionRevision=a.orderId
 AND OLD.width=a.oldWidth AND OLD.x0=a.centerX-a.oldWidth/2 AND OLD.z0=a.centerZ-a.oldWidth/2
 AND NEW.width=a.newWidth AND NEW.x0=a.centerX-a.newWidth/2 AND NEW.z0=a.centerZ-a.newWidth/2)
OR EXISTS (SELECT 1 FROM land_expansion_orders other WHERE other.land!=OLD.id AND other.state IN (1,2,3)
 AND other.dimension=NEW.dimension AND other.world=NEW.world
 AND other.centerX-other.newWidth/2<NEW.x0+NEW.width AND other.centerX+other.newWidth/2>NEW.x0
 AND other.centerZ-other.newWidth/2<NEW.z0+NEW.width AND other.centerZ+other.newWidth/2>NEW.z0)
BEGIN SELECT RAISE(ABORT,'exact armed original required for land geometry change'); END;
PRAGMA user_version=2;
)SQL";
inline constexpr char expansionChecksum[]="530118a6c27c9e1a56371b8a6ef27f91dad8e6fa45dde74a7f08134cc491ae1e";
}
