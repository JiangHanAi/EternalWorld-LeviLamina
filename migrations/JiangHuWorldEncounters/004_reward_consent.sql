
CREATE TABLE rewardClaimRefs(
    roundKey TEXT NOT NULL, player TEXT NOT NULL,
    claimRef TEXT NOT NULL UNIQUE CHECK(length(claimRef)=32 AND claimRef<>'00000000000000000000000000000000'),
    PRIMARY KEY(roundKey,player),
    FOREIGN KEY(roundKey,player) REFERENCES rewardRequests(roundKey,player)
) STRICT;
INSERT INTO rewardClaimRefs(roundKey,player,claimRef)
    SELECT roundKey,player,lower(hex(randomblob(16))) FROM rewardRequests;
CREATE TABLE rewardConsent(
    roundKey TEXT NOT NULL, player TEXT NOT NULL,
    requestKey TEXT NOT NULL CHECK(length(requestKey)=32),
    confirmedAt INTEGER NOT NULL CHECK(confirmedAt>0),
    PRIMARY KEY(roundKey,player),
    UNIQUE(player,requestKey),
    FOREIGN KEY(roundKey,player) REFERENCES rewardClaimRefs(roundKey,player)
) STRICT;
CREATE TABLE rewardConsentActions(
    player TEXT NOT NULL, requestKey TEXT NOT NULL CHECK(length(requestKey)=32),
    roundKey TEXT NOT NULL,
    PRIMARY KEY(player,requestKey),
    FOREIGN KEY(roundKey,player) REFERENCES rewardConsent(roundKey,player)
) STRICT;
PRAGMA user_version=4;
