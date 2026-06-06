import { env } from 'cloudflare:workers'
import { Readability } from '@mozilla/readability'
import { parseHTML } from 'linkedom'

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

// ---------- primary: our crawl service (search1api) ----------

interface CrawlResult {
  title?: string
  link?: string
  content?: string
}

async function crawl(url: string): Promise<CrawlResult | null> {
  const token = (env as { SEARCH1API_TOKEN?: string }).SEARCH1API_TOKEN
  if (!token) return null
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

// ---------- fallback: fetch + Mozilla Readability ----------

const BLOCK_TAGS = new Set([
  'P', 'H1', 'H2', 'H3', 'H4', 'H5', 'H6',
  'LI', 'BLOCKQUOTE', 'PRE', 'FIGCAPTION',
])

function htmlToText(html: string): string {
  const { document } = parseHTML(`<body>${html}</body>`)
  const blocks: string[] = []
  for (const el of document.querySelectorAll('*')) {
    if (!BLOCK_TAGS.has(el.tagName)) continue
    if (el.querySelector(Array.from(BLOCK_TAGS).join(','))) continue
    const text = (el.textContent || '').replace(/\s+/g, ' ').trim()
    if (text) blocks.push(text)
  }
  let text = blocks.join('\n\n')
  if (!text) text = (document.body?.textContent || '').replace(/\n{3,}/g, '\n\n').trim()
  return text
}

async function extractWithReadability(url: string): Promise<ExtractedArticle> {
  const res = await fetch(url, {
    headers: {
      'user-agent':
        'Mozilla/5.0 (Macintosh; Intel Mac OS X 10_15_7) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/124.0 Safari/537.36',
      accept: 'text/html,application/xhtml+xml',
    },
    redirect: 'follow',
  })
  if (!res.ok) throw new Error(`fetch failed: ${res.status} ${res.statusText}`)
  const html = await res.text()

  const { document } = parseHTML(html)
  const parsed = new Readability(document).parse()
  if (!parsed || !parsed.content) {
    const title = document.querySelector('title')?.textContent?.trim() || url
    const body = (document.body?.textContent || '').replace(/\s+/g, ' ').trim()
    return { url, title, byline: null, excerpt: null, content: body, wordCount: countWords(body) }
  }
  const content = htmlToText(parsed.content)
  return {
    url,
    title: (parsed.title || document.querySelector('title')?.textContent || url).trim(),
    byline: parsed.byline?.trim() || parsed.siteName?.trim() || null,
    excerpt: parsed.excerpt?.trim() || null,
    content,
    wordCount: countWords(content),
  }
}

// ---------- public ----------

export async function extractArticle(rawUrl: string): Promise<ExtractedArticle> {
  const url = new URL(rawUrl).toString() // throws on invalid url

  // Primary: our crawl service (handles JS-rendered pages, returns Markdown).
  try {
    const r = await crawl(url)
    if (r?.content && r.content.trim()) {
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
  } catch {
    // fall through to Readability
  }

  return extractWithReadability(url)
}
