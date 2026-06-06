-- PaperS3 reader: article queue
CREATE TABLE IF NOT EXISTS articles (
  id          INTEGER PRIMARY KEY AUTOINCREMENT,
  url         TEXT    NOT NULL,
  title       TEXT    NOT NULL DEFAULT '',
  byline      TEXT,                       -- author / site
  excerpt     TEXT,                       -- short summary
  content     TEXT    NOT NULL DEFAULT '', -- extracted plain text
  word_count  INTEGER NOT NULL DEFAULT 0,
  status      TEXT    NOT NULL DEFAULT 'unread', -- unread | read
  created_at  INTEGER NOT NULL,           -- unix seconds
  read_at     INTEGER                     -- unix seconds, null until read
);

CREATE INDEX IF NOT EXISTS idx_articles_status_created
  ON articles (status, created_at DESC);
