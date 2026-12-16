#pragma once
#include <string_view>

namespace eternal::core::detail {
inline constexpr std::string_view schemaV15 = R"SQL(
-- No retroactive scope changes: each row is written in the originating
-- incident and hold transaction, only under an independently enabled policy.
CREATE TABLE transfer_frequency_gift_funding_scope(
    incidentId INTEGER PRIMARY KEY REFERENCES transfer_frequency_holds(incidentId)
) STRICT;
CREATE TRIGGER transfer_frequency_gift_scope_fixed BEFORE UPDATE ON transfer_frequency_gift_funding_scope
BEGIN SELECT RAISE(ABORT,'gift funding hold scope is immutable'); END;
CREATE TRIGGER transfer_frequency_gift_scope_retained BEFORE DELETE ON transfer_frequency_gift_funding_scope
BEGIN SELECT RAISE(ABORT,'gift funding hold scope is retained'); END;
PRAGMA user_version=15;
)SQL";
} // namespace eternal::core::detail
