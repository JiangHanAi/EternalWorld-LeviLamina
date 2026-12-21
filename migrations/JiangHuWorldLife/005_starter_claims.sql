
CREATE UNIQUE INDEX starter_plan_owner_version ON starterPlans(player,planVersion);
CREATE TABLE starterClaims(
    player TEXT PRIMARY KEY,
    planVersion INTEGER NOT NULL CHECK(planVersion>0),
    receipt TEXT NOT NULL UNIQUE CHECK(length(receipt)=32 AND receipt NOT GLOB '*[^0-9a-f]*'
                                   AND receipt<>'00000000000000000000000000000000'),
    submittedAt INTEGER NOT NULL CHECK(submittedAt>=0),
    FOREIGN KEY(player,planVersion) REFERENCES starterPlans(player,planVersion)
) STRICT;
PRAGMA user_version=5;
