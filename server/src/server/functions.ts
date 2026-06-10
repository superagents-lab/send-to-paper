import { createServerFn } from '@tanstack/react-start'
import { waitUntil } from 'cloudflare:workers'
import {
  deleteArticle,
  getArticle,
  insertUrl,
  listArticles,
  setStatus,
} from './db'
import { processQueue } from './process'

export const listArticlesFn = createServerFn({ method: 'GET' }).handler(
  async () => {
    return listArticles()
  },
)

export const getArticleFn = createServerFn({ method: 'GET' })
  .inputValidator((d: { id: number }) => ({ id: Number(d.id) }))
  .handler(async ({ data }) => getArticle(data.id))

export const addArticleFn = createServerFn({ method: 'POST' })
  .inputValidator((d: { url: string }) => {
    const url = (d?.url || '').trim()
    if (!url) throw new Error('Please enter an article URL')
    try {
      return { url: new URL(url).toString() } // validate only; no network
    } catch {
      throw new Error('Invalid URL')
    }
  })
  .handler(async ({ data }) => {
    // Record the URL and return immediately; crawl + translate run in the
    // background (waitUntil now, cron backstops).
    const row = await insertUrl(data.url)
    waitUntil(processQueue(1))
    return row
  })

export const toggleReadFn = createServerFn({ method: 'POST' })
  .inputValidator((d: { id: number; status: 'read' | 'unread' }) => d)
  .handler(async ({ data }) => {
    await setStatus(data.id, data.status)
    return { ok: true }
  })

export const deleteArticleFn = createServerFn({ method: 'POST' })
  .inputValidator((d: { id: number }) => d)
  .handler(async ({ data }) => {
    await deleteArticle(data.id)
    return { ok: true }
  })
