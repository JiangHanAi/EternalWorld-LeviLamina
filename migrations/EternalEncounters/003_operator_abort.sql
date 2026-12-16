
CREATE TABLE operatorAborts(
    roundKey TEXT PRIMARY KEY REFERENCES rounds(roundKey),
    spawnKey TEXT NOT NULL,
    terminalKey TEXT NOT NULL UNIQUE,
    observedAt INTEGER NOT NULL CHECK(observedAt>0)
) STRICT;
PRAGMA user_version=3;
