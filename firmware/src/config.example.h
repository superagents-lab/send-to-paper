// Copy this file to `config.h` and fill in your values.
// config.h is gitignored so your Wi-Fi password / token never get committed.
#pragma once

// --- Wi-Fi ---
#define WIFI_SSID "your-wifi-ssid"
#define WIFI_PASS "your-wifi-password"

// --- Reader service ---
// Your deployed server, no trailing slash.
#define SERVER_BASE "https://your-domain.example.com"
// The READER_TOKEN you set as a Cloudflare secret.
#define READER_TOKEN "your-reader-token"

// --- Behavior ---
// How many minutes of inactivity before deep sleep (0 = never).
#define SLEEP_AFTER_MINUTES 5
