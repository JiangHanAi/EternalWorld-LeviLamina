
-- Expected slot contents, captured before the live write. These are local
-- corroboration data only, not a persisted BDS save acknowledgement.
CREATE TABLE native_parcel_slot_plans(
    deliveryId INTEGER NOT NULL REFERENCES delivery_requests(id),
    attempt INTEGER NOT NULL CHECK(attempt>0),
    slot INTEGER NOT NULL CHECK(slot BETWEEN 0 AND 35),
    beforeHash TEXT NOT NULL CHECK(length(beforeHash)=64 AND beforeHash NOT GLOB '*[^0-9a-f]*'),
    afterHash TEXT NOT NULL CHECK(length(afterHash)=64 AND afterHash NOT GLOB '*[^0-9a-f]*'),
    CHECK(beforeHash<>afterHash),
    PRIMARY KEY(deliveryId,attempt)
) STRICT;
PRAGMA user_version=19;
