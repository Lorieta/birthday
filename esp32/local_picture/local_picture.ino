// Displays esp32/data/images/picture.jpg from a generated C array.
// This avoids Wi-Fi/API so it can be used to test the ST7735 wiring.
#include <Arduino.h>
#include <SPI.h>
#include <Adafruit_GFX.h>
#include <Adafruit_ST7735.h>
#include <TJpg_Decoder.h>

#include "picture_jpg.h"

// ST7735S wiring (VSPI: SCK=18, MOSI=23)
#define TFT_CS   5
#define TFT_DC   16  // Change to 2 if your DC wire is on GPIO2
#define TFT_RST  4
#define TFT_BL   21  // Ignored if backlight is tied directly to 3V3

// Try INITR_GREENTAB / INITR_REDTAB if the panel stays white or colors are wrong.
#define TFT_INIT INITR_BLACKTAB

Adafruit_ST7735 tft = Adafruit_ST7735(TFT_CS, TFT_DC, TFT_RST);
int16_t imageOffsetX = 0;

bool tftOutput(int16_t x, int16_t y, uint16_t w, uint16_t h, uint16_t *bitmap) {
  if (y >= tft.height()) return false;
  tft.drawRGBBitmap(x + imageOffsetX, y, bitmap, w, h);
  return true;
}

void setup() {
  Serial.begin(115200);
  delay(200);
  Serial.println("\nLocal picture test");

  pinMode(TFT_BL, OUTPUT);
  digitalWrite(TFT_BL, HIGH);

  tft.initR(TFT_INIT);
  tft.setRotation(0);
  tft.fillScreen(ST77XX_RED);
  delay(700);
  tft.fillScreen(ST77XX_BLACK);

  uint16_t jpgW = 0, jpgH = 0;
  JRESULT sizeResult = TJpgDec.getJpgSize(&jpgW, &jpgH, picture_jpg, picture_jpg_len);
  Serial.printf("JPEG: %ux%u, %u bytes, sizeResult=%d\n",
                jpgW, jpgH, (unsigned)picture_jpg_len, (int)sizeResult);

  if (sizeResult == JDR_OK && jpgW <= tft.width() && jpgH <= tft.height()) {
    imageOffsetX = (tft.width() - jpgW) / 2;
    TJpgDec.setJpgScale(1);
    TJpgDec.setSwapBytes(false);
    TJpgDec.setCallback(tftOutput);

    JRESULT drawResult = TJpgDec.drawJpg(0, 0, picture_jpg, picture_jpg_len);
    Serial.printf("Draw result: %d, offsetX=%d\n", (int)drawResult, imageOffsetX);
  } else {
    Serial.println("JPEG size does not fit the display");
    tft.fillScreen(ST77XX_BLUE);
  }
}

void loop() {}
