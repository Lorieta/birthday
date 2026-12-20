#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <SPI.h>
#include <Adafruit_GFX.h>
#include <Adafruit_ST7735.h>
#include <TJpg_Decoder.h>

#include "secrets.h"

// ST7735S 1.8" 128x160 SPI wiring (VSPI: SCK=18, MOSI=23)
#define TFT_CS   5
#define TFT_DC   16   // Confirmed working pin for this panel
#define TFT_RST  4
#define TFT_BL   21

#define MAX_PHOTO_BYTES 45000

const unsigned long POLL_INTERVAL_MS = 15000;
const unsigned long DOWNLOAD_TIMEOUT_MS = 15000;

Adafruit_ST7735 tft = Adafruit_ST7735(TFT_CS, TFT_DC, TFT_RST);

String lastEtag = "";
bool hasDisplayedPhoto = false;
uint8_t jpgBuffer[MAX_PHOTO_BYTES];

bool tftOutput(int16_t x, int16_t y, uint16_t w, uint16_t h, uint16_t *bitmap) {
  if (y >= tft.height()) return false;
  tft.drawRGBBitmap(x, y, bitmap, w, h);
  return true;
}

void showStatus(const String &title, const String &detail,
                uint16_t accentColor = ST77XX_CYAN) {
  tft.fillScreen(ST77XX_BLACK);
  tft.setTextWrap(true);
  tft.setTextSize(1);
  tft.setTextColor(accentColor);
  tft.setCursor(6, 12);
  tft.println(title);

  tft.setTextColor(ST77XX_WHITE);
  tft.setCursor(6, 32);
  tft.println(detail);
}

void connectWiFi() {
  if (WiFi.status() == WL_CONNECTED) return;

  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  Serial.print("Connecting to WiFi");
  if (!hasDisplayedPhoto) {
    showStatus("WiFi", "Connecting to\n" + String(WIFI_SSID), ST77XX_YELLOW);
  }

  unsigned long start = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - start < 20000) {
    delay(500);
    Serial.print(".");
  }

  if (WiFi.status() == WL_CONNECTED) {
    Serial.println("\nWiFi connected: " + WiFi.localIP().toString());
    if (!hasDisplayedPhoto) {
      showStatus("WiFi Connected", WiFi.localIP().toString() + "\nFetching photo...",
                 ST77XX_GREEN);
    }
  } else {
    Serial.println("\nWiFi failed");
    if (!hasDisplayedPhoto) {
      showStatus("WiFi Error", "Could not connect.\nRetrying...", ST77XX_RED);
    }
  }
}

size_t readHttpBody(HTTPClient &http, uint8_t *outBuf, size_t maxBytes) {
  int contentLen = http.getSize();
  WiFiClient *stream = http.getStreamPtr();
  size_t totalRead = 0;
  unsigned long lastDataMs = millis();

  while (http.connected() && (contentLen < 0 || totalRead < (size_t)contentLen)) {
    size_t avail = stream->available();
    if (avail > 0) {
      size_t space = maxBytes - totalRead;
      if (space == 0) {
        Serial.println("Photo exceeded buffer limit");
        return 0;
      }
      size_t toRead = avail < space ? avail : space;
      int n = stream->readBytes(outBuf + totalRead, toRead);
      if (n > 0) {
        totalRead += n;
        lastDataMs = millis();
      }
    } else if (millis() - lastDataMs > DOWNLOAD_TIMEOUT_MS) {
      Serial.println("Download timed out");
      break;
    } else {
      delay(10);
    }
  }

  return totalRead;
}

void fetchLatestPhoto() {
  connectWiFi();
  if (WiFi.status() != WL_CONNECTED) return;

  WiFiClient plainClient;
  WiFiClientSecure secureClient;
  HTTPClient http;
  http.setTimeout(15000);
  const String latestUrl = LATEST_URL;
  bool requestStarted = false;
  if (latestUrl.startsWith("https://")) {
    secureClient.setInsecure(); // Replace with setCACert(...) for production
    requestStarted = http.begin(secureClient, LATEST_URL);
  } else if (latestUrl.startsWith("http://")) {
    requestStarted = http.begin(plainClient, LATEST_URL);
  }

  if (!requestStarted) {
    Serial.println("HTTP begin failed");
    if (!hasDisplayedPhoto) {
      showStatus("HTTP Error", "begin() failed", ST77XX_RED);
    }
    return;
  }

  http.addHeader("Authorization", String("Bearer ") + DEVICE_TOKEN);
  if (lastEtag.length() > 0) {
    http.addHeader("If-None-Match", lastEtag);
  }

  const char *headerKeys[] = {"ETag"};
  http.collectHeaders(headerKeys, 1);

  Serial.println("GET /api/latest ...");
  int code = http.GET();

  if (code == HTTP_CODE_NOT_MODIFIED) {
    Serial.println("Photo unchanged (304)");
  } else if (code == HTTP_CODE_OK) {
    String newEtag = http.header("ETag");
    int expectedLen = http.getSize();
    if (expectedLen > MAX_PHOTO_BYTES) {
      Serial.printf("Photo too large: %d bytes\n", expectedLen);
      if (!hasDisplayedPhoto) {
        showStatus("Photo Error", "Too large:\n" + String(expectedLen) + " bytes",
                   ST77XX_RED);
      }
    } else {
      size_t readBytes = readHttpBody(http, jpgBuffer, MAX_PHOTO_BYTES);
      bool complete = (expectedLen < 0 || readBytes == (size_t)expectedLen);
      if (complete && readBytes > 4) {
        Serial.printf("Downloaded %u bytes (ETag: %s)\n", (unsigned)readBytes,
                      newEtag.c_str());
        uint16_t jpgW = 0, jpgH = 0;
        if (TJpgDec.getJpgSize(&jpgW, &jpgH, jpgBuffer, readBytes) == JDR_OK) {
          tft.fillScreen(ST77XX_BLACK);
          TJpgDec.setSwapBytes(false);
          JRESULT res = TJpgDec.drawJpg(0, 0, jpgBuffer, readBytes);
          if (res == JDR_OK) {
            hasDisplayedPhoto = true;
            if (newEtag.length() > 0) {
              lastEtag = newEtag;
            }
            Serial.printf("Displayed %ux%u JPEG\n", jpgW, jpgH);
          } else {
            Serial.printf("JPEG draw failed: %d\n", (int)res);
            if (!hasDisplayedPhoto) {
              showStatus("JPEG Error", "drawJpg: " + String((int)res),
                         ST77XX_RED);
            }
          }
        } else {
          Serial.println("Invalid JPEG data");
          if (!hasDisplayedPhoto) {
            showStatus("JPEG Error", "Invalid JPEG", ST77XX_RED);
          }
        }
      } else {
        Serial.printf("Incomplete download: %u / %d\n", (unsigned)readBytes,
                      expectedLen);
        if (!hasDisplayedPhoto) {
          showStatus("Download Error", String((unsigned)readBytes) + " / " +
                                           String(expectedLen) + " B",
                     ST77XX_RED);
        }
      }
    }
  } else {
    String body = http.getString();
    if (body.length() > 80) body = body.substring(0, 80);
    Serial.printf("GET /api/latest failed: %d (%s)\n", code, body.c_str());
    if (!hasDisplayedPhoto) {
      showStatus("HTTP " + String(code), body.length() ? body : "Request failed",
                 code == 404 ? ST77XX_YELLOW : ST77XX_RED);
    }
  }

  http.end();
}

void setup() {
  Serial.begin(115200);
  delay(200);

  pinMode(TFT_BL, OUTPUT);
  digitalWrite(TFT_BL, HIGH);

  tft.initR(INITR_BLACKTAB);
  tft.setRotation(0);
  tft.fillScreen(ST77XX_BLACK);

  TJpgDec.setJpgScale(1);
  TJpgDec.setSwapBytes(false);
  TJpgDec.setCallback(tftOutput);

  showStatus("Birthday Pin", "Starting up...", ST77XX_MAGENTA);
  connectWiFi();
  fetchLatestPhoto();
}

void loop() {
  delay(POLL_INTERVAL_MS);
  fetchLatestPhoto();
}
