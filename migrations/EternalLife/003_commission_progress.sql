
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
