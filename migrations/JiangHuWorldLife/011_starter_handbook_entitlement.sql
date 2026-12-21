
-- An account-bound digital privilege, not any physical game item.
-- The original authenticated claim is the identity of the single edition grant.
CREATE TABLE starterHandbooks(
    player TEXT PRIMARY KEY,
    claimReceipt TEXT NOT NULL UNIQUE,
    edition INTEGER NOT NULL CHECK(edition=1),
    issuedAt INTEGER NOT NULL CHECK(issuedAt BETWEEN 259200000 AND 253402271999999),
    FOREIGN KEY(player,claimReceipt) REFERENCES starterClaims(player,receipt)
) STRICT;
CREATE TRIGGER starter_handbook_entitlement_fixed BEFORE UPDATE ON starterHandbooks
BEGIN SELECT RAISE(ABORT,'account-bound starter handbook is immutable'); END;
PRAGMA user_version=11;
