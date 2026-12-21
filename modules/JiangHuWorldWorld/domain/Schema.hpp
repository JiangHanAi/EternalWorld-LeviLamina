#pragma once
namespace eternal::world {
inline constexpr char schema[] = R"SQL(
CREATE TABLE schema_migration(
    version INTEGER PRIMARY KEY,
    checksum TEXT NOT NULL,
    appliedAt INTEGER NOT NULL
) STRICT;
CREATE TABLE known_players(
    player TEXT PRIMARY KEY CHECK(length(player)=32),
    duel INTEGER NOT NULL DEFAULT 0 CHECK(duel IN(0,1))
) STRICT;
CREATE TABLE native_events(
    event TEXT PRIMARY KEY CHECK(length(event)=32),
    fingerprint TEXT NOT NULL,
    seenAt INTEGER NOT NULL
) STRICT;
CREATE TABLE lands(
    id INTEGER PRIMARY KEY,
    owner TEXT NOT NULL REFERENCES known_players(player),
    world TEXT NOT NULL CHECK(length(world)=32),
    dimension INTEGER NOT NULL,
    x0 INTEGER NOT NULL, z0 INTEGER NOT NULL,
    width INTEGER NOT NULL CHECK(width IN(32,48,64,96)),
    source TEXT UNIQUE NOT NULL REFERENCES native_events(event)
) STRICT;
CREATE INDEX land_by_owner ON lands(owner,id);
CREATE TABLE land_cells(
    world TEXT NOT NULL, dimension INTEGER NOT NULL,
    cx INTEGER NOT NULL, cz INTEGER NOT NULL,
    land INTEGER NOT NULL REFERENCES lands(id) ON DELETE CASCADE,
    PRIMARY KEY(world,dimension,cx,cz,land)
) STRICT;
CREATE TABLE members(
    land INTEGER NOT NULL REFERENCES lands(id) ON DELETE CASCADE,
    member TEXT NOT NULL REFERENCES known_players(player),
    role INTEGER NOT NULL CHECK(role IN(1,2)),
    PRIMARY KEY(land,member)
) STRICT;
CREATE TABLE member_changes(
    actor TEXT NOT NULL, request TEXT NOT NULL,
    land INTEGER NOT NULL, member TEXT NOT NULL,
    role INTEGER NOT NULL CHECK(role BETWEEN 0 AND 2),
    changedAt INTEGER NOT NULL,
    PRIMARY KEY(actor,request)
) STRICT;
CREATE TABLE homes(
    owner TEXT NOT NULL REFERENCES known_players(player),
    slot INTEGER NOT NULL CHECK(slot BETWEEN 1 AND 4),
    world TEXT NOT NULL, dimension INTEGER NOT NULL,
    x INTEGER NOT NULL, y INTEGER NOT NULL, z INTEGER NOT NULL,
    main INTEGER NOT NULL DEFAULT 0 CHECK(main IN(0,1)),
    shared INTEGER NOT NULL DEFAULT 0 CHECK(shared IN(0,1)),
    revision TEXT NOT NULL REFERENCES native_events(event),
    PRIMARY KEY(owner,slot)
) STRICT;
CREATE UNIQUE INDEX one_main ON homes(owner) WHERE main=1;
CREATE TABLE deaths(
    event TEXT PRIMARY KEY REFERENCES native_events(event),
    player TEXT NOT NULL REFERENCES known_players(player),
    world TEXT NOT NULL, dimension INTEGER NOT NULL,
    x INTEGER NOT NULL, y INTEGER NOT NULL, z INTEGER NOT NULL,
    diedAt INTEGER NOT NULL CHECK(diedAt>=0)
) STRICT;
CREATE INDEX death_by_owner ON deaths(player,diedAt DESC,event);
PRAGMA application_id=1163349079;
PRAGMA user_version=1;
)SQL";
inline constexpr char checksum[] = "bf48f69308ba5cf7dd3565fd5193f0fdeffd3fc1873ee20924787eb828b472f8";
}
