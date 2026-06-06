import { createFileRoute } from '@tanstack/react-router'
import { checkAuth, json } from '#/server/auth'
import { deleteArticle, getArticle } from '#/server/db'

export const Route = createFileRoute('/api/articles/$id')({
  server: {
    handlers: {
      // Full article for the device to render.
      // `?format=text` returns the plain-text body as text/plain so the
      // firmware can stream it without parsing a large JSON blob.
      GET: async ({ request, params }) => {
        const denied = checkAuth(request)
        if (denied) return denied
        const id = Number(params.id)
        if (!Number.isInteger(id)) return json({ error: 'bad id' }, 400)
        const article = await getArticle(id)
        if (!article) return json({ error: 'not found' }, 404)

        if (new URL(request.url).searchParams.get('format') === 'text') {
          // First line is the title, then a blank line, then the body.
          const body = `${article.title}\n\n${article.content}`
          return new Response(body, {
            headers: {
              'content-type': 'text/plain; charset=utf-8',
              'cache-control': 'no-store',
            },
          })
        }
        return json(article)
      },

      DELETE: async ({ request, params }) => {
        const denied = checkAuth(request)
        if (denied) return denied
        const id = Number(params.id)
        if (!Number.isInteger(id)) return json({ error: 'bad id' }, 400)
        await deleteArticle(id)
        return json({ ok: true })
      },
    },
  },
})
