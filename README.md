# PaperS3 稍后读 / 电子书阅读器

把网页文章一键推送到 [M5Stack PaperS3](https://docs.m5stack.com/en/core/PaperS3)（4.7" 墨水屏，ESP32-S3）上离线阅读。
体验类似 Send-to-Kindle：手机分享菜单发出 → 云端**抓取正文 + AI 翻译/摘要** → 设备联网取下来翻页读。

**线上：** https://papers3.fatwang2.com （网页可添加/阅读文章、对照原文与译文）

## 架构

```
 手机/电脑                        云服务 (Cloudflare Workers)                    PaperS3 设备
┌──────────┐  分享 URL   ┌──────────────────────────────────┐  Wi-Fi 拉取  ┌────────────────┐
│ 分享菜单  │ ──POST──▶  │ 1. 抓正文 (search1api crawl)        │ ◀──GET───   │ 缓存秒开列表     │
│iOS快捷指令│            │ 2. Qwen3 异步翻译/摘要/整理 (cron)    │             │ 墨水屏分页阅读   │
└──────────┘            │ 3. D1 队列 + 设备 API + 网页阅读     │  ──POST──▶  │ 离线缓存/统计    │
                        └──────────────────────────────────┘  标记已读    │ 黄历休眠屏       │
                                                                          └────────────────┘
```

## 目录

| 目录 | 内容 | 状态 |
|------|------|------|
| [`server/`](server/README.md) | 云服务端：TanStack Start + Cloudflare Workers + D1 + Workers AI。正文抓取、AI 翻译/摘要、文章队列、设备 REST API、网页阅读、iOS 快捷指令 | ✅ 上线 |
| [`firmware/`](firmware/README.md) | 设备固件：PlatformIO + Arduino + M5Unified/M5GFX。列表、墨水屏分页阅读、离线缓存、阅读统计、黄历休眠屏、抗锯齿中文字库 | ✅ 真机运行 |

## 端到端流程

1. **添加**：在任意 App 分享网页 → iOS 快捷指令 `POST /api/articles {url}` → 云端 5 秒内抓正文入队并返回（`status:queued`）。
2. **处理**：后台（`waitUntil` + 每分钟 cron）用 Qwen3 把文章翻成中文（非中文）、生成中文摘要、整理排版。处理完才进入待读列表。
3. **阅读**：设备开机秒开缓存列表；按侧键联网同步拉新文章并预缓存正文；点开文章墨水屏分页阅读，开头是 AI 摘要。
4. **回收**：标记已读 → 设备本地缓存清理 + 队列移除；云端保留 30 天后自动删。

## 关键特性

**云端**
- 正文抓取用自有 [search1api](https://www.search1api.com/) crawl 服务（能处理 JS 动态页），失败回退 Mozilla Readability。
- **Workers AI（Qwen3-30B）异步处理**：英文/日文等翻译成中文、整理排版、开头加中文摘要；分块并行翻译；个人量级基本在每天免费额度内。
- 网页阅读页可在「译文/整理」与「原文」间切换。
- 黄历接口（`lunar-typescript`，离线算农历/干支/宜忌）供设备做休眠屏。

**设备**
- **离线优先**：列表/正文/进度缓存在内部 Flash（LittleFS），开机秒开、断网可读。
- **省电**：看书时 Wi-Fi 关闭；空闲深睡（~9µA），休眠屏显示当日**黄历**（墨水屏零耗电常显）。
- **抗锯齿中文**：STHeiti 黑体生成的 VLW 字库，存独立 flash 分区、内存映射读取（零 RAM）。
- **阅读统计**：今日/累计 时长 + 字数。
- 任意页快速标已读、阅读进度记忆、同步状态可见（局部刷新）。

## 快速开始

**云服务**（详见 [server/README.md](server/README.md)）
```bash
cd server && npm install
npx wrangler d1 migrations apply papers3-reader --local
npm run dev          # http://localhost:3000
```

**固件**（详见 [firmware/README.md](firmware/README.md)）
```bash
cd firmware
cp src/config.example.h src/config.h   # 填 Wi-Fi（SERVER_BASE/token 已预置）
pio run -t upload                       # 烧录（设备需进下载模式）
```
