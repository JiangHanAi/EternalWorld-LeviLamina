#pragma once

namespace eternal::management::schema {
inline constexpr char sql[] = R"SQL(CREATE TABLE schema_migration(
    version INTEGER PRIMARY KEY, checksum TEXT NOT NULL, appliedAt INTEGER NOT NULL
) STRICT;
CREATE TABLE cases(
    id INTEGER PRIMARY KEY,
    requester TEXT NOT NULL CHECK(length(requester)=32),
    player TEXT NOT NULL CHECK(length(player)=32 AND player<>requester),
    kind TEXT NOT NULL CHECK(kind IN ('warning','ban','unban','coin','reputation','xp')),
    delta INTEGER NOT NULL,
    reason TEXT NOT NULL CHECK(length(reason) BETWEEN 1 AND 256),
    openedAt INTEGER NOT NULL CHECK(openedAt>=0),
    state TEXT NOT NULL,
    CHECK((kind IN ('warning','ban','unban') AND delta=0) OR
          (kind IN ('coin','reputation','xp') AND delta<>0)),
    CHECK((kind='warning' AND state IN ('unread','acknowledged','appealed','dismissed','upheld'))
       OR (kind<>'warning' AND state IN ('pending','approved','rejected','withdrawn')))
) STRICT;
CREATE INDEX cases_player ON cases(player,id DESC);
CREATE INDEX cases_review ON cases(state,id);
CREATE UNIQUE INDEX one_open_action ON cases(player,kind)
    WHERE state='pending' AND kind<>'warning';
CREATE TABLE case_events(
    seq INTEGER PRIMARY KEY,
    caseId INTEGER NOT NULL REFERENCES cases(id),
    actor TEXT NOT NULL CHECK(length(actor)=32),
    requestId TEXT NOT NULL CHECK(length(requestId)=32),
    verb TEXT NOT NULL CHECK(verb IN ('open','ack','appeal','dismiss','uphold','approve','reject','withdraw')),
    prior TEXT NOT NULL,
    result TEXT NOT NULL,
    reason TEXT NOT NULL CHECK(length(reason) BETWEEN 1 AND 256),
    recordedAt INTEGER NOT NULL CHECK(recordedAt>=0),
    UNIQUE(actor,requestId)
) STRICT;
CREATE INDEX case_timeline ON case_events(caseId,seq);
CREATE TRIGGER immutable_case BEFORE UPDATE OF requester,player,kind,delta,reason,openedAt ON cases
BEGIN SELECT RAISE(ABORT,'Case identity is immutable'); END;
CREATE TRIGGER immutable_events BEFORE UPDATE ON case_events
BEGIN SELECT RAISE(ABORT,'Review records are immutable'); END;
CREATE TRIGGER retain_events BEFORE DELETE ON case_events
BEGIN SELECT RAISE(ABORT,'Review records must be retained'); END;
CREATE TABLE audit_cursor(
    id INTEGER PRIMARY KEY CHECK(id=1),
    exported INTEGER NOT NULL CHECK(exported>=0)
) STRICT;
INSERT INTO audit_cursor VALUES(1,0);
PRAGMA user_version=1;
)SQL";
inline constexpr char sha256[] = "c23651735d90e63779de24e85fbd3e4f870d9485f8cbd56c00e731302851d2c8";
} // namespace eternal::management::schema
