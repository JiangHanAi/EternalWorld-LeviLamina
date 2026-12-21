
CREATE TABLE friendCodes(
    player TEXT PRIMARY KEY REFERENCES profiles(player),
    code TEXT NOT NULL UNIQUE CHECK(length(code)=32)
) STRICT;
CREATE TABLE friendCases(
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    low TEXT NOT NULL REFERENCES profiles(player),
    high TEXT NOT NULL REFERENCES profiles(player),
    sender TEXT NOT NULL REFERENCES profiles(player),
    recipient TEXT NOT NULL REFERENCES profiles(player),
    createdAt INTEGER NOT NULL CHECK(createdAt>=0),
    updatedAt INTEGER NOT NULL CHECK(updatedAt>=0),
    state INTEGER NOT NULL CHECK(state IN (1,2,3)),
    CHECK(low<high AND ((sender=low AND recipient=high) OR (sender=high AND recipient=low)))
) STRICT;
CREATE UNIQUE INDEX friend_active_pair ON friendCases(low,high) WHERE state IN (1,2);
CREATE INDEX friend_sender_state ON friendCases(sender,state,id);
CREATE INDEX friend_recipient_state ON friendCases(recipient,state,id);
CREATE INDEX friend_sender_time ON friendCases(sender,createdAt);
CREATE TABLE friendBlocks(
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    blocker TEXT NOT NULL REFERENCES profiles(player),
    blocked TEXT NOT NULL REFERENCES profiles(player),
    createdAt INTEGER NOT NULL CHECK(createdAt>=0),
    CHECK(blocker<>blocked),
    UNIQUE(blocker,blocked)
) STRICT;
CREATE TABLE friendPrivacy(
    player TEXT PRIMARY KEY REFERENCES profiles(player),
    hidden INTEGER NOT NULL CHECK(hidden IN (0,1))
) STRICT;
CREATE TABLE friendOperations(
    player TEXT NOT NULL REFERENCES profiles(player),
    requestKey TEXT NOT NULL CHECK(length(requestKey)=32),
    action INTEGER NOT NULL CHECK(action BETWEEN 1 AND 10),
    operand TEXT NOT NULL,
    result INTEGER NOT NULL CHECK(result IN (0,1,2,3,4,5)),
    caseId INTEGER NOT NULL CHECK(caseId>=0),
    PRIMARY KEY(player,requestKey)
) STRICT;
PRAGMA user_version=2;
