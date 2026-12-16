
CREATE TABLE checkinCoreLedger(
    player TEXT NOT NULL,
    day INTEGER NOT NULL,
    world TEXT NOT NULL CHECK(length(world)=32 AND world NOT GLOB '*[^0-9a-f]*'
                              AND world<>'00000000000000000000000000000000'),
    boundAt INTEGER NOT NULL CHECK(boundAt>=0),
    coreReceipt TEXT UNIQUE CHECK(length(coreReceipt)=32 AND coreReceipt NOT GLOB '*[^0-9a-f]*'
                                  AND coreReceipt<>'00000000000000000000000000000000'),
    completedAt INTEGER CHECK(completedAt>=0),
    PRIMARY KEY(player,day),
    FOREIGN KEY(player,day) REFERENCES checkinClaims(player,day),
    CHECK((coreReceipt IS NULL)=(completedAt IS NULL))
) STRICT;
CREATE TRIGGER checkin_core_ledger_no_rebind
BEFORE UPDATE ON checkinCoreLedger
WHEN NEW.player<>OLD.player OR NEW.day<>OLD.day OR NEW.world<>OLD.world OR NEW.boundAt<>OLD.boundAt
     OR OLD.coreReceipt IS NOT NULL
BEGIN
    SELECT RAISE(ABORT,'check-in ledger claim and original receipt are immutable');
END;
PRAGMA user_version=8;
