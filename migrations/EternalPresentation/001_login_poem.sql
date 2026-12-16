CREATE TABLE login_poem_attempts(
    player TEXT PRIMARY KEY CHECK(length(player)=32),
    serviceDay INTEGER NOT NULL CHECK(serviceDay>=0),
    reservationSession TEXT NOT NULL CHECK(length(reservationSession)>0),
    didAttempt INTEGER NOT NULL CHECK(didAttempt IN (0,1))
) STRICT;
PRAGMA application_id=1163350092;
PRAGMA user_version=1;
