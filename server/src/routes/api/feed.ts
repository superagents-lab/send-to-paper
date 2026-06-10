import { createFileRoute } from '@tanstack/react-router'
import { checkAuth, json } from '#/server/auth'
import { listArticles } from '#/server/db'

// Device polls this to learn which articles are waiting.
// Light payload (no full content) — device then fetches /api/articles/:id.
export const Route = createFileRoute('/api/feed')({
  server: {
    handlers: {
      GET: async ({ request }) => {
        const denied = checkAuth(request)
        if (denied) return denied
        const status = new URL(request.url).searchParams.get('status')
        const filter =
          status === 'all' ? undefined : status === 'read' ? 'read' : 'unread'
        // readyOnly: in-progress articles (still crawling/translating) have no
        // body yet — handing them to the device would cache empty text.
        const articles = await listArticles(filter, true)
        // Beijing (UTC+8) "MM-DD HH:MM" for the device's sync-status line.
        const bj = new Date(Date.now() + 8 * 3600 * 1000)
        const p = (n: number) => String(n).padStart(2, '0')
        const now = `${p(bj.getUTCMonth() + 1)}-${p(bj.getUTCDate())} ${p(bj.getUTCHours())}:${p(bj.getUTCMinutes())}`
        return json({
          now,
          count: articles.length,
          articles: articles.map((a) => ({
            id: a.id,
            url: a.url,
            title: a.title,
            byline: a.byline,
            excerpt: a.excerpt,
            word_count: a.word_count,
            status: a.status,
            created_at: a.created_at,
          })),
        })
      },
    },
  },
})
