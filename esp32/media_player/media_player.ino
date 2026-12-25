#include <WiFi.h>
#include <WiFiClient.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <Preferences.h>
#include <WebServer.h>
#include <SPI.h>
#include <Adafruit_GFX.h>
#include <Adafruit_ST7735.h>
#include <TJpg_Decoder.h>
#include <ArduinoJson.h>

#include "secrets.h"

// ST7735S 1.8" 128x160 SPI wiring (VSPI: SCK=18, MOSI=23)
#define TFT_CS   5
#define TFT_DC   16
#define TFT_RST  4
#define TFT_BL   21

#define MAX_FRAME_BYTES 45000
#define MAX_MEDIA_ITEMS 40
#define VIDEO_FPS       5  // 5 fps
#define FRAME_DELAY_MS  (1000 / VIDEO_FPS)

// Access point (hotspot) credentials — phone connects here first when no
// working WiFi is configured.
#define AP_SSID  "ESP32-Setup"
#define AP_PASS  "birthday123"

// NVS namespace + keys for persisted WiFi credentials
#define NVS_NAMESPACE "wifi"
#define NVS_KEY_SSID  "ssid"
#define NVS_KEY_PASS  "pass"

// NVS key for the selected photo public ID (user can pick one in config UI)
#define NVS_KEY_PHOTO "photo"

Adafruit_ST7735 tft = Adafruit_ST7735(TFT_CS, TFT_DC, TFT_RST);

struct MediaItem {
  String id;
  String type;   // "photo" or "video"
  String title;
  float duration; // videos only, seconds
};

MediaItem mediaList[MAX_MEDIA_ITEMS];
int mediaCount = 0;
int currentIndex = 0;
int urlIndex = 0;  // 0 = primary (Netlify), 1 = fallback (local)

uint8_t frameBuffer[MAX_FRAME_BYTES];

Preferences prefs;
WebServer server(80);

// Resolved WiFi credentials (NVS takes precedence over secrets.h)
String effectiveSsid;
String effectivePass;

// System state
enum class SystemMode { SETUP_AP, MEDIA_STA };
SystemMode sysMode = SystemMode::SETUP_AP;

bool pendingStaConnect = false;   // set by /wifi-config handler
bool staConnected = false;        // true once STA is up
String selectedPhotoId;           // user-picked photo to display (from NVS)
bool pendingPhotoChange = false;  // set by /api/device/set-photo handler
bool selectedPhotoShown = false;  // true once selectedPhotoId is rendered
bool selectedPhotoTriedRefresh = false;
unsigned long lastMediaRetryMs = 0;

void waitWithServer(unsigned long ms) {
  unsigned long start = millis();
  while (millis() - start < ms) {
    server.handleClient();
    if (pendingStaConnect || pendingPhotoChange) return;
    delay(15);
  }
}

// ---------- TFT helpers ----------

void showStatus(const String &title, const String &detail,
                uint16_t accentColor = ST77XX_CYAN) {
  tft.fillScreen(ST77XX_BLACK);
  tft.setTextWrap(true);
  tft.setTextSize(1);
  tft.setTextColor(accentColor);
  tft.setCursor(4, 4);
  tft.println(title);
  tft.setTextColor(ST77XX_WHITE);
  tft.setCursor(4, 24);
  tft.println(detail);
  tft.setCursor(4, tft.height() - 12);
  tft.setTextColor(0x4208); // dark grey in RGB565
  tft.setTextSize(1);
  tft.print("WiFi: ");
  tft.print(WiFi.localIP());
}

// ---------- JPEG decoder callback ----------

bool tftOutput(int16_t x, int16_t y, uint16_t w, uint16_t h, uint16_t *bitmap) {
  if (y >= tft.height()) return false;
  tft.startWrite();
  tft.setAddrWindow(x, y, w, h);
  tft.writePixels(bitmap, (uint32_t)w * h, true);
  tft.endWrite();
  return true;
}

String urlencode(const String &str) {
  String encoded = "";
  char c;
  char buf[4];
  for (int i = 0; i < str.length(); i++) {
    c = str.charAt(i);
    if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
      encoded += c;
    } else if (c == ' ') {
      encoded += "%20";
    } else {
      snprintf(buf, sizeof(buf), "%%%02X", (unsigned char)c);
      encoded += buf;
    }
  }
  return encoded;
}

// Encodes each path segment while preserving literal '/' separators for
// Cloudinary folder paths like "scrapbook/abc123".
String encodeCloudinaryPath(const String &str) {
  String encoded = "";
  char c;
  char buf[4];
  for (int i = 0; i < str.length(); i++) {
    c = str.charAt(i);
    if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~' || c == '/') {
      encoded += c;
    } else if (c == ' ') {
      encoded += "%20";
    } else {
      snprintf(buf, sizeof(buf), "%%%02X", (unsigned char)c);
      encoded += buf;
    }
  }
  return encoded;
}

// ---------- Persisted WiFi credentials ----------

bool loadWifiCredentials() {
  if (!prefs.begin(NVS_NAMESPACE, false)) {
    Serial.println("Failed to open NVS namespace");
    return false;
  }
  String ssid = prefs.getString(NVS_KEY_SSID, "");
  String pass = prefs.getString(NVS_KEY_PASS, "");
  prefs.end();

  if (ssid.length() > 0) {
    effectiveSsid = ssid;
    effectivePass = pass;
    Serial.printf("Loaded WiFi creds from NVS: ssid=%s\n", ssid.c_str());
    return true;
  }

  effectiveSsid = WIFI_SSID;
  effectivePass = WIFI_PASS;
  Serial.println("No NVS creds; using secrets.h fallback");
  return false;
}

bool saveWifiCredentials(const String &ssid, const String &pass) {
  if (!prefs.begin(NVS_NAMESPACE, false)) {
    Serial.println("Failed to open NVS for write");
    return false;
  }
  prefs.putString(NVS_KEY_SSID, ssid);
  prefs.putString(NVS_KEY_PASS, pass);
  prefs.end();
  effectiveSsid = ssid;
  effectivePass = pass;
  Serial.printf("Saved WiFi creds to NVS: ssid=%s\n", ssid.c_str());
  return true;
}

String loadSelectedPhoto() {
  if (!prefs.begin(NVS_NAMESPACE, true)) {
    Serial.println("Failed to open NVS for read");
    return "";
  }
  String id = prefs.getString(NVS_KEY_PHOTO, "");
  prefs.end();
  if (id.length() > 0) {
    Serial.printf("Loaded selected photo from NVS: %s\n", id.c_str());
  }
  return id;
}

bool saveSelectedPhoto(const String &id) {
  if (!prefs.begin(NVS_NAMESPACE, false)) {
    Serial.println("Failed to open NVS for write");
    return false;
  }
  prefs.putString(NVS_KEY_PHOTO, id);
  prefs.end();
  selectedPhotoId = id;
  Serial.printf("Saved selected photo to NVS: %s\n", id.c_str());
  return true;
}

bool clearSelectedPhoto() {
  if (!prefs.begin(NVS_NAMESPACE, false)) {
    Serial.println("Failed to open NVS for write");
    return false;
  }
  prefs.remove(NVS_KEY_PHOTO);
  prefs.end();
  selectedPhotoId = "";
  Serial.println("Cleared selected photo from NVS");
  return true;
}

// ---------- WiFi scan ----------

String jsonEscape(String s) {
  String out = "";
  for (size_t i = 0; i < s.length(); i++) {
    char c = s.charAt(i);
    switch (c) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\b': out += "\\b"; break;
      case '\f': out += "\\f"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      default:
        if ((uint8_t)c < 0x20) {
          char buf[8];
          snprintf(buf, sizeof(buf), "\\u%04x", c);
          out += buf;
        } else {
          out += c;
        }
        break;
    }
  }
  return out;
}

String scanNetworksJson() {
  int n = WiFi.scanNetworks();
  String json = "{\"networks\":[";
  for (int i = 0; i < n; i++) {
    if (i > 0) json += ",";
    String ssidRaw = WiFi.SSID(i);
    ssidRaw.trim();
    String ssid = jsonEscape(ssidRaw);
    int32_t rssi = WiFi.RSSI(i);
    json += "{\"ssid\":\"" + ssid + "\",\"rssi\":" + String(rssi) + "}";
  }
  json += "]}";
  return json;
}

// ---------- STA connection helper ----------

// Attempts to connect to the given SSID/password in STA mode.
// Returns true once connected (or false after maxRetries).
bool tryConnectSta(const String &ssid, const String &pass, int maxRetries) {
  WiFi.disconnect(true);
  delay(100);
  WiFi.mode(WIFI_STA);
  WiFi.begin(ssid.c_str(), pass.c_str());
  Serial.printf("Connecting to STA ssid=%s ...\n", ssid.c_str());
  for (int i = 0; i < maxRetries; i++) {
    if (WiFi.status() == WL_CONNECTED) {
      Serial.println("STA connected");
      staConnected = true;
      Serial.printf("STA IP: %s\n", WiFi.localIP().toString().c_str());
      return true;
    }
    delay(500);
    Serial.print(".");
  }
  Serial.println();
  Serial.println("STA connect failed");
  staConnected = false;
  return false;
}

// ---------- AP mode (hotspot) ----------

void startApMode() {
  WiFi.mode(WIFI_AP);
  WiFi.softAP(AP_SSID, AP_PASS);
  sysMode = SystemMode::SETUP_AP;
  Serial.printf("AP mode started: SSID=%s IP=%s\n", AP_SSID,
                WiFi.softAPIP().toString().c_str());
  showStatus("WiFi Setup", "Connect phone to: " + String(AP_SSID), ST77XX_YELLOW);
  delay(2000);
  showStatus("WiFi Setup", "Open: " + WiFi.softAPIP().toString() + "/wifi-config",
             ST77XX_YELLOW);
}

// ---------- HTTP helpers (plain client for http://, TLS for https://) ----------

static WiFiClient sharedClient;

class BufferStream : public Stream {
 public:
  BufferStream(uint8_t *b, size_t cap) : buf(b), cap(cap), pos(0) {}
  size_t write(uint8_t c) override {
    if (pos < cap) buf[pos++] = c;
    return 1;
  }
  size_t write(const uint8_t *d, size_t n) override {
    size_t space = cap - pos;
    size_t toCopy = n < space ? n : space;
    if (toCopy) {
      memcpy(buf + pos, d, toCopy);
      pos += toCopy;
    }
    return toCopy;
  }
  int available() override { return 0; }
  int read() override { return -1; }
  int peek() override { return -1; }
  void flush() override {}
  size_t size() const { return pos; }
  bool overflowed() const { return pos >= cap; }

 private:
  uint8_t *buf;
  size_t cap;
  size_t pos;
};

bool fetchToBuffer(const String &url, uint8_t *buf, size_t bufSize,
                   size_t &outLen) {
  WiFiClientSecure secureClient;
  HTTPClient http;
  http.setTimeout(15000);
  http.setReuse(false);
  http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);

  bool begun;
  if (url.startsWith("https://")) {
    secureClient.setInsecure();
    begun = http.begin(secureClient, url);
  } else {
    sharedClient.stop();
    begun = http.begin(sharedClient, url);
  }
  if (!begun) {
    Serial.println("fetch: begin() failed");
    return false;
  }

  http.addHeader("Authorization", String("Bearer ") + DEVICE_TOKEN);
  int code = http.GET();
  if (code != 200) {
    Serial.printf("fetch: GET returned %d (%s)\n", code,
                  http.errorToString(code).c_str());
    http.end();
    sharedClient.stop();
    if (!url.startsWith("https://")) {
      delay(300);
      sharedClient.stop();
      if (http.begin(sharedClient, url)) {
        http.addHeader("Authorization", String("Bearer ") + DEVICE_TOKEN);
        code = http.GET();
      }
      if (code != 200) {
        Serial.printf("fetch: retry failed %d\n", code);
        http.end();
        sharedClient.stop();
        return false;
      }
    } else {
      return false;
    }
  }

  int len = http.getSize();
  if (len > 0 && (size_t)len > bufSize) {
    Serial.printf("fetch: too big len=%d (max %u)\n", len, (unsigned)bufSize);
    http.end();
    sharedClient.stop();
    return false;
  }

  BufferStream sink(buf, bufSize);
  int written = http.writeToStream(&sink);
  http.end();

  if (written < 0 || sink.size() == 0 || sink.overflowed()) {
    Serial.printf("fetch: stream failed written=%d size=%u\n", written,
                  (unsigned)sink.size());
    sharedClient.stop();
    return false;
  }
  outLen = sink.size();
  Serial.printf("fetch: got %u bytes\n", (unsigned)outLen);
  return true;
}

// Persistent TLS client for Cloudinary keep-alive (avoids a ~1-2.5s TLS
// handshake on every single photo/video frame).
static WiFiClientSecure cloudSecureClient;
static HTTPClient cloudHttp;
static bool cloudTlsInitialized = false;

static String getCloudinaryThumbnailBase() {
  String base = String(CLOUDINARY_BASE);
  base.replace("q_85", "q_80");
  return base;
}

// Same as fetchToBuffer but without the Authorization header — for fetching
// directly from public Cloudinary URLs with TLS keep-alive reuse.
bool fetchToBufferNoAuth(const String &url, uint8_t *buf, size_t bufSize,
                         size_t &outLen) {
  const bool isHttps = url.startsWith("https://");
  if (isHttps && !cloudTlsInitialized) {
    cloudSecureClient.setInsecure();
    cloudTlsInitialized = true;
  }

  for (int attempt = 0; attempt < 2; attempt++) {
    HTTPClient localHttp;
    HTTPClient &http = isHttps ? cloudHttp : localHttp;
    http.setTimeout(6000);
    http.setReuse(isHttps);
    http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);

    bool begun;
    if (isHttps) {
      begun = http.begin(cloudSecureClient, url);
    } else {
      sharedClient.stop();
      begun = http.begin(sharedClient, url);
    }
    if (!begun) {
      Serial.println("fetch-noauth: begin() failed");
      if (isHttps) {
        http.setReuse(false);
        http.end();
        cloudSecureClient.stop();
      } else {
        http.end();
        sharedClient.stop();
      }
      if (attempt == 0) { delay(150); continue; }
      return false;
    }

    int code = http.GET();
    if (code != 200) {
      Serial.printf("fetch-noauth: GET returned %d (%s)\n", code,
                    http.errorToString(code).c_str());
      if (isHttps) {
        http.setReuse(false);
        http.end();
        cloudSecureClient.stop();
      } else {
        http.end();
        sharedClient.stop();
      }
      if (attempt == 0) { delay(150); continue; }
      return false;
    }

    BufferStream sink(buf, bufSize);
    int written = http.writeToStream(&sink);
    http.end();

    if (written >= 0 && sink.size() > 0 && !sink.overflowed()) {
      outLen = sink.size();
      Serial.printf("fetch-noauth: got %u bytes\n", (unsigned)outLen);
      return true;
    }

    Serial.printf("fetch-noauth: stream failed written=%d size=%u (attempt %d)\n",
                  written, (unsigned)sink.size(), attempt + 1);
    if (isHttps) {
      cloudHttp.setReuse(false);
      cloudHttp.end();
      cloudSecureClient.stop();
    } else {
      sharedClient.stop();
    }
    if (attempt == 0) { delay(150); continue; }
    return false;
  }
  return false;
}

bool fetchJson(const String &url, String &out) {
  WiFiClientSecure secureClient;
  HTTPClient http;
  http.setTimeout(15000);
  http.setReuse(false);
  http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);

  bool begun;
  if (url.startsWith("https://")) {
    secureClient.setInsecure();
    begun = http.begin(secureClient, url);
  } else {
    sharedClient.stop();
    begun = http.begin(sharedClient, url);
  }
  if (!begun) {
    Serial.println("http.begin() failed");
    return false;
  }
  Serial.println("http.begin() ok, sending GET...");
  http.addHeader("Authorization", String("Bearer ") + DEVICE_TOKEN);
  int code = http.GET();
  Serial.printf("GET returned: %d\n", code);
  if (code != 200) {
    Serial.printf("HTTP error: %s\n", http.errorToString(code).c_str());
    http.end();
    sharedClient.stop();
    return false;
  }
  out = http.getString();
  http.end();
  Serial.printf("Response length: %d\n", out.length());
  return out.length() > 0;
}

// ---------- Web server handlers ----------

void handleRoot() {
  server.sendHeader("Access-Control-Allow-Origin", "*");
  String html = FPSTR(R"rawliteral(
<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="UTF-8">
<meta name="viewport" content="width=device-width, initial-scale=1.0">
<title>ESP32 WiFi Setup</title>
<style>
  * { box-sizing: border-box; margin: 0; padding: 0; }
  body { font-family: -apple-system, BlinkMacSystemFont, "Segoe UI", Roboto, sans-serif; background: #0f172a; color: #e2e8f0; padding: 16px; min-height: 100vh; }
  h1 { font-size: 20px; margin: 0 0 16px 0; font-weight: 600; }
  .card { background: #1e293b; border-radius: 10px; padding: 20px; margin-bottom: 16px; box-shadow: 0 4px 6px rgba(0,0,0,0.1); }
  .card p { font-size: 13px; opacity: 0.7; margin-bottom: 8px; }
  .card p:last-child { margin-bottom: 0; }
  .ip-badge { display: inline-block; background: #334155; padding: 4px 10px; border-radius: 4px; font-family: monospace; font-size: 14px; margin-top: 6px; }
  button { width: 100%; padding: 14px; background: #3b82f6; color: #fff; border: none; border-radius: 8px; font-size: 16px; font-weight: 600; cursor: pointer; margin-top: 12px; }
  button:disabled { background: #64748b; cursor: not-allowed; opacity: 0.7; }
  button.secondary { background: #475569; margin-top: 8px; }
  .input-group { margin-bottom: 14px; }
  .input-group label { display: block; font-size: 13px; opacity: 0.8; margin-bottom: 6px; font-weight: 500; }
  .input-group input { width: 100%; padding: 12px; background: #0f172a; border: 1px solid #475569; border-radius: 6px; color: #e2e8f0; font-size: 16px; box-sizing: border-box; }
  .network-list { margin-top: 12px; }
  .network { display: flex; align-items: center; justify-content: space-between; padding: 12px 14px; background: #334155; border: 1px solid #475569; border-radius: 8px; margin-bottom: 8px; cursor: pointer; transition: all 0.2s; }
  .network:hover { border-color: #64748b; }
  .network.selected { border-color: #3b82f6; background: #1e40af; }
  .network-info { flex: 1; }
  .network-ssid { font-size: 15px; font-weight: 500; display: block; }
  .network-rssi { font-size: 11px; opacity: 0.6; margin-top: 2px; }
  .network-bar { width: 60px; display: flex; gap: 2px; }
  .bar { width: 6px; height: 8px; background: #475569; border-radius: 2px; }
  .bar.filled { background: #22d3ee; }
  .photo-item { padding: 10px; background: #334155; border: 2px solid #475569; border-radius: 8px; cursor: pointer; transition: all 0.2s; display: flex; flex-direction: column; align-items: center; }
  .photo-item:hover { border-color: #64748b; }
  .photo-item.selected { border-color: #3b82f6; background: #1e40af; }
  .photo-thumb { width: 60px; height: 75px; object-fit: cover; border-radius: 6px; margin-bottom: 4px; background: #1e293b; display: block; }
  .photo-title { font-size: 11px; opacity: 0.8; text-align: center; }
  .msg { margin-top: 16px; padding: 14px; border-radius: 8px; font-size: 14px; font-weight: 500; display: none; }
  .msg.success { background: #166534; color: #fff; border: 1px solid #16a34a; }
  .msg.error { background: #7f1d1d; color: #fff; border: 1px solid #dc2626; }
  .spinner { display: none; width: 16px; height: 16px; border: 2px solid #475569; border-top: 2px solid #3b82f6; border-radius: 50%; animation: spin 1s linear infinite; margin: 0 auto 8px; }
  @keyframes spin { to { transform: rotate(360deg); } }
</style>
</head>
<body>
  <h1>ESP32 WiFi Setup</h1>

  <div class="card">
    <p>Device IP</p>
    <span class="ip-badge" id="deviceIp">192.168.4.1</span>
  </div>

  <div class="card">
    <button id="scanBtn" type="button" onclick="scanNetworks()">&#8635; Scan for Networks</button>
    <div id="scanStatus" style="font-size:13px; opacity:0.7; margin-top:8px;"></div>
    <div class="network-list" id="networkList"></div>
  </div>

  <form id="wifiForm" class="card">
    <div class="input-group">
      <label for="ssid">Network Name (SSID)</label>
      <input type="text" id="ssid" name="ssid" placeholder="Select or type SSID" autocomplete="off">
    </div>
    <div class="input-group">
      <label for="pass">Password</label>
      <input type="password" id="pass" name="pass" placeholder="WiFi password" autocomplete="off">
    </div>
    <button type="submit">Save &amp; Reboot Device</button>
    <button type="button" class="secondary" onclick="location.reload()">Cancel</button>
  </form>

  <div id="msg" class="msg"></div>

  <div id="debugInfo" style="margin-top:12px; font-size:11px; opacity:0.5; font-family: monospace;"></div>

  <div class="card">
    <p>Display Photo</p>
    <div id="photoStatus" style="font-size:13px; opacity:0.7; margin-top:8px;"></div>
    <div id="photoList" style="margin-top:8px; display: grid; grid-template-columns: repeat(2, 1fr); gap: 8px;"></div>
    <button id="setPhotoBtn" type="button" onclick="savePhotoSelection()">Set as Display Photo</button>
    <button id="cycleBtn" type="button" class="secondary" onclick="clearPhotoSelection()">Cycle All Media</button>
  </div>

<script>
const scanBtn = document.getElementById('scanBtn');
const scanStatus = document.getElementById('scanStatus');
const networkList = document.getElementById('networkList');
const ssidInput = document.getElementById('ssid');
const wifiForm = document.getElementById('wifiForm');
const msg = document.getElementById('msg');

let selectedSsid = '';
let networks = [];

async function scanNetworks() {
  scanBtn.disabled = true;
  scanBtn.textContent = 'Scanning\u2026';
  scanStatus.textContent = '';
  networkList.innerHTML = '';
  msg.style.display = 'none';
  try {
    const res = await fetch('/wifi-scan', { headers: { Accept: 'application/json' } });
    if (!res.ok) throw new Error('Scan failed: ' + res.status);
    const data = await res.json();
    networks = data.networks || [];
    renderNetworks(networks);
    scanStatus.textContent = networks.length + ' network' + (networks.length !== 1 ? 's found' : ' found');
  } catch (e) {
    scanStatus.textContent = 'Scan failed: ' + e.message;
    showMessage(e.message, 'error');
  } finally {
    scanBtn.disabled = false;
    scanBtn.textContent = '\u21bb Scan Again';
  }
}

function renderNetworks(list) {
  networkList.innerHTML = '';
  if (list.length === 0) {
    networkList.innerHTML = '<div style="padding:12px; font-size:14px; opacity:0.6;">No networks found.</div>';
    return;
  }
  list.forEach(net => {
    const el = document.createElement('button');
    el.type = 'button';
    el.className = 'network' + (net.ssid === selectedSsid ? ' selected' : '');
    el.innerHTML = '<div class="network-info"><span class="network-ssid">' + escapeHtml(net.ssid) + '</span><span class="network-rssi">' + net.rssi + ' dBm</span></div><div class="network-bar">' + bars(net.rssi).map(() => '<div class="bar filled"></div>').join('') + '</div>';
    el.onclick = function(e) {
      e.preventDefault();
      e.stopPropagation();
      selectNetwork(net.ssid, el);
    };
    el.ontouchend = function(e) {
      e.preventDefault();
      e.stopPropagation();
      selectNetwork(net.ssid, el);
    };
    networkList.appendChild(el);
  });
}

function selectNetwork(ssid, el) {
  console.log('Selected network:', ssid);
  selectedSsid = ssid;
  // Persist in localStorage as backup
  try { localStorage.setItem('esp32_ssid', ssid); } catch(e) {}
  if (ssidInput) {
    ssidInput.value = ssid;
    ssidInput.dispatchEvent(new Event('input', { bubbles: true }));
  }
  document.querySelectorAll('.network').forEach(n => n.classList.remove('selected'));
  el.classList.add('selected');
  showMessage('Selected: ' + escapeHtml(ssid), 'success');
  // Update debug info
  const debug = document.getElementById('debugInfo');
  if (debug) debug.textContent = 'Will send SSID: ' + escapeHtml(ssid);
}

function bars(rssi) {
  if (rssi >= -50) return [1,2,3,4];
  if (rssi >= -60) return [1,2,3];
  if (rssi >= -70) return [1,2];
  if (rssi >= -80) return [1];
  return [1];
}

function escapeHtml(s) {
  return s.replace(/&/g,'&amp;').replace(/</g,'&lt;').replace(/>/g,'&gt;');
}

function showMessage(text, type) {
  msg.textContent = text;
  msg.className = 'msg ' + type;
  msg.style.display = 'block';
  setTimeout(() => { msg.style.display = 'none'; }, 5000);
}

wifiForm.addEventListener('submit', async (e) => {
  e.preventDefault();
  const typedSsid = ssidInput.value.trim();
  const ssid = typedSsid || selectedSsid;
  const pass = document.getElementById('pass').value;
  console.log('Submit - typed:', JSON.stringify(typedSsid), 'selected:', JSON.stringify(selectedSsid), 'final:', JSON.stringify(ssid));
  if (!ssid) {
    // Last resort: check localStorage
    try { const ls = localStorage.getItem('esp32_ssid'); if (ls) { console.log('Falling back to localStorage:', ls); ssidInput.value = ls; } } catch(e) {}
    showMessage('Please select or enter a network name.', 'error'); return;
  }
  const btn = wifiForm.querySelector('button[type="submit"]');
  btn.disabled = true;
  btn.textContent = 'Saving\u2026';
  msg.style.display = 'none';
  try {
    const res = await fetch('/wifi-config', {
      method: 'POST',
      headers: { 'Content-Type': 'application/x-www-form-urlencoded', Accept: 'application/json' },
      body: 'ssid=' + encodeURIComponent(ssid) + '&pass=' + encodeURIComponent(pass)
    });
    const data = await res.json();
    if (res.ok && data.ok) {
      showMessage(data.message || 'Saved. Rebooting...', 'success');
      btn.textContent = 'Saved\u2026';
    } else {
      showMessage(data.error || 'Save failed (' + res.status + ')', 'error');
      btn.disabled = false;
      btn.textContent = 'Save & Reboot Device';
    }
  } catch (e) {
    showMessage('Could not reach device: ' + e.message, 'error');
    btn.disabled = false;
    btn.textContent = 'Save & Reboot Device';
  }
});

// Auto-scan on load
// Restore selected SSID from localStorage as backup
try {
  const lsSsid = localStorage.getItem('esp32_ssid');
  if (lsSsid && ssidInput) {
    selectedSsid = lsSsid;
    ssidInput.value = lsSsid;
    document.getElementById('debugInfo').textContent = 'Will send SSID: ' + escapeHtml(lsSsid);
  }
} catch(e) {}
scanNetworks();

// Show actual device IP (works in both AP and STA modes)
const deviceIpEl = document.getElementById('deviceIp');
if (deviceIpEl && location.hostname) deviceIpEl.textContent = location.hostname;

// ---------- Photo gallery ----------
const photoList = document.getElementById('photoList');
let photos = [];
let selectedPhotoIdJs = '';

async function loadPhotos() {
  photoList.innerHTML = '<div style="padding:12px; font-size:13px; opacity:0.6;">Loading photos\u2026</div>';
  try {
    const res = await fetch('/api/device/media', { headers: { Accept: 'application/json' } });
    if (!res.ok) throw new Error('Media list failed: ' + res.status);
    const data = await res.json();
    photos = (data.items || []).filter(p => p.type === 'photo');
    renderPhotos();
    document.getElementById('photoStatus').textContent = photos.length + ' photo' + (photos.length !== 1 ? 's' : '') + ' available';
  } catch (e) {
    document.getElementById('photoStatus').textContent = 'Photo load failed: ' + e.message;
    photoList.innerHTML = '<div style="padding:12px; font-size:13px; color:#dc2626;">Could not load photos. Make sure device has internet access.</div>';
  }
}

const CLOUDINARY_THUMB_BASE = '__CLOUDINARY_BASE__';

function encodeCloudinaryPath(id) {
  return id.split('/').map(encodeURIComponent).join('/');
}

function renderPhotos() {
  photoList.innerHTML = '';
  if (photos.length === 0) {
    photoList.innerHTML = '<div style="padding:12px; font-size:13px; opacity:0.6;">No photos found.</div>';
    return;
  }
  photos.forEach(p => {
    const el = document.createElement('div');
    el.className = 'photo-item' + (p.id === selectedPhotoIdJs ? ' selected' : '');
    const directUrl = CLOUDINARY_THUMB_BASE + '/' + encodeCloudinaryPath(p.id) + '.jpg';
    const proxyUrl = '/api/device/photo?publicId=' + encodeURIComponent(p.id);
    const img = document.createElement('img');
    img.className = 'photo-thumb';
    img.loading = 'lazy';
    img.decoding = 'async';
    img.alt = p.title;
    img.src = directUrl;
    img.onerror = function() {
      img.onerror = null;
      img.src = proxyUrl;
    };
    const title = document.createElement('div');
    title.className = 'photo-title';
    title.textContent = p.title;
    el.appendChild(img);
    el.appendChild(title);
    el.onclick = function(e) {
      e.preventDefault();
      e.stopPropagation();
      selectPhoto(p.id, el);
    };
    el.ontouchend = function(e) {
      e.preventDefault();
      e.stopPropagation();
      selectPhoto(p.id, el);
    };
    photoList.appendChild(el);
  });
}

function selectPhoto(id, el) {
  selectedPhotoIdJs = id;
  document.querySelectorAll('.photo-item').forEach(n => n.classList.remove('selected'));
  el.classList.add('selected');
  showMessage('Selected photo: ' + escapeHtml(id), 'success');
  document.getElementById('photoStatus').textContent = 'Will set: ' + escapeHtml(id);
}

async function savePhotoSelection() {
  const id = selectedPhotoIdJs;
  if (!id) { showMessage('Please select a photo first.', 'error'); return; }
  const btn = document.getElementById('setPhotoBtn');
  btn.disabled = true;
  btn.textContent = 'Saving\u2026';
  try {
    const res = await fetch('/api/device/set-photo', {
      method: 'POST',
      headers: { 'Content-Type': 'application/x-www-form-urlencoded', Accept: 'application/json' },
      body: 'id=' + encodeURIComponent(id)
    });
    const data = await res.json();
    if (res.ok && data.ok) {
      try { localStorage.setItem('esp32_photo', id); } catch(e) {}
      showMessage(data.message || 'Photo saved.', 'success');
    } else {
      showMessage(data.error || 'Save failed (' + res.status + ')', 'error');
    }
  } catch (e) {
    showMessage('Could not save: ' + e.message, 'error');
  } finally {
    btn.disabled = false;
    btn.textContent = 'Set as Display Photo';
  }
}

async function clearPhotoSelection() {
  const btn = document.getElementById('cycleBtn');
  btn.disabled = true;
  try {
    const res = await fetch('/api/device/set-photo', {
      method: 'POST',
      headers: { 'Content-Type': 'application/x-www-form-urlencoded', Accept: 'application/json' },
      body: 'id='
    });
    const data = await res.json();
    if (res.ok && data.ok) {
      selectedPhotoIdJs = '';
      try { localStorage.removeItem('esp32_photo'); } catch(e) {}
      document.querySelectorAll('.photo-item').forEach(n => n.classList.remove('selected'));
      document.getElementById('photoStatus').textContent = 'Cycling all media';
      showMessage('Cycling all media.', 'success');
    } else {
      showMessage(data.error || 'Clear failed (' + res.status + ')', 'error');
    }
  } catch (e) {
    showMessage('Could not clear: ' + e.message, 'error');
  } finally {
    btn.disabled = false;
  }
}

// Restore selected photo from localStorage
try {
  const lsPhoto = localStorage.getItem('esp32_photo');
  if (lsPhoto) {
    selectedPhotoIdJs = lsPhoto;
    document.getElementById('photoStatus').textContent = 'Will set: ' + escapeHtml(lsPhoto);
  }
} catch(e) {}
loadPhotos();
</script>
</body>
</html>
)rawliteral");
  html.replace("__CLOUDINARY_BASE__", getCloudinaryThumbnailBase());
  server.send(200, "text/html", html);
}

void handleWifiScan() {
  server.sendHeader("Access-Control-Allow-Origin", "*");
  server.send(200, "application/json", scanNetworksJson());
}

void handleWifiConfig() {
  server.sendHeader("Access-Control-Allow-Origin", "*");
  if (server.method() != HTTP_POST) {
    server.send(405, "text/plain", "Method not allowed");
    return;
  }

  // Read form-encoded fields directly (ESP32 WebServer parses these natively)
  String ssid = server.arg("ssid");
  String pass = server.arg("pass");
  ssid.trim();
  Serial.printf("wifi-config received: ssid='%s' pass='%s' (args=%d)\n",
                ssid.c_str(), pass.c_str(), server.args());
  for (int i = 0; i < server.args(); i++) {
    Serial.printf("  arg[%d]: '%s' = '%s'\n", i, server.argName(i).c_str(), server.arg(i).c_str());
  }

  if (ssid.length() == 0) {
    server.send(400, "application/json", "{\"error\":\"ssid required\"}");
    return;
  }

  if (!saveWifiCredentials(ssid, pass)) {
    server.send(500, "application/json", "{\"error\":\"failed to save\"}");
    return;
  }

  // Respond first, then attempt STA connection in the main loop.
  pendingStaConnect = true;
  server.send(200, "application/json",
              "{\"ok\":true,\"message\":\"Saved. Connecting...\"}");
}

void handleDeviceMedia() {
  server.sendHeader("Access-Control-Allow-Origin", "*");
  if (server.method() != HTTP_GET) {
    server.send(405, "text/plain", "Method not allowed");
    return;
  }
  String json;
  bool ok = false;
  for (int i = 0; i < 2 && !ok; i++) {
    String base = (i == 0) ? String(LATEST_URL_PRIMARY) : String(LATEST_URL_FALLBACK);
    String url = base + "/api/device/media";
    Serial.printf("device-media: fetching %s\n", url.c_str());
    ok = fetchJson(url, json);
    if (!ok) {
      Serial.printf("device-media: URL %d failed\n", i);
    }
  }
  if (!ok) {
    server.send(502, "application/json", "{\"error\":\"failed to fetch media list\"}");
    return;
  }
  server.send(200, "application/json", json);
}

void handleSetPhoto() {
  server.sendHeader("Access-Control-Allow-Origin", "*");
  if (server.method() != HTTP_POST) {
    server.send(405, "text/plain", "Method not allowed");
    return;
  }
  String id = server.arg("id");
  id.trim();
  Serial.printf("set-photo received: id='%s'\n", id.c_str());
  if (id.length() == 0) {
    // Clear selection and return to cycling mode immediately
    clearSelectedPhoto();
    selectedPhotoShown = false;
    selectedPhotoTriedRefresh = false;
    pendingPhotoChange = true;
    server.send(200, "application/json", "{\"ok\":true,\"message\":\"Photo selection cleared\"}");
    return;
  }
  if (!saveSelectedPhoto(id)) {
    server.send(500, "application/json", "{\"error\":\"failed to save photo selection\"}");
    return;
  }
  selectedPhotoShown = false;
  selectedPhotoTriedRefresh = false;
  pendingPhotoChange = true;
  server.send(200, "application/json", "{\"ok\":true,\"message\":\"Photo selected\"}");
}

void handleDevicePhoto() {
  server.sendHeader("Access-Control-Allow-Origin", "*");
  if (server.method() != HTTP_GET) {
    server.send(405, "text/plain", "Method not allowed");
    return;
  }
  String publicId = server.arg("publicId");
  publicId.trim();
  if (publicId.length() == 0) {
    server.send(400, "text/plain", "Missing publicId");
    return;
  }
  // Fetch directly from Cloudinary (baseline JPEG, q_80) and stream binary bytes
  // fetchToBufferNoAuth() already handles keep-alive and 1 retry on a fresh socket.
  String url = getCloudinaryThumbnailBase() + "/" + encodeCloudinaryPath(publicId) + ".jpg";
  size_t len = 0;
  if (!fetchToBufferNoAuth(url, frameBuffer, MAX_FRAME_BYTES, len)) {
    server.send(502, "text/plain", "Failed to fetch photo");
    return;
  }
  server.setContentLength(len);
  server.send(200, "image/jpeg", "");
  WiFiClient client = server.client();
  size_t written = 0;
  while (written < len && client.connected()) {
    size_t n = client.write(frameBuffer + written, len - written);
    if (n == 0) break;
    written += n;
  }
}

// ---------- Media list ----------

bool loadMediaList() {
  String json;
  bool ok = false;
  for (int i = 0; i < 2 && !ok; i++) {
    urlIndex = i;
    String base = (i == 0) ? String(LATEST_URL_PRIMARY) : String(LATEST_URL_FALLBACK);
    String url = base + "/api/device/media";
    Serial.println(url.c_str());
    showStatus("Loading media...", url);
    ok = fetchJson(url, json);
    if (!ok) {
      Serial.printf("URL %d failed, trying fallback\n", i);
    }
  }
  if (!ok) {
    showStatus("Error", "Failed to fetch media list", ST77XX_RED);
    Serial.println("Failed to fetch media list (both URLs)");
    return false;
  }

  Serial.printf("JSON length: %d\n", json.length());
  Serial.println(json.substring(0, 200).c_str());

  JsonDocument doc;
  DeserializationError err = deserializeJson(doc, json);
  if (err) {
    showStatus("Error", String("JSON parse: ") + err.c_str(), ST77XX_RED);
    Serial.printf("JSON parse error: %s\n", err.c_str());
    return false;
  }

  JsonArray items = doc["items"].as<JsonArray>();
  mediaCount = 0;
  for (JsonObject item : items) {
    if (mediaCount >= MAX_MEDIA_ITEMS) break;
    const char *id = item["id"];
    const char *type = item["type"];
    const char *title = item["title"];
    if (!id || !type) continue;

    mediaList[mediaCount].id = id;
    mediaList[mediaCount].type = type;
    mediaList[mediaCount].title = title ? title : id;
    mediaList[mediaCount].duration = item["duration"] | 0.0f;
    mediaCount++;
  }

  Serial.printf("Parsed %d media items\n", mediaCount);
  return mediaCount > 0;
}

// ---------- Display a photo ----------

bool displayPhoto(const String &publicId) {
  // Fetch directly from Cloudinary — bypasses Netlify function timeouts.
  // Cloudinary serves baseline JPEG for small 128×160 images, which TJpgDec
  // on the ESP32 can decode. No auth header needed for public Cloudinary URLs.
  String url = String(CLOUDINARY_BASE) + "/" + encodeCloudinaryPath(publicId) + ".jpg";

  size_t len = 0;
  bool ok = false;
  for (int i = 0; i < 1; i++) {  // single attempt, Cloudinary is reliable
    ok = fetchToBufferNoAuth(url, frameBuffer, MAX_FRAME_BYTES, len);
    if (!ok) Serial.printf("Photo fetch failed\n");
  }
  if (!ok) {
    Serial.println("Failed to fetch photo from Cloudinary");
    return false;
  }

  Serial.printf("Photo fetched: %d bytes\n", len);
  TJpgDec.setSwapBytes(false);
  uint8_t jres = TJpgDec.drawJpg(0, 0, frameBuffer, len);
  Serial.printf("drawJpg result: %d\n", jres);
  return jres == 0;
}

// ---------- Play a video (frame by frame) ----------

bool playVideo(const String &publicId, float duration) {
  if (duration <= 0) duration = 5.0;
  int frameCount = (int)(duration * VIDEO_FPS);
  if (frameCount < 1) frameCount = 1;
  if (frameCount > 150) frameCount = 150;

  showStatus("Video", mediaList[currentIndex].title + " (" +
               String(frameCount) + " frames)", ST77XX_YELLOW);
  Serial.printf("Playing video: %d frames\n", frameCount);

  TJpgDec.setSwapBytes(false);

  for (int f = 0; f < frameCount; f++) {
    float t = (float)f / VIDEO_FPS;
    // Build Cloudinary video frame URL directly (bypasses Netlify)
    String url = String(CLOUDINARY_VIDEO_BASE);
    // Insert so_<time> transform after "upload/"
    int uploadPos = url.indexOf("upload/");
    if (uploadPos >= 0) {
      url = url.substring(0, uploadPos + 7) + "so_" + String(t, 2) + "," +
            url.substring(uploadPos + 7);
    }
    url += "/" + encodeCloudinaryPath(publicId) + ".jpg";

    size_t len = 0;
    bool frameOk = fetchToBufferNoAuth(url, frameBuffer, MAX_FRAME_BYTES, len);
    if (frameOk) {
      TJpgDec.drawJpg(0, 0, frameBuffer, len);

      tft.setTextSize(1);
      tft.setTextColor(ST77XX_BLACK, ST77XX_WHITE);
      tft.fillRect(0, tft.height() - 10, tft.width(), 10, ST77XX_WHITE);
      tft.setCursor(2, tft.height() - 9);
      tft.print("Frame ");
      tft.print(f + 1);
      tft.print("/");
      tft.print(frameCount);
    } else {
      Serial.printf("Frame %d failed\n", f);
    }

    waitWithServer(FRAME_DELAY_MS);
    if (pendingStaConnect || pendingPhotoChange) return true;
  }

  waitWithServer(1000);
  return true;
}

// ---------- Transition from AP setup to STA media mode ----------

void transitionToStaMedia() {
  Serial.println("Transitioning AP -> STA media mode...");
  WiFi.mode(WIFI_STA);
  if (!tryConnectSta(effectiveSsid, effectivePass, 40)) {
    showStatus("WiFi failed", "Reverting to hotspot", ST77XX_RED);
    delay(2000);
    startApMode();
    return;
  }

  sysMode = SystemMode::MEDIA_STA;
  showStatus("WiFi connected", effectiveSsid, ST77XX_GREEN);
  delay(1500);

  selectedPhotoShown = false;
  selectedPhotoTriedRefresh = false;
  lastMediaRetryMs = millis();

  if (!loadMediaList()) {
    showStatus("No media", "Upload photos to Cloudinary first", ST77XX_RED);
    return;
  }

  Serial.printf("Loaded %d media items\n", mediaCount);
  for (int i = 0; i < mediaCount; i++) {
    Serial.printf("  [%d] %s: %s\n", i, mediaList[i].type.c_str(),
                  mediaList[i].title.c_str());
  }
}

// ---------- Setup / Loop ----------

void setup() {
  Serial.begin(115200);
  delay(500);

  pinMode(TFT_BL, OUTPUT);
  digitalWrite(TFT_BL, HIGH);

  tft.initR(INITR_BLACKTAB);
  tft.setSPISpeed(27000000);
  tft.setRotation(0);
  tft.fillScreen(ST77XX_BLACK);
  TJpgDec.setCallback(tftOutput);

  // TFT self-test: draw a color bar to confirm the screen is working
  tft.fillRect(0, 0, 32, tft.height(), ST77XX_RED);
  tft.fillRect(32, 0, 32, tft.height(), ST77XX_GREEN);
  tft.fillRect(64, 0, 32, tft.height(), ST77XX_BLUE);
  tft.fillRect(96, 0, 32, tft.height(), ST77XX_WHITE);
  delay(1000);
  tft.fillScreen(ST77XX_BLACK);

  // Load WiFi credentials (NVS first, secrets.h fallback)
  loadWifiCredentials();

  // Load selected photo (if user picked one in config UI)
  selectedPhotoId = loadSelectedPhoto();

  // Try STA connection using saved credentials
  showStatus("Connecting WiFi...", effectiveSsid);
  bool staOk = tryConnectSta(effectiveSsid, effectivePass, 20);

  if (staOk) {
    sysMode = SystemMode::MEDIA_STA;
  } else {
    // No working STA connection -> start hotspot for phone config
    startApMode();
  }

  // Web server routes (available in both AP and STA modes)
  server.on("/", HTTP_GET, handleRoot);
  server.on("/wifi-scan", HTTP_GET, handleWifiScan);
  server.on("/wifi-config", HTTP_POST, handleWifiConfig);
  server.on("/api/device/media", HTTP_GET, handleDeviceMedia);
  server.on("/api/device/photo", HTTP_GET, handleDevicePhoto);
  server.on("/api/device/set-photo", HTTP_POST, handleSetPhoto);
  server.begin();
  if (sysMode == SystemMode::SETUP_AP) {
    Serial.printf("Config web server started on AP http://%s/wifi-config\n",
                  WiFi.softAPIP().toString().c_str());
  } else {
    Serial.printf("Config web server started on STA http://%s/wifi-config\n",
                  WiFi.localIP().toString().c_str());
  }

  if (sysMode == SystemMode::MEDIA_STA) {
    showStatus("WiFi connected", effectiveSsid, ST77XX_GREEN);
    delay(1500);
    lastMediaRetryMs = millis();
    if (!loadMediaList()) {
      showStatus("No media", "Retrying in 15s...", ST77XX_RED);
    } else {
      Serial.printf("Loaded %d media items\n", mediaCount);
      for (int i = 0; i < mediaCount; i++) {
        Serial.printf("  [%d] %s: %s\n", i, mediaList[i].type.c_str(),
                      mediaList[i].title.c_str());
      }
    }
  }
}

void loop() {
  server.handleClient();

  // Pending STA connect from /wifi-config (AP mode -> STA media)
  if (pendingStaConnect) {
    pendingStaConnect = false;
    transitionToStaMedia();
  }

  if (sysMode != SystemMode::MEDIA_STA) {
    // In AP setup mode, just service web clients
    delay(10);
    return;
  }

  if (mediaCount == 0) {
    if (millis() - lastMediaRetryMs >= 15000) {
      lastMediaRetryMs = millis();
      loadMediaList();
    }
    delay(20);
    return;
  }

  // If the user picked a specific photo, display it and stay responsive to
  // web config changes (no blocking while(true) loop).
  if (selectedPhotoId.length() > 0) {
    if (!pendingPhotoChange && selectedPhotoShown) {
      delay(50);
      return;
    }

    pendingPhotoChange = false;
    int foundIdx = -1;
    for (int i = 0; i < mediaCount; i++) {
      if (mediaList[i].id == selectedPhotoId) {
        foundIdx = i;
        break;
      }
    }

    if (foundIdx < 0 && !selectedPhotoTriedRefresh) {
      selectedPhotoTriedRefresh = true;
      if (loadMediaList()) {
        for (int i = 0; i < mediaCount; i++) {
          if (mediaList[i].id == selectedPhotoId) {
            foundIdx = i;
            break;
          }
        }
      }
    }

    if (foundIdx >= 0) {
      currentIndex = foundIdx;
      Serial.printf("Displaying selected photo: %s\n", selectedPhotoId.c_str());
      bool ok = mediaList[foundIdx].type == "photo"
                    ? displayPhoto(mediaList[foundIdx].id)
                    : playVideo(mediaList[foundIdx].id, mediaList[foundIdx].duration);
      if (!ok) {
        showStatus("Error", "Failed to load selected photo", ST77XX_RED);
      }
      selectedPhotoShown = true;
      return;
    }

    Serial.printf("Selected photo %s not found in media list, cycling all\n",
                  selectedPhotoId.c_str());
    selectedPhotoId = "";
    selectedPhotoShown = false;
  }

  pendingPhotoChange = false;
  MediaItem &item = mediaList[currentIndex];
  Serial.printf("Displaying [%d/%d] %s: %s\n", currentIndex + 1, mediaCount,
                item.type.c_str(), item.title.c_str());

  bool ok = false;
  if (item.type == "photo") {
    ok = displayPhoto(item.id);
    if (ok) waitWithServer(4000);
  } else if (item.type == "video") {
    ok = playVideo(item.id, item.duration);
  }

  if (pendingStaConnect || pendingPhotoChange) return;

  if (!ok) {
    showStatus("Error", "Failed to load " + item.title, ST77XX_RED);
    waitWithServer(3000);
  }

  currentIndex = (currentIndex + 1) % mediaCount;

  if (currentIndex == 0) {
    showStatus("Refreshing...", "Checking for new media");
    Serial.println("Refreshing media list...");
    loadMediaList();
  }
}
