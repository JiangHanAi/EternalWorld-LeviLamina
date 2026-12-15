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
}
