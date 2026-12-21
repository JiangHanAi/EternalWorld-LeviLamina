-- Any original buyer-side settlement takes precedence over an expiry return.
CREATE INDEX settlements_resource_history ON settlements(resource,committed);
PRAGMA user_version=30;
