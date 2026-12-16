CREATE TABLE login_poem_delivery(
    player TEXT PRIMARY KEY CHECK(length(player)=32),
    surface INTEGER NOT NULL CHECK(surface IN (1,2))
) STRICT;
PRAGMA user_version=2;
