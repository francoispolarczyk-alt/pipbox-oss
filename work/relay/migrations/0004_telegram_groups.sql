CREATE TABLE IF NOT EXISTS telegram_routes (
  box_id TEXT PRIMARY KEY CHECK (box_id IN ('box-a', 'box-b')),
  chat_id TEXT NOT NULL
);
CREATE TABLE IF NOT EXISTS telegram_group_codes (
  code_hash TEXT PRIMARY KEY,
  box_id TEXT NOT NULL CHECK (box_id IN ('box-a', 'box-b')),
  owner_user_id TEXT NOT NULL,
  expires_at INTEGER NOT NULL,
  used_at INTEGER,
  chat_id TEXT
);
