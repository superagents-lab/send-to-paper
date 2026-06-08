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
        <Link to="/" className="text-sm text-[var(--lagoon-deep)]">‹ 返回列表</Link>
        <p className="mt-8 text-[var(--sea-ink-soft)]">文章不存在。</p>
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
        ‹ 返回列表
      </Link>

      <h1 className="mt-4 text-2xl font-bold tracking-tight text-[var(--sea-ink)] sm:text-3xl">
        {article.title || '(无标题)'}
      </h1>

      <p className="mt-2 flex flex-wrap items-center gap-x-3 gap-y-1 text-xs text-[var(--sea-ink-soft)]">
        <span>{article.word_count} 字</span>
        {article.proc === 'fetching' && <span>· 抓取中…</span>}
        {article.proc === 'pending' && <span>· 翻译中…</span>}
        {article.proc === 'failed' && <span>· 翻译失败（显示原文）</span>}
        <a
          href={article.url}
          target="_blank"
          rel="noreferrer"
          className="text-[var(--lagoon-deep)] no-underline hover:underline"
        >
          · 原始链接 ↗
        </a>
      </p>

      {hasOriginal && (
        <div className="mt-5 flex gap-2">
          <button className={pill(tab === 'processed')} onClick={() => setTab('processed')}>
            译文 / 整理
          </button>
          <button className={pill(tab === 'original')} onClick={() => setTab('original')}>
            原文
          </button>
        </div>
      )}

      <article className="mt-6">
        {article.proc === 'fetching' ? (
          <p className="text-[var(--sea-ink-soft)]">正在抓取正文，稍后刷新…</p>
        ) : (
          <Paragraphs text={body} />
        )}
      </article>
    </main>
  )
}
