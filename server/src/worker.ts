// Custom Worker entry: TanStack Start's fetch handler + a cron `scheduled`
// handler that processes pending articles (translate/summarize/tidy).
import { createStartHandler, defaultStreamHandler } from '@tanstack/react-start/server'
import { processPending } from './server/process'
import { purgeOldRead } from './server/db'

const fetchHandler = createStartHandler(defaultStreamHandler)

const RETENTION_DAYS = 30

async function cronWork() {
  await processPending(5)
  // retention: drop read articles older than RETENTION_DAYS
  try {
    const n = await purgeOldRead(RETENTION_DAYS)
    if (n) console.log(`[cron] purged ${n} old read articles`)
  } catch (e) {
    console.error('[cron] purge failed:', (e as Error).message)
  }
}

export default {
  fetch: fetchHandler,
  async scheduled(
    _controller: ScheduledController,
    _env: unknown,
    ctx: ExecutionContext,
  ) {
    ctx.waitUntil(cronWork())
  },
}
