// PaperS3 Reader — firmware
//
// Flow: boot -> Wi-Fi -> GET /api/feed -> list screen ->
//       tap an article -> GET text -> paginated reader ->
//       read to the end -> mark read -> back to list.
//
// M5GFX auto-detects the PaperS3 e-ink panel + GT911 touch via M5.begin().

#include <M5Unified.h>
#include <WiFi.h>
#include <LittleFS.h>
#include <esp_partition.h>
#include <ArduinoJson.h>
#include <math.h>
#include <vector>
#include "api.h"
#include "cache.h"
#include "config.h"
#include "qrcodegen.h"

// ---- layout constants ----
static const int MARGIN_X = 28;
static const int READER_HEADER_H = 56;  // top strip: tap to return to list
static const int BODY_TOP = 68;
static const int BODY_BOTTOM = 56;  // reserved for footer

// ---- font sizes in pixels (tune for readability) ----
// We render with an anti-aliased VLW font (data/font.vlw) when present;
// otherwise we fall back to the built-in bitmap efont (jagged but always there).
static const int VLW_PX = 34;       // native size the VLW was generated at
static const int BODY_PX = 34;      // article body
static const int LIST_TITLE_PX = 30;
static const int LIST_META_PX = 22;
static const int UI_PX = 24;        // headers / footers / messages

static bool gHasVlw = false;
static int gLineH = 44;  // body line pitch, computed from the actual font

static const int LIST_TOP = 108;
static const int LIST_ROW_H = 128;

// list header: a tappable ↻ refresh icon (top-right), inline with the sync time
static const int REFRESH_R = 13;   // refresh icon radius

// list pagination
static const int PAGE_SIZE = 6;    // articles per list page
static const int FOOTER_H = 84;    // bottom strip: pagination + battery

// Cache-first auto-sync: after landing on the list, wait this long before the
// background refresh kicks in — long enough to tap into an article first (which
// defers the sync until you return to the list).
static const uint32_t AUTO_SYNC_GRACE_MS = 1200;

// ---- state ----
enum Screen { SCREEN_LIST, SCREEN_READER, SCREEN_QR };
static Screen screen = SCREEN_LIST;

static M5Canvas canvas(&M5.Display);
static int SW = 960, SH = 540;

static std::vector<FeedItem> feed;
static int listRows = 0;  // how many items are actually drawn on the list

static int curArticleId = 0;
static String curTitle;
static String curUrl;  // original URL of the open article (QR share)
static std::vector<String> gLines;
static int page = 0, totalPages = 1, linesPerPage = 1;

static uint32_t lastActivity = 0;
static String gSyncStatus;  // shown on the list: last sync result + time

// Cache-first auto-sync state. gNeedSync is armed once at boot; it fires when we
// are on the list and AUTO_SYNC_GRACE_MS has passed since we (re)entered it.
static bool gNeedSync = false;
static uint32_t gListEnteredMs = 0;  // millis when the list screen was last shown

// Background sync (FreeRTOS task on core 0). The task does network + LittleFS
// only; all drawing stays in loop(), which polls gSyncState and applies the
// result. UI keeps responding while the radio works.
enum SyncState { SYNC_IDLE, SYNC_RUNNING, SYNC_OK, SYNC_FAIL };
static volatile SyncState gSyncState = SYNC_IDLE;
static std::vector<FeedItem> gSyncFeed;  // task writes; loop reads after SYNC_OK
static String gSyncNowStr;               // server time from the feed response
static int gSyncMissing = 0;             // bodies that failed to download

static int gListPage = 0;  // current list page (0-based)

// reading stats
static ReadingStats gStats;
static uint32_t gReaderEnterMs = 0;  // millis when reading started (0 = not reading)
static int gCurWordCount = 0;        // word count of the article being read

static void statsRollover(const String& today) {
  if (today.length() && gStats.date != today) {
    gStats.date = today;
    gStats.todaySec = 0;
    gStats.todayWords = 0;
  }
}

// Add the time spent in the reader since gReaderEnterMs to today + total.
static void accrueReadingTime() {
  if (gReaderEnterMs == 0) return;
  uint32_t sec = (millis() - gReaderEnterMs) / 1000;
  gReaderEnterMs = 0;
  if (sec == 0) return;
  gStats.todaySec += sec;
  gStats.totalSec += sec;
  saveStats(gStats);
}

// ---------- drawing helpers ----------

// fast = quick low-quality refresh (instant feedback); otherwise a clean
// high-quality refresh for reading.
static void pushCanvas(bool fast = false) {
  M5.Display.setEpdMode(fast ? epd_mode_t::epd_fastest : epd_mode_t::epd_quality);
  canvas.pushSprite(0, 0);
}

// Select text size in pixels. With the VLW loaded we just scale it (≤1.0,
// clean downscale); otherwise fall back to the bitmap efont. Always set the
// size explicitly because it persists across draws.
static void useFont(int px) {
  if (gHasVlw) {
    canvas.setTextSize((float)px / VLW_PX);  // VLW stays the active font
  } else {
    canvas.setFont(&fonts::efontCN_24);
    canvas.setTextSize((float)px / 24.0f);
  }
}

static void drawMessage(const String& msg, bool fast = false) {
  canvas.fillSprite(TFT_WHITE);
  canvas.setTextColor(TFT_BLACK, TFT_WHITE);
  useFont(UI_PX);
  canvas.setTextDatum(middle_center);
  canvas.drawString(msg, SW / 2, SH / 2);
  canvas.setTextDatum(top_left);
  pushCanvas(fast);
}

static String readingTime(int words) {
  int m = (words + 349) / 350;
  if (m < 1) m = 1;
  return String(m) + " 分钟";
}

static String fmtDuration(uint32_t sec) {
  uint32_t m = sec / 60;
  if (m < 60) return String(m) + "分";
  return String(m / 60) + "时" + String(m % 60) + "分";
}

static String fmtWords(uint32_t n) {
  if (n < 10000) return String(n) + "字";
  return String(n / 10000.0, 1) + "万字";
}

// Battery state, read fresh each time the list is drawn (cheap, no extra
// e-ink refresh). Returns "" if the gauge isn't readable.
static String batteryText() {
  int lvl = M5.Power.getBatteryLevel();  // 0-100, -1 if unknown
  if (lvl < 0) return "";
  bool charging = M5.Power.isCharging();
  return (charging ? "充电 " : "电量 ") + String(lvl) + "%";
}

// truncate a UTF-8 string to fit `maxW` pixels, adding an ellipsis.
static String fit(const String& s, int maxW) {
  if (canvas.textWidth(s) <= maxW) return s;
  String out = "";
  int i = 0, n = s.length();
  while (i < n) {
    uint8_t c = (uint8_t)s[i];
    int len = 1;
    if (c >= 0x80) {
      if ((c & 0xE0) == 0xC0) len = 2;
      else if ((c & 0xF0) == 0xE0) len = 3;
      else if ((c & 0xF8) == 0xF0) len = 4;
    }
    String trial = out + s.substring(i, i + len) + "…";
    if (canvas.textWidth(trial) > maxW) break;
    out += s.substring(i, i + len);
    i += len;
  }
  return out + "…";
}

// A small clockwise "reload" glyph: a ring open at the top with an arrowhead.
static void drawRefreshIcon(int cx, int cy) {
  const int r = REFRESH_R;
  canvas.drawCircle(cx, cy, r, TFT_BLACK);
  canvas.drawCircle(cx, cy, r - 1, TFT_BLACK);  // 2px ring
  canvas.fillRect(cx - 3, cy - r - 2, 13, 7, TFT_WHITE);  // gap at the top
  // arrowhead at the right side of the gap, pointing down (clockwise motion)
  canvas.fillTriangle(cx + 2, cy - r - 3, cx + 13, cy - r - 3, cx + 8, cy - r + 7,
                      TFT_BLACK);
}

static void drawList() {
  screen = SCREEN_LIST;
  gListEnteredMs = millis();
  canvas.fillSprite(TFT_WHITE);
  canvas.setTextColor(TFT_BLACK, TFT_WHITE);

  // header: title (left) + sync time and a tappable ↻ refresh icon (right),
  // all on one row.
  // All three header elements share one vertical center (hcy) so they line up
  // despite different font sizes: title (left) · battery (center) · time+↻ (right)
  const int hcy = 34;
  canvas.setTextColor(TFT_BLACK, TFT_WHITE);
  useFont(UI_PX);
  canvas.setTextDatum(middle_left);
  {
    String title = String("稍后读  (") + feed.size() + ")";
    canvas.drawString(title, MARGIN_X, hcy);
  }
  {
    String bat = batteryText();
    if (bat.length()) {
      useFont(20);
      canvas.setTextDatum(middle_center);
      canvas.drawString(bat, SW / 2, hcy);
    }
  }
  {
    int icx = SW - MARGIN_X - REFRESH_R;
    drawRefreshIcon(icx, hcy);
    if (gSyncStatus.length()) {
      int textRight = icx - REFRESH_R - 12;
      useFont(20);
      canvas.setTextDatum(middle_right);
      // clip to the right zone — a long (legacy) status can't reach the battery
      canvas.setClipRect(320, 10, textRight + 4 - 320, 48);
      canvas.drawString(gSyncStatus, textRight, hcy);
      canvas.clearClipRect();
    }
  }
  canvas.setTextDatum(top_left);
  canvas.drawFastHLine(MARGIN_X, LIST_TOP - 22, SW - 2 * MARGIN_X, TFT_BLACK);

  if (feed.empty()) {
    canvas.setTextDatum(middle_center);
    canvas.drawString("队列空了，去网页添加文章", SW / 2, SH / 2);
    canvas.setTextDatum(top_left);
    pushCanvas();
    listRows = 0;
    return;
  }

  int total = (int)feed.size();
  int pages = (total + PAGE_SIZE - 1) / PAGE_SIZE;
  if (gListPage >= pages) gListPage = pages - 1;
  if (gListPage < 0) gListPage = 0;
  int start = gListPage * PAGE_SIZE;
  listRows = min(PAGE_SIZE, total - start);
  int innerW = SW - 2 * MARGIN_X;
  for (int i = 0; i < listRows; i++) {
    const FeedItem& it = feed[start + i];
    int y = LIST_TOP + i * LIST_ROW_H;
    useFont(LIST_TITLE_PX);
    canvas.setCursor(MARGIN_X, y);
    canvas.print(fit(it.title.length() ? it.title : String("(无标题)"), innerW));
    int titleH = canvas.fontHeight();
    useFont(LIST_META_PX);
    String meta;
    if (it.byline.length()) meta += it.byline + "  ·  ";
    meta += String(it.wordCount) + " 字  ·  " + readingTime(it.wordCount);
    canvas.setCursor(MARGIN_X, y + titleH + 12);
    canvas.print(fit(meta, innerW));
    // clearer row divider: a 2px medium-gray rule
    if (i < listRows - 1)
      canvas.fillRect(MARGIN_X, y + LIST_ROW_H - 18, innerW, 2,
                      canvas.color888(140, 140, 140));
  }

  // footer: a single, vertically-centered row — 上一页 (left) / 页码·电量
  // (center) / 下一页 (right).
  canvas.drawFastHLine(MARGIN_X, SH - FOOTER_H, SW - 2 * MARGIN_X, TFT_LIGHTGRAY);
  int fy = SH - FOOTER_H / 2;  // vertical center of the footer band
  useFont(22);
  canvas.setTextColor(TFT_BLACK, TFT_WHITE);
  if (gListPage > 0) {
    canvas.setTextDatum(middle_left);
    canvas.drawString("< 上一页", MARGIN_X, fy);
  }
  if (gListPage < pages - 1) {
    canvas.setTextDatum(middle_right);
    canvas.drawString("下一页 >", SW - MARGIN_X, fy);
  }
  // center: page indicator only (battery now lives in the header)
  if (pages > 1) {
    canvas.setTextDatum(middle_center);
    canvas.drawString(String(gListPage + 1) + " / " + pages, SW / 2, fy);
  }
  canvas.setTextDatum(top_left);
  pushCanvas();
}

// ---------- text layout (UTF-8 aware greedy wrap) ----------

// next layout unit: a single space, a run of ASCII non-space, or one
// multibyte (CJK) character. Advances `i`.
static String nextUnit(const String& s, int& i) {
  int n = s.length();
  if (i >= n) return "";
  uint8_t c = (uint8_t)s[i];
  if (c == ' ' || c == '\t') {
    i++;
    return " ";
  }
  if (c < 0x80) {
    int start = i;
    while (i < n) {
      uint8_t d = (uint8_t)s[i];
      if (d >= 0x80 || d == ' ' || d == '\t') break;
      i++;
    }
    return s.substring(start, i);
  }
  int len = 1;
  if ((c & 0xE0) == 0xC0) len = 2;
  else if ((c & 0xF0) == 0xE0) len = 3;
  else if ((c & 0xF8) == 0xF0) len = 4;
  int start = i;
  i += len;
  if (i > n) i = n;
  return s.substring(start, i);
}

static void wrapParagraph(const String& para, int usableWidth) {
  if (para.length() == 0) {
    gLines.push_back("");
    return;
  }
  String line = "";
  int i = 0;
  while (i < (int)para.length()) {
    String unit = nextUnit(para, i);
    if (unit == " " && line.length() == 0) continue;
    String trial = line + unit;
    if (canvas.textWidth(trial) > usableWidth && line.length() > 0) {
      gLines.push_back(line);
      line = (unit == " ") ? "" : unit;
    } else {
      line = trial;
    }
  }
  if (line.length() > 0) gLines.push_back(line);
}

static void layoutArticle(const String& content) {
  useFont(BODY_PX);
  gLineH = canvas.fontHeight() + 10;  // line pitch from the actual font size
  gLines.clear();
  int usableWidth = SW - 2 * MARGIN_X;
  int start = 0, n = content.length();
  for (int i = 0; i <= n; i++) {
    if (i == n || content[i] == '\n') {
      String para = content.substring(start, i);
      para.replace("\r", "");
      wrapParagraph(para, usableWidth);
      start = i + 1;
    }
  }
  linesPerPage = (SH - BODY_TOP - BODY_BOTTOM) / gLineH;
  if (linesPerPage < 1) linesPerPage = 1;
  totalPages = (gLines.size() + linesPerPage - 1) / linesPerPage;
  if (totalPages < 1) totalPages = 1;
}

static void drawReader() {
  screen = SCREEN_READER;
  canvas.fillSprite(TFT_WHITE);
  canvas.setTextColor(TFT_BLACK, TFT_WHITE);

  // header strip — left: back to list, right: mark read
  useFont(UI_PX);
  canvas.setTextDatum(middle_left);
  canvas.drawString("< 列表", MARGIN_X, READER_HEADER_H / 2);
  canvas.setTextDatum(middle_right);
  canvas.drawString("已读 √", SW - MARGIN_X, READER_HEADER_H / 2);
  canvas.setTextDatum(top_left);
  canvas.drawFastHLine(MARGIN_X, READER_HEADER_H - 6, SW - 2 * MARGIN_X,
                       TFT_LIGHTGRAY);

  useFont(BODY_PX);
  int y = BODY_TOP;
  int startLine = page * linesPerPage;
  for (int k = 0; k < linesPerPage; k++) {
    int idx = startLine + k;
    if (idx >= (int)gLines.size()) break;
    canvas.setCursor(MARGIN_X, y);
    canvas.print(gLines[idx]);
    y += gLineH;
  }

  // footer — all three labels share one vertical center for alignment
  canvas.drawFastHLine(MARGIN_X, SH - BODY_BOTTOM + 6, SW - 2 * MARGIN_X,
                       TFT_LIGHTGRAY);
  useFont(UI_PX);
  int footY = SH - 24;
  canvas.setTextDatum(middle_left);
  canvas.drawString(page > 0 ? "< 上一页" : "< 返回", MARGIN_X, footY);
  canvas.setTextDatum(middle_center);
  canvas.drawString(String(page + 1) + " / " + totalPages, SW / 2, footY);
  canvas.setTextDatum(middle_right);
  // last page: the bottom-right corner becomes the share button (QR of the
  // original URL). Marking read stays on the header's "已读 √" and on the
  // body-right tap past the end.
  bool lastPage = page + 1 >= totalPages;
  canvas.drawString(lastPage ? (curUrl.length() ? "扫码分享" : "标记已读 >")
                             : "下一页 >",
                    SW - MARGIN_X, footY);
  canvas.setTextDatum(top_left);
  pushCanvas();
}

// ---------- QR share (offline, on-device) ----------

// Full-screen QR code of the article's original URL. Generated entirely
// on-device (vendored qrcodegen, pure compute). Tap anywhere to return.
static void drawQrShare() {
  if (curUrl.length() == 0) return;

  // version 25 caps the URL at ~1k bytes — far above any sane article URL,
  // and the two work buffers still fit comfortably on the stack (~1.7KB each).
  static uint8_t qr[qrcodegen_BUFFER_LEN_FOR_VERSION(25)];
  static uint8_t tmp[qrcodegen_BUFFER_LEN_FOR_VERSION(25)];
  bool ok = qrcodegen_encodeText(curUrl.c_str(), tmp, qr, qrcodegen_Ecc_MEDIUM,
                                 qrcodegen_VERSION_MIN, 25,
                                 qrcodegen_Mask_AUTO, true);
  if (!ok) {
    drawMessage("链接太长,无法生成二维码", true);
    delay(1500);
    drawReader();
    return;
  }

  screen = SCREEN_QR;
  canvas.fillSprite(TFT_WHITE);
  canvas.setTextColor(TFT_BLACK, TFT_WHITE);

  // article title up top, wrapped to at most the space above the code
  useFont(UI_PX);
  canvas.setTextDatum(top_center);
  canvas.drawString(fit(curTitle.length() ? curTitle : String("分享原文"),
                        SW - 2 * MARGIN_X),
                    SW / 2, 64);
  canvas.setTextDatum(top_left);

  int n = qrcodegen_getSize(qr);
  int scale = (SW - 160) / n;
  if (scale < 2) scale = 2;
  if (scale > 14) scale = 14;
  int qsize = n * scale;
  int x0 = (SW - qsize) / 2;
  int y0 = (SH - qsize) / 2;
  // quiet zone comes free: the canvas is already white
  for (int yy = 0; yy < n; yy++)
    for (int xx = 0; xx < n; xx++)
      if (qrcodegen_getModule(qr, xx, yy))
        canvas.fillRect(x0 + xx * scale, y0 + yy * scale, scale, scale,
                        TFT_BLACK);

  useFont(UI_PX);
  canvas.setTextDatum(bottom_center);
  canvas.drawString("扫码打开原文", SW / 2, y0 + qsize + 70);
  useFont(20);
  canvas.drawString("点击任意处返回", SW / 2, SH - 40);
  canvas.setTextDatum(top_left);
  pushCanvas();
}

// ---------- almanac sleep cover ----------

// draw `s` starting at (x,y), wrapping at maxW; returns the y after the last
// line. Uses the current font.
static int drawWrapped(const String& s, int x, int y, int maxW, int lineH) {
  String line = "";
  int i = 0;
  while (i < (int)s.length()) {
    String unit = nextUnit(s, i);
    if (unit == " " && line.length() == 0) continue;
    String trial = line + unit;
    if (canvas.textWidth(trial) > maxW && line.length() > 0) {
      canvas.setCursor(x, y);
      canvas.print(line);
      y += lineH;
      line = (unit == " ") ? "" : unit;
    } else {
      line = trial;
    }
  }
  if (line.length() > 0) {
    canvas.setCursor(x, y);
    canvas.print(line);
    y += lineH;
  }
  return y;
}

static String joinArray(JsonArrayConst arr) {
  String s = "";
  for (JsonVariantConst v : arr) {
    if (s.length()) s += "  ";
    s += (const char*)v;
  }
  return s;
}

// Render today's almanac (黄历) as a full-screen standby cover. No-op (leaves
// the current screen) if no almanac is cached.
static void drawSleepCover() {
  String jsonText;
  JsonDocument doc;
  bool hasAlm = loadAlmanac(jsonText) && !deserializeJson(doc, jsonText);

  canvas.fillSprite(TFT_WHITE);
  canvas.setTextColor(TFT_BLACK, TFT_WHITE);
  canvas.drawRect(16, 16, SW - 32, SH - 32, TFT_BLACK);
  canvas.drawRect(18, 18, SW - 36, SH - 36, TFT_BLACK);

  // No almanac yet (not synced) — still show a clear standby card so sleep is
  // never mistaken for the live list.
  const uint16_t rule = canvas.color888(110, 110, 110);

  // No almanac yet (not synced) — still show a clear standby card so sleep is
  // never mistaken for the live list.
  if (!hasAlm) {
    canvas.setTextDatum(middle_center);
    useFont(54);
    canvas.drawString("稍后读", SW / 2, SH / 2 - 80);
    useFont(26);
    canvas.drawString("待机中", SW / 2, SH / 2 - 10);
    String bat = batteryText();
    if (bat.length()) canvas.drawString(bat, SW / 2, SH / 2 + 50);
    useFont(28);
    canvas.drawString(
        "今日阅读 " + fmtDuration(gStats.todaySec) + " · " + fmtWords(gStats.todayWords),
        SW / 2, SH / 2 + 140);
    useFont(24);
    canvas.drawString(
        "累计 " + fmtDuration(gStats.totalSec) + " · " + fmtWords(gStats.totalWords),
        SW / 2, SH / 2 + 184);
    canvas.setTextDatum(top_left);
    pushCanvas();
    return;
  }

  const int cx = SW / 2;

  // Content is distributed across the full 540x960 portrait, not packed at
  // the top: date header → lunar hero → ganzhi → 宜/忌 → hint.

  // date header
  canvas.setTextDatum(top_center);
  useFont(50);
  canvas.drawString((const char*)doc["date"], cx, 56);
  useFont(30);
  canvas.drawString((const char*)doc["weekday"], cx, 124);
  canvas.drawFastHLine(48, 186, SW - 96, rule);

  // lunar date — the visual centerpiece
  useFont(28);
  canvas.drawString("农历", cx, 240);
  useFont(64);
  canvas.drawString((const char*)doc["lunar"], cx, 290);
  canvas.drawFastHLine(48, 392, SW - 96, rule);

  // ganzhi / shengxiao / jieqi
  useFont(30);
  canvas.drawString((const char*)doc["ganzhi"], cx, 440);
  String sx = String((const char*)doc["shengxiao"]);
  String jq = String((const char*)(doc["jieqi"] | ""));
  canvas.drawString(jq.length() ? sx + "    " + jq : sx, cx, 494);
  canvas.drawFastHLine(48, 552, SW - 96, rule);
  canvas.setTextDatum(top_left);

  // 宜 / 忌 (lower third)
  const int labelX = 48;
  const int termX = labelX + 62;
  const int termW = SW - termX - 40;
  int y = 600;

  useFont(40);
  canvas.setCursor(labelX, y);
  canvas.print("宜");
  useFont(32);
  y = drawWrapped(joinArray(doc["yi"].as<JsonArrayConst>()), termX, y + 6,
                  termW, 46) + 26;

  useFont(40);
  canvas.setCursor(labelX, y);
  canvas.print("忌");
  useFont(32);
  String ji = joinArray(doc["ji"].as<JsonArrayConst>());
  if (ji.length() == 0) ji = "无";
  drawWrapped(ji, termX, y + 6, termW, 46);

  // reading stats: 今日 a touch larger than 累计, both solid black (no wake hint).
  // Spaced to sit clearly inside the bottom border (~942): divider 848,
  // 今日 baseline 892 (864-892), 累计 baseline 930 (906-930).
  canvas.drawFastHLine(48, SH - 112, SW - 96, rule);
  canvas.setTextDatum(bottom_center);
  useFont(28);
  canvas.drawString(
      "今日阅读 " + fmtDuration(gStats.todaySec) + " · " + fmtWords(gStats.todayWords),
      cx, SH - 68);
  useFont(24);
  canvas.drawString(
      "累计 " + fmtDuration(gStats.totalSec) + " · " + fmtWords(gStats.totalWords),
      cx, SH - 30);
  canvas.setTextDatum(top_left);

  pushCanvas();
}

// ---------- actions ----------

// Online sync: flush queued read-marks, refresh the list, prefetch new
// article bodies into the cache, then turn Wi-Fi off. Falls back to the
// cached list when offline.
// Repaint ONLY the status line (top-right) with a fast partial e-ink refresh,
// so showing "同步中…" / a failure doesn't trigger a full-screen flash. The
// canvas must already hold the current list.
static void drawStatusOnly() {
  // Only the sync-time text, inline left of the static ↻ icon. The icon (x≳486)
  // and the title (x≲200) are left untouched, so the flip doesn't flash them.
  const int icx = SW - MARGIN_X - REFRESH_R;
  const int textRight = icx - REFRESH_R - 12;
  // start the clear band right of the centered battery so it's never erased
  const int sx = 320, sy = 16, sw = textRight - sx + 4, sh = 36;
  canvas.fillRect(sx, sy, sw, sh, TFT_WHITE);
  if (gSyncStatus.length()) {
    useFont(20);
    canvas.setTextColor(TFT_BLACK, TFT_WHITE);
    canvas.setTextDatum(middle_right);
    canvas.setClipRect(sx, sy, sw, sh);
    canvas.drawString(gSyncStatus, textRight, 34);
    canvas.clearClipRect();
    canvas.setTextDatum(top_left);
  }
  M5.Display.setEpdMode(epd_mode_t::epd_fastest);
  M5.Display.setClipRect(sx, sy, sw, sh);
  canvas.pushSprite(0, 0);
  M5.Display.clearClipRect();
}

// The network half of a sync — runs on the background task, never draws.
static void syncTaskBody() {
  Serial.printf("[sync] task start, free heap=%u\n", (unsigned)ESP.getFreeHeap());
  if (!wifiConnect()) {
    Serial.println("[sync] wifi FAILED");
    wifiOff();
    gSyncState = SYNC_FAIL;
    return;
  }
  Serial.print("[wifi] connected, IP=");
  Serial.println(WiFi.localIP());

  // 1) flush offline "mark read" actions
  for (int id : getPendingReads()) {
    if (apiMarkRead(id)) Serial.printf("[sync] flushed read %d\n", id);
  }
  clearPendingReads();

  // 2) refresh the list
  std::vector<FeedItem> fresh;
  String now;
  if (!apiGetFeed(fresh, now)) {
    Serial.println("[feed] fetch FAILED");
    wifiOff();
    gSyncState = SYNC_FAIL;
    return;
  }
  Serial.printf("[feed] %d articles @ %s\n", (int)fresh.size(), now.c_str());

  // 3) prefetch bodies we don't have yet (one retry per article — a transient
  // failure here used to mean "looks synced but won't open offline")
  int missing = 0;
  std::vector<int> ids;
  for (const FeedItem& it : fresh) {
    ids.push_back(it.id);
    if (hasArticle(it.id)) continue;
    String text;
    bool ok = apiGetArticleText(it.id, text) ||
              apiGetArticleText(it.id, text);
    if (ok) {
      saveArticle(it.id, text);
      Serial.printf("[sync] cached article %d (%d bytes)\n", it.id,
                    (int)text.length());
    } else {
      missing++;
      Serial.printf("[sync] article %d body FAILED\n", it.id);
    }
  }
  pruneArticles(ids);  // drop cache for articles read elsewhere (web)

  // 4) today's almanac for the sleep cover
  String alm;
  if (apiGetAlmanac(alm)) {
    saveAlmanac(alm);
    Serial.println("[almanac] cached");
  }

  wifiOff();  // sync done — radio off to save power while reading
  gSyncFeed = fresh;
  gSyncNowStr = now;
  gSyncMissing = missing;
  gSyncState = SYNC_OK;
}

static void syncTask(void*) {
  syncTaskBody();
  Serial.printf("[sync] task done, stack low-water %u bytes free\n",
                (unsigned)uxTaskGetStackHighWaterMark(nullptr));
  vTaskDelete(nullptr);
}

// Kick off a background sync. UI stays live; loop() applies the result.
static void syncNow(bool partialStart = true) {
  if (gSyncState == SYNC_RUNNING) return;
  lastActivity = millis();  // a sync counts as activity (don't sleep right after)
  if (partialStart && screen == SCREEN_LIST) {
    gSyncStatus = "同步中…";
    drawStatusOnly();
  }
  gSyncState = SYNC_RUNNING;
  // 24KB stack: the TLS handshake + JSON parsing run on this task's stack
  // (mbedTLS alone can eat ~10KB). Core 0 — the Arduino loop (touch +
  // drawing) stays on core 1.
  if (xTaskCreatePinnedToCore(syncTask, "sync", 24576, nullptr, 1, nullptr, 0) !=
      pdPASS) {
    gSyncState = SYNC_FAIL;
  }
}

// Apply a finished background sync on the UI side (called from loop()).
static void applySyncResult() {
  // Articles marked read on-device while the sync ran are queued in
  // pending.txt — hide them from the fresh list so they don't pop back.
  std::vector<int> pend = getPendingReads();
  std::vector<FeedItem> fresh;
  for (const FeedItem& it : gSyncFeed) {
    bool hide = false;
    for (int id : pend)
      if (id == it.id) { hide = true; break; }
    if (!hide) fresh.push_back(it);
  }
  feed = fresh;
  saveFeed(feed);
  gSyncFeed.clear();
  // compact header status: time-only (drop the date) so it fits the right zone
  // beside the centered battery readout.
  String hm = gSyncNowStr;
  int sp = hm.lastIndexOf(' ');
  if (sp >= 0) hm = hm.substring(sp + 1);
  gSyncStatus = "更新 " + (hm.length() ? hm : String("成功"));
  if (gSyncMissing > 0) gSyncStatus += " 缺" + String(gSyncMissing);
  saveSyncStatus(gSyncStatus);
  if (gSyncNowStr.length() >= 5)
    statsRollover(gSyncNowStr.substring(0, 5));  // "MM-DD" — reset "today"
  if (screen == SCREEN_LIST) drawList();
  // in the reader: nothing to repaint now — the list redraws on return
}

static void openArticle(int idx) {
  if (idx < 0 || idx >= (int)feed.size()) return;
  curArticleId = feed[idx].id;
  curTitle = feed[idx].title;
  curUrl = feed[idx].url;
  gCurWordCount = feed[idx].wordCount;

  drawMessage("打开中…", true);  // instant feedback (fast e-ink refresh)

  String text;
  if (!hasArticle(curArticleId) && gSyncState == SYNC_RUNNING) {
    // the background sync is probably downloading this body right now —
    // wait for it instead of opening a second connection. Tap to cancel.
    drawMessage("同步中,正在获取文章…", true);
    uint32_t start = millis();
    while (gSyncState == SYNC_RUNNING && !hasArticle(curArticleId) &&
           millis() - start < 30000) {
      M5.update();
      if (M5.Touch.getDetail().wasPressed()) {
        drawList();
        return;
      }
      delay(100);
    }
  }
  if (hasArticle(curArticleId)) {
    loadArticle(curArticleId, text);  // offline, instant
  } else {
    // not cached yet — fetch on demand. One short Wi-Fi attempt only: this
    // path runs in the UI loop, and the old 4×8s retry ladder froze the
    // screen on "加载文章…" for half a minute when offline.
    drawMessage("加载文章…");
    if (!wifiConnect(8000, 1) || !apiGetArticleText(curArticleId, text)) {
      wifiOff();
      drawMessage("文章未缓存且无网络");
      delay(1500);
      drawList();
      return;
    }
    saveArticle(curArticleId, text);
    wifiOff();
  }
  Serial.printf("[article] id=%d, %d bytes\n", curArticleId,
                (int)text.length());
  layoutArticle(text);
  page = loadProgress(curArticleId);  // resume where we left off
  if (page >= totalPages) page = totalPages - 1;
  if (page < 0) page = 0;
  Serial.printf("[article] %d lines, %d pages, resume p%d\n",
                (int)gLines.size(), totalPages, page);
  drawReader();
  gReaderEnterMs = millis();  // start counting reading time
}

static void finishArticle() {
  accrueReadingTime();
  // a marked-read article counts toward words read
  gStats.todayWords += gCurWordCount;
  gStats.totalWords += gCurWordCount;
  saveStats(gStats);
  // Mark read offline (instant) and queue the server update for the next
  // sync — avoids a slow Wi-Fi reconnect just to flip one flag.
  addPendingRead(curArticleId);
  Serial.printf("[read] queued %d for next sync\n", curArticleId);
  removeArticle(curArticleId);  // free the cache + progress
  for (size_t i = 0; i < feed.size(); i++) {
    if (feed[i].id == curArticleId) {
      feed.erase(feed.begin() + i);
      break;
    }
  }
  saveFeed(feed);
  drawList();
}

// ---------- input ----------

static void onListTap(int x, int y) {
  // top-right corner = the ↻ refresh icon (generous hit area for e-ink touch)
  if (y < LIST_TOP - 22 && x > SW / 2) {
    syncNow();
    return;
  }
  if (feed.empty()) {
    syncNow();
    return;
  }
  // footer = pagination: left third -> prev page, right third -> next page
  if (y >= SH - FOOTER_H) {
    int pages = ((int)feed.size() + PAGE_SIZE - 1) / PAGE_SIZE;
    if (x < SW / 3 && gListPage > 0) {
      gListPage--;
      drawList();
    } else if (x > SW * 2 / 3 && gListPage < pages - 1) {
      gListPage++;
      drawList();
    }
    return;
  }
  if (y < LIST_TOP) return;
  int row = (y - LIST_TOP) / LIST_ROW_H;
  if (row >= 0 && row < listRows) openArticle(gListPage * PAGE_SIZE + row);
}

static void readerPrev() {
  if (page > 0) {
    page--;
    saveProgress(curArticleId, page);
    drawReader();
  }
}

static void readerNext() {
  if (page + 1 < totalPages) {
    page++;
    saveProgress(curArticleId, page);
    drawReader();
  } else {
    finishArticle();  // past the end -> mark read, back to list
  }
}

static void onReaderTap(int x, int y) {
  if (y < READER_HEADER_H) {
    if (x > SW / 2) {
      finishArticle();  // header right: mark read + back to list
    } else {
      accrueReadingTime();
      drawList();  // header left: back to list
    }
    return;
  }
  // last page: the bottom-right footer corner is the share button (a bit of
  // extra height above the footer line for a comfortable e-ink hit area)
  if (page + 1 >= totalPages && curUrl.length() && x > SW * 2 / 3 &&
      y >= SH - 90) {
    drawQrShare();
    return;
  }
  if (x < SW / 3) readerPrev();
  else readerNext();
}

// ---------- sleep ----------

static void goToSleep() {
  Serial.println("[sleep] cover + deep sleep");
  accrueReadingTime();  // count time if we dozed off while reading
  wifiOff();  // radio is normally already off; safety
  drawSleepCover();  // always shows a standby screen, then zero-power hold
  M5.Power.deepSleep();
}

// Flip-to-sleep (FAT-705): place the device face-down and it locks right away
// instead of waiting out the inactivity timer. Polls the BMI270 at ~4Hz; the
// posture must hold ~1.2s so a quick re-grab doesn't trigger it.
// (Wake stays on the side key: GT911/IMU interrupts aren't on RTC-wakeup-capable
// pins, so deep sleep can only be left via the hardware key.)
static void checkFlipSleep() {
  static uint32_t lastPoll = 0;
  static uint32_t faceDownSince = 0;
  if (millis() - lastPoll < 250) return;
  lastPoll = millis();

  float ax, ay, az;
  if (!M5.Imu.getAccel(&ax, &ay, &az)) return;

  // measured on-device: lying flat FACE-UP reads az ≈ -1g, so face-down is
  // az ≈ +1g. Roughly flat = little gravity on X/Y.
  bool faceDown = az > 0.75f && fabsf(ax) < 0.45f && fabsf(ay) < 0.45f;

  // low-rate accel trace for tuning thresholds over serial
  static uint32_t lastLog = 0;
  if (millis() - lastLog >= 2000) {
    lastLog = millis();
    Serial.printf("[imu] ax=%.2f ay=%.2f az=%.2f faceDown=%d\n", ax, ay, az,
                  faceDown);
  }

  if (!faceDown) {
    faceDownSince = 0;
    return;
  }
  if (faceDownSince == 0) {
    faceDownSince = millis();
    return;
  }
  if (millis() - faceDownSince >= 1200) goToSleep();
}

// ---------- arduino ----------

void setup() {
  auto cfg = M5.config();
  M5.begin(cfg);

  Serial.begin(115200);
  delay(300);
  Serial.printf("\n[boot] PaperS3 Reader, display %dx%d\n", M5.Display.width(),
                M5.Display.height());

  // portrait (540 x 960). Use 2 instead of 0 if it comes up upside-down.
  M5.Display.setRotation(0);
  SW = M5.Display.width();
  SH = M5.Display.height();

  M5.Display.setEpdMode(epd_mode_t::epd_quality);
  canvas.setColorDepth(8);  // 8-bit grayscale, mapped to the EPD's 16 levels
  canvas.setPsram(true);
  canvas.createSprite(SW, SH);

  cacheInit();

  // Anti-aliased CJK font: the VLW lives in a raw "font" flash partition and
  // is memory-mapped (read directly from flash — zero RAM). Falls back to the
  // bitmap efont if the partition isn't flashed.
  {
    const esp_partition_t* fp = esp_partition_find_first(
        ESP_PARTITION_TYPE_DATA, (esp_partition_subtype_t)0x40, "font");
    if (fp) {
      const void* ptr = nullptr;
      spi_flash_mmap_handle_t h;
      if (esp_partition_mmap(fp, 0, fp->size, SPI_FLASH_MMAP_DATA, &ptr, &h) ==
          ESP_OK) {
        gHasVlw = canvas.loadFont((const uint8_t*)ptr);
      }
    }
    Serial.printf("[font] vlw %s\n", gHasVlw ? "loaded(mmap)" : "absent->efont");
  }

  // BMI270 (flip-to-sleep). M5.begin probes it over I2C; just report.
  Serial.printf("[imu] %s\n",
                M5.Imu.isEnabled() ? "enabled (flip-to-sleep on)" : "absent");

  // Boot: show the cached list instantly, then refresh in the background.
  // Reading never waits on the network — the sync is deferred while you're in
  // an article and runs when you return to the list (see loop()).
  loadCachedFeed(feed);
  loadStats(gStats);
  gSyncStatus = loadSyncStatus();  // last sync result, e.g. "● 已更新 06-05 12:07"
  drawList();                      // sets gListEnteredMs
  gNeedSync = true;                // arm cache-first auto-sync
  lastActivity = millis();
}

void loop() {
  M5.update();

  // React on touch-down (wasPressed) for snappy response. wasClicked()
  // needs a clean quick release with little movement, which fingers on
  // e-ink often miss — hence the "hard to tap" feel. Using only the press
  // edge (one event per touch) also avoids the old double-trigger bug.
  auto t = M5.Touch.getDetail();
  if (t.wasPressed()) {
    lastActivity = millis();
    if (screen == SCREEN_LIST) onListTap(t.x, t.y);
    else if (screen == SCREEN_QR) drawReader();  // tap anywhere: back
    else onReaderTap(t.x, t.y);
  }

  // Background sync finished? Apply its result on the UI side.
  if (gSyncState == SYNC_OK) {
    gSyncState = SYNC_IDLE;
    applySyncResult();
  } else if (gSyncState == SYNC_FAIL) {
    gSyncState = SYNC_IDLE;
    gSyncStatus = "同步失败";
    saveSyncStatus(gSyncStatus);
    if (screen == SCREEN_LIST) drawStatusOnly();
  }

  // NOTE: PaperS3's side key is a hardware power/reset key — M5.BtnPWR can't be
  // read in software on this board (PMIC = pmic_adc, no button support). So
  // there is no in-app side-key handling; pressing it resets the device, which
  // boots cache-first and auto-syncs below. In-app actions are touch-only.

  // Cache-first auto-sync: armed at boot, fires once we're settled on the list.
  // If you tapped into an article first, screen != LIST defers it until you
  // return — so reading is never interrupted and the list refreshes on return.
  if (gNeedSync && screen == SCREEN_LIST &&
      millis() - gListEnteredMs >= AUTO_SYNC_GRACE_MS) {
    gNeedSync = false;
    syncNow();
  }

  // flip the device face-down -> lock right away (no countdown)
  checkFlipSleep();

  // inactivity -> deep sleep with the almanac standby cover
  if (SLEEP_AFTER_MINUTES > 0 &&
      millis() - lastActivity > (uint32_t)SLEEP_AFTER_MINUTES * 60000UL) {
    goToSleep();
  }

  delay(20);
}
