import { createFileRoute, Link, useRouter } from '@tanstack/react-router'
import { useState } from 'react'
import {
  addArticleFn,
  deleteArticleFn,
  listArticlesFn,
  toggleReadFn,
} from '#/server/functions'

export const Route = createFileRoute('/')({
  // Reads D1 in the loader — bindings aren't available at build time,
  // so this route must not be prerendered.
  ssr: true,
  loader: async () => ({ articles: await listArticlesFn() }),
  component: App,
})

function fmtDate(unix: number): string {
  return new Date(unix * 1000).toLocaleString('zh-CN', {
    month: '2-digit',
    day: '2-digit',
    hour: '2-digit',
    minute: '2-digit',
  })
}

function readingMinutes(words: number): number {
  return Math.max(1, Math.round(words / 350))
}

function App() {
  const { articles } = Route.useLoaderData()
  const router = useRouter()
  const [url, setUrl] = useState('')
  const [busy, setBusy] = useState(false)
  const [error, setError] = useState<string | null>(null)

  const unread = articles.filter((a) => a.status === 'unread')
  const read = articles.filter((a) => a.status === 'read')

  async function add(e: React.FormEvent) {
    e.preventDefault()
    if (!url.trim() || busy) return
    setBusy(true)
    setError(null)
    try {
      await addArticleFn({ data: { url: url.trim() } })
      setUrl('')
      await router.invalidate()
    } catch (err) {
      setError(String((err as Error).message || '添加失败'))
    } finally {
      setBusy(false)
    }
  }

  async function toggle(id: number, status: 'read' | 'unread') {
    await toggleReadFn({ data: { id, status } })
    await router.invalidate()
  }

  async function remove(id: number) {
    await deleteArticleFn({ data: { id } })
    await router.invalidate()
  }

  return (
    <main className="page-wrap mx-auto max-w-3xl px-4 pb-16 pt-12">
      <header className="mb-8">
        <p className="island-kicker mb-2">PaperS3 阅读队列</p>
        <h1 className="display-title text-3xl font-bold tracking-tight text-[var(--sea-ink)] sm:text-4xl">
          稍后读
        </h1>
        <p className="mt-2 text-sm text-[var(--sea-ink-soft)]">
          粘贴文章链接 → 自动抽取正文 → 推送到墨水屏阅读。
        </p>
      </header>

      <form onSubmit={add} className="mb-8 flex gap-2">
        <input
          type="url"
          value={url}
          onChange={(e) => setUrl(e.target.value)}
          placeholder="https://example.com/article"
          className="flex-1 rounded-xl border border-[rgba(23,58,64,0.2)] bg-white/70 px-4 py-2.5 text-sm outline-none focus:border-[rgba(50,143,151,0.6)]"
        />
        <button
          type="submit"
          disabled={busy}
          className="rounded-xl bg-[var(--lagoon-deep)] px-5 py-2.5 text-sm font-semibold text-white transition hover:opacity-90 disabled:opacity-50"
        >
          {busy ? '提交中…' : '添加'}
        </button>
      </form>
      {error && (
        <p className="mb-6 rounded-lg bg-red-50 px-4 py-2 text-sm text-red-700">
          {error}
        </p>
      )}

      <Section title={`未读 (${unread.length})`}>
        {unread.length === 0 ? (
          <Empty>队列空了，去添加一篇文章吧。</Empty>
        ) : (
          unread.map((a) => (
            <Card
              key={a.id}
              article={a}
              onToggle={() => toggle(a.id, 'read')}
              onDelete={() => remove(a.id)}
            />
          ))
        )}
      </Section>

      {read.length > 0 && (
        <Section title={`已读 (${read.length})`}>
          {read.map((a) => (
            <Card
              key={a.id}
              article={a}
              dim
              onToggle={() => toggle(a.id, 'unread')}
              onDelete={() => remove(a.id)}
            />
          ))}
        </Section>
      )}
    </main>
  )
}

function Section({
  title,
  children,
}: {
  title: string
  children: React.ReactNode
}) {
  return (
    <section className="mb-8">
      <h2 className="island-kicker mb-3">{title}</h2>
      <div className="space-y-2">{children}</div>
    </section>
  )
}

function Empty({ children }: { children: React.ReactNode }) {
  return (
    <p className="rounded-xl border border-dashed border-[rgba(23,58,64,0.2)] px-4 py-6 text-center text-sm text-[var(--sea-ink-soft)]">
      {children}
    </p>
  )
}

type Summary = Awaited<ReturnType<typeof listArticlesFn>>[number]

const PROC_LABEL: Record<string, string> = {
  fetching: '抓取中…',
  pending: '翻译中…',
  failed: '处理失败',
}

function Card({
  article: a,
  dim,
  onToggle,
  onDelete,
}: {
  article: Summary
  dim?: boolean
  onToggle: () => void
  onDelete: () => void
}) {
  const processing = a.proc === 'fetching' || a.proc === 'pending'
  const procLabel = PROC_LABEL[a.proc]
  const meta = processing
    ? [procLabel, fmtDate(a.created_at)]
    : [
        a.byline,
        a.proc === 'failed' ? procLabel : `${a.word_count} 字`,
        a.proc === 'failed' ? null : `约 ${readingMinutes(a.word_count)} 分钟`,
        fmtDate(a.created_at),
      ]
  return (
    <article
      className={`island-shell flex items-start gap-3 rounded-2xl p-4 ${
        dim ? 'opacity-60' : ''
      }`}
    >
      <div className="min-w-0 flex-1">
        {processing ? (
          <span className="block truncate text-sm font-semibold text-[var(--sea-ink-soft)]">
            {a.title || a.url}
          </span>
        ) : (
          <Link
            to="/read/$id"
            params={{ id: String(a.id) }}
            className="block truncate text-sm font-semibold text-[var(--sea-ink)] no-underline hover:underline"
          >
            {a.title || a.url}
          </Link>
        )}
        <p className="mt-1 truncate text-xs text-[var(--sea-ink-soft)]">
          {meta.filter(Boolean).join(' · ')}
        </p>
      </div>
      <div className="flex shrink-0 gap-2">
        <button
          onClick={onToggle}
          className="rounded-lg border border-[rgba(23,58,64,0.2)] px-2.5 py-1 text-xs text-[var(--sea-ink)] transition hover:bg-black/5"
        >
          {a.status === 'unread' ? '标记已读' : '标记未读'}
        </button>
        <button
          onClick={onDelete}
          className="rounded-lg border border-[rgba(23,58,64,0.2)] px-2.5 py-1 text-xs text-red-600 transition hover:bg-red-50"
        >
          删除
        </button>
      </div>
    </article>
  )
}
