
CREATE TABLE acquisition_details(acquisitionId INTEGER PRIMARY KEY REFERENCES acquisitions(id),category TEXT NOT NULL CHECK(category IN ('crop','wood_stone','iron_ingot','mob_drops')),quantity INTEGER NOT NULL CHECK(quantity>0 AND quantity<=320)) STRICT;
PRAGMA user_version=7;
