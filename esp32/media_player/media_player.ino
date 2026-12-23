#include <WiFi.h>
#include <WiFiClient.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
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
#define VIDEO_FPS       5
#define FRAME_DELAY_MS  (1000 / VIDEO_FPS)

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

uint8_t frameBuffer[MAX_FRAME_BYTES];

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
  tft.drawRGBBitmap(x, y, bitmap, w, h);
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

// ---------- HTTP helpers (plain client for http://, TLS for https://) ----------

// Reuse a single plain client across requests to avoid socket exhaustion.
static WiFiClient sharedClient;

// In-memory stream sink so HTTPClient can decode chunked responses.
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
  http.setReuse(false); // server closes idle conns after 5s; avoid stale reuse
  http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);

  bool begun;
  if (url.startsWith("https://")) {
    secureClient.setInsecure(); // replace with setCACert for production
    begun = http.begin(secureClient, url);
  } else {
    sharedClient.stop(); // force a fresh TCP connection each request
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
    // One retry after a brief pause (transient refusals / stale sockets).
    // Only meaningful for plain http — the TLS client is fresh per call.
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

  // writeToStream handles content-length, chunked and close-delimited bodies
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

// ---------- Media list ----------

bool loadMediaList() {
  String json;
  String url = String(LATEST_URL_BASE) + "/api/device/media";
  Serial.println(url.c_str());
  showStatus("Loading media...", url);

  if (!fetchJson(url, json)) {
    showStatus("Error", "Failed to fetch media list", ST77XX_RED);
    Serial.println("Failed to fetch media list");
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
  String url = String(LATEST_URL_BASE) + "/api/device/photo?publicId=" +
               urlencode(publicId);

  size_t len = 0;
  if (!fetchToBuffer(url, frameBuffer, MAX_FRAME_BYTES, len)) {
    Serial.println("Failed to fetch photo");
    return false;
  }

  Serial.printf("Photo fetched: %d bytes\n", len);
  TJpgDec.setSwapBytes(false);
  TJpgDec.drawJpg(0, 0, frameBuffer, len);
  return true;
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
    String url = String(LATEST_URL_BASE) + "/api/device/frame?publicId=" +
                 urlencode(publicId) + "&t=" + String(t, 2);

    size_t len = 0;
    if (fetchToBuffer(url, frameBuffer, MAX_FRAME_BYTES, len)) {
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

    delay(FRAME_DELAY_MS);
  }

  delay(1000);
  return true;
}

// ---------- Setup / Loop ----------

void setup() {
  Serial.begin(115200);
  delay(500);

  pinMode(TFT_BL, OUTPUT);
  digitalWrite(TFT_BL, HIGH);

  tft.initR(INITR_BLACKTAB);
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

  showStatus("Connecting WiFi...", WIFI_SSID);
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
  }
  Serial.println();
  Serial.print("WiFi connected: ");
  Serial.println(WiFi.localIP());

  if (!loadMediaList()) {
    showStatus("No media", "Upload photos to Cloudinary first", ST77XX_RED);
    while (true) delay(1000);
  }

  Serial.printf("Loaded %d media items\n", mediaCount);
  for (int i = 0; i < mediaCount; i++) {
    Serial.printf("  [%d] %s: %s\n", i, mediaList[i].type.c_str(),
                  mediaList[i].title.c_str());
  }
}

void loop() {
  if (mediaCount == 0) {
    delay(5000);
    return;
  }

  MediaItem &item = mediaList[currentIndex];
  Serial.printf("Displaying [%d/%d] %s: %s\n", currentIndex + 1, mediaCount,
                item.type.c_str(), item.title.c_str());

  bool ok = false;
  if (item.type == "photo") {
    ok = displayPhoto(item.id);
    if (ok) delay(4000);
  } else if (item.type == "video") {
    ok = playVideo(item.id, item.duration);
  }

  if (!ok) {
    showStatus("Error", "Failed to load " + item.title, ST77XX_RED);
    delay(3000);
  }

  currentIndex = (currentIndex + 1) % mediaCount;

  if (currentIndex == 0) {
    showStatus("Refreshing...", "Checking for new media");
    Serial.println("Refreshing media list...");
    loadMediaList();
  }
}
