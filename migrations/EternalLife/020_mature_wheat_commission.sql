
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
