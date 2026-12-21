#pragma once
#include <string_view>

namespace eternal::core::detail {
inline constexpr std::string_view schemaV24 = R"SQL(
-- Observed only while isolated detection has been explicitly enabled.
CREATE TABLE rapid_gain_epochs(
    epoch TEXT PRIMARY KEY,
    startedAt INTEGER NOT NULL CHECK(startedAt>0)
) STRICT;
CREATE TABLE rapid_gain_postings(
    entryId INTEGER PRIMARY KEY REFERENCES entries(id),
    transactionId TEXT NOT NULL UNIQUE REFERENCES receipts(transactionId),
    epoch TEXT NOT NULL REFERENCES rapid_gain_epochs(epoch),
    recipient TEXT NOT NULL REFERENCES players(uuid),
    source TEXT NOT NULL CHECK(source IN ('peer_transfer','peer_gift')),
    observedMs INTEGER NOT NULL CHECK(observedMs>=0),
    deltaMinor INTEGER NOT NULL CHECK(deltaMinor>0),
    prefixHigh INTEGER NOT NULL CHECK(prefixHigh>=0),
    prefixLow INTEGER NOT NULL CHECK(prefixLow>=0)
) STRICT;
CREATE INDEX rapid_gain_recipient_window ON rapid_gain_postings(epoch,recipient,observedMs DESC,entryId DESC);
CREATE TABLE rapid_gain_incidents(
    id INTEGER PRIMARY KEY,
    postingId INTEGER NOT NULL UNIQUE REFERENCES rapid_gain_postings(entryId),
    fromExclusiveMs INTEGER NOT NULL CHECK(fromExclusiveMs>=0),
    throughInclusiveMs INTEGER NOT NULL CHECK(throughInclusiveMs-fromExclusiveMs=300000),
    priorMinor INTEGER NOT NULL CHECK(priorMinor BETWEEN 0 AND 5000000),
    triggerMinor INTEGER NOT NULL CHECK(triggerMinor>5000000-priorMinor)
) STRICT;
CREATE TABLE rapid_gain_console_cursor(
    id INTEGER PRIMARY KEY CHECK(id=1),
    reservedThrough INTEGER NOT NULL CHECK(reservedThrough>=0)
) STRICT;
INSERT INTO rapid_gain_console_cursor VALUES(1,0);
CREATE TRIGGER rapid_gain_epochs_fixed BEFORE UPDATE ON rapid_gain_epochs
BEGIN SELECT RAISE(ABORT,'rapid gain evidence is immutable'); END;
CREATE TRIGGER rapid_gain_epochs_retained BEFORE DELETE ON rapid_gain_epochs
BEGIN SELECT RAISE(ABORT,'rapid gain evidence is retained'); END;
CREATE TRIGGER rapid_gain_postings_fixed BEFORE UPDATE ON rapid_gain_postings
BEGIN SELECT RAISE(ABORT,'rapid gain evidence is immutable'); END;
CREATE TRIGGER rapid_gain_postings_retained BEFORE DELETE ON rapid_gain_postings
BEGIN SELECT RAISE(ABORT,'rapid gain evidence is retained'); END;
CREATE TRIGGER rapid_gain_incidents_fixed BEFORE UPDATE ON rapid_gain_incidents
BEGIN SELECT RAISE(ABORT,'rapid gain evidence is immutable'); END;
CREATE TRIGGER rapid_gain_incidents_retained BEFORE DELETE ON rapid_gain_incidents
BEGIN SELECT RAISE(ABORT,'rapid gain evidence is retained'); END;
PRAGMA user_version=24;
)SQL";
} // namespace eternal::core::detail
