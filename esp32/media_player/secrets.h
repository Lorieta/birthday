#pragma once

// WiFi credentials
#define WIFI_SSID "Wifi"
#define WIFI_PASS "Jhewel23"

// API base URLs — production first, local as fallback
#define LATEST_URL_PRIMARY "https://hbd-maryjoy.netlify.app"
#define LATEST_URL_FALLBACK "http://192.168.1.4:3000"

// Device token (must match DEVICE_TOKEN in .env.local / Netlify env)
#define DEVICE_TOKEN "43c6fb5304374a7092ae992493228fb0"
