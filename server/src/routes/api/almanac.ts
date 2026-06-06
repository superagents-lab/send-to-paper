import { createFileRoute } from '@tanstack/react-router'
import { Solar } from 'lunar-typescript'
import { checkAuth, json } from '#/server/auth'

const WEEK = ['日', '一', '二', '三', '四', '五', '六']

// Today's Chinese almanac (黄历), computed offline with lunar-typescript.
// Used by the device as a sleep/standby cover.
export const Route = createFileRoute('/api/almanac')({
  server: {
    handlers: {
      GET: async ({ request }) => {
        const denied = checkAuth(request)
        if (denied) return denied

        // Workers run in UTC; shift to Beijing (UTC+8) for "today".
        const bj = new Date(Date.now() + 8 * 3600 * 1000)
        const y = bj.getUTCFullYear()
        const m = bj.getUTCMonth() + 1
        const d = bj.getUTCDate()

        const solar = Solar.fromYmd(y, m, d)
        const lunar = solar.getLunar()
        const ji = lunar.getDayJi()

        return json({
          date: `${y}年${m}月${d}日`,
          weekday: '星期' + WEEK[solar.getWeek()],
          lunar: `${lunar.getMonthInChinese()}月${lunar.getDayInChinese()}`,
          ganzhi: `${lunar.getYearInGanZhi()}年 ${lunar.getMonthInGanZhi()}月 ${lunar.getDayInGanZhi()}日`,
          shengxiao: '属' + lunar.getYearShengXiao(),
          jieqi: lunar.getJieQi() || '',
          yi: lunar.getDayYi().slice(0, 9),
          ji: ji[0] === '无' ? [] : ji.slice(0, 9),
        })
      },
    },
  },
})
