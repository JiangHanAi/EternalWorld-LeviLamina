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
