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
#include <vector>
#include "api.h"
#include "cache.h"
#include "config.h"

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

// ---- state ----
enum Screen { SCREEN_LIST, SCREEN_READER };
static Screen screen = SCREEN_LIST;

static M5Canvas canvas(&M5.Display);
static int SW = 960, SH = 540;

static std::vector<FeedItem> feed;
static int listRows = 0;  // how many items are actually drawn on the list

static int curArticleId = 0;
static String curTitle;
static std::vector<String> gLines;
static int page = 0, totalPages = 1, linesPerPage = 1;

static uint32_t lastActivity = 0;
static String gSyncStatus;  // shown on the list: last sync result + time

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

static void drawList() {
  screen = SCREEN_LIST;
  canvas.fillSprite(TFT_WHITE);
  canvas.setTextColor(TFT_BLACK, TFT_WHITE);

  // header: title (left) + last sync status (right)
  useFont(UI_PX);
  canvas.setCursor(MARGIN_X, 28);
  canvas.print(String("稍后读  (") + feed.size() + ")");
  if (gSyncStatus.length()) {
    useFont(22);
    canvas.setTextDatum(top_right);
    canvas.drawString(gSyncStatus, SW - MARGIN_X, 34);
    canvas.setTextDatum(top_left);
  }
  canvas.drawFastHLine(MARGIN_X, LIST_TOP - 22, SW - 2 * MARGIN_X, TFT_BLACK);

  if (feed.empty()) {
    canvas.setTextDatum(middle_center);
    canvas.drawString("队列空了，去网页添加文章", SW / 2, SH / 2);
    canvas.setTextDatum(top_left);
    pushCanvas();
    listRows = 0;
    return;
  }

  int maxRows = (SH - LIST_TOP - 20) / LIST_ROW_H;
  listRows = min((int)feed.size(), maxRows);
  int innerW = SW - 2 * MARGIN_X;
  for (int i = 0; i < listRows; i++) {
    const FeedItem& it = feed[i];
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

  // footer: two lines — reading stats (left) + battery / hint (right)
  canvas.drawFastHLine(MARGIN_X, SH - 64, SW - 2 * MARGIN_X, TFT_LIGHTGRAY);
  useFont(20);
  canvas.setTextDatum(bottom_left);
  canvas.drawString(
      "今日 " + fmtDuration(gStats.todaySec) + " · " + fmtWords(gStats.todayWords),
      MARGIN_X, SH - 38);
  canvas.drawString(
      "累计 " + fmtDuration(gStats.totalSec) + " · " + fmtWords(gStats.totalWords),
      MARGIN_X, SH - 10);
  canvas.setTextDatum(bottom_right);
  String bat = batteryText();
  if (bat.length()) canvas.drawString(bat, SW - MARGIN_X, SH - 38);
  canvas.drawString("点按阅读 · 侧键刷新", SW - MARGIN_X, SH - 10);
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
  canvas.drawString(page + 1 >= totalPages ? "标记已读 >" : "下一页 >",
                    SW - MARGIN_X, footY);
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
  if (!hasAlm) {
    canvas.setTextDatum(middle_center);
    useFont(54);
    canvas.drawString("稍后读", SW / 2, SH / 2 - 70);
    useFont(26);
    canvas.drawString("待机中 · 按侧键唤醒", SW / 2, SH / 2);
    String bat = batteryText();
    if (bat.length()) canvas.drawString(bat, SW / 2, SH / 2 + 64);
    canvas.setTextDatum(top_left);
    pushCanvas();
    return;
  }

  const int cx = SW / 2;
  const uint16_t rule = canvas.color888(110, 110, 110);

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

  useFont(24);
  canvas.setTextDatum(bottom_center);
  canvas.drawString("按侧键唤醒", cx, SH - 28);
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
  const int sx = 248, sy = 14, sw = SW - sx, sh = 50;
  canvas.fillRect(sx, sy, sw, sh, TFT_WHITE);
  if (gSyncStatus.length()) {
    useFont(22);
    canvas.setTextColor(TFT_BLACK, TFT_WHITE);
    canvas.setTextDatum(top_right);
    canvas.drawString(gSyncStatus, SW - MARGIN_X, 34);
    canvas.setTextDatum(top_left);
  }
  M5.Display.setEpdMode(epd_mode_t::epd_fastest);
  M5.Display.setClipRect(sx, sy, sw, sh);
  canvas.pushSprite(0, 0);
  M5.Display.clearClipRect();
}

// partialStart=true: we're already on the list, so flip the status to "同步中…"
// with a partial refresh. false: caller already drew the full list (boot).
static void syncNow(bool partialStart = true) {
  if (partialStart) {
    gSyncStatus = "同步中…";
    drawStatusOnly();
  }
  if (!wifiConnect()) {
    Serial.println("[sync] wifi FAILED");
    wifiOff();
    gSyncStatus = "× 同步失败，请重试";
    saveSyncStatus(gSyncStatus);
    drawStatusOnly();  // list unchanged — only the status line needs updating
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
    gSyncStatus = "× 同步失败，请重试";
    saveSyncStatus(gSyncStatus);
    drawStatusOnly();  // list unchanged — only the status line needs updating
    return;
  }
  feed = fresh;
  saveFeed(feed);
  gSyncStatus = "● 已更新 " + (now.length() ? now : String("成功"));
  saveSyncStatus(gSyncStatus);
  if (now.length() >= 5) statsRollover(now.substring(0, 5));  // "MM-DD" — reset "today"
  Serial.printf("[feed] %d articles @ %s\n", (int)feed.size(), now.c_str());

  // 3) prefetch bodies we don't have yet
  std::vector<int> ids;
  for (const FeedItem& it : feed) {
    ids.push_back(it.id);
    if (hasArticle(it.id)) continue;
    String text;
    if (apiGetArticleText(it.id, text)) {
      saveArticle(it.id, text);
      Serial.printf("[sync] cached article %d (%d bytes)\n", it.id,
                    (int)text.length());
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
  drawList();
}

static void openArticle(int idx) {
  if (idx < 0 || idx >= (int)feed.size()) return;
  curArticleId = feed[idx].id;
  curTitle = feed[idx].title;
  gCurWordCount = feed[idx].wordCount;

  drawMessage("打开中…", true);  // instant feedback (fast e-ink refresh)

  String text;
  if (hasArticle(curArticleId)) {
    loadArticle(curArticleId, text);  // offline, instant
  } else {
    // not cached yet — fetch on demand
    drawMessage("加载文章…");
    if (!apiGetArticleText(curArticleId, text)) {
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

static void onListTap(int /*x*/, int y) {
  if (feed.empty()) {
    syncNow();
    return;
  }
  if (y < LIST_TOP) return;
  int idx = (y - LIST_TOP) / LIST_ROW_H;
  if (idx >= 0 && idx < listRows) openArticle(idx);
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
  if (x < SW / 3) readerPrev();
  else readerNext();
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

  // Boot: show the cached list instantly and stay interactive — no auto-sync.
  // Reading shouldn't wait on the network; press the side button to sync.
  loadCachedFeed(feed);
  loadStats(gStats);
  gSyncStatus = loadSyncStatus();  // last sync result, e.g. "● 已更新 06-05 12:07"
  drawList();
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
    else onReaderTap(t.x, t.y);
  }

  // side (power) button: reader -> next page, list -> sync/refresh
  if (M5.BtnPWR.wasClicked()) {
    lastActivity = millis();
    if (screen == SCREEN_READER) readerNext();
    else syncNow();
  }

  // inactivity -> deep sleep. Leave the current page on screen: e-ink holds
  // the image with zero power, so don't waste a refresh on a sleep notice.
  if (SLEEP_AFTER_MINUTES > 0 &&
      millis() - lastActivity > (uint32_t)SLEEP_AFTER_MINUTES * 60000UL) {
    Serial.println("[sleep] cover + deep sleep");
    accrueReadingTime();  // count time if we dozed off while reading
    wifiOff();  // radio is normally already off; safety
    drawSleepCover();  // always shows a standby screen, then zero-power hold
    M5.Power.deepSleep();
  }

  delay(20);
}
