#pragma once
#include <string_view>

namespace eternal::content::detail {
inline constexpr std::string_view schemaV1 = R"SQL(
CREATE TABLE revisions(
 kind INTEGER NOT NULL CHECK(kind BETWEEN 1 AND 5), key TEXT NOT NULL,
 version INTEGER NOT NULL CHECK(version>0), title TEXT NOT NULL, body TEXT NOT NULL,
 PRIMARY KEY(kind,key,version)
) STRICT;
CREATE TABLE published(
 kind INTEGER NOT NULL, key TEXT NOT NULL, version INTEGER NOT NULL,
 publishedAt INTEGER NOT NULL CHECK(publishedAt>=0),
 PRIMARY KEY(kind,key), FOREIGN KEY(kind,key,version) REFERENCES revisions(kind,key,version)
) STRICT;
CREATE TABLE publication_audit(
 actor TEXT NOT NULL, request TEXT NOT NULL, action INTEGER NOT NULL CHECK(action BETWEEN 1 AND 3),
 kind INTEGER NOT NULL, key TEXT NOT NULL, expected INTEGER NOT NULL CHECK(expected>=0),
 version INTEGER NOT NULL, atMs INTEGER NOT NULL CHECK(atMs>=0), reason TEXT NOT NULL,
 PRIMARY KEY(actor,request), FOREIGN KEY(kind,key,version) REFERENCES revisions(kind,key,version)
) STRICT;
PRAGMA application_id=1163346766;
PRAGMA user_version=1;
)SQL";
inline constexpr std::string_view schemaV2 = R"SQL(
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
)SQL";
inline constexpr std::string_view schemaV3 = R"SQL(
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
)SQL";
inline constexpr std::string_view schemaV4 = R"SQL(
CREATE TABLE event_ticket_campaigns(
 eventKey TEXT NOT NULL, version INTEGER NOT NULL, kind INTEGER NOT NULL DEFAULT 5 CHECK(kind=5),
 publicationNo INTEGER NOT NULL CHECK(publicationNo>0), startsAt INTEGER NOT NULL CHECK(startsAt>=0),
 expiresAt INTEGER NOT NULL CHECK(expiresAt>startsAt), totalCap INTEGER NOT NULL CHECK(totalCap BETWEEN 1 AND 4096),
 personCap INTEGER NOT NULL CHECK(personCap BETWEEN 1 AND 8 AND personCap<=totalCap),
 PRIMARY KEY(eventKey,version), FOREIGN KEY(kind,eventKey,version) REFERENCES revisions(kind,key,version)
) STRICT;
CREATE TABLE event_ticket_codes(
 digest TEXT NOT NULL PRIMARY KEY CHECK(length(digest)=64 AND digest NOT GLOB '*[^0-9a-f]*'),
 eventKey TEXT NOT NULL, version INTEGER NOT NULL, issuer TEXT NOT NULL, issuedAt INTEGER NOT NULL,
 FOREIGN KEY(eventKey,version) REFERENCES event_ticket_campaigns(eventKey,version)
) STRICT;
CREATE TABLE event_ticket_entries(
 digest TEXT NOT NULL, player TEXT NOT NULL CHECK(length(player)=32), claimedAt INTEGER NOT NULL CHECK(claimedAt>=0),
 PRIMARY KEY(digest,player), FOREIGN KEY(digest) REFERENCES event_ticket_codes(digest)
) STRICT;
CREATE INDEX event_ticket_codes_campaign ON event_ticket_codes(eventKey,version);
CREATE INDEX event_ticket_entries_owner ON event_ticket_entries(player,claimedAt DESC);
PRAGMA user_version=4;
)SQL";
}
