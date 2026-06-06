import { env } from 'cloudflare:workers'

/**
 * Check the device's bearer token against READER_TOKEN.
 * Accepts either `Authorization: Bearer <token>` or `?token=<token>`
 * (the query form is convenient for constrained firmware HTTP clients).
 * Returns a Response to short-circuit on failure, or null when authorized.
 */
export function checkAuth(request: Request): Response | null {
  const expected = (env as { READER_TOKEN?: string }).READER_TOKEN
  if (!expected) {
    return json({ error: 'server missing READER_TOKEN' }, 500)
  }
  const auth = request.headers.get('authorization')
  const headerToken = auth?.replace(/^Bearer\s+/i, '').trim()
  const queryToken = new URL(request.url).searchParams.get('token')
  const provided = headerToken || queryToken
  if (provided !== expected) {
    return json({ error: 'unauthorized' }, 401)
  }
  return null
}

export function json(data: unknown, status = 200): Response {
  return new Response(JSON.stringify(data), {
    status,
    headers: {
      'content-type': 'application/json; charset=utf-8',
      'cache-control': 'no-store',
    },
  })
}
