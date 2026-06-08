import { createFileRoute } from '@tanstack/react-router'
import { waitUntil } from 'cloudflare:workers'
import { checkAuth, json } from '#/server/auth'
import { insertUrl, listArticles } from '#/server/db'
import { processQueue } from '#/server/process'

export const Route = createFileRoute('/api/articles')({
  server: {
    handlers: {
      // Ingest: { url } -> record the URL and return immediately. Crawling +
      // translation happen in the background (waitUntil now, cron as backstop).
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
        url = (url || '').trim()
        if (!url) return json({ error: 'missing url' }, 400)
        // Cheap synchronous validation only — no network. Bad URLs still 400.
        try {
          url = new URL(url).toString()
        } catch {
          return json({ error: 'invalid url' }, 400)
        }

        const row = await insertUrl(url)
        // Kick the queue now; the cron trigger is the backstop if this is cut off.
        waitUntil(processQueue(1))
        return json(
          {
            id: row.id,
            status: 'queued', // crawling + translating in the background
          },
          201,
        )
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
