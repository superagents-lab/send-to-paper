import { createFileRoute } from '@tanstack/react-router'
import { waitUntil } from 'cloudflare:workers'
import { checkAuth, json } from '#/server/auth'
import { extractArticle } from '#/server/extract'
import { insertArticle, listArticles } from '#/server/db'
import { processPending } from '#/server/process'

export const Route = createFileRoute('/api/articles')({
  server: {
    handlers: {
      // Ingest: { url } -> fetch, extract readable text, enqueue.
      // Used by the iOS Shortcut / share sheet and any client.
      POST: async ({ request }) => {
        const denied = checkAuth(request)
        if (denied) return denied

        let url: string | undefined
        const ct = request.headers.get('content-type') || ''
        try {
          if (ct.includes('application/json')) {
            url = (await request.json<{ url?: string }>()).url
          } else if (ct.includes('form')) {
            url = String((await request.formData()).get('url') || '')
          } else {
            url = (await request.text()).trim()
          }
        } catch {
          return json({ error: 'invalid body' }, 400)
        }
        if (!url) return json({ error: 'missing url' }, 400)

        try {
          const extracted = await extractArticle(url)
          const row = await insertArticle(extracted)
          // Fast path: start processing this article in the background now;
          // the cron trigger is the backstop if this is cut off.
          waitUntil(processPending(1))
          return json(
            {
              id: row.id,
              title: row.title,
              status: 'queued', // translating/summarizing in the background
            },
            201,
          )
        } catch (err) {
          return json(
            { error: 'extract failed', detail: String((err as Error).message) },
            502,
          )
        }
      },

      // Admin/debug listing (full queue).
      GET: async ({ request }) => {
        const denied = checkAuth(request)
        if (denied) return denied
        const status = new URL(request.url).searchParams.get('status')
        const filter = status === 'read' || status === 'unread' ? status : undefined
        return json({ articles: await listArticles(filter) })
      },
    },
  },
})
