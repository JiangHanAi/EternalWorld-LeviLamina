#pragma once
#include <string_view>
namespace eternal::life::detail {
inline constexpr std::string_view commissionAllClearSchema=R"SQL(
-- Private eligibility only. No ledger, native XP, item, or whole-bonus receipt.
CREATE TABLE commissionAllClearEntitlements(
    player TEXT NOT NULL CHECK(length(player)=32),
    world TEXT NOT NULL CHECK(length(world)=32),
    period INTEGER NOT NULL CHECK(period IN (1,2)),
    startsAt INTEGER NOT NULL CHECK(startsAt>0 AND (startsAt+14400000)%86400000=0),
    endsAt INTEGER NOT NULL CHECK(endsAt-startsAt=CASE period WHEN 1 THEN 86400000 ELSE 604800000 END),
    entitlementId TEXT NOT NULL UNIQUE CHECK(length(entitlementId)=32
      AND entitlementId NOT GLOB '*[^0-9a-f]*' AND entitlementId<>'00000000000000000000000000000000'),
    terms TEXT NOT NULL CHECK(length(terms) BETWEEN 1 AND 3072),
    firstClose TEXT NOT NULL REFERENCES commission_reward_finalizations(closeId),
    secondClose TEXT NOT NULL REFERENCES commission_reward_finalizations(closeId),
    thirdClose TEXT NOT NULL REFERENCES commission_reward_finalizations(closeId),
    recordedAt INTEGER NOT NULL CHECK(recordedAt>=startsAt AND recordedAt<endsAt),
    PRIMARY KEY(player,period,startsAt),
    CHECK(period=1 OR ((startsAt+14400000)/86400000+3)%7=0),
    CHECK(firstClose<>secondClose AND firstClose<>thirdClose AND secondClose<>thirdClose)
) STRICT;
CREATE TRIGGER commission_all_clear_original_scope BEFORE INSERT ON commissionAllClearEntitlements
WHEN 3<>(
  SELECT count(DISTINCT c.key) FROM commission_reward_finalizations f
   JOIN commission_reward_claims c USING(claimId)
   WHERE f.closeId IN(NEW.firstClose,NEW.secondClose,NEW.thirdClose)
    AND c.player=NEW.player AND c.world=NEW.world AND c.period=NEW.period
    AND c.startsAt=NEW.startsAt AND c.endsAt=NEW.endsAt
    AND f.finalizedAt>=c.preparedAt AND f.finalizedAt<=NEW.recordedAt
)
BEGIN SELECT RAISE(ABORT,'all-clear entitlement must own three exact current-period closures'); END;
CREATE TRIGGER commission_all_clear_fixed BEFORE UPDATE ON commissionAllClearEntitlements
BEGIN SELECT RAISE(ABORT,'commission all-clear entitlement is immutable'); END;
CREATE TRIGGER commission_all_clear_retained BEFORE DELETE ON commissionAllClearEntitlements
BEGIN SELECT RAISE(ABORT,'commission all-clear entitlement must be retained'); END;
PRAGMA user_version=33;
)SQL";
}
