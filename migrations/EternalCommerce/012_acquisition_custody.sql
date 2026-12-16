
ALTER TABLE native_custody_attempts ADD COLUMN stackCount INTEGER NOT NULL DEFAULT 0
    CHECK(stackCount BETWEEN 0 AND 64);
CREATE TABLE acquisition_custody(
    reference TEXT PRIMARY KEY REFERENCES native_custody_attempts(reference),
    acquisitionId INTEGER NOT NULL REFERENCES acquisitions(id),
    attachedAtMs INTEGER NOT NULL CHECK(attachedAtMs>=0)
) STRICT;
CREATE INDEX acquisition_custody_parent ON acquisition_custody(acquisitionId);
PRAGMA user_version=12;
