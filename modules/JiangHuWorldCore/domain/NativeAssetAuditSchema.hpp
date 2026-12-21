#pragma once
#include <string_view>

namespace eternal::core::detail {
inline constexpr std::string_view schemaV27 = R"SQL(
-- Signed native manual balance operations only. Never backfill history or
-- promote a Management case approval into a committed monetary action.
CREATE TABLE native_asset_admin_audit(
    id INTEGER PRIMARY KEY,
    transactionId TEXT UNIQUE NOT NULL REFERENCES receipts(transactionId) DEFERRABLE INITIALLY DEFERRED,
    entryId INTEGER UNIQUE NOT NULL REFERENCES entries(id),
    originalAuditId INTEGER UNIQUE NOT NULL REFERENCES audit(id),
    source TEXT NOT NULL CHECK(source IN ('native_asset','native_confirmed_diagnostic')),
    actorUuid TEXT NOT NULL REFERENCES players(uuid),
    actorPlayerId TEXT NOT NULL CHECK(length(actorPlayerId)=39),
    targetUuid TEXT NOT NULL REFERENCES players(uuid),
    targetPlayerId TEXT NOT NULL CHECK(length(targetPlayerId)=39),
    authorizingRole TEXT NOT NULL CHECK(authorizingRole IN ('owner','admin','economy_manager','economy')),
    identityRevision INTEGER NOT NULL CHECK(identityRevision>0),
    permissionRevision INTEGER NOT NULL CHECK(permissionRevision>0),
    action TEXT NOT NULL CHECK(action IN ('asset.add','asset.deduct')),
    asset TEXT NOT NULL CHECK(asset IN ('coin','reputation')),
    beforeMinor INTEGER NOT NULL CHECK(beforeMinor>=0),
    deltaMinor INTEGER NOT NULL CHECK(deltaMinor<>0),
    afterMinor INTEGER NOT NULL CHECK(afterMinor>=0),
    reason TEXT NOT NULL CHECK(length(CAST(reason AS BLOB)) BETWEEN 1 AND 256),
    reasonSha256 TEXT NOT NULL CHECK(length(reasonSha256)=64 AND reasonSha256 NOT GLOB '*[^0-9a-f]*'),
    requestId TEXT NOT NULL CHECK(length(requestId)=32 AND requestId NOT GLOB '*[^0-9a-f]*' AND requestId<>'00000000000000000000000000000000'),
    originalKey TEXT NOT NULL CHECK(length(originalKey)=32 AND originalKey NOT GLOB '*[^0-9a-f]*' AND originalKey<>'00000000000000000000000000000000'),
    requestHash TEXT NOT NULL CHECK(length(requestHash)=64 AND requestHash NOT GLOB '*[^0-9a-f]*'),
    committedAt INTEGER NOT NULL CHECK(committedAt>0),
    CHECK(afterMinor-beforeMinor=deltaMinor),
    CHECK((action='asset.add' AND deltaMinor>0) OR (action='asset.deduct' AND deltaMinor<0)),
    CHECK(asset='coin' OR authorizingRole IN ('owner','admin')),
    CHECK(source='native_asset' OR (actorUuid=targetUuid AND asset='coin' AND deltaMinor=100))
) STRICT;
CREATE TRIGGER native_asset_admin_audit_no_replace BEFORE INSERT ON native_asset_admin_audit
WHEN EXISTS(SELECT 1 FROM native_asset_admin_audit
 WHERE id=NEW.id OR transactionId=NEW.transactionId OR entryId=NEW.entryId OR originalAuditId=NEW.originalAuditId)
BEGIN SELECT RAISE(ABORT,'native asset audit original already exists'); END;
CREATE TRIGGER native_asset_admin_audit_fixed BEFORE UPDATE ON native_asset_admin_audit
BEGIN SELECT RAISE(ABORT,'native asset audit is immutable'); END;
CREATE TRIGGER native_asset_admin_audit_retained BEFORE DELETE ON native_asset_admin_audit
BEGIN SELECT RAISE(ABORT,'native asset audit is retained'); END;
PRAGMA user_version=27;
)SQL";
} // namespace eternal::core::detail
