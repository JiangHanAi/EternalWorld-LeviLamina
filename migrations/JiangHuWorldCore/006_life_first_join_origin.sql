
-- No history is inferred. Only the real player creation path inserts a fact,
-- in the same transaction that establishes the stable identity and accounts.
CREATE TABLE life_first_join_origin(
    playerUuid TEXT PRIMARY KEY REFERENCES players(uuid),
    firstSeen INTEGER NOT NULL CHECK(firstSeen BETWEEN 259200000 AND 253402271999999)
) STRICT;
CREATE TRIGGER life_first_join_origin_immutable BEFORE UPDATE ON life_first_join_origin
BEGIN SELECT RAISE(ABORT,'first join origin is immutable'); END;
PRAGMA user_version=6;
