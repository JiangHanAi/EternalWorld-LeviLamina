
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
