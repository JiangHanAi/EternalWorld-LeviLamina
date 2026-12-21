#pragma once
#include <string_view>
namespace eternal::life::detail {
// Keep this embedded copy byte-identical to migrations/JiangHuWorldLife/001_initial.sql.
inline constexpr std::string_view initialSchema = R"sql(
CREATE TABLE profiles(
    player TEXT PRIMARY KEY CHECK(length(player)=32),
    welcomeAt INTEGER CHECK(welcomeAt>=0),
    xpEarned INTEGER NOT NULL DEFAULT 0 CHECK(xpEarned>=0)
) STRICT;
CREATE TABLE starterPlans(
    player TEXT PRIMARY KEY REFERENCES profiles(player),
    requestedAt INTEGER NOT NULL CHECK(requestedAt>=0),
    planVersion INTEGER NOT NULL CHECK(planVersion=1),
    coinMinor INTEGER NOT NULL CHECK(coinMinor=30000),
    bread INTEGER NOT NULL CHECK(bread=8),
    torches INTEGER NOT NULL CHECK(torches=16),
    woodenSword INTEGER NOT NULL CHECK(woodenSword=1),
    leatherBoots INTEGER NOT NULL CHECK(leatherBoots=1),
    handbook INTEGER NOT NULL CHECK(handbook=1)
) STRICT;
CREATE TABLE checkins(
    player TEXT NOT NULL REFERENCES profiles(player),
    day INTEGER NOT NULL CHECK(day>=0),
    requestedAt INTEGER NOT NULL CHECK(requestedAt>=0),
    coinMinor INTEGER NOT NULL CHECK(coinMinor BETWEEN 8000 AND 16000),
    xp INTEGER NOT NULL CHECK(xp BETWEEN 60 AND 120),
    reputation INTEGER NOT NULL CHECK(reputation=10),
    item TEXT NOT NULL,
    itemCount INTEGER NOT NULL CHECK(itemCount>0),
    extraCoinMinor INTEGER NOT NULL CHECK(extraCoinMinor>=0),
    settledAt INTEGER CHECK(settledAt>=requestedAt),
    CHECK((length(item)>0 AND extraCoinMinor=0) OR
          (item='' AND itemCount=1 AND extraCoinMinor BETWEEN 5000 AND 10000)),
    PRIMARY KEY(player,day)
) STRICT;
CREATE TABLE progressBatches(
    batchKey TEXT PRIMARY KEY CHECK(length(batchKey)=32),
    payload TEXT NOT NULL
) STRICT;
CREATE TABLE taskProgress(
    player TEXT NOT NULL REFERENCES profiles(player),
    period INTEGER NOT NULL CHECK(period IN (1,2,3)),
    cycle INTEGER NOT NULL CHECK(cycle>=0),
    definitionKey TEXT NOT NULL,
    definitionRevision INTEGER NOT NULL CHECK(definitionRevision>0),
    target INTEGER NOT NULL CHECK(target>0),
    done INTEGER NOT NULL CHECK(done>=0 AND done<=target),
    PRIMARY KEY(player,period,cycle,definitionKey,definitionRevision)
) STRICT;
CREATE INDEX task_progress_by_cycle ON taskProgress(player,period,cycle);
PRAGMA application_id=1163349068;
PRAGMA user_version=1;
)sql";
inline constexpr std::string_view friendsSchema = R"sql(
CREATE TABLE friendCodes(
    player TEXT PRIMARY KEY REFERENCES profiles(player),
    code TEXT NOT NULL UNIQUE CHECK(length(code)=32)
) STRICT;
CREATE TABLE friendCases(
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    low TEXT NOT NULL REFERENCES profiles(player),
    high TEXT NOT NULL REFERENCES profiles(player),
    sender TEXT NOT NULL REFERENCES profiles(player),
    recipient TEXT NOT NULL REFERENCES profiles(player),
    createdAt INTEGER NOT NULL CHECK(createdAt>=0),
    updatedAt INTEGER NOT NULL CHECK(updatedAt>=0),
    state INTEGER NOT NULL CHECK(state IN (1,2,3)),
    CHECK(low<high AND ((sender=low AND recipient=high) OR (sender=high AND recipient=low)))
) STRICT;
CREATE UNIQUE INDEX friend_active_pair ON friendCases(low,high) WHERE state IN (1,2);
CREATE INDEX friend_sender_state ON friendCases(sender,state,id);
CREATE INDEX friend_recipient_state ON friendCases(recipient,state,id);
CREATE INDEX friend_sender_time ON friendCases(sender,createdAt);
CREATE TABLE friendBlocks(
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    blocker TEXT NOT NULL REFERENCES profiles(player),
    blocked TEXT NOT NULL REFERENCES profiles(player),
    createdAt INTEGER NOT NULL CHECK(createdAt>=0),
    CHECK(blocker<>blocked),
    UNIQUE(blocker,blocked)
) STRICT;
CREATE TABLE friendPrivacy(
    player TEXT PRIMARY KEY REFERENCES profiles(player),
    hidden INTEGER NOT NULL CHECK(hidden IN (0,1))
) STRICT;
CREATE TABLE friendOperations(
    player TEXT NOT NULL REFERENCES profiles(player),
    requestKey TEXT NOT NULL CHECK(length(requestKey)=32),
    action INTEGER NOT NULL CHECK(action BETWEEN 1 AND 10),
    operand TEXT NOT NULL,
    result INTEGER NOT NULL CHECK(result IN (0,1,2,3,4,5)),
    caseId INTEGER NOT NULL CHECK(caseId>=0),
    PRIMARY KEY(player,requestKey)
) STRICT;
PRAGMA user_version=2;
)sql";
inline constexpr std::string_view commissionSchema = R"SQL(
CREATE TABLE commission_facts(
 factKey TEXT PRIMARY KEY CHECK(length(factKey)=48),
 player TEXT NOT NULL REFERENCES profiles(player),
 observedAt INTEGER NOT NULL CHECK(observedAt>=0)
) STRICT;
CREATE TABLE commission_runs(
 world TEXT NOT NULL CHECK(length(world)=32),
 player TEXT NOT NULL REFERENCES profiles(player),
 key TEXT NOT NULL CHECK(key GLOB 'commission-?*'),
 period INTEGER NOT NULL CHECK(period IN (1,2,3)),
 startsAt INTEGER NOT NULL CHECK(startsAt>=0),
 endsAt INTEGER NOT NULL CHECK(endsAt>startsAt),
 version INTEGER NOT NULL CHECK(version>0),
 target INTEGER NOT NULL CHECK(target BETWEEN 1 AND 1000000),
 done INTEGER NOT NULL CHECK(done BETWEEN 0 AND target),
 PRIMARY KEY(world,player,key,period,startsAt)
) STRICT;
CREATE INDEX commission_runs_window ON commission_runs(world,player,startsAt,endsAt);
PRAGMA user_version=3;
)SQL";
inline constexpr std::string_view presenceSchema=R"SQL(
CREATE TABLE friendPresence(
    player TEXT PRIMARY KEY REFERENCES profiles(player),
    enabled INTEGER NOT NULL CHECK(enabled IN (0,1))
) STRICT;
ALTER TABLE friendOperations RENAME TO friendOperationsV3;
CREATE TABLE friendOperations(
    player TEXT NOT NULL REFERENCES profiles(player),
    requestKey TEXT NOT NULL CHECK(length(requestKey)=32),
    action INTEGER NOT NULL CHECK(action BETWEEN 1 AND 11),
    operand TEXT NOT NULL,
    result INTEGER NOT NULL CHECK(result IN (0,1,2,3,4,5)),
    caseId INTEGER NOT NULL CHECK(caseId>=0),
    PRIMARY KEY(player,requestKey)
) STRICT;
INSERT INTO friendOperations(player,requestKey,action,operand,result,caseId)
    SELECT player,requestKey,action,operand,result,caseId FROM friendOperationsV3;
DROP TABLE friendOperationsV3;
PRAGMA user_version=4;
)SQL";
inline constexpr std::string_view starterClaimSchema=R"SQL(
CREATE UNIQUE INDEX starter_plan_owner_version ON starterPlans(player,planVersion);
CREATE TABLE starterClaims(
    player TEXT PRIMARY KEY,
    planVersion INTEGER NOT NULL CHECK(planVersion>0),
    receipt TEXT NOT NULL UNIQUE CHECK(length(receipt)=32 AND receipt NOT GLOB '*[^0-9a-f]*'
                                   AND receipt<>'00000000000000000000000000000000'),
    submittedAt INTEGER NOT NULL CHECK(submittedAt>=0),
    FOREIGN KEY(player,planVersion) REFERENCES starterPlans(player,planVersion)
) STRICT;
PRAGMA user_version=5;
)SQL";
inline constexpr std::string_view checkinClaimSchema=R"SQL(
CREATE TABLE checkinClaims(
    player TEXT NOT NULL,
    day INTEGER NOT NULL CHECK(day>=0),
    planVersion INTEGER NOT NULL CHECK(planVersion=1),
    receipt TEXT NOT NULL UNIQUE CHECK(length(receipt)=32 AND receipt NOT GLOB '*[^0-9a-f]*'
                                   AND receipt<>'00000000000000000000000000000000'),
    requestedAt INTEGER NOT NULL CHECK(requestedAt>=0),
    submittedAt INTEGER NOT NULL CHECK(submittedAt>=requestedAt),
    coinMinor INTEGER NOT NULL CHECK(coinMinor BETWEEN 8000 AND 16000),
    xp INTEGER NOT NULL CHECK(xp BETWEEN 60 AND 120),
    reputation INTEGER NOT NULL CHECK(reputation=10),
    item TEXT NOT NULL CHECK(length(item)<=64),
    itemCount INTEGER NOT NULL CHECK(itemCount>0),
    extraCoinMinor INTEGER NOT NULL CHECK(extraCoinMinor>=0),
    CHECK((length(item)>0 AND extraCoinMinor=0) OR
          (item='' AND itemCount=1 AND extraCoinMinor BETWEEN 5000 AND 10000)),
    PRIMARY KEY(player,day),
    FOREIGN KEY(player,day) REFERENCES checkins(player,day)
) STRICT;
CREATE TRIGGER checkin_claim_frozen_source
BEFORE UPDATE OF player,day,requestedAt,coinMinor,xp,reputation,item,itemCount,extraCoinMinor ON checkins
WHEN EXISTS(SELECT 1 FROM checkinClaims WHERE player=OLD.player AND day=OLD.day)
BEGIN
    SELECT RAISE(ABORT,'check-in plan is bound to its claim');
END;
PRAGMA user_version=6;
)SQL";
inline constexpr std::string_view checkinSettlementSchema=R"SQL(
CREATE TABLE checkinSettlementLegs(
    player TEXT NOT NULL,
    day INTEGER NOT NULL,
    kind INTEGER NOT NULL CHECK(kind IN (1,2,3)),
    intentKey TEXT NOT NULL UNIQUE CHECK(substr(intentKey,1,16)='life.checkin.v1/' AND
       substr(intentKey,17,32) NOT GLOB '*[^0-9a-f]*' AND
       substr(intentKey,17,32)<>'00000000000000000000000000000000' AND
       substr(intentKey,49)=CASE kind WHEN 1 THEN '/ledger' WHEN 2 THEN '/xp' ELSE '/item' END),
    coinMinor INTEGER NOT NULL,
    reputation INTEGER NOT NULL,
    xp INTEGER NOT NULL,
    item TEXT NOT NULL,
    itemCount INTEGER NOT NULL,
    PRIMARY KEY(player,day,kind),
    FOREIGN KEY(player,day) REFERENCES checkinClaims(player,day),
    CHECK((kind=1 AND coinMinor BETWEEN 8000 AND 26000 AND reputation=10 AND xp=0 AND item='' AND itemCount=0) OR
          (kind=2 AND coinMinor=0 AND reputation=0 AND xp BETWEEN 60 AND 120 AND item='' AND itemCount=0) OR
          (kind=3 AND coinMinor=0 AND reputation=0 AND xp=0 AND length(item) BETWEEN 1 AND 64 AND itemCount BETWEEN 1 AND 16))
) STRICT;
-- This private projection has no granted or settled state; it only encodes the
-- durable destination, payload and retry key of an existing, exact Life claim.
CREATE VIEW checkinSettlementPlanV1 AS
WITH kinds(kind) AS (VALUES(1),(2),(3))
SELECT c.player,c.day,k.kind,
       'life.checkin.v1/'||c.receipt||CASE k.kind WHEN 1 THEN '/ledger' WHEN 2 THEN '/xp' ELSE '/item' END AS intentKey,
       CASE WHEN k.kind=1 THEN c.coinMinor+c.extraCoinMinor ELSE 0 END AS coinMinor,
       CASE WHEN k.kind=1 THEN c.reputation ELSE 0 END AS reputation,
       CASE WHEN k.kind=2 THEN c.xp ELSE 0 END AS xp,
       CASE WHEN k.kind=3 THEN c.item ELSE '' END AS item,
       CASE WHEN k.kind=3 THEN c.itemCount ELSE 0 END AS itemCount
FROM checkinClaims c JOIN checkins s ON s.player=c.player AND s.day=c.day
CROSS JOIN kinds k
WHERE s.settledAt IS NULL AND c.planVersion=1
  AND c.requestedAt=s.requestedAt AND (c.requestedAt+14400000)/86400000=c.day
  AND c.coinMinor=s.coinMinor AND c.reputation=s.reputation AND c.xp=s.xp
  AND c.item=s.item AND c.itemCount=s.itemCount AND c.extraCoinMinor=s.extraCoinMinor
  AND (k.kind<>3 OR c.item<>'');
INSERT INTO checkinSettlementLegs(player,day,kind,intentKey,coinMinor,reputation,xp,item,itemCount)
SELECT player,day,kind,intentKey,coinMinor,reputation,xp,item,itemCount FROM checkinSettlementPlanV1;
CREATE TRIGGER checkin_prepare_settlement_legs AFTER INSERT ON checkinClaims
BEGIN
    INSERT INTO checkinSettlementLegs(player,day,kind,intentKey,coinMinor,reputation,xp,item,itemCount)
    SELECT player,day,kind,intentKey,coinMinor,reputation,xp,item,itemCount
    FROM checkinSettlementPlanV1 WHERE player=NEW.player AND day=NEW.day;
    SELECT CASE WHEN
        (SELECT count(*) FROM checkinSettlementLegs WHERE player=NEW.player AND day=NEW.day)
           <> CASE WHEN NEW.item='' THEN 2 ELSE 3 END
        THEN RAISE(ABORT,'check-in settlement plan cannot be pinned') END;
END;
CREATE TRIGGER checkin_settlement_source_immutable BEFORE UPDATE ON checkinClaims
WHEN EXISTS(SELECT 1 FROM checkinSettlementLegs WHERE player=OLD.player AND day=OLD.day)
BEGIN
    SELECT RAISE(ABORT,'check-in claim is bound to its settlement plan');
END;
CREATE TRIGGER checkin_settlement_intent_immutable BEFORE UPDATE ON checkinSettlementLegs
BEGIN
    SELECT RAISE(ABORT,'check-in settlement intent is immutable');
END;
PRAGMA user_version=7;
)SQL";
inline constexpr std::string_view checkinCoreLedgerSchema=R"SQL(
CREATE TABLE checkinCoreLedger(
    player TEXT NOT NULL,
    day INTEGER NOT NULL,
    world TEXT NOT NULL CHECK(length(world)=32 AND world NOT GLOB '*[^0-9a-f]*'
                              AND world<>'00000000000000000000000000000000'),
    boundAt INTEGER NOT NULL CHECK(boundAt>=0),
    coreReceipt TEXT UNIQUE CHECK(length(coreReceipt)=32 AND coreReceipt NOT GLOB '*[^0-9a-f]*'
                                  AND coreReceipt<>'00000000000000000000000000000000'),
    completedAt INTEGER CHECK(completedAt>=0),
    PRIMARY KEY(player,day),
    FOREIGN KEY(player,day) REFERENCES checkinClaims(player,day),
    CHECK((coreReceipt IS NULL)=(completedAt IS NULL))
) STRICT;
CREATE TRIGGER checkin_core_ledger_no_rebind
BEFORE UPDATE ON checkinCoreLedger
WHEN NEW.player<>OLD.player OR NEW.day<>OLD.day OR NEW.world<>OLD.world OR NEW.boundAt<>OLD.boundAt
     OR OLD.coreReceipt IS NOT NULL
BEGIN
    SELECT RAISE(ABORT,'check-in ledger claim and original receipt are immutable');
END;
PRAGMA user_version=8;
)SQL";
inline constexpr std::string_view starterItemRouteSchema = R"SQL(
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
)SQL";
inline constexpr std::string_view starterSilverSchema = R"SQL(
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
)SQL";
inline constexpr std::string_view starterHandbookSchema = R"SQL(
-- An account-bound digital privilege, not any physical game item.
-- The original authenticated claim is the identity of the single edition grant.
CREATE TABLE starterHandbooks(
    player TEXT PRIMARY KEY,
    claimReceipt TEXT NOT NULL UNIQUE,
    edition INTEGER NOT NULL CHECK(edition=1),
    issuedAt INTEGER NOT NULL CHECK(issuedAt BETWEEN 259200000 AND 253402271999999),
    FOREIGN KEY(player,claimReceipt) REFERENCES starterClaims(player,receipt)
) STRICT;
CREATE TRIGGER starter_handbook_entitlement_fixed BEFORE UPDATE ON starterHandbooks
BEGIN SELECT RAISE(ABORT,'account-bound starter handbook is immutable'); END;
PRAGMA user_version=11;
)SQL";
inline constexpr std::string_view checkinNativeXpSchema = R"SQL(
-- Journals the only native attempt for an exact ordinary claim. No retry on
-- a crash, unknown outcome, matching live balance, or recopy of either store.
CREATE TABLE nativeCheckinXp(
    attemptId TEXT PRIMARY KEY CHECK(length(attemptId)=32),
    player TEXT NOT NULL,
    day INTEGER NOT NULL,
    world TEXT NOT NULL CHECK(length(world)=32),
    claimReceipt TEXT NOT NULL UNIQUE REFERENCES checkinClaims(receipt),
    coreReceipt TEXT NOT NULL UNIQUE REFERENCES checkinCoreLedger(coreReceipt),
    xp INTEGER NOT NULL CHECK(xp BETWEEN 60 AND 120),
    beforeXp INTEGER NOT NULL CHECK(beforeXp BETWEEN 0 AND 1000000000),
    startedAt INTEGER NOT NULL CHECK(startedAt>0),
    exactLiveAt INTEGER CHECK(exactLiveAt>=startedAt),
    UNIQUE(player,day),
    FOREIGN KEY(player,day) REFERENCES checkinCoreLedger(player,day)
) STRICT;
CREATE TRIGGER native_checkin_xp_pinned BEFORE UPDATE ON nativeCheckinXp
WHEN NEW.attemptId<>OLD.attemptId OR NEW.player<>OLD.player OR NEW.day<>OLD.day OR
     NEW.world<>OLD.world OR NEW.claimReceipt<>OLD.claimReceipt OR NEW.coreReceipt<>OLD.coreReceipt OR
     NEW.xp<>OLD.xp OR NEW.beforeXp<>OLD.beforeXp OR NEW.startedAt<>OLD.startedAt OR OLD.exactLiveAt IS NOT NULL
BEGIN SELECT RAISE(ABORT,'native check-in XP attempt is immutable'); END;
CREATE TABLE nativeCheckinXpReviews(
    attemptId TEXT PRIMARY KEY REFERENCES nativeCheckinXp(attemptId),
    reviewer TEXT NOT NULL CHECK(length(reviewer)=32),
    traceHash TEXT NOT NULL UNIQUE CHECK(length(traceHash)=64),
    reloadHash TEXT NOT NULL UNIQUE CHECK(length(reloadHash)=64),
    reviewedAt INTEGER NOT NULL CHECK(reviewedAt>0),
    CHECK(traceHash<>reloadHash)
) STRICT;
PRAGMA user_version=12;
)SQL";
inline constexpr std::string_view checkinMaterialSchema = R"SQL(
-- Link the original Commerce parcel; this is not a delivered flag.
CREATE TABLE checkinMaterialRoutes(
    player TEXT NOT NULL,
    day INTEGER NOT NULL,
    originalId INTEGER NOT NULL UNIQUE CHECK(originalId>0),
    PRIMARY KEY(player,day),
    FOREIGN KEY(player,day) REFERENCES checkinCoreLedger(player,day)
) STRICT;
CREATE TRIGGER checkin_material_original_fixed BEFORE UPDATE ON checkinMaterialRoutes
BEGIN SELECT RAISE(ABORT,'check-in parcel origin is immutable'); END;
PRAGMA user_version=13;
)SQL";
inline constexpr std::string_view ordinaryFinalizationSchema = R"SQL(
-- Closure is a proof snapshot, not a reward trigger. No legacy row is adopted.
CREATE TABLE checkinOrdinaryFinalizations(
    player TEXT NOT NULL,
    day INTEGER NOT NULL,
    claimReceipt TEXT NOT NULL UNIQUE REFERENCES checkinClaims(receipt),
    coreReceipt TEXT NOT NULL UNIQUE REFERENCES checkinCoreLedger(coreReceipt),
    xpAttempt TEXT NOT NULL UNIQUE REFERENCES nativeCheckinXpReviews(attemptId),
    materialId INTEGER UNIQUE,
    materialAttempt INTEGER,
    materialSlot INTEGER,
    materialBeforeHash TEXT,
    materialAfterHash TEXT,
    materialProofHash TEXT UNIQUE,
    materialReviewedAt INTEGER,
    finalizedAt INTEGER NOT NULL CHECK(finalizedAt>0),
    PRIMARY KEY(player,day),
    FOREIGN KEY(player,day) REFERENCES checkinCoreLedger(player,day),
    CHECK((materialId IS NULL AND materialAttempt IS NULL AND materialSlot IS NULL AND
           materialBeforeHash IS NULL AND materialAfterHash IS NULL AND materialProofHash IS NULL AND
           materialReviewedAt IS NULL) OR
          (materialId IS NOT NULL AND materialId>0 AND materialAttempt IS NOT NULL AND materialAttempt>0 AND
           materialSlot IS NOT NULL AND materialSlot BETWEEN 0 AND 35 AND
           materialBeforeHash IS NOT NULL AND length(materialBeforeHash)=64 AND materialAfterHash IS NOT NULL AND
           length(materialAfterHash)=64 AND materialBeforeHash<>materialAfterHash AND
           materialProofHash IS NOT NULL AND length(materialProofHash)=64 AND
           materialReviewedAt IS NOT NULL AND materialReviewedAt BETWEEN 1 AND finalizedAt))
) STRICT;
CREATE TRIGGER ordinary_finalization_fixed BEFORE UPDATE ON checkinOrdinaryFinalizations
BEGIN SELECT RAISE(ABORT,'ordinary check-in finalization is immutable'); END;
CREATE INDEX checkin_settled_player_day ON checkins(player,day) WHERE settledAt IS NOT NULL;
-- Finalizations point to this exact independent XP audit. Do not permit
-- any later edit or deletion of the audit behind an already issued receipt.
CREATE TRIGGER native_checkin_xp_review_fixed BEFORE UPDATE ON nativeCheckinXpReviews
BEGIN SELECT RAISE(ABORT,'native check-in XP review is immutable'); END;
CREATE TRIGGER native_checkin_xp_review_retained BEFORE DELETE ON nativeCheckinXpReviews
BEGIN SELECT RAISE(ABORT,'native check-in XP review must be retained'); END;
PRAGMA user_version=14;
)SQL";
inline constexpr std::string_view commissionRewardSchema=R"SQL(
CREATE TABLE commission_reward_claims(
 claimId TEXT PRIMARY KEY CHECK(length(claimId)=32 AND claimId NOT GLOB '*[^0-9a-f]*' AND
  claimId<>'00000000000000000000000000000000'),
 world TEXT NOT NULL, player TEXT NOT NULL, key TEXT NOT NULL, period INTEGER NOT NULL,
 startsAt INTEGER NOT NULL, endsAt INTEGER NOT NULL CHECK(endsAt>startsAt),
 version INTEGER NOT NULL CHECK(version>0), target INTEGER NOT NULL CHECK(target BETWEEN 1 AND 1000000),
 coinMinor INTEGER NOT NULL CHECK(coinMinor BETWEEN 0 AND 1000000),
 reputation INTEGER NOT NULL CHECK(reputation BETWEEN 0 AND 10000),
 xp INTEGER NOT NULL CHECK(xp BETWEEN 0 AND 2147483647),
 preparedAt INTEGER NOT NULL CHECK(preparedAt>=startsAt AND preparedAt<endsAt),
 FOREIGN KEY(world,player,key,period,startsAt) REFERENCES commission_runs(world,player,key,period,startsAt),
 UNIQUE(world,player,key,period,startsAt),
 CHECK(coinMinor>0 OR reputation>0 OR xp>0)
) STRICT;
CREATE TRIGGER commission_reward_claim_fixed BEFORE UPDATE ON commission_reward_claims
BEGIN SELECT RAISE(ABORT,'commission reward claim is immutable'); END;
CREATE TRIGGER commission_reward_claim_retained BEFORE DELETE ON commission_reward_claims
BEGIN SELECT RAISE(ABORT,'commission reward claim must be retained'); END;
CREATE TABLE commission_reward_core_receipts(
 claimId TEXT PRIMARY KEY REFERENCES commission_reward_claims(claimId),
 scopeId TEXT NOT NULL CHECK(length(scopeId)=32 AND scopeId NOT GLOB '*[^0-9a-f]*'),
 orderId TEXT NOT NULL UNIQUE CHECK(length(orderId)=32 AND orderId NOT GLOB '*[^0-9a-f]*'),
 receiptId TEXT NOT NULL UNIQUE CHECK(length(receiptId)=32 AND receiptId NOT GLOB '*[^0-9a-f]*'),
 committedAt INTEGER NOT NULL CHECK(committedAt>0)
) STRICT;
CREATE TRIGGER commission_reward_core_fixed BEFORE UPDATE ON commission_reward_core_receipts
BEGIN SELECT RAISE(ABORT,'commission reward Core receipt is immutable'); END;
CREATE TRIGGER commission_reward_core_retained BEFORE DELETE ON commission_reward_core_receipts
BEGIN SELECT RAISE(ABORT,'commission reward Core receipt must be retained'); END;
PRAGMA user_version=15;
)SQL";
inline constexpr std::string_view commissionNativeXpSchema = R"SQL(
-- Distinct from ordinary check-in. A claim admits exactly one engine write.
-- XP-only contracts remain pending; there is no fabricated zero ledger order.
CREATE TABLE nativeCommissionXp(
    attemptId TEXT PRIMARY KEY CHECK(length(attemptId)=32),
    claimId TEXT NOT NULL UNIQUE REFERENCES commission_reward_claims(claimId),
    world TEXT NOT NULL CHECK(length(world)=32),
    player TEXT NOT NULL CHECK(length(player)=32),
    version INTEGER NOT NULL CHECK(version>0),
    coreOrder TEXT NOT NULL CHECK(length(coreOrder)=32),
    coreReceipt TEXT NOT NULL UNIQUE REFERENCES commission_reward_core_receipts(receiptId),
    xp INTEGER NOT NULL CHECK(xp BETWEEN 1 AND 1000000),
    beforeXp INTEGER NOT NULL CHECK(beforeXp BETWEEN 0 AND 1000000000),
    startedAt INTEGER NOT NULL CHECK(startedAt>0),
    exactLiveAt INTEGER CHECK(exactLiveAt>=startedAt)
) STRICT;
CREATE TRIGGER native_commission_xp_pinned BEFORE UPDATE ON nativeCommissionXp
WHEN NEW.attemptId<>OLD.attemptId OR NEW.claimId<>OLD.claimId OR NEW.world<>OLD.world OR
     NEW.player<>OLD.player OR NEW.version<>OLD.version OR NEW.coreOrder IS NOT OLD.coreOrder OR
     NEW.coreReceipt IS NOT OLD.coreReceipt OR NEW.xp<>OLD.xp OR NEW.beforeXp<>OLD.beforeXp OR
     NEW.startedAt<>OLD.startedAt OR OLD.exactLiveAt IS NOT NULL
BEGIN SELECT RAISE(ABORT,'native commission XP attempt is immutable'); END;
CREATE TABLE nativeCommissionXpReviews(
    attemptId TEXT PRIMARY KEY REFERENCES nativeCommissionXp(attemptId),
    reviewer TEXT NOT NULL CHECK(length(reviewer)=32),
    traceHash TEXT NOT NULL UNIQUE CHECK(length(traceHash)=64),
    reloadHash TEXT NOT NULL UNIQUE CHECK(length(reloadHash)=64),
    reviewedAt INTEGER NOT NULL CHECK(reviewedAt>0),
    CHECK(traceHash<>reloadHash)
) STRICT;
CREATE TRIGGER native_commission_xp_retained BEFORE DELETE ON nativeCommissionXp
BEGIN SELECT RAISE(ABORT,'native commission XP attempt must be retained'); END;
CREATE TRIGGER native_commission_xp_review_fixed BEFORE UPDATE ON nativeCommissionXpReviews
BEGIN SELECT RAISE(ABORT,'native commission XP review is immutable'); END;
CREATE TRIGGER native_commission_xp_review_retained BEFORE DELETE ON nativeCommissionXpReviews
BEGIN SELECT RAISE(ABORT,'native commission XP review must be retained'); END;
PRAGMA user_version=16;
)SQL";
inline constexpr std::string_view commissionXpAdmissionSchema = R"SQL(
-- Rebuild to allow a real XP-only claim without a manufactured currency row.
-- Preserve all legacy attempts and audit evidence, including pending unknowns.
CREATE TABLE nativeCommissionXpV2(
    attemptId TEXT PRIMARY KEY CHECK(length(attemptId)=32),
    claimId TEXT NOT NULL UNIQUE REFERENCES commission_reward_claims(claimId),
    world TEXT NOT NULL CHECK(length(world)=32),
    player TEXT NOT NULL CHECK(length(player)=32),
    version INTEGER NOT NULL CHECK(version>0),
    coreOrder TEXT CHECK(length(coreOrder)=32),
    coreReceipt TEXT UNIQUE REFERENCES commission_reward_core_receipts(receiptId),
    xp INTEGER NOT NULL CHECK(xp BETWEEN 1 AND 1000000),
    beforeXp INTEGER NOT NULL CHECK(beforeXp BETWEEN 0 AND 1000000000),
    startedAt INTEGER NOT NULL CHECK(startedAt>0),
    exactLiveAt INTEGER CHECK(exactLiveAt>=startedAt),
    protocol INTEGER NOT NULL CHECK(protocol IN (1,2)),
    permitId TEXT UNIQUE CHECK(length(permitId)=32 AND permitId NOT GLOB '*[^0-9a-f]*'
                               AND permitId<>'00000000000000000000000000000000'),
    permitIssuedAt INTEGER,
    permitExpiresAt INTEGER,
    CHECK((coreOrder IS NULL)=(coreReceipt IS NULL)),
    CHECK(protocol=2 OR (coreReceipt IS NOT NULL AND permitId IS NULL)),
    CHECK((permitId IS NULL AND permitIssuedAt IS NULL AND permitExpiresAt IS NULL AND
           (protocol=1 OR exactLiveAt IS NULL)) OR
          (protocol=2 AND permitId IS NOT NULL AND permitIssuedAt IS NOT NULL AND
           permitExpiresAt IS NOT NULL AND permitIssuedAt>=startedAt AND permitExpiresAt>permitIssuedAt AND
           (exactLiveAt IS NULL OR exactLiveAt BETWEEN permitIssuedAt AND permitExpiresAt)))
) STRICT;
CREATE TABLE nativeCommissionXpReviewsV2(
    attemptId TEXT PRIMARY KEY REFERENCES nativeCommissionXpV2(attemptId),
    reviewer TEXT NOT NULL CHECK(length(reviewer)=32),
    traceHash TEXT NOT NULL UNIQUE CHECK(length(traceHash)=64),
    reloadHash TEXT NOT NULL UNIQUE CHECK(length(reloadHash)=64),
    reviewedAt INTEGER NOT NULL CHECK(reviewedAt>0),
    CHECK(traceHash<>reloadHash)
) STRICT;
INSERT INTO nativeCommissionXpV2
 SELECT attemptId,claimId,world,player,version,coreOrder,coreReceipt,xp,beforeXp,startedAt,exactLiveAt,
       1,NULL,NULL,NULL FROM nativeCommissionXp;
INSERT INTO nativeCommissionXpReviewsV2 SELECT * FROM nativeCommissionXpReviews;
DROP TRIGGER native_commission_xp_review_fixed;
DROP TRIGGER native_commission_xp_review_retained;
DROP TRIGGER native_commission_xp_pinned;
DROP TRIGGER native_commission_xp_retained;
DROP TABLE nativeCommissionXpReviews;
DROP TABLE nativeCommissionXp;
ALTER TABLE nativeCommissionXpV2 RENAME TO nativeCommissionXp;
ALTER TABLE nativeCommissionXpReviewsV2 RENAME TO nativeCommissionXpReviews;

CREATE TRIGGER native_commission_xp_permit_only BEFORE INSERT ON nativeCommissionXp
WHEN NEW.protocol<>2 OR NEW.permitId IS NOT NULL OR NEW.exactLiveAt IS NOT NULL
BEGIN SELECT RAISE(ABORT,'new commission XP intent must precede Core admission'); END;
CREATE TRIGGER native_commission_xp_pinned BEFORE UPDATE ON nativeCommissionXp
WHEN NEW.attemptId<>OLD.attemptId OR NEW.claimId<>OLD.claimId OR NEW.world<>OLD.world OR
     NEW.player<>OLD.player OR NEW.version<>OLD.version OR NEW.coreOrder IS NOT OLD.coreOrder OR
     NEW.coreReceipt IS NOT OLD.coreReceipt OR NEW.xp<>OLD.xp OR NEW.beforeXp<>OLD.beforeXp OR
     NEW.startedAt<>OLD.startedAt OR NEW.protocol<>OLD.protocol OR OLD.protocol<>2 OR
     (OLD.permitId IS NOT NULL AND (NEW.permitId IS NOT OLD.permitId OR
       NEW.permitIssuedAt IS NOT OLD.permitIssuedAt OR NEW.permitExpiresAt IS NOT OLD.permitExpiresAt)) OR
     (OLD.exactLiveAt IS NOT NULL AND NEW.exactLiveAt IS NOT OLD.exactLiveAt) OR
     (OLD.permitId IS NULL AND NEW.exactLiveAt IS NOT NULL)
BEGIN SELECT RAISE(ABORT,'commission XP intent and permit are immutable'); END;
CREATE TRIGGER native_commission_xp_retained BEFORE DELETE ON nativeCommissionXp
BEGIN SELECT RAISE(ABORT,'native commission XP attempt must be retained'); END;
CREATE TRIGGER native_commission_xp_review_fixed BEFORE UPDATE ON nativeCommissionXpReviews
BEGIN SELECT RAISE(ABORT,'native commission XP review is immutable'); END;
CREATE TRIGGER native_commission_xp_review_retained BEFORE DELETE ON nativeCommissionXpReviews
BEGIN SELECT RAISE(ABORT,'native commission XP review must be retained'); END;

-- Block new permits for natural cycles that could have previously run the
-- pre-permit engine path, even if an independent restore lost that old row.
CREATE TABLE commissionXpPermitActivation(
    singleton INTEGER PRIMARY KEY CHECK(singleton=1),
    activatedAt INTEGER NOT NULL CHECK(activatedAt BETWEEN 259200000 AND 253402271999999)
) STRICT;
INSERT INTO commissionXpPermitActivation VALUES(1,CAST(unixepoch('subsec')*1000 AS INTEGER));
CREATE TRIGGER commission_xp_activation_fixed BEFORE UPDATE ON commissionXpPermitActivation
BEGIN SELECT RAISE(ABORT,'commission XP activation is immutable'); END;
CREATE TRIGGER commission_xp_activation_retained BEFORE DELETE ON commissionXpPermitActivation
BEGIN SELECT RAISE(ABORT,'commission XP activation must be retained'); END;
PRAGMA user_version=17;
)SQL";
inline constexpr std::string_view commissionFinalizationSchema=R"SQL(
-- No wallet or XP writes. Exactly one private closure for an already
-- proved original; absent award legs have no synthetic evidence.
CREATE TABLE commission_reward_finalizations(
 claimId TEXT PRIMARY KEY REFERENCES commission_reward_claims(claimId),
 closeId TEXT NOT NULL UNIQUE CHECK(length(closeId)=32 AND closeId NOT GLOB '*[^0-9a-f]*'),
 walletScope TEXT CHECK(length(walletScope)=32),
 walletOrder TEXT UNIQUE REFERENCES commission_reward_core_receipts(orderId),
 walletReceipt TEXT UNIQUE REFERENCES commission_reward_core_receipts(receiptId),
 walletAt INTEGER,
 xpAttempt TEXT UNIQUE REFERENCES nativeCommissionXpReviews(attemptId),
 xpProtocol INTEGER,
 xpPermit TEXT UNIQUE CHECK(length(xpPermit)=32),
 xpTraceHash TEXT CHECK(length(xpTraceHash)=64),
 xpReloadHash TEXT CHECK(length(xpReloadHash)=64),
 xpReviewedAt INTEGER,
 finalizedAt INTEGER NOT NULL CHECK(finalizedAt>0),
 CHECK(walletReceipt IS NOT NULL OR xpAttempt IS NOT NULL),
 CHECK((walletScope IS NULL AND walletOrder IS NULL AND walletReceipt IS NULL AND walletAt IS NULL) OR
       (walletScope IS NOT NULL AND walletOrder IS NOT NULL AND walletReceipt IS NOT NULL AND walletAt IS NOT NULL
        AND walletAt BETWEEN 1 AND finalizedAt)),
 CHECK((xpAttempt IS NULL AND xpProtocol IS NULL AND xpPermit IS NULL AND xpTraceHash IS NULL
        AND xpReloadHash IS NULL AND xpReviewedAt IS NULL) OR
       (xpAttempt IS NOT NULL AND xpProtocol IS NOT NULL AND
        ((xpProtocol=1 AND xpPermit IS NULL AND walletReceipt IS NOT NULL) OR
         (xpProtocol=2 AND xpPermit IS NOT NULL)) AND
        xpTraceHash IS NOT NULL AND xpReloadHash IS NOT NULL AND xpTraceHash<>xpReloadHash AND
        xpReviewedAt IS NOT NULL AND xpReviewedAt BETWEEN 1 AND finalizedAt))
) STRICT;
CREATE TRIGGER commission_reward_finalization_fixed BEFORE UPDATE ON commission_reward_finalizations
BEGIN SELECT RAISE(ABORT,'commission reward finalization is immutable'); END;
CREATE TRIGGER commission_reward_finalization_retained BEFORE DELETE ON commission_reward_finalizations
BEGIN SELECT RAISE(ABORT,'commission reward finalization must be retained'); END;
PRAGMA user_version=18;
)SQL";
inline constexpr std::string_view nativeOrbXpSchema = R"SQL(
-- Distinct progress evidence: persistent engine orb, in one verified world.
CREATE TABLE nativeOrbXpFacts(
    world TEXT NOT NULL CHECK(length(world)=32 AND world NOT GLOB '*[^0-9a-f]*'),
    orb TEXT NOT NULL CHECK(length(orb)=16 AND orb NOT GLOB '*[^0-9a-f]*'),
    player TEXT NOT NULL REFERENCES profiles(player),
    points INTEGER NOT NULL CHECK(points BETWEEN 1 AND 1000000),
    observedAt INTEGER NOT NULL CHECK(observedAt BETWEEN 259200000 AND 253402271999999),
    PRIMARY KEY(world,orb)
) STRICT;
CREATE TRIGGER native_orb_xp_fixed BEFORE UPDATE ON nativeOrbXpFacts
BEGIN SELECT RAISE(ABORT,'native XP fact is immutable'); END;
CREATE TRIGGER native_orb_xp_retained BEFORE DELETE ON nativeOrbXpFacts
BEGIN SELECT RAISE(ABORT,'native XP fact must be retained'); END;
PRAGMA user_version=19;
)SQL";
inline constexpr std::string_view commissionMatureWheatSchema=R"SQL(
-- A loaded Overworld coordinate can contribute once to one natural
-- commission cycle. Replays or resaving the same plot cannot mint progress.
CREATE TABLE commission_wheat_facts(
 world TEXT NOT NULL CHECK(length(world)=32),
 key TEXT NOT NULL CHECK(key GLOB 'commission-?*'),
 period INTEGER NOT NULL CHECK(period BETWEEN 1 AND 3),
 startsAt INTEGER NOT NULL CHECK(startsAt>=0),
 x INTEGER NOT NULL CHECK(x BETWEEN -30000000 AND 30000000),
 y INTEGER NOT NULL CHECK(y BETWEEN -2048 AND 2047),
 z INTEGER NOT NULL CHECK(z BETWEEN -30000000 AND 30000000),
 player TEXT NOT NULL REFERENCES profiles(player),
 observedAt INTEGER NOT NULL CHECK(observedAt>=startsAt),
 PRIMARY KEY(world,key,period,startsAt,x,y,z)
) STRICT;
CREATE INDEX commission_wheat_player_run ON commission_wheat_facts(world,player,key,period,startsAt);
CREATE TRIGGER commission_wheat_fact_fixed BEFORE UPDATE ON commission_wheat_facts
BEGIN SELECT RAISE(ABORT,'verified wheat evidence is immutable'); END;
CREATE TRIGGER commission_wheat_fact_retained BEFORE DELETE ON commission_wheat_facts
BEGIN SELECT RAISE(ABORT,'verified wheat evidence must be retained'); END;
PRAGMA user_version=20;
)SQL";
inline constexpr std::string_view honoraryTitleEquipmentSchema=R"SQL(
-- Proof-backed Life honorary titles only; no asset or native XP writes.
CREATE TABLE lifeHonoraryTitleEntitlements(
    player TEXT NOT NULL REFERENCES profiles(player),
    title INTEGER NOT NULL CHECK(title IN (1,2)),
    unlockedAt INTEGER NOT NULL CHECK(unlockedAt BETWEEN 259200000 AND 253402271999999),
    PRIMARY KEY(player,title)
) STRICT;
CREATE TABLE lifeHonoraryTitleEquipment(
    player TEXT PRIMARY KEY,
    title INTEGER NOT NULL CHECK(title IN (1,2)),
    FOREIGN KEY(player,title) REFERENCES lifeHonoraryTitleEntitlements(player,title)
) STRICT;
CREATE TRIGGER life_honorary_title_entitlement_fixed BEFORE UPDATE ON lifeHonoraryTitleEntitlements
BEGIN SELECT RAISE(ABORT,'Life honorary title entitlement is immutable'); END;
CREATE TRIGGER life_honorary_title_entitlement_retained BEFORE DELETE ON lifeHonoraryTitleEntitlements
BEGIN SELECT RAISE(ABORT,'Life honorary title entitlement must be retained'); END;
PRAGMA user_version=21;
)SQL";
inline constexpr std::string_view historicalMakeupSchema = R"SQL(
-- Historical reservation only. It never inserts checkins, draws rewards,
-- mutates the wallet, or implies an approved payment capability.
CREATE TABLE historicalMakeupRequests(
    player TEXT NOT NULL REFERENCES profiles(player),
    missedDay INTEGER NOT NULL CHECK(missedDay>=0),
    reservationId TEXT NOT NULL UNIQUE CHECK(length(reservationId)=32
        AND reservationId NOT GLOB '*[^0-9a-f]*' AND reservationId<>'00000000000000000000000000000000'),
    world TEXT NOT NULL CHECK(length(world)=32 AND world NOT GLOB '*[^0-9a-f]*'
        AND world<>'00000000000000000000000000000000'),
    reservedAt INTEGER NOT NULL CHECK(reservedAt BETWEEN 259200000 AND 253402271999999),
    executionDay INTEGER NOT NULL CHECK(executionDay-missedDay BETWEEN 1 AND 7),
    calendarMonth INTEGER NOT NULL CHECK(calendarMonth BETWEEN 197001 AND 999912),
    feeMinor INTEGER NOT NULL CHECK(feeMinor=15000),
    planVersion INTEGER NOT NULL CHECK(planVersion=1),
    commerceReviewId INTEGER NOT NULL CHECK(commerceReviewId>0),
    commerceApprovedAt INTEGER NOT NULL CHECK(commerceApprovedAt>0 AND commerceApprovedAt<=reservedAt),
    approvalFirstDay INTEGER NOT NULL CHECK(approvalFirstDay>=0 AND approvalFirstDay<=executionDay),
    approvalEndDay INTEGER NOT NULL CHECK(approvalEndDay>executionDay AND approvalEndDay-approvalFirstDay<=31),
    scopeDigest TEXT NOT NULL CHECK(length(scopeDigest)=64 AND scopeDigest NOT GLOB '*[^0-9a-f]*'),
    systemSnapshot TEXT NOT NULL CHECK(length(systemSnapshot)=64 AND systemSnapshot NOT GLOB '*[^0-9a-f]*'),
    assessmentHash TEXT NOT NULL CHECK(length(assessmentHash)=64 AND assessmentHash NOT GLOB '*[^0-9a-f]*'),
    expectedUpperNumerator INTEGER NOT NULL CHECK(expectedUpperNumerator BETWEEN 127500 AND 149999),
    PRIMARY KEY(player,missedDay)
) STRICT;
CREATE TRIGGER historical_makeup_request_fixed BEFORE UPDATE ON historicalMakeupRequests
BEGIN SELECT RAISE(ABORT,'historic makeup request is immutable'); END;
CREATE TRIGGER historical_makeup_request_retained BEFORE DELETE ON historicalMakeupRequests
BEGIN SELECT RAISE(ABORT,'historic makeup request must be retained'); END;
PRAGMA user_version=22;
)SQL";
inline constexpr std::string_view commissionWalkingSchema=R"SQL(
-- The exact native batches are retained, including what was observed vs
-- the amount credited after capping at the immutable original goal.
CREATE TABLE commission_walk_batches(
    batchId TEXT PRIMARY KEY CHECK(length(batchId)=32 AND batchId NOT GLOB '*[^0-9a-f]*'
        AND batchId<>'00000000000000000000000000000000'),
    world TEXT NOT NULL,player TEXT NOT NULL,key TEXT NOT NULL,
    period INTEGER NOT NULL CHECK(period BETWEEN 1 AND 3),
    startsAt INTEGER NOT NULL,endsAt INTEGER NOT NULL,version INTEGER NOT NULL CHECK(version>0),
    target INTEGER NOT NULL CHECK(target BETWEEN 1 AND 1000000),
    firstAt INTEGER NOT NULL CHECK(firstAt>=startsAt),
    lastAt INTEGER NOT NULL CHECK(lastAt>=firstAt AND lastAt<endsAt AND lastAt-firstAt<=90000),
    observedMm INTEGER NOT NULL CHECK(observedMm BETWEEN 1 AND 900000),
    creditedMm INTEGER NOT NULL CHECK(creditedMm BETWEEN 1 AND observedMm),
    FOREIGN KEY(world,player,key,period,startsAt)
        REFERENCES commission_runs(world,player,key,period,startsAt)
) STRICT;
CREATE INDEX commission_walk_original_run
    ON commission_walk_batches(world,player,key,period,startsAt,endsAt,target);
CREATE TRIGGER commission_walk_fixed BEFORE UPDATE ON commission_walk_batches
BEGIN SELECT RAISE(ABORT,'verified walking evidence is immutable'); END;
CREATE TRIGGER commission_walk_retained BEFORE DELETE ON commission_walk_batches
BEGIN SELECT RAISE(ABORT,'verified walking evidence must be retained'); END;
PRAGMA user_version=23;
)SQL";
inline constexpr std::string_view commissionHonoraryTitleSchema=R"SQL(
-- Preserve original permanent entitlements and equipped choices, expanding
-- the only accepted IDs by one independently proved commission title.
CREATE TABLE lifeHonoraryTitleEntitlementsV24(
    player TEXT NOT NULL REFERENCES profiles(player),
    title INTEGER NOT NULL CHECK(title IN (1,2,3)),
    unlockedAt INTEGER NOT NULL CHECK(unlockedAt BETWEEN 259200000 AND 253402271999999),
    PRIMARY KEY(player,title)
) STRICT;
CREATE TABLE lifeHonoraryTitleEquipmentV24(
    player TEXT PRIMARY KEY,
    title INTEGER NOT NULL CHECK(title IN (1,2,3)),
    FOREIGN KEY(player,title) REFERENCES lifeHonoraryTitleEntitlementsV24(player,title)
) STRICT;
INSERT INTO lifeHonoraryTitleEntitlementsV24(player,title,unlockedAt)
 SELECT player,title,unlockedAt FROM lifeHonoraryTitleEntitlements;
INSERT INTO lifeHonoraryTitleEquipmentV24(player,title)
 SELECT player,title FROM lifeHonoraryTitleEquipment;
DROP TABLE lifeHonoraryTitleEquipment;
DROP TRIGGER life_honorary_title_entitlement_fixed;
DROP TRIGGER life_honorary_title_entitlement_retained;
DROP TABLE lifeHonoraryTitleEntitlements;
ALTER TABLE lifeHonoraryTitleEntitlementsV24 RENAME TO lifeHonoraryTitleEntitlements;
ALTER TABLE lifeHonoraryTitleEquipmentV24 RENAME TO lifeHonoraryTitleEquipment;
CREATE TRIGGER life_honorary_title_entitlement_fixed BEFORE UPDATE ON lifeHonoraryTitleEntitlements
BEGIN SELECT RAISE(ABORT,'Life honorary title entitlement is immutable'); END;
CREATE TRIGGER life_honorary_title_entitlement_retained BEFORE DELETE ON lifeHonoraryTitleEntitlements
BEGIN SELECT RAISE(ABORT,'Life honorary title entitlement must be retained'); END;
CREATE INDEX commission_reward_claims_player_original ON commission_reward_claims(player,claimId);
PRAGMA user_version=24;
)SQL";
inline constexpr std::string_view historicalMakeupDrawSchema=R"SQL(
-- Private source-only draw; one exact Core fee cannot fund another original.
CREATE TABLE historicalMakeupDraws(
    player TEXT NOT NULL,
    missedDay INTEGER NOT NULL CHECK(missedDay>=0),
    world TEXT NOT NULL,
    reservationId TEXT NOT NULL UNIQUE,
    feeOrder TEXT NOT NULL UNIQUE CHECK(length(feeOrder)=32 AND feeOrder NOT GLOB '*[^0-9a-f]*'
        AND feeOrder<>'00000000000000000000000000000000'),
    feeReceipt TEXT NOT NULL UNIQUE CHECK(length(feeReceipt)=32 AND feeReceipt NOT GLOB '*[^0-9a-f]*'
        AND feeReceipt<>'00000000000000000000000000000000'),
    chargedDay INTEGER NOT NULL CHECK(chargedDay-missedDay BETWEEN 1 AND 7),
    feeCommittedAt INTEGER NOT NULL CHECK(feeCommittedAt BETWEEN 259200000 AND 253402271999999
        AND chargedDay=(feeCommittedAt+14400000)/86400000),
    frozenAt INTEGER NOT NULL CHECK(frozenAt BETWEEN feeCommittedAt AND 253402271999999),
    planVersion INTEGER NOT NULL CHECK(planVersion=1),
    baseCoinMinor INTEGER NOT NULL CHECK(baseCoinMinor BETWEEN 8000 AND 16000 AND baseCoinMinor%100=0),
    xp INTEGER NOT NULL CHECK(xp BETWEEN 60 AND 120),
    reputation INTEGER NOT NULL CHECK(reputation=10),
    item TEXT NOT NULL CHECK(length(item)<=31),
    itemCount INTEGER NOT NULL,
    extraCoinMinor INTEGER NOT NULL,
    CHECK((item='' AND itemCount=0 AND extraCoinMinor BETWEEN 5000 AND 10000 AND extraCoinMinor%100=0)
       OR (item<>'' AND itemCount BETWEEN 1 AND 16 AND extraCoinMinor=0)),
    PRIMARY KEY(player,missedDay),
    FOREIGN KEY(player,missedDay) REFERENCES historicalMakeupRequests(player,missedDay)
) STRICT;
CREATE TRIGGER historical_makeup_draw_original BEFORE INSERT ON historicalMakeupDraws
WHEN NOT EXISTS (SELECT 1 FROM historicalMakeupRequests r
    WHERE r.player=NEW.player AND r.missedDay=NEW.missedDay AND r.world=NEW.world
      AND r.reservationId=NEW.reservationId AND r.planVersion=NEW.planVersion AND r.feeMinor=15000
      AND r.reservedAt<=NEW.feeCommittedAt AND r.executionDay<=NEW.chargedDay
      AND NEW.chargedDay>=r.approvalFirstDay AND NEW.chargedDay<r.approvalEndDay)
 OR EXISTS (SELECT 1 FROM checkins s WHERE s.player=NEW.player AND s.day=NEW.missedDay)
BEGIN SELECT RAISE(ABORT,'historical makeup draw lacks the exact private original'); END;
CREATE TRIGGER historical_makeup_draw_fixed BEFORE UPDATE ON historicalMakeupDraws
BEGIN SELECT RAISE(ABORT,'historical makeup draw is immutable'); END;
CREATE TRIGGER historical_makeup_draw_retained BEFORE DELETE ON historicalMakeupDraws
BEGIN SELECT RAISE(ABORT,'historical makeup draw must be retained'); END;
PRAGMA user_version=25;
)SQL";
inline constexpr std::string_view commissionNaturalIronSchema=R"SQL(
-- The same world coordinate cannot be reborn as a second original,
-- even after an operator restores a save with the same identity.
CREATE TABLE commission_iron_originals(
 world TEXT NOT NULL CHECK(length(world)=32),
 x INTEGER NOT NULL CHECK(x BETWEEN -30000000 AND 30000000),
 y INTEGER NOT NULL CHECK(y BETWEEN -2048 AND 2047),
 z INTEGER NOT NULL CHECK(z BETWEEN -30000000 AND 30000000),
 player TEXT NOT NULL REFERENCES profiles(player),
 observedAt INTEGER NOT NULL CHECK(observedAt BETWEEN 259200000 AND 253402271999999),
 oreKind INTEGER NOT NULL CHECK(oreKind IN (1,2)),
 PRIMARY KEY(world,x,y,z),
 UNIQUE(world,x,y,z,player)
) STRICT;
CREATE TABLE commission_iron_proofs(
 world TEXT NOT NULL,player TEXT NOT NULL,key TEXT NOT NULL,period INTEGER NOT NULL,startsAt INTEGER NOT NULL,
 x INTEGER NOT NULL,y INTEGER NOT NULL,z INTEGER NOT NULL,
 PRIMARY KEY(world,player,key,period,startsAt,x,y,z),
 FOREIGN KEY(world,x,y,z,player) REFERENCES commission_iron_originals(world,x,y,z,player),
 FOREIGN KEY(world,player,key,period,startsAt) REFERENCES commission_runs(world,player,key,period,startsAt)
) STRICT;
CREATE TRIGGER commission_iron_original_fixed BEFORE UPDATE ON commission_iron_originals
BEGIN SELECT RAISE(ABORT,'natural iron original is immutable'); END;
CREATE TRIGGER commission_iron_original_retained BEFORE DELETE ON commission_iron_originals
BEGIN SELECT RAISE(ABORT,'natural iron original must be retained'); END;
CREATE TRIGGER commission_iron_proof_fixed BEFORE UPDATE ON commission_iron_proofs
BEGIN SELECT RAISE(ABORT,'natural iron run evidence is immutable'); END;
CREATE TRIGGER commission_iron_proof_retained BEFORE DELETE ON commission_iron_proofs
BEGIN SELECT RAISE(ABORT,'natural iron run evidence must be retained'); END;
PRAGMA user_version=26;
)SQL";
inline constexpr std::string_view paidTitleEquipmentSchema=R"SQL(
-- Core retains real paid ownership. Life stores only the current choice and
-- the exact Core original to re-check before using a paid appearance.
CREATE TABLE lifePaidTitleEquipment(
    player TEXT PRIMARY KEY REFERENCES profiles(player),
    rank INTEGER NOT NULL CHECK(rank BETWEEN 1 AND 6),
    world TEXT NOT NULL CHECK(length(world)=32 AND world NOT GLOB '*[^0-9a-f]*'
                              AND world<>'00000000000000000000000000000000'),
    original TEXT NOT NULL UNIQUE CHECK(length(original)=32 AND original NOT GLOB '*[^0-9a-f]*'
                                         AND original<>'00000000000000000000000000000000')
) STRICT;
CREATE TRIGGER life_honorary_title_single_slot BEFORE INSERT ON lifeHonoraryTitleEquipment
WHEN EXISTS(SELECT 1 FROM lifePaidTitleEquipment WHERE player=NEW.player)
BEGIN SELECT RAISE(ABORT,'Life title slot is already occupied'); END;
CREATE TRIGGER life_paid_title_single_slot BEFORE INSERT ON lifePaidTitleEquipment
WHEN EXISTS(SELECT 1 FROM lifeHonoraryTitleEquipment WHERE player=NEW.player)
BEGIN SELECT RAISE(ABORT,'Life title slot is already occupied'); END;
CREATE TRIGGER life_paid_title_owner_fixed BEFORE UPDATE OF player ON lifePaidTitleEquipment
WHEN NEW.player<>OLD.player BEGIN SELECT RAISE(ABORT,'Life title wearer is immutable'); END;
CREATE TRIGGER life_honorary_title_owner_fixed BEFORE UPDATE OF player ON lifeHonoraryTitleEquipment
WHEN NEW.player<>OLD.player BEGIN SELECT RAISE(ABORT,'Life title wearer is immutable'); END;
PRAGMA user_version=27;
)SQL";
}
