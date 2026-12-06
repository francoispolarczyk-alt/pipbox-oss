CREATE TABLE IF NOT EXISTS messages (
  id TEXT PRIMARY KEY,
  sender TEXT NOT NULL CHECK (sender IN ('box-a', 'box-b')),
  recipient TEXT NOT NULL CHECK (recipient IN ('box-a', 'box-b')),
  created_at INTEGER NOT NULL,
  stored_at INTEGER,
  played_at INTEGER,
  bytes INTEGER NOT NULL,
  content_sha256 TEXT
);

CREATE INDEX IF NOT EXISTS inbox_unplayed
  ON messages (recipient, played_at, created_at);

-- Telegram-originated voice notes use a separate table to preserve the
-- deployed messages table's sender constraint and avoid rebuilding it.
CREATE TABLE IF NOT EXISTS telegram_messages (
  id TEXT PRIMARY KEY,
  chat_id TEXT NOT NULL,
  recipient TEXT NOT NULL CHECK (recipient IN ('box-a', 'box-b')),
  created_at INTEGER NOT NULL,
  stored_at INTEGER,
  played_at INTEGER,
  bytes INTEGER NOT NULL
);

CREATE INDEX IF NOT EXISTS telegram_inbox_unplayed
  ON telegram_messages (recipient, played_at, created_at);

CREATE TABLE IF NOT EXISTS telegram_chats (
  chat_id TEXT PRIMARY KEY,
  box_id TEXT NOT NULL CHECK (box_id IN ('box-a', 'box-b')),
  first_name TEXT NOT NULL DEFAULT '',
  role TEXT NOT NULL CHECK (role IN ('owner', 'member')),
  created_at INTEGER NOT NULL
);

CREATE UNIQUE INDEX IF NOT EXISTS telegram_one_owner_per_box
  ON telegram_chats (box_id) WHERE role = 'owner';

CREATE TABLE IF NOT EXISTS telegram_invites (
  code_hash TEXT PRIMARY KEY,
  box_id TEXT NOT NULL CHECK (box_id IN ('box-a', 'box-b')),
  role TEXT NOT NULL CHECK (role IN ('owner', 'member')),
  created_at INTEGER NOT NULL,
  expires_at INTEGER NOT NULL,
  used_at INTEGER,
  used_by_chat_id TEXT
);

CREATE TABLE IF NOT EXISTS telegram_outbound_messages (
  id TEXT NOT NULL,
  sender TEXT NOT NULL CHECK (sender IN ('box-a', 'box-b')),
  chat_id TEXT NOT NULL,
  created_at INTEGER NOT NULL,
  sending_at INTEGER,
  sent_at INTEGER,
  telegram_message_id TEXT,
  bytes INTEGER NOT NULL,
  PRIMARY KEY (id, sender)
);
