-- Apply only inside the verified operator migration transaction.
CREATE TABLE case_events_v2(
    seq INTEGER PRIMARY KEY,
    caseId INTEGER NOT NULL REFERENCES cases(id),
    actor TEXT NOT NULL CHECK(length(actor)=32),
    requestId TEXT NOT NULL CHECK(length(requestId)=32),
    verb TEXT NOT NULL CHECK(verb IN ('open','ack','appeal','dismiss','uphold','approve','reject','withdraw','triage')),
    prior TEXT NOT NULL,
    result TEXT NOT NULL,
    reason TEXT NOT NULL CHECK(length(reason) BETWEEN 1 AND 256),
    recordedAt INTEGER NOT NULL CHECK(recordedAt>=0),
    UNIQUE(actor,requestId),
    CHECK(verb<>'triage' OR (prior=result AND prior IN ('pending','unread','acknowledged','appealed')))
) STRICT;
INSERT INTO case_events_v2(seq,caseId,actor,requestId,verb,prior,result,reason,recordedAt)
SELECT seq,caseId,actor,requestId,verb,prior,result,reason,recordedAt FROM case_events ORDER BY seq;
DROP TRIGGER immutable_events;
DROP TRIGGER retain_events;
DROP TABLE case_events;
ALTER TABLE case_events_v2 RENAME TO case_events;
CREATE INDEX case_timeline ON case_events(caseId,seq);
CREATE INDEX case_triage_timeline ON case_events(caseId,seq) WHERE verb='triage';
CREATE UNIQUE INDEX one_triage_per_reviewer_state
    ON case_events(caseId,actor,prior) WHERE verb='triage';
CREATE TRIGGER immutable_events BEFORE UPDATE ON case_events
BEGIN SELECT RAISE(ABORT,'Review records are immutable'); END;
CREATE TRIGGER retain_events BEFORE DELETE ON case_events
BEGIN SELECT RAISE(ABORT,'Review records must be retained'); END;
PRAGMA user_version=2;
