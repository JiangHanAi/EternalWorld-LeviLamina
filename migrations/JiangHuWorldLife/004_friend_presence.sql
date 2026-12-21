
CREATE TABLE friendPresence(
    player TEXT PRIMARY KEY REFERENCES profiles(player),
    enabled INTEGER NOT NULL CHECK(enabled IN (0,1))
) STRICT;
ALTER TABLE friendOperations RENAME TO friendOperationsV3;
CREATE TABLE friendOperations(
    player TEXT NOT NULL REFERENCES profiles(player),
    requestKey TEXT NOT NULL CHECK(length(requestKey)=32),
    action INTEGER NOT NULL CHECK(action BETWEEN 1 AND 11),
    operand TEXT NOT NULL,
    result INTEGER NOT NULL CHECK(result IN (0,1,2,3,4,5)),
    caseId INTEGER NOT NULL CHECK(caseId>=0),
    PRIMARY KEY(player,requestKey)
) STRICT;
INSERT INTO friendOperations(player,requestKey,action,operand,result,caseId)
    SELECT player,requestKey,action,operand,result,caseId FROM friendOperationsV3;
DROP TABLE friendOperationsV3;
PRAGMA user_version=4;
