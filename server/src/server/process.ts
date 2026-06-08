import { env } from 'cloudflare:workers'
import { countWords, extractArticle } from './extract'
import {
  failAttempt,
  fetchedArticle,
  finishProcessing,
  listFetching,
  listPending,
  type ArticleRow,
} from './db'

const MODEL = '@cf/qwen/qwen3-30b-a3b-fp8'
const CHUNK_CHARS = 3000 // translate in small pieces — long one-shot translation
const MAX_CHUNKS = 8 //      makes the small model "lazy" and skip the body
const SUMMARY_INPUT = 8000
const MAX_ATTEMPTS = 3
const MAX_FETCH_ATTEMPTS = 3

// think=true: Qwen3 reasons first (needed for full-article translation, but it
// burns tokens on a <think> block — give it room). think=false: direct answer,
// for simple tasks (title, summary) where a small max_tokens would otherwise be
// eaten entirely by the thinking block.
async function ai(prompt: string, maxTokens: number, think = true): Promise<string> {
  const result = (await (env as { AI: { run: Function } }).AI.run(MODEL, {
    messages: [{ role: 'user', content: think ? prompt : `${prompt}\n/no_think` }],
    max_tokens: maxTokens,
    enable_thinking: think,
  })) as { response?: string; choices?: Array<{ message?: { content?: string } }> }
  return (result.response || result.choices?.[0]?.message?.content || '')
    .replace(/<think>[\s\S]*?<\/think>/g, '')
    .trim()
}

function isChinese(text: string): boolean {
  const s = text.slice(0, 2000)
  const cjk = (s.match(/[一-鿿]/g) || []).length
  const nonSpace = s.replace(/\s/g, '').length
  return nonSpace > 0 && cjk / nonSpace > 0.2
}

// Split into ~CHUNK_CHARS pieces on paragraph boundaries.
function chunk(text: string): string[] {
  const paras = text.split(/\n{2,}/)
  const chunks: string[] = []
  let cur = ''
  for (const p of paras) {
    if (cur && cur.length + p.length > CHUNK_CHARS) {
      chunks.push(cur)
      cur = ''
    }
    cur = cur ? `${cur}\n\n${p}` : p
    while (cur.length > CHUNK_CHARS * 1.6) {
      chunks.push(cur.slice(0, CHUNK_CHARS))
      cur = cur.slice(CHUNK_CHARS)
    }
  }
  if (cur.trim()) chunks.push(cur)
  return chunks
}

async function translateChunk(text: string): Promise<string> {
  try {
    const out = await ai(
      `把下面的内容翻译成自然、流畅、地道的简体中文。要求：逐段翻译，保留分段；只输出译文，不要加任何说明、标题或摘要。\n\n${text}`,
      4096,
    )
    return out || text // fall back to original on empty
  } catch {
    return text // one chunk failing shouldn't sink the whole article
  }
}

async function translateTitle(title: string): Promise<string> {
  if (!title.trim()) return title
  try {
    const out = await ai(
      `把下面的标题翻译成简洁、地道的简体中文。产品名、品牌名、专有名词保留英文原文（如 Workers AI、GitHub、OpenAI）。只输出译文一行，不要引号、不要解释：\n${title}`,
      256,
      false,
    )
    return out.split('\n')[0].trim() || title
  } catch {
    return title
  }
}

async function summarize(text: string): Promise<string> {
  return ai(
    `用 2~3 句话、简体中文概括下面文章的要点。只输出摘要本身，不要前缀。\n\n${text.slice(0, SUMMARY_INPUT)}`,
    512,
    false,
  )
}

async function processOne(a: ArticleRow): Promise<void> {
  try {
    const orig = a.orig_content || a.content
    let body: string
    let title = a.title
    if (isChinese(orig)) {
      body = orig // crawl already returns clean Chinese; don't risk re-mangling
    } else {
      const parts = chunk(orig).slice(0, MAX_CHUNKS)
      // translate all chunks + the title concurrently
      const [translated, tTitle] = await Promise.all([
        Promise.all(parts.map(translateChunk)),
        translateTitle(a.title),
      ])
      body = translated.join('\n\n')
      title = tTitle
    }
    const summary = await summarize(isChinese(orig) ? orig : body)
    const content = summary ? `摘要：${summary}\n\n${body}` : body
    await finishProcessing(a.id, title, content, countWords(content))
  } catch (e) {
    console.error(`[process] article ${a.id} failed:`, (e as Error).message)
    await failAttempt(a.id, a.attempts + 1, MAX_ATTEMPTS)
  }
}

// Stage 1: crawl a freshly-submitted URL. On success the row flips to 'pending'
// and gets picked up by the translate stage; on repeated failure -> 'failed'.
async function fetchOne(a: ArticleRow): Promise<void> {
  try {
    const extracted = await extractArticle(a.url)
    await fetchedArticle(a.id, extracted)
  } catch (e) {
    console.error(`[fetch] article ${a.id} failed:`, (e as Error).message)
    await failAttempt(a.id, a.attempts + 1, MAX_FETCH_ATTEMPTS, 'fetching')
  }
}

// Drain the queue: crawl pending URLs, then translate/summarize. A just-crawled
// item turns 'pending' and is translated within the same pass.
export async function processQueue(limit = 3): Promise<number> {
  const fetching = await listFetching(limit)
  for (const a of fetching) await fetchOne(a)
  const pending = await listPending(limit)
  for (const a of pending) await processOne(a)
  return fetching.length + pending.length
}
