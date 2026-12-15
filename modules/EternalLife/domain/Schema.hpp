#pragma once
#include <string_view>
namespace eternal::life::detail {
// Keep this embedded copy byte-identical to migrations/EternalLife/001_initial.sql.
inline constexpr std::string_view initialSchema = R"sql(
CREATE TABLE profiles(
    player TEXT PRIMARY KEY CHECK(length(player)=32),
    welcomeAt INTEGER CHECK(welcomeAt>=0),
    xpEarned INTEGER NOT NULL DEFAULT 0 CHECK(xpEarned>=0)
) STRICT;
CREATE TABLE starterPlans(
    player TEXT PRIMARY KEY REFERENCES profiles(player),
    requestedAt INTEGER NOT NULL CHECK(requestedAt>=0),
    planVersion INTEGER NOT NULL CHECK(planVersion=1),
    coinMinor INTEGER NOT NULL CHECK(coinMinor=30000),
    bread INTEGER NOT NULL CHECK(bread=8),
    torches INTEGER NOT NULL CHECK(torches=16),
    woodenSword INTEGER NOT NULL CHECK(woodenSword=1),
    leatherBoots INTEGER NOT NULL CHECK(leatherBoots=1),
    handbook INTEGER NOT NULL CHECK(handbook=1)
) STRICT;
CREATE TABLE checkins(
    player TEXT NOT NULL REFERENCES profiles(player),
    day INTEGER NOT NULL CHECK(day>=0),
    requestedAt INTEGER NOT NULL CHECK(requestedAt>=0),
    coinMinor INTEGER NOT NULL CHECK(coinMinor BETWEEN 8000 AND 16000),
    xp INTEGER NOT NULL CHECK(xp BETWEEN 60 AND 120),
    reputation INTEGER NOT NULL CHECK(reputation=10),
    item TEXT NOT NULL,
    itemCount INTEGER NOT NULL CHECK(itemCount>0),
    extraCoinMinor INTEGER NOT NULL CHECK(extraCoinMinor>=0),
    settledAt INTEGER CHECK(settledAt>=requestedAt),
    CHECK((length(item)>0 AND extraCoinMinor=0) OR
          (item='' AND itemCount=1 AND extraCoinMinor BETWEEN 5000 AND 10000)),
    PRIMARY KEY(player,day)
) STRICT;
CREATE TABLE progressBatches(
    batchKey TEXT PRIMARY KEY CHECK(length(batchKey)=32),
    payload TEXT NOT NULL
) STRICT;
CREATE TABLE taskProgress(
    player TEXT NOT NULL REFERENCES profiles(player),
    period INTEGER NOT NULL CHECK(period IN (1,2,3)),
    cycle INTEGER NOT NULL CHECK(cycle>=0),
    definitionKey TEXT NOT NULL,
    definitionRevision INTEGER NOT NULL CHECK(definitionRevision>0),
    target INTEGER NOT NULL CHECK(target>0),
    done INTEGER NOT NULL CHECK(done>=0 AND done<=target),
    PRIMARY KEY(player,period,cycle,definitionKey,definitionRevision)
) STRICT;
CREATE INDEX task_progress_by_cycle ON taskProgress(player,period,cycle);
PRAGMA application_id=1163349068;
PRAGMA user_version=1;
)sql";
}
