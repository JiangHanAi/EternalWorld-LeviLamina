
CREATE TABLE settlements(actor TEXT NOT NULL,requestId TEXT NOT NULL,resource TEXT NOT NULL,payloadHash TEXT NOT NULL,createdAtMs INTEGER NOT NULL,committed INTEGER NOT NULL DEFAULT 0 CHECK(committed IN (0,1)),PRIMARY KEY(actor,requestId)) STRICT;
CREATE UNIQUE INDEX settlement_pending ON settlements(resource) WHERE committed=0;
PRAGMA user_version=6;
