
CREATE TABLE system_market_orders(
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    buyer TEXT NOT NULL,
    item TEXT NOT NULL,
    quantity INTEGER NOT NULL CHECK(quantity BETWEEN 1 AND 64),
    totalMinor INTEGER NOT NULL CHECK(totalMinor>0),
    createdAtMs INTEGER NOT NULL CHECK(createdAtMs>=0),
    expiresAtMs INTEGER NOT NULL CHECK(expiresAtMs>createdAtMs),
    deliveryId INTEGER UNIQUE REFERENCES delivery_requests(id)
) STRICT;
CREATE INDEX system_market_quote_limit ON system_market_orders(buyer,expiresAtMs)
    WHERE deliveryId IS NULL;
CREATE UNIQUE INDEX delivery_system_market ON delivery_requests(source)
    WHERE source GLOB 'market:*';
PRAGMA user_version=11;
