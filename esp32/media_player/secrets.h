#pragma once

// WiFi credentials
#define WIFI_SSID "PLDTHOMEFIBR044a0"
#define WIFI_PASS "PLDTWIFIpb42h!"

// API base URL — use local dev or production
// Local dev (Wi-Fi interface IP; Ethernet 192.168.1.9 is disconnected):
#define LATEST_URL_BASE "http://192.168.1.4:3000"
// Production (uncomment to use deployed site):
// #define LATEST_URL_BASE "https://hbd-maryjoy.netlify.app"

// Device token (must match DEVICE_TOKEN in .env.local / Netlify env)
#define DEVICE_TOKEN "43c6fb5304374a7092ae992493228fb0"
