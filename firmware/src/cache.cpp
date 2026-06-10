#include "cache.h"
#include <LittleFS.h>
#include <ArduinoJson.h>

static const char* FEED_PATH = "/feed.json";
static const char* PENDING_PATH = "/pending.txt";

bool cacheInit() {
  return LittleFS.begin(true);  // format on first use if needed
}

static String artPath(int id) { return String("/a") + id + ".txt"; }
static String progPath(int id) { return String("/p") + id + ".txt"; }

// ---- feed ----

bool loadCachedFeed(std::vector<FeedItem>& out) {
  File f = LittleFS.open(FEED_PATH, "r");
  if (!f) return false;
  JsonDocument doc;
  DeserializationError err = deserializeJson(doc, f);
  f.close();
  if (err) return false;
  out.clear();
  for (JsonObject a : doc.as<JsonArray>()) {
    FeedItem it;
    it.id = a["id"] | 0;
    it.title = a["title"] | "";
    it.byline = a["byline"] | "";
    it.url = a["url"] | "";
    it.wordCount = a["wc"] | 0;
    out.push_back(it);
  }
  return true;
}

void saveFeed(const std::vector<FeedItem>& feed) {
  JsonDocument doc;
  JsonArray arr = doc.to<JsonArray>();
  for (const FeedItem& it : feed) {
    JsonObject o = arr.add<JsonObject>();
    o["id"] = it.id;
    o["title"] = it.title;
    o["byline"] = it.byline;
    o["url"] = it.url;
    o["wc"] = it.wordCount;
  }
  File f = LittleFS.open(FEED_PATH, "w");
  if (!f) return;
  serializeJson(doc, f);
  f.close();
}

// ---- article bodies ----

bool hasArticle(int id) { return LittleFS.exists(artPath(id)); }

bool loadArticle(int id, String& out) {
  File f = LittleFS.open(artPath(id), "r");
  if (!f) return false;
  out = "";
  out.reserve(f.size() + 1);
  while (f.available()) out += (char)f.read();
  f.close();
  return true;
}

void saveArticle(int id, const String& text) {
  File f = LittleFS.open(artPath(id), "w");
  if (!f) return;
  f.print(text);
  f.close();
}

void removeArticle(int id) {
  LittleFS.remove(artPath(id));
  LittleFS.remove(progPath(id));
}

void pruneArticles(const std::vector<int>& keepIds) {
  File root = LittleFS.open("/");
  if (!root) return;
  std::vector<int> orphans;
  for (File f = root.openNextFile(); f; f = root.openNextFile()) {
    String name = f.name();
    int slash = name.lastIndexOf('/');
    String base = slash >= 0 ? name.substring(slash + 1) : name;
    if (base.startsWith("a") && base.endsWith(".txt")) {
      int id = base.substring(1, base.length() - 4).toInt();
      bool keep = false;
      for (int k : keepIds)
        if (k == id) { keep = true; break; }
      if (id > 0 && !keep) orphans.push_back(id);
    }
  }
  root.close();
  for (int id : orphans) removeArticle(id);
}

// ---- reading position ----

int loadProgress(int id) {
  File f = LittleFS.open(progPath(id), "r");
  if (!f) return 0;
  int p = f.parseInt();
  f.close();
  return p < 0 ? 0 : p;
}

void saveProgress(int id, int page) {
  File f = LittleFS.open(progPath(id), "w");
  if (!f) return;
  f.print(page);
  f.close();
}

// ---- pending mark-read queue ----

std::vector<int> getPendingReads() {
  std::vector<int> ids;
  File f = LittleFS.open(PENDING_PATH, "r");
  if (!f) return ids;
  while (f.available()) {
    int id = f.parseInt();
    if (id > 0) ids.push_back(id);
  }
  f.close();
  return ids;
}

void addPendingRead(int id) {
  // avoid duplicates
  for (int existing : getPendingReads())
    if (existing == id) return;
  File f = LittleFS.open(PENDING_PATH, "a");
  if (!f) return;
  f.printf("%d\n", id);
  f.close();
}

void clearPendingReads() { LittleFS.remove(PENDING_PATH); }

// ---- almanac ----

static const char* ALMANAC_PATH = "/almanac.json";

void saveAlmanac(const String& jsonText) {
  File f = LittleFS.open(ALMANAC_PATH, "w");
  if (!f) return;
  f.print(jsonText);
  f.close();
}

bool loadAlmanac(String& out) {
  File f = LittleFS.open(ALMANAC_PATH, "r");
  if (!f) return false;
  out = "";
  out.reserve(f.size() + 1);
  while (f.available()) out += (char)f.read();
  f.close();
  return out.length() > 0;
}

// ---- sync status ----

static const char* SYNC_PATH = "/sync.txt";

void saveSyncStatus(const String& s) {
  File f = LittleFS.open(SYNC_PATH, "w");
  if (!f) return;
  f.print(s);
  f.close();
}

String loadSyncStatus() {
  File f = LittleFS.open(SYNC_PATH, "r");
  if (!f) return "";
  String s = "";
  while (f.available()) s += (char)f.read();
  f.close();
  return s;
}

// ---- reading stats ----

static const char* STATS_PATH = "/stats.txt";

void saveStats(const ReadingStats& s) {
  File f = LittleFS.open(STATS_PATH, "w");
  if (!f) return;
  f.printf("%s,%u,%u,%u,%u", s.date.c_str(), s.todaySec, s.totalSec,
           s.todayWords, s.totalWords);
  f.close();
}

bool loadStats(ReadingStats& s) {
  File f = LittleFS.open(STATS_PATH, "r");
  if (!f) return false;
  String l = "";
  while (f.available()) l += (char)f.read();
  f.close();
  // CSV: date,todaySec,totalSec,todayWords,totalWords
  int c1 = l.indexOf(','), c2 = l.indexOf(',', c1 + 1),
      c3 = l.indexOf(',', c2 + 1), c4 = l.indexOf(',', c3 + 1);
  if (c1 < 0 || c4 < 0) return false;
  s.date = l.substring(0, c1);
  s.todaySec = l.substring(c1 + 1, c2).toInt();
  s.totalSec = l.substring(c2 + 1, c3).toInt();
  s.todayWords = l.substring(c3 + 1, c4).toInt();
  s.totalWords = l.substring(c4 + 1).toInt();
  return true;
}
