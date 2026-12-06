-- Add a ready marker so concurrent retries cannot overwrite an audio object
-- while its D1 row is being reserved. Existing messages were already stored.
ALTER TABLE messages ADD COLUMN stored_at INTEGER;
UPDATE messages SET stored_at = created_at WHERE stored_at IS NULL;
