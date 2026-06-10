import { env } from 'cloudflare:workers'
import type { ExtractedArticle } from './extract'

export type ProcState = 'fetching' | 'pending' | 'done' | 'failed'

export interface ArticleRow {
  id: number
  url: string
  title: string
  byline: string | null
  excerpt: string | null
  content: string
  word_count: number
  status: 'unread' | 'read'
  created_at: number
  read_at: number | null
  proc: ProcState
  orig_content: string | null
  attempts: number
}

/** Summary shape (no full content) for lists. */
export type ArticleSummary = Omit<ArticleRow, 'content' | 'orig_content'>

const db = () => env.DB

// Ingest is async: record just the URL and return immediately. The background
// queue crawls (fetching -> pending), then translates (pending -> done/failed).
export async function insertUrl(url: string): Promise<ArticleRow> {
  const now = Math.floor(Date.now() / 1000)
  const result = await db()
    .prepare(
      `INSERT INTO articles
         (url, title, byline, excerpt, content, orig_content, word_count, status, created_at, proc)
       VALUES (?, '', NULL, NULL, '', NULL, 0, 'unread', ?, 'fetching')
       RETURNING *`,
    )
    .bind(url, now)
    .first<ArticleRow>()
  if (!result) throw new Error('insert failed')
  return result
}

// Crawl finished: fill in the extracted text and hand off to translation.
// Reset attempts so the translate stage gets its own retry budget.
export async function fetchedArticle(id: number, a: ExtractedArticle): Promise<void> {
  await db()
    .prepare(
      `UPDATE articles
         SET title = ?, byline = ?, excerpt = ?, content = ?, orig_content = ?,
             word_count = ?, attempts = 0, proc = 'pending'
       WHERE id = ?`,
    )
    .bind(a.title, a.byline, a.excerpt, a.content, a.content, a.wordCount, id)
    .run()
}

// Feed: show everything, including in-progress items (fetching/pending) so the
// user gets immediate feedback after submitting. The UI renders a status chip.
export async function listArticles(
  status?: 'unread' | 'read',
  readyOnly = false,
): Promise<ArticleSummary[]> {
  const where: string[] = []
  if (status) where.push('status = ?')
  // readyOnly: the device caches bodies for offline reading, so only hand it
  // articles whose content is actually there — done, or failed with the raw
  // crawl as a fallback. In-progress items would cache as empty text.
  if (readyOnly) where.push("proc IN ('done', 'failed') AND content != ''")
  const sql = `SELECT id, url, title, byline, excerpt, word_count, status, created_at, read_at, proc, attempts
               FROM articles
               ${where.length ? `WHERE ${where.join(' AND ')}` : ''}
               ORDER BY created_at DESC`
  const stmt = status ? db().prepare(sql).bind(status) : db().prepare(sql)
  const { results } = await stmt.all<ArticleSummary>()
  return results ?? []
}

export async function getArticle(id: number): Promise<ArticleRow | null> {
  return db().prepare('SELECT * FROM articles WHERE id = ?').bind(id).first<ArticleRow>()
}

export async function setStatus(id: number, status: 'unread' | 'read'): Promise<void> {
  const readAt = status === 'read' ? Math.floor(Date.now() / 1000) : null
  await db()
    .prepare('UPDATE articles SET status = ?, read_at = ? WHERE id = ?')
    .bind(status, readAt, id)
    .run()
}

export async function deleteArticle(id: number): Promise<void> {
  await db().prepare('DELETE FROM articles WHERE id = ?').bind(id).run()
}

// Retention: delete read articles whose read_at is older than `days`.
export async function purgeOldRead(days: number): Promise<number> {
  const cutoff = Math.floor(Date.now() / 1000) - days * 86400
  const r = await db()
    .prepare("DELETE FROM articles WHERE status = 'read' AND read_at IS NOT NULL AND read_at < ?")
    .bind(cutoff)
    .run()
  return r.meta?.changes ?? 0
}

// ---- background processing ----

export async function listFetching(limit: number): Promise<ArticleRow[]> {
  const { results } = await db()
    .prepare("SELECT * FROM articles WHERE proc = 'fetching' ORDER BY created_at ASC LIMIT ?")
    .bind(limit)
    .all<ArticleRow>()
  return results ?? []
}

export async function listPending(limit: number): Promise<ArticleRow[]> {
  const { results } = await db()
    .prepare("SELECT * FROM articles WHERE proc = 'pending' ORDER BY created_at ASC LIMIT ?")
    .bind(limit)
    .all<ArticleRow>()
  return results ?? []
}

export async function finishProcessing(
  id: number,
  title: string,
  content: string,
  wordCount: number,
): Promise<void> {
  await db()
    .prepare(
      "UPDATE articles SET title = ?, content = ?, word_count = ?, proc = 'done' WHERE id = ?",
    )
    .bind(title, content, wordCount, id)
    .run()
}

// Record a failed attempt; retry from `retryState` until maxAttempts, then give
// up (proc='failed'). retryState is 'fetching' for crawl, 'pending' for translate.
export async function failAttempt(
  id: number,
  attempts: number,
  maxAttempts: number,
  retryState: ProcState = 'pending',
): Promise<void> {
  const proc = attempts >= maxAttempts ? 'failed' : retryState
  await db()
    .prepare('UPDATE articles SET attempts = ?, proc = ? WHERE id = ?')
    .bind(attempts, proc, id)
    .run()
}
