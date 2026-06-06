import { env } from 'cloudflare:workers'
import type { ExtractedArticle } from './extract'

export type ProcState = 'pending' | 'done' | 'failed'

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

export async function insertArticle(a: ExtractedArticle): Promise<ArticleRow> {
  const now = Math.floor(Date.now() / 1000)
  // Store the raw extracted text in both content (fallback) and orig_content;
  // the background job rewrites content with the translated/tidied version.
  const result = await db()
    .prepare(
      `INSERT INTO articles
         (url, title, byline, excerpt, content, orig_content, word_count, status, created_at, proc)
       VALUES (?, ?, ?, ?, ?, ?, ?, 'unread', ?, 'pending')
       RETURNING *`,
    )
    .bind(a.url, a.title, a.byline, a.excerpt, a.content, a.content, a.wordCount, now)
    .first<ArticleRow>()
  if (!result) throw new Error('insert failed')
  return result
}

// Feed: only articles that finished processing (done or failed — failed still
// shows the original text so nothing is lost). Pending ones stay hidden.
export async function listArticles(
  status?: 'unread' | 'read',
): Promise<ArticleSummary[]> {
  const where = ["proc IN ('done','failed')"]
  if (status) where.push('status = ?')
  const sql = `SELECT id, url, title, byline, excerpt, word_count, status, created_at, read_at, proc, attempts
               FROM articles
               WHERE ${where.join(' AND ')}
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

// Record a failed attempt; give up (proc='failed', keep original content) after maxAttempts.
export async function failAttempt(id: number, attempts: number, maxAttempts: number): Promise<void> {
  const proc = attempts >= maxAttempts ? 'failed' : 'pending'
  await db()
    .prepare('UPDATE articles SET attempts = ?, proc = ? WHERE id = ?')
    .bind(attempts, proc, id)
    .run()
}
