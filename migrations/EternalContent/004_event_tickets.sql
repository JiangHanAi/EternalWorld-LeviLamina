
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
