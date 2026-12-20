#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>

#include "secrets.h"

const unsigned long POLL_INTERVAL_MS = 15000;
String lastEtag = "";

void connectWiFi() {
  if (WiFi.status() == WL_CONNECTED) return;

  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  Serial.print("Connecting to WiFi");
  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
  }
  Serial.println("\nWiFi connected");
}

void fetchLatestPhoto() {
  connectWiFi();

  WiFiClientSecure client;
  client.setInsecure(); // Replace with setCACert(...) for production

  HTTPClient http;
  if (!http.begin(client, LATEST_URL)) {
    Serial.println("HTTP begin failed");
    return;
  }

  http.addHeader("Authorization", String("Bearer ") + DEVICE_TOKEN);
  if (lastEtag.length() > 0) {
    http.addHeader("If-None-Match", lastEtag);
  }

  const char* headerKeys[] = {"ETag"};
  http.collectHeaders(headerKeys, 1);

  int code = http.GET();
  if (code == HTTP_CODE_NOT_MODIFIED) {
    Serial.println("Photo unchanged (304)");
  } else if (code == HTTP_CODE_OK) {
    String newEtag = http.header("ETag");
    if (newEtag.length() > 0) {
      lastEtag = newEtag;
    }

    int len = http.getSize();
    WiFiClient* stream = http.getStreamPtr();
    if (len > 0) {
      uint8_t* jpgBuf = (uint8_t*)malloc(len);
      if (jpgBuf) {
        size_t readBytes = stream->readBytes(jpgBuf, len);
        Serial.printf("Downloaded %u bytes (ETag: %s)\n", (unsigned)readBytes, lastEtag.c_str());
        // TODO: pass jpgBuf / readBytes to your display decoder
        free(jpgBuf);
      } else {
        Serial.println("Failed to allocate JPEG buffer");
      }
    }
  } else {
    Serial.printf("GET /api/latest failed: %d\n", code);
  }

  http.end();
}

void setup() {
  Serial.begin(115200);
  connectWiFi();
  fetchLatestPhoto();
}

void loop() {
  delay(POLL_INTERVAL_MS);
  fetchLatestPhoto();
}
