# PaperS3 Reader — device firmware

A read-later client for the M5Stack PaperS3. Boots instantly into the cached list → tap an article → paged e-ink reading → mark read. Idle? It deep-sleeps behind a daily almanac standby screen.

- **Framework**: Arduino (ESP32-S3) via PlatformIO
- **Display/touch**: M5Unified + M5GFX (auto-detects the PaperS3 panel + GT911 touch)
- **Font**: anti-aliased VLW CJK font (falls back to the built-in bitmap efont if absent)

## Configuration

```bash
cp src/config.example.h src/config.h   # gitignored
```

`src/config.h`: `WIFI_SSID` / `WIFI_PASS` (your 2.4 GHz network), `SERVER_BASE` (your deployed server, e.g. `https://your-domain.example.com`), `READER_TOKEN` (must match the server's secret), `SLEEP_AFTER_MINUTES` (deep sleep after N idle minutes, 0 = never).

## Build & flash

```bash
pio run                 # build
pio run -t upload       # flash over USB-C
```

> ⚠️ After `SLEEP_AFTER_MINUTES` idle minutes the device deep-sleeps and its USB serial port disappears.
> Before flashing, **single-press the side key to wake it**, or **hold the side key for download mode** (red LED blinks on the back).

## Anti-aliased CJK font (VLW)

Body text uses an anti-aliased VLW font generated from a system font. It lives in a dedicated raw `font` flash partition and is **memory-mapped (zero RAM)**; if the partition is empty the firmware falls back to the built-in bitmap efont. Coverage: ASCII + GB2312 (~6763 CJK chars) + common punctuation.

Regenerate when changing font or size:
```bash
python3 tools/generate_vlw.py          # writes data/font.vlw (34 px, ~6.8 MB)
pio run -t upload                      # flash the app (includes the partition table)
python3 ~/.platformio/packages/tool-esptoolpy/esptool.py \
  --chip esp32s3 --port /dev/cu.usbmodemXXXX --baud 1500000 \
  write_flash 0x410000 data/font.vlw   # flash the font partition
```
Change the font in `tools/generate_vlw.py` (`FONT_PATH`/`PIXEL`); change render sizes via the `*_PX` constants at the top of `src/main.cpp`.

## Usage

**List screen**
- Tap an article → open it (instant "opening…" feedback)
- Tap the ↻ icon (top-right) → sync. Sync runs on a **background task** — the UI stays responsive and you can open articles while it works. A cache-first auto-sync also fires shortly after boot (deferred if you're already reading).
- Header shows battery and the last sync time (partial refresh, no full-screen flash)

**Reader** (header: left "< 列表" back, right "已读 √" mark read)
- Tap left third: previous page | right two-thirds: next page (past the end → mark read)
- On the **last page** the bottom-right corner becomes **QR share**: tap it to show an offline-generated QR code of the original URL; tap anywhere to return
- Reading progress is remembered per article

**Sleep**
- Idle for `SLEEP_AFTER_MINUTES` → deep sleep showing the **daily almanac** (zero-power e-ink hold); single-press the side key to wake
- **Flip to sleep**: place the device face-down (held ~1.2 s) and it locks immediately — no countdown. Wake stays on the side key: neither the touch nor the IMU interrupt is wired to an RTC-wakeup-capable pin, so deep sleep can only be left via the hardware key.

## Hardware / partitions

PaperS3 = ESP32-S3R8 (8 MB octal PSRAM) + 16 MB flash. There's no dedicated board profile in the official platform, so we build against `m5stack-cores3` (same silicon, `qio_opi`) and let `M5.begin()` auto-detect the panel/touch at runtime.

Custom partition table `partitions_papers3.csv`: one 4 MB app + a 7.5 MB raw `font` partition + ~4.4 MB LittleFS (cache/stats).

## Implemented

- Offline-first cache (LittleFS): list / bodies / reading progress; instant boot, offline reading
- Background (non-blocking) sync with per-article retry; failed bodies are reported in the status line and retried next sync
- Wi-Fi off while reading; gentle reconnect (no eraseap, avoids router-side rejection of rapid reconnects); offline read-marks are queued and flushed on the next sync
- Anti-aliased VLW CJK font (flash mmap, zero RAM)
- Reading stats (today/total time + words), progress memory, quick mark-read from any page
- Visible sync status (partial refresh of the header corner only)
- Almanac standby screen (`/api/almanac` cached at sync time)
- Orphan cleanup: cached articles read elsewhere are pruned at sync
- QR share of the original URL, generated fully on-device (vendored [qrcodegen](https://www.nayuki.io/page/qr-code-generator-library))
- Flip-to-sleep via the BMI270 accelerometer

## Known limitations

- TLS uses `setInsecure()` (fine for a personal device; pin a root CA for strict checking)
- Page turns / list redraws are full refreshes (only the status line uses partial refresh)
- Font covers GB2312; rare/traditional characters may be missing (render blank)
- The device clock isn't set from an RTC sync; "today" for stats is defined by the date returned by the latest sync
