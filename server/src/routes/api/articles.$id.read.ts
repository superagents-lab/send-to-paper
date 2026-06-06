import { createFileRoute } from '@tanstack/react-router'
import { checkAuth, json } from '#/server/auth'
import { getArticle, setStatus } from '#/server/db'

// Device calls this after the user finishes (or to unmark).
// POST /api/articles/:id/read        -> mark read
// POST /api/articles/:id/read?status=unread -> mark unread
export const Route = createFileRoute('/api/articles/$id/read')({
  server: {
    handlers: {
      POST: async ({ request, params }) => {
        const denied = checkAuth(request)
        if (denied) return denied
        const id = Number(params.id)
        if (!Number.isInteger(id)) return json({ error: 'bad id' }, 400)
        if (!(await getArticle(id))) return json({ error: 'not found' }, 404)
        const status =
          new URL(request.url).searchParams.get('status') === 'unread'
            ? 'unread'
            : 'read'
        await setStatus(id, status)
        return json({ ok: true, status })
      },
    },
  },
})
