# Send to Paper — cloud backend

The backend that pushes web articles to an M5Stack PaperS3 e-ink reader: extract content → AI translate/summarize → device API + web reader.

- **Framework**: TanStack Start (React) · **Deploy**: Cloudflare Workers · **Storage**: D1 (SQLite)
- **Extraction**: [search1api](https://www.search1api.com/) crawl (handles JS-heavy pages); no local fallback — failures are retried, then marked `failed`
- **AI processing**: Cloudflare Workers AI (`@cf/qwen/qwen3-30b-a3b-fp8`), async translation/summary/cleanup
- **Almanac**: `lunar-typescript` (offline lunar calendar / heavenly stems / daily activities)

## Data flow

```
Shortcut ──POST /api/articles {url}──▶ record URL, return immediately ──▶ D1 (proc=fetching)
                                            │
   cron (per minute) + waitUntil ──▶ crawl ▶ Qwen3 translate+summarize ──▶ D1 (proc=done)
                                            │
PaperS3 ──GET /api/feed (ready articles only)──▶ list ──GET /api/articles/:id?format=text──▶ body (summary first)
        ──POST /api/articles/:id/read──▶ mark read (kept 30 days, then purged by cron)
```

## Local development

```bash
npm install
npx wrangler d1 migrations apply papers3-reader --local   # init local D1
npm run dev                                                # http://localhost:3000
```

Put local secrets in `.dev.vars` (gitignored): `READER_TOKEN` (device auth), `SEARCH1API_TOKEN` (crawling).
Local dev uses a local D1 instance; the AI binding proxies to real Workers AI using your logged-in account.

## API

Auth, either way: header `Authorization: Bearer <READER_TOKEN>` or query `?token=<READER_TOKEN>`.

| Method | Path | Description |
|--------|------|-------------|
| `POST` | `/api/articles` | Enqueue. Body: JSON `{"url":"..."}` / form `url=` / plain-text URL. **Returns `201` immediately** with `{id,status:"queued"}`; crawling + processing are async |
| `GET`  | `/api/articles` | Full queue listing (admin/debug). `?status=read\|unread` |
| `GET`  | `/api/feed` | Unread queue for the device — **only articles whose body is ready** (`done`, or `failed` with the raw crawl as fallback), so the device never caches an empty body. Includes each article's `url` (for the on-device QR share) and `now` (Beijing `MM-DD HH:MM` for the sync-status line). `?status=read\|all` |
| `GET`  | `/api/articles/:id` | Full JSON for one article (`content` processed, `orig_content` original). `?format=text` returns plain text (title + body) for the firmware to stream |
| `POST` | `/api/articles/:id/read` | Mark read; `?status=unread` to undo |
| `DELETE` | `/api/articles/:id` | Delete |
| `GET`  | `/api/almanac` | Today's almanac JSON (device standby screen) |

```bash
TOK=dev-token-change-me
curl -X POST localhost:3000/api/articles -H "authorization: Bearer $TOK" \
     -H 'content-type: application/json' -d '{"url":"https://example.com/post"}'
curl "localhost:3000/api/feed?token=$TOK"
```

## Web UI

- `/` — queue management (add / mark read / delete); titles link to the reader.
- `/read/:id` — reader page; non-Chinese articles can switch between the processed translation and the original.

## AI pipeline (`src/server/process.ts`)

- Language detection by CJK character ratio: **non-Chinese → translated to Chinese in parallel chunks**; Chinese → kept as-is.
- Both paths get a Chinese summary prepended and the layout tidied; titles are translated too (brand/product names stay in English).
- Long texts make small models lazy when translated in one shot, so they are **chunked by paragraph** and stitched back. Translation runs with `enable_thinking: true` (better instruction following); title/summary with `false` (avoids thinking blocks eating the token budget).
- 3 failed attempts → `proc = failed`. For translate-stage failures the original crawl text is still served; crawl-stage failures have no body, so the article shows as failed on the web and is excluded from the device feed.
- Triggers: `waitUntil(processQueue(1))` fast path after `POST`, with a per-minute cron as backstop (`processQueue(5)`). The cron also purges read articles older than 30 days (`src/worker.ts` custom entry with `scheduled`).

## iOS Shortcut (one-tap send from the share sheet)

1. Shortcuts app → new shortcut → (i) panel → enable **Show in Share Sheet**, accept **URLs / Safari web pages**.
2. Add **"Get Contents of URL"**:
   - URL: `https://your-domain.example.com/api/articles`
   - Method: **POST**; header `Authorization` = `Bearer <READER_TOKEN>`
   - Request body **JSON**, field `url` = **Shortcut Input**
3. (Optional) add "Show Notification" with a static text like "Sent to Paper ✓". The response is just `{id,status:"queued"}` — crawling/translation run async, so there is no title to show yet.
4. Name it "Send to Paper". From any app: Share → Send to Paper.

## Deploy to Cloudflare

```bash
npx wrangler d1 create papers3-reader          # first time: create the DB, put database_id into wrangler.jsonc
npx wrangler d1 migrations apply papers3-reader --remote
npx wrangler secret put READER_TOKEN           # device auth token
npx wrangler secret put SEARCH1API_TOKEN       # crawl service token
npm run deploy
```

`wrangler.jsonc` declares: the D1 binding `DB`, the AI binding `AI`, the per-minute cron, and the custom entry `src/worker.ts`. The default `workers.dev` URL works out of the box; to use your own domain, attach it in the Cloudflare dashboard (Workers → Settings → Domains & Routes) or add a `routes` entry.

> ⚠️ Routes that read D1 must not be prerendered (bindings don't exist at build time) — the home and reader pages load data at runtime via loaders.
