#pragma once
#include <Arduino.h>
#include <vector>

struct FeedItem {
  int id = 0;
  String title;
  String byline;
  int wordCount = 0;
};

// Connect to Wi-Fi (from config.h). Blocks up to timeoutMs. Returns success.
bool wifiConnect(uint32_t timeoutMs = 20000);

// Turn the Wi-Fi radio fully off to save power (offline reading).
void wifiOff();

// GET /api/feed -> fills `out` with unread items, and `nowOut` with the
// server's Beijing time string ("MM-DD HH:MM"). Returns success.
bool apiGetFeed(std::vector<FeedItem>& out, String& nowOut);

// GET /api/articles/:id?format=text -> plain-text body into `out`.
// First line is the title, then a blank line, then the article text.
bool apiGetArticleText(int id, String& out);

// POST /api/articles/:id/read -> mark as read. Returns success.
bool apiMarkRead(int id);

// GET /api/almanac -> today's almanac JSON (raw body) into `out`.
bool apiGetAlmanac(String& out);
