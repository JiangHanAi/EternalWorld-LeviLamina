
-- A deposit consumes one whole hotbar stack. Older rows have no recorded
-- plan: never manufacture a pre-mutation observation during an upgrade.
ALTER TABLE native_custody_attempts ADD COLUMN beforeHash TEXT
    CHECK(beforeHash IS NULL OR (length(beforeHash)=64 AND beforeHash NOT GLOB '*[^0-9a-f]*'));
ALTER TABLE native_custody_attempts ADD COLUMN afterHash TEXT
    CHECK((beforeHash IS NULL AND afterHash IS NULL) OR
          (beforeHash IS NOT NULL AND afterHash IS NOT NULL AND length(afterHash)=64
           AND afterHash NOT GLOB '*[^0-9a-f]*' AND beforeHash<>afterHash));
CREATE TRIGGER native_intake_plan_required BEFORE INSERT ON native_custody_attempts
WHEN NEW.beforeHash IS NULL OR NEW.afterHash IS NULL OR NEW.stackCount=0
BEGIN SELECT RAISE(ABORT,'missing native intake slot plan'); END;
CREATE TRIGGER native_intake_plan_fixed BEFORE UPDATE OF
    reference,sellerUuid,item,nbt,displayName,slot,startedAtMs,stackCount,beforeHash,afterHash
    ON native_custody_attempts
BEGIN SELECT RAISE(ABORT,'native intake slot plan is immutable'); END;
PRAGMA user_version=21;
