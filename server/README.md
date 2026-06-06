# PaperS3 Reader — 云服务端

把网页文章一键推送到 M5Stack PaperS3 墨水屏阅读的后端：抓正文 → AI 翻译/摘要 → 设备 API + 网页阅读。

- **框架**：TanStack Start (React) · **部署**：Cloudflare Workers · **存储**：D1 (SQLite)
- **正文抓取**：自有 [search1api](https://www.search1api.com/) crawl（处理动态页），回退 `@mozilla/readability` + `linkedom`
- **AI 处理**：Cloudflare Workers AI（`@cf/qwen/qwen3-30b-a3b-fp8`）异步翻译/摘要/整理
- **黄历**：`lunar-typescript`（离线算农历/干支/宜忌）

## 数据流

```
快捷指令 ──POST /api/articles {url}──▶ crawl 抓正文 ──▶ D1 (proc=pending, 立即返回)
                                            │
   cron(每分钟) + waitUntil ──▶ Qwen3 翻译+摘要+整理 ──▶ D1 (proc=done)
                                            │
PaperS3 ──GET /api/feed (只返回 done)──▶ 列表 ──GET /api/articles/:id?format=text──▶ 中文正文(带摘要)
        ──POST /api/articles/:id/read──▶ 标记已读（云端保留 30 天后 cron 自动删）
```

## 本地开发

```bash
npm install
npx wrangler d1 migrations apply papers3-reader --local   # 初始化本地 D1
npm run dev                                                # http://localhost:3000
```

`.dev.vars`（gitignore）里放本地密钥：`READER_TOKEN`（设备鉴权）、`SEARCH1API_TOKEN`（抓取）。
本地 dev 下 D1 用本地实例、AI 绑定会代理到真实 Workers AI（用已登录账号）。

## API

鉴权二选一：请求头 `Authorization: Bearer <READER_TOKEN>` 或查询参数 `?token=<READER_TOKEN>`。

| 方法 | 路径 | 说明 |
|------|------|------|
| `POST` | `/api/articles` | 入队。Body：JSON `{"url":"..."}` / 表单 `url=` / 纯文本 URL。**立即返回** `{id,title,status:"queued"}`，翻译在后台 |
| `GET`  | `/api/feed` | 待读列表（仅处理完成的）。含 `now`（北京 `MM-DD HH:MM`，设备做同步时间）。`?status=read\|all` |
| `GET`  | `/api/articles/:id` | 单篇完整 JSON（`content` 译文、`orig_content` 原文等）。`?format=text` 返回纯文本（标题+正文，供固件流式读） |
| `POST` | `/api/articles/:id/read` | 标记已读；`?status=unread` 取消 |
| `DELETE` | `/api/articles/:id` | 删除 |
| `GET`  | `/api/almanac` | 当日黄历 JSON（设备休眠屏用） |

```bash
TOK=dev-token-change-me
curl -X POST localhost:3000/api/articles -H "authorization: Bearer $TOK" \
     -H 'content-type: application/json' -d '{"url":"https://example.com/post"}'
curl "localhost:3000/api/feed?token=$TOK"
```

## 网页

- `/`：文章队列管理（添加 / 标记已读 / 删除），标题可点进阅读页。
- `/read/:id`：阅读页，非中文文章可在「译文/整理」与「原文」间切换。

## AI 处理逻辑（`src/server/process.ts`）

- 判断语言（中文字符占比）：**非中文 → 分块并行翻译**成中文；中文 → 保留原文。
- 两者都：开头加一段中文摘要 + 整理排版；标题也翻译（保留产品/品牌英文名）。
- 长文一次性翻译会让小模型"偷懒"，故**按段分块**翻译再拼接；翻译用 `enable_thinking:true`（指令遵循好），标题/摘要用 `false`（避免思考块占满 token）。
- 失败重试 3 次后 `proc=failed`，仍显示原文（不丢文章）。
- 触发：`POST` 后 `waitUntil(processPending(1))` 快路径 + cron（`* * * * *`）兜底。cron 同时清理 30 天前的已读（`src/worker.ts` 自定义入口加 `scheduled`）。

## iOS 快捷指令（分享菜单一键发送）

1. 「快捷指令」App → 新建 → 顶部 (i) 打开**「在共享表单中显示」**，类型勾选 **URL / Safari 网页**。
2. 动作**「获取 URL 内容」**：
   - URL：`https://papers3.fatwang2.com/api/articles`
   - 方法：**POST**；请求头 `Authorization` = `Bearer <READER_TOKEN>`
   - 请求体 **JSON**，字段 `url` = **「快捷指令输入」**
3. （可选）加「获取词典值」取 `title`，再「显示通知」展示。命名「发送到 PaperS3」。
4. 之后任意 App → 分享 → 发送到 PaperS3。

## 部署到 Cloudflare

```bash
npx wrangler d1 create papers3-reader          # 首次：建库，把 database_id 填回 wrangler.jsonc
npx wrangler d1 migrations apply papers3-reader --remote
npx wrangler secret put READER_TOKEN           # 设备鉴权 token
npx wrangler secret put SEARCH1API_TOKEN        # 抓取服务 token
npm run deploy
```

`wrangler.jsonc` 已配：D1 绑定 `DB`、AI 绑定 `AI`、自定义域名 `papers3.fatwang2.com`、cron `* * * * *`、自定义入口 `src/worker.ts`。

> ⚠️ 查 D1 的路由不能预渲染（构建时无绑定）——本项目首页/阅读页用 loader 运行时读取，已避开。
