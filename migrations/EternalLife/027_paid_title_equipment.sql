
-- Core retains real paid ownership. Life stores only the current choice and
-- the exact Core original to re-check before using a paid appearance.
CREATE TABLE lifePaidTitleEquipment(
    player TEXT PRIMARY KEY REFERENCES profiles(player),
    rank INTEGER NOT NULL CHECK(rank BETWEEN 1 AND 6),
    world TEXT NOT NULL CHECK(length(world)=32 AND world NOT GLOB '*[^0-9a-f]*'
                              AND world<>'00000000000000000000000000000000'),
    original TEXT NOT NULL UNIQUE CHECK(length(original)=32 AND original NOT GLOB '*[^0-9a-f]*'
                                         AND original<>'00000000000000000000000000000000')
) STRICT;
CREATE TRIGGER life_honorary_title_single_slot BEFORE INSERT ON lifeHonoraryTitleEquipment
WHEN EXISTS(SELECT 1 FROM lifePaidTitleEquipment WHERE player=NEW.player)
BEGIN SELECT RAISE(ABORT,'Life title slot is already occupied'); END;
CREATE TRIGGER life_paid_title_single_slot BEFORE INSERT ON lifePaidTitleEquipment
WHEN EXISTS(SELECT 1 FROM lifeHonoraryTitleEquipment WHERE player=NEW.player)
BEGIN SELECT RAISE(ABORT,'Life title slot is already occupied'); END;
CREATE TRIGGER life_paid_title_owner_fixed BEFORE UPDATE OF player ON lifePaidTitleEquipment
WHEN NEW.player<>OLD.player BEGIN SELECT RAISE(ABORT,'Life title wearer is immutable'); END;
CREATE TRIGGER life_honorary_title_owner_fixed BEFORE UPDATE OF player ON lifeHonoraryTitleEquipment
WHEN NEW.player<>OLD.player BEGIN SELECT RAISE(ABORT,'Life title wearer is immutable'); END;
PRAGMA user_version=27;
