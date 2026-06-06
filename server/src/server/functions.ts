import { createServerFn } from '@tanstack/react-start'
import { waitUntil } from 'cloudflare:workers'
import {
  deleteArticle,
  getArticle,
  insertArticle,
  listArticles,
  setStatus,
} from './db'
import { extractArticle } from './extract'
import { processPending } from './process'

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
    if (!url) throw new Error('请输入文章 URL')
    return { url }
  })
  .handler(async ({ data }) => {
    const extracted = await extractArticle(data.url)
    const row = await insertArticle(extracted)
    waitUntil(processPending(1)) // start translating/summarizing now; cron backstops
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
