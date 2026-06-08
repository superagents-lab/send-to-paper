import { env } from 'cloudflare:workers'

export interface ExtractedArticle {
  url: string
  title: string
  byline: string | null
  excerpt: string | null
  content: string // clean plain text, paragraphs separated by blank lines
  wordCount: number
}

export function countWords(text: string): number {
  const cjk = (text.match(/[一-鿿぀-ヿ]/g) || []).length
  const latin = (text.replace(/[一-鿿぀-ヿ]/g, ' ').match(/[A-Za-z0-9]+/g) || []).length
  return cjk + latin
}

// ---------- crawl service (search1api) ----------

interface CrawlResult {
  title?: string
  link?: string
  content?: string
}

async function crawl(url: string): Promise<CrawlResult | null> {
  const token = (env as { SEARCH1API_TOKEN?: string }).SEARCH1API_TOKEN
  if (!token) throw new Error('SEARCH1API_TOKEN not configured')
  const res = await fetch('https://api.search1api.com/crawl', {
    method: 'POST',
    headers: {
      authorization: `Bearer ${token}`,
      'content-type': 'application/json',
    },
    body: JSON.stringify({ url }),
  })
  if (!res.ok) throw new Error(`crawl failed: ${res.status}`)
  const data = (await res.json()) as { results?: CrawlResult }
  return data.results ?? null
}

// Convert the crawl service's Markdown into reader-friendly plain text: drop
// images/links/emphasis markers, flatten tables, keep paragraph breaks.
function markdownToText(md: string): string {
  let t = md
  t = t.replace(/!\[[^\]]*\]\([^)]*\)/g, '') // images
  t = t.replace(/\[([^\]]*)\]\([^)]*\)/g, '$1') // links -> text
  t = t.replace(/\*\*([^*]+)\*\*/g, '$1') // bold
  t = t.replace(/\*([^*]+)\*/g, '$1') // italic
  t = t.replace(/`([^`]+)`/g, '$1') // inline code

  const out: string[] = []
  for (const raw of t.split('\n')) {
    let l = raw.trim()
    if (/^```/.test(l)) continue // code fence
    if (/^([-*_])\1{2,}$/.test(l.replace(/\s/g, ''))) {
      out.push('') // horizontal rule -> blank line
      continue
    }
    l = l.replace(/^#{1,6}\s*/, '') // headings
    l = l.replace(/^>\s?/, '') // blockquote
    l = l.replace(/^[-*+]\s+/, '• ') // bullet
    if (l.startsWith('|')) {
      const cells = l.split('|').map((c) => c.trim()).filter(Boolean)
      if (cells.every((c) => /^:?-+:?$/.test(c))) continue // separator row
      l = cells.join('  ')
    }
    out.push(l)
  }
  return out.join('\n').replace(/\n{3,}/g, '\n\n').trim()
}

// ---------- public ----------

export async function extractArticle(rawUrl: string): Promise<ExtractedArticle> {
  const url = new URL(rawUrl).toString() // throws on invalid url

  const r = await crawl(url)
  if (!r?.content || !r.content.trim()) {
    throw new Error('crawl returned empty content')
  }
  const title = (r.title || url).trim()
  let content = markdownToText(r.content)
  // crawled content often repeats the title as its first heading line
  const nl = content.indexOf('\n')
  const firstLine = (nl === -1 ? content : content.slice(0, nl)).trim()
  if (firstLine === title) content = content.slice(nl === -1 ? content.length : nl).trim()
  return {
    url,
    title,
    byline: null,
    excerpt: content.slice(0, 100) || null,
    content,
    wordCount: countWords(content),
  }
}
