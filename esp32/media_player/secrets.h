#pragma once

// WiFi credentials
#define WIFI_SSID "Wifi"
#define WIFI_PASS "Jhewel23"

// API base URLs — production first, local as fallback
#define LATEST_URL_PRIMARY "https://hbd-maryjoy.netlify.app"
#define LATEST_URL_FALLBACK "http://192.168.1.11:3000"

// Cloudinary (direct fetch for photos/frames, bypasses Netlify function timeouts)
// q_85 (not q_auto) — q_auto delivers progressive JPEG which TJpgDec rejects
#define CLOUDINARY_BASE "https://res.cloudinary.com/tbqsgij4/image/upload/w_128,h_160,c_fill,f_jpg,q_85"
#define CLOUDINARY_VIDEO_BASE "https://res.cloudinary.com/tbqsgij4/video/upload/w_128,h_160,c_fill,f_jpg,q_85"

// Device token (must match DEVICE_TOKEN in .env.local / Netlify env)
#define DEVICE_TOKEN "43c6fb5304374a7092ae992493228fb0"
