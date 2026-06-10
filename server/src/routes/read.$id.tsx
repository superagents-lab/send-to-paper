import { createFileRoute, Link } from '@tanstack/react-router'
import { useState } from 'react'
import { getArticleFn } from '#/server/functions'

export const Route = createFileRoute('/read/$id')({
  ssr: true,
  loader: async ({ params }) => ({
    article: await getArticleFn({ data: { id: Number(params.id) } }),
  }),
  component: ReadPage,
})

function Paragraphs({ text }: { text: string }) {
  return (
    <div className="prose prose-neutral max-w-none whitespace-pre-wrap leading-8 text-[var(--sea-ink)]">
      {text}
    </div>
  )
}

function ReadPage() {
  const { article } = Route.useLoaderData()
  const [tab, setTab] = useState<'processed' | 'original'>('processed')

  if (!article) {
    return (
      <main className="mx-auto max-w-3xl px-4 pt-12">
        <Link to="/" className="text-sm text-[var(--lagoon-deep)]">‹ Back to list</Link>
        <p className="mt-8 text-[var(--sea-ink-soft)]">Article not found.</p>
      </main>
    )
  }

  const hasOriginal = !!article.orig_content && article.orig_content !== article.content
  const body =
    tab === 'original' ? article.orig_content || article.content : article.content

  const pill = (active: boolean) =>
    `rounded-full px-4 py-1.5 text-sm font-semibold transition ${
      active
        ? 'bg-[var(--lagoon-deep)] text-white'
        : 'border border-[rgba(23,58,64,0.2)] text-[var(--sea-ink)] hover:bg-black/5'
    }`

  return (
    <main className="mx-auto max-w-3xl px-4 pb-20 pt-10">
      <Link to="/" className="text-sm text-[var(--lagoon-deep)] no-underline">
        ‹ Back to list
      </Link>

      <h1 className="mt-4 text-2xl font-bold tracking-tight text-[var(--sea-ink)] sm:text-3xl">
        {article.title || '(untitled)'}
      </h1>

      <p className="mt-2 flex flex-wrap items-center gap-x-3 gap-y-1 text-xs text-[var(--sea-ink-soft)]">
        <span>{article.word_count} words</span>
        {article.proc === 'fetching' && <span>· Fetching…</span>}
        {article.proc === 'pending' && <span>· Translating…</span>}
        {article.proc === 'failed' && <span>· Translation failed (showing original)</span>}
        <a
          href={article.url}
          target="_blank"
          rel="noreferrer"
          className="text-[var(--lagoon-deep)] no-underline hover:underline"
        >
          · Original link ↗
        </a>
      </p>

      {hasOriginal && (
        <div className="mt-5 flex gap-2">
          <button className={pill(tab === 'processed')} onClick={() => setTab('processed')}>
            Translated
          </button>
          <button className={pill(tab === 'original')} onClick={() => setTab('original')}>
            Original
          </button>
        </div>
      )}

      <article className="mt-6">
        {article.proc === 'fetching' ? (
          <p className="text-[var(--sea-ink-soft)]">Fetching the article — check back in a moment…</p>
        ) : (
          <Paragraphs text={body} />
        )}
      </article>
    </main>
  )
}
