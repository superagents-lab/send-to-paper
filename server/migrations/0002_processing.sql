-- Async LLM processing (translate + summarize + tidy).
-- Existing rows default to proc='done' so they keep showing.
ALTER TABLE articles ADD COLUMN proc TEXT NOT NULL DEFAULT 'done'; -- pending | done | failed
ALTER TABLE articles ADD COLUMN orig_content TEXT;                 -- pre-LLM text, for retry
ALTER TABLE articles ADD COLUMN attempts INTEGER NOT NULL DEFAULT 0;

CREATE INDEX IF NOT EXISTS idx_articles_proc ON articles (proc);
