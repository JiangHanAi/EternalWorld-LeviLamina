
CREATE TABLE commission_definitions(
 kind INTEGER NOT NULL DEFAULT 5 CHECK(kind=5),
 key TEXT NOT NULL CHECK(key GLOB 'commission-?*'),
 version INTEGER NOT NULL,
 period INTEGER NOT NULL CHECK(period BETWEEN 1 AND 3),
 eventKind INTEGER NOT NULL CHECK(eventKind BETWEEN 1 AND 5),
 goal INTEGER NOT NULL CHECK(goal BETWEEN 1 AND 1000000),
 startsAt INTEGER NOT NULL CHECK(startsAt>=0),
 endsAt INTEGER NOT NULL CHECK(endsAt>startsAt),
 PRIMARY KEY(kind,key,version),
 FOREIGN KEY(kind,key,version) REFERENCES revisions(kind,key,version)
) STRICT;
PRAGMA user_version=2;
