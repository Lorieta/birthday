# ESP32 ST7735S photo viewer

## Arduino sketch

The ready-to-flash Arduino implementation is in
`latest_photo/latest_photo.ino`. It requires:

- `WiFi`
- `Adafruit GFX Library`
- `Adafruit ST7735 and ST7789 Library`
- `TJpg_Decoder`

Copy `latest_photo/secrets.h.example` to `latest_photo/secrets.h`, then set:

- `WIFI_SSID`
- `WIFI_PASS`
- `LATEST_URL` to `https://your-app.netlify.app/api/latest`
- `DEVICE_TOKEN` to match the deployed `DEVICE_TOKEN` environment variable

Keep `secrets.h` local; it is excluded by `.gitignore`.

The sketch polls the backend every 15 seconds, sends the bearer token and
`If-None-Match` ETag, and draws downloaded 128x160 JPEGs on the ST7735S.
For local development, set `LATEST_URL` to the computer's LAN address, such as
`http://192.168.1.9:3000/api/latest` (not `localhost`), and start Next.js bound
to `0.0.0.0`. The ESP32 and computer must be on the same reachable network.
The sketch uses plain HTTP for local URLs and TLS for HTTPS URLs.

The Arduino sketch wiring is ST7735 CS=GPIO5, DC=GPIO2, RST=GPIO4, SCLK=GPIO18,
and MOSI=GPIO23.

This ESP-IDF project displays a JPEG stored in the SPIFFS image folder.

1. Copy your JPEG to `data/images/picture.jpg`.
2. Connect the display as shown below, using 3.3 V logic.
3. In VS Code, select **ESP-IDF: Set Espressif Device Target** and choose `esp32`.
4. Run **ESP-IDF: Build your project**, then **ESP-IDF: Flash your project**.
   The SPIFFS image is included in the flash step.

| TFT pin | ESP32 DevKit V1 pin |
| --- | --- |
| GND | GND |
| VCC | 3V3 |
| SCL | GPIO18 |
| SDA (MOSI) | GPIO23 |
| RST | GPIO4 |
| DC | GPIO16 |
| CS | GPIO5 |
| BLK | GPIO21, or 3V3 for always-on backlight |

The code defaults to a 128x160 portrait display. Change the pin and size
definitions near the top of `main/main.c` if your module differs. Some ST7735S
modules need a display offset or different color order; if the picture is
shifted or colors are wrong, those settings depend on the exact display module.

The SPIFFS source folder is `data/images`. The bundled JPEG is used as a
fallback when the backend is unavailable. Only JPEG images are supported.
SPIFFS paths are limited to 63 characters; keep unrelated large files outside
`data/images`, since every file in that folder is packed into the partition.

## Backend latest-photo polling

Open **ESP-IDF: SDK Configuration Editor** and set the values under
**Birthday Pin**:

- Wi-Fi SSID and password.
- Latest photo URL, such as `https://your-site.netlify.app/api/latest`.
- Device API token, matching the deployed `DEVICE_TOKEN` environment variable.
- Photo poll interval, which defaults to 30 seconds.

The pin sends `Authorization: Bearer <token>` and uses `If-None-Match` with
the backend ETag to avoid redrawing unchanged photos.
