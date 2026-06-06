#pragma once
#include <Arduino.h>
#include <vector>
#include "api.h"

// Local offline cache, backed by LittleFS on internal flash (no SD needed).
// Stores the article list, each article's text, per-article reading position,
// and a queue of "mark read" actions made while offline.

bool cacheInit();

// Feed list (the unread queue).
bool loadCachedFeed(std::vector<FeedItem>& out);
void saveFeed(const std::vector<FeedItem>& feed);

// Article bodies.
bool hasArticle(int id);
bool loadArticle(int id, String& out);
void saveArticle(int id, const String& text);
void removeArticle(int id);
// Remove cached articles whose id is NOT in keepIds (read elsewhere -> orphan).
void pruneArticles(const std::vector<int>& keepIds);

// Reading position (page index), per article.
int loadProgress(int id);
void saveProgress(int id, int page);

// Mark-read actions queued while offline, flushed on the next sync.
void addPendingRead(int id);
std::vector<int> getPendingReads();
void clearPendingReads();

// Today's almanac JSON (for the sleep cover).
void saveAlmanac(const String& jsonText);
bool loadAlmanac(String& out);

// Last sync-status line (persists across reboot so the list shows it before
// the next sync finishes).
void saveSyncStatus(const String& s);
String loadSyncStatus();

// Reading statistics (device-local).
struct ReadingStats {
  String date;            // "MM-DD" of the current day (from last sync)
  uint32_t todaySec = 0;
  uint32_t totalSec = 0;
  uint32_t todayWords = 0;
  uint32_t totalWords = 0;
};
bool loadStats(ReadingStats& s);
void saveStats(const ReadingStats& s);
