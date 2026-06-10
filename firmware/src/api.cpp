#include "api.h"
#include "config.h"

#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>

bool wifiConnect(uint32_t timeoutMs, int maxAttempts) {
  if (WiFi.status() == WL_CONNECTED) return true;

  WiFi.persistent(false);
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(true);  // modem power-save while connected

  // Gentle connect: reuse saved config (no eraseap) — repeatedly tearing the
  // association down and re-authenticating makes some routers reject rapid
  // reconnects (Reason 8 ASSOC_LEAVE). Only soft-disconnect between retries.
  const int attempts = maxAttempts < 1 ? 1 : maxAttempts;
  uint32_t perTry = timeoutMs / attempts;
  if (perTry < 6000) perTry = 6000;
  for (int i = 0; i < attempts; i++) {
    if (i > 0) {
      WiFi.disconnect(false);  // soft — keep config, just retry
      delay(200);
    }
    WiFi.begin(WIFI_SSID, WIFI_PASS);
    uint32_t start = millis();
    while (WiFi.status() != WL_CONNECTED && millis() - start < perTry) {
      delay(150);
    }
    if (WiFi.status() == WL_CONNECTED) return true;
    Serial.printf("[wifi] attempt %d failed\n", i + 1);
  }
  return false;
}

void wifiOff() {
  WiFi.disconnect(false);  // disconnect but KEEP credentials (no eraseap)
  WiFi.mode(WIFI_OFF);     // radio off for low-power reading
}

// Shared TLS client. setInsecure() skips cert validation — fine for a
// personal device; swap in a pinned root CA later if you want strict TLS.
static void beginClient(WiFiClientSecure& client) {
  client.setInsecure();
  client.setTimeout(15000);
}

static String authHeader() {
  return String("Bearer ") + READER_TOKEN;
}

bool apiGetFeed(std::vector<FeedItem>& out, String& nowOut) {
  if (!wifiConnect()) return false;
  WiFiClientSecure client;
  beginClient(client);
  HTTPClient http;
  String url = String(SERVER_BASE) + "/api/feed";
  if (!http.begin(client, url)) return false;
  http.addHeader("authorization", authHeader());

  int code = http.GET();
  if (code != 200) {
    http.end();
    return false;
  }

  // Only parse the fields we need; ignore the rest to bound memory.
  JsonDocument filter;
  filter["now"] = true;
  filter["articles"][0]["id"] = true;
  filter["articles"][0]["title"] = true;
  filter["articles"][0]["byline"] = true;
  filter["articles"][0]["url"] = true;
  filter["articles"][0]["word_count"] = true;

  JsonDocument doc;
  DeserializationError err =
      deserializeJson(doc, http.getStream(), DeserializationOption::Filter(filter));
  http.end();
  if (err) return false;

  nowOut = (const char*)(doc["now"] | "");
  out.clear();
  for (JsonObject a : doc["articles"].as<JsonArray>()) {
    FeedItem item;
    item.id = a["id"] | 0;
    item.title = a["title"] | "";
    item.byline = a["byline"] | "";
    item.url = a["url"] | "";
    item.wordCount = a["word_count"] | 0;
    out.push_back(item);
  }
  return true;
}

bool apiGetArticleText(int id, String& out) {
  if (!wifiConnect()) return false;
  WiFiClientSecure client;
  beginClient(client);
  HTTPClient http;
  String url = String(SERVER_BASE) + "/api/articles/" + id + "?format=text";
  if (!http.begin(client, url)) return false;
  http.addHeader("authorization", authHeader());

  int code = http.GET();
  if (code != 200) {
    http.end();
    return false;
  }

  int len = http.getSize();
  out = "";
  if (len > 0) out.reserve(len + 1);  // large buffers land in PSRAM
  // Read the body in chunks straight into the String.
  WiFiClient* stream = http.getStreamPtr();
  uint8_t buf[1024];
  while (http.connected() && (len > 0 || len == -1)) {
    size_t avail = stream->available();
    if (avail) {
      int n = stream->readBytes(buf, min(avail, sizeof(buf)));
      out.concat((const char*)buf, n);
      if (len > 0) len -= n;
    } else {
      delay(5);
    }
    if (len == 0) break;
  }
  http.end();
  return out.length() > 0;
}

bool apiGetAlmanac(String& out) {
  if (!wifiConnect()) return false;
  WiFiClientSecure client;
  beginClient(client);
  HTTPClient http;
  String url = String(SERVER_BASE) + "/api/almanac";
  if (!http.begin(client, url)) return false;
  http.addHeader("authorization", authHeader());
  int code = http.GET();
  if (code == 200) out = http.getString();
  http.end();
  return code == 200 && out.length() > 0;
}

bool apiMarkRead(int id) {
  if (!wifiConnect()) return false;
  WiFiClientSecure client;
  beginClient(client);
  HTTPClient http;
  String url = String(SERVER_BASE) + "/api/articles/" + id + "/read";
  if (!http.begin(client, url)) return false;
  http.addHeader("authorization", authHeader());
  int code = http.POST("");
  http.end();
  return code == 200;
}
