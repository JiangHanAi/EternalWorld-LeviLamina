
CREATE TABLE commission_reward_terms(
 kind INTEGER NOT NULL DEFAULT 5 CHECK(kind=5),
 key TEXT NOT NULL CHECK(key GLOB 'commission-?*'),
 version INTEGER NOT NULL,
 coinMinor INTEGER NOT NULL CHECK(coinMinor BETWEEN 0 AND 1000000),
 xp INTEGER NOT NULL CHECK(xp BETWEEN 0 AND 2147483647),
 reputation INTEGER NOT NULL CHECK(reputation BETWEEN 0 AND 10000),
 CHECK(coinMinor>0 OR xp>0 OR reputation>0),
 PRIMARY KEY(kind,key,version),
 FOREIGN KEY(kind,key,version) REFERENCES commission_definitions(kind,key,version)
) STRICT;
CREATE INDEX commission_publication_version ON publication_audit(kind,key,version) WHERE action=2;
CREATE TRIGGER commission_reward_terms_new_revision
 BEFORE INSERT ON commission_reward_terms WHEN EXISTS (
  SELECT 1 FROM commission_reward_terms t WHERE t.kind=NEW.kind AND t.key=NEW.key AND t.version=NEW.version
 ) OR EXISTS (
  SELECT 1 FROM publication_audit a
  WHERE a.kind=NEW.kind AND a.key=NEW.key AND a.version=NEW.version AND a.action=2
 )
 BEGIN SELECT RAISE(ABORT,'Commission revision already has frozen terms or was published'); END;
CREATE TRIGGER commission_reward_terms_immutable_update
 BEFORE UPDATE ON commission_reward_terms
 BEGIN SELECT RAISE(ABORT,'Commission terms are immutable'); END;
CREATE TRIGGER commission_reward_terms_immutable_delete
 BEFORE DELETE ON commission_reward_terms
 BEGIN SELECT RAISE(ABORT,'Commission terms are immutable'); END;
PRAGMA user_version=3;
