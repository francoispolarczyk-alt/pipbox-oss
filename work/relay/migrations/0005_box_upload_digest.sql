-- SCHOOL WORKER ONLY. Apply once to an existing database after migration 0003.
-- Fresh databases already include this column in schema.sql: do not reapply.
-- Null preserves historical messages; an unfinished legacy upload binds its
-- digest on the first authenticated retry. No data or played receipts change.
ALTER TABLE messages ADD COLUMN content_sha256 TEXT;
