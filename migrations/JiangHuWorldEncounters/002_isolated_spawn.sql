
CREATE TABLE isolatedSpawnAttempts(
    roundKey TEXT PRIMARY KEY,
    spawnKey TEXT NOT NULL UNIQUE,
    templateKey TEXT NOT NULL,
    revision INTEGER NOT NULL CHECK(revision>0),
    entityType TEXT NOT NULL,
    reservedAt INTEGER NOT NULL CHECK(reservedAt>0),
    FOREIGN KEY(templateKey,revision) REFERENCES bossTemplates(templateKey,revision)
) STRICT;
PRAGMA user_version=2;
