#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_check.h"
#include "esp_err.h"
#include "esp_crt_bundle.h"
#include "esp_event.h"
#include "esp_http_client.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_vendor.h"
#include "esp_lcd_st7735.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_spiffs.h"
#include "esp_wifi.h"
#include "nvs_flash.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/task.h"
#include "jpeg_decoder.h"
#include "sdkconfig.h"

#define LCD_WIDTH 128
#define LCD_HEIGHT 160

#define LCD_PIN_SCLK GPIO_NUM_18
#define LCD_PIN_MOSI GPIO_NUM_23
#define LCD_PIN_CS GPIO_NUM_5
#define LCD_PIN_DC GPIO_NUM_16
#define LCD_PIN_RST GPIO_NUM_4
#define LCD_PIN_BL GPIO_NUM_21
#define LCD_BACKLIGHT_ON_LEVEL 1

#define IMAGE_PATH "/spiffs/images/picture.jpg"
#define IMAGE_MAX_BYTES (1024U * 1024U)
#define BACKEND_IMAGE_MAX_BYTES (40U * 1000U)
#define WIFI_CONNECTED_BIT BIT0
#define WIFI_FAIL_BIT BIT1

static const char *TAG = "photo_viewer";
static esp_lcd_panel_handle_t lcd_panel;
static esp_lcd_panel_io_handle_t panel_io;
static EventGroupHandle_t wifi_event_group;
static char photo_etag[80];

// Clean ST7735S init sequence:
// - Avoids waveshare/esp_lcd_st7735's default SWRESET (which wipes MADCTL set by panel_st7735_init)
// - Sends 0 data bytes for no-parameter commands (SLPOUT, INVOFF, NORON, DISPON)
static const st7735_lcd_init_cmd_t st7735s_init_cmds[] = {
    {ST7735_SLPOUT, NULL, 0, 120},
    {ST7735_FRMCTR1, (uint8_t[]){0x01, 0x2C, 0x2D}, 3, 0},
    {ST7735_FRMCTR2, (uint8_t[]){0x01, 0x2C, 0x2D}, 3, 0},
    {ST7735_FRMCTR3, (uint8_t[]){0x01, 0x2C, 0x2D, 0x01, 0x2C, 0x2D}, 6, 0},
    {ST7735_INVCTR, (uint8_t[]){0x07}, 1, 0},
    {ST7735_PWCTR1, (uint8_t[]){0xA2, 0x02, 0x84}, 3, 0},
    {ST7735_PWCTR2, (uint8_t[]){0xC5}, 1, 0},
    {ST7735_PWCTR3, (uint8_t[]){0x0A, 0x00}, 2, 0},
    {ST7735_PWCTR4, (uint8_t[]){0x8A, 0x2A}, 2, 0},
    {ST7735_PWCTR5, (uint8_t[]){0x8A, 0xEE}, 2, 0},
    {ST7735_VMCTR1, (uint8_t[]){0x0E}, 1, 0},
    {ST7735_INVOFF, NULL, 0, 0},
    {ST7735_COLMOD, (uint8_t[]){0x05}, 1, 0},
    {ST7735_GMCTRP1, (uint8_t[]){0x02, 0x1C, 0x07, 0x12, 0x37, 0x32, 0x29, 0x2D, 0x29, 0x25, 0x2B, 0x39, 0x00, 0x01, 0x03, 0x10}, 16, 0},
    {ST7735_GMCTRN1, (uint8_t[]){0x03, 0x1D, 0x07, 0x06, 0x2E, 0x2C, 0x29, 0x2D, 0x2E, 0x2E, 0x37, 0x3F, 0x00, 0x00, 0x02, 0x10}, 16, 0},
    {ST7735_NORON, NULL, 0, 10},
    {ST7735_DISPON, NULL, 0, 100},
};

static esp_err_t init_lcd(void)
{
    const spi_bus_config_t bus_config = {
        .sclk_io_num = LCD_PIN_SCLK,
        .mosi_io_num = LCD_PIN_MOSI,
        .miso_io_num = GPIO_NUM_NC,
        .quadwp_io_num = GPIO_NUM_NC,
        .quadhd_io_num = GPIO_NUM_NC,
        .max_transfer_sz = LCD_WIDTH * LCD_HEIGHT * sizeof(uint16_t),
    };
    ESP_RETURN_ON_ERROR(spi_bus_initialize(SPI2_HOST, &bus_config, SPI_DMA_CH_AUTO),
                        TAG, "SPI bus initialization failed");

    const esp_lcd_panel_io_spi_config_t io_config = {
        .dc_gpio_num = LCD_PIN_DC,
        .cs_gpio_num = LCD_PIN_CS,
        .pclk_hz = 10 * 1000 * 1000,
        .lcd_cmd_bits = 8,
        .lcd_param_bits = 8,
        .spi_mode = 0,
        .trans_queue_depth = 10,
    };
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)SPI2_HOST,
                                                  &io_config, &panel_io),
                        TAG, "LCD SPI interface initialization failed");

    st7735_vendor_config_t vendor_config = {
        .init_cmds = st7735s_init_cmds,
        .init_cmds_size = sizeof(st7735s_init_cmds) / sizeof(st7735s_init_cmds[0]),
    };
    const esp_lcd_panel_dev_config_t panel_config = {
        .reset_gpio_num = LCD_PIN_RST,
        .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB,
        .bits_per_pixel = 16,
        .vendor_config = &vendor_config,
    };
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_st7735(panel_io, &panel_config, &lcd_panel),
                        TAG, "ST7735 panel creation failed");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_reset(lcd_panel), TAG, "LCD reset failed");
    vTaskDelay(pdMS_TO_TICKS(120));
    ESP_RETURN_ON_ERROR(esp_lcd_panel_init(lcd_panel), TAG, "LCD initialization failed");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_invert_color(lcd_panel, false),
                        TAG, "LCD color inversion setup failed");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_disp_on_off(lcd_panel, true),
                        TAG, "LCD display enable failed");

    const gpio_config_t backlight_config = {
        .pin_bit_mask = 1ULL << LCD_PIN_BL,
        .mode = GPIO_MODE_OUTPUT,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&backlight_config), TAG, "Backlight GPIO setup failed");
    ESP_RETURN_ON_ERROR(gpio_set_level(LCD_PIN_BL, LCD_BACKLIGHT_ON_LEVEL),
                        TAG, "Backlight enable failed");
    ESP_LOGI(TAG, "LCD initialized (%dx%d, 10 MHz SPI, BL=GPIO%d level %d)",
             LCD_WIDTH, LCD_HEIGHT, LCD_PIN_BL, LCD_BACKLIGHT_ON_LEVEL);
    return ESP_OK;
}

static esp_err_t fill_lcd(uint16_t color_be)
{
    uint16_t *line = malloc(LCD_WIDTH * sizeof(uint16_t));
    if (line == NULL) {
        return ESP_ERR_NO_MEM;
    }
    for (int x = 0; x < LCD_WIDTH; ++x) {
        line[x] = color_be;
    }

    esp_err_t err = ESP_OK;
    for (int y = 0; y < LCD_HEIGHT; ++y) {
        err = esp_lcd_panel_draw_bitmap(lcd_panel, 0, y, LCD_WIDTH, y + 1, line);
        if (err != ESP_OK) {
            break;
        }
        err = esp_lcd_panel_io_tx_param(panel_io, -1, NULL, 0);
        if (err != ESP_OK) {
            break;
        }
    }
    free(line);
    return err;
}

static esp_err_t read_image(const char *path, uint8_t **data, uint32_t *size)
{
    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        ESP_LOGE(TAG, "Cannot open %s; add the JPEG to data/images and rebuild", path);
        return ESP_ERR_NOT_FOUND;
    }

    esp_err_t err = ESP_OK;
    uint8_t *buffer = NULL;
    if (fseek(file, 0, SEEK_END) != 0) {
        err = ESP_FAIL;
        goto cleanup;
    }

    long file_size = ftell(file);
    if (file_size <= 0 || (unsigned long)file_size > IMAGE_MAX_BYTES) {
        ESP_LOGE(TAG, "Image size must be between 1 byte and %u bytes", IMAGE_MAX_BYTES);
        err = ESP_ERR_INVALID_SIZE;
        goto cleanup;
    }
    if (fseek(file, 0, SEEK_SET) != 0) {
        err = ESP_FAIL;
        goto cleanup;
    }

    buffer = malloc((size_t)file_size);
    if (buffer == NULL) {
        err = ESP_ERR_NO_MEM;
        goto cleanup;
    }
    if (fread(buffer, 1, (size_t)file_size, file) != (size_t)file_size) {
        err = ESP_FAIL;
        goto cleanup;
    }

    *data = buffer;
    *size = (uint32_t)file_size;
    buffer = NULL;

cleanup:
    free(buffer);
    fclose(file);
    return err;
}

static esp_err_t draw_rgb565_fit(const uint16_t *pixels, uint16_t src_w, uint16_t src_h)
{
    if (src_w <= LCD_WIDTH && src_h <= LCD_HEIGHT) {
        const int x = (LCD_WIDTH - src_w) / 2;
        const int y = (LCD_HEIGHT - src_h) / 2;
        ESP_LOGI(TAG, "Drawing %ux%u at (%d, %d)", src_w, src_h, x, y);
        esp_err_t err = esp_lcd_panel_draw_bitmap(lcd_panel, x, y,
                                                  x + src_w, y + src_h, pixels);
        if (err == ESP_OK) {
            err = esp_lcd_panel_io_tx_param(panel_io, -1, NULL, 0);
        }
        return err;
    }

    uint16_t dst_w = LCD_WIDTH;
    uint16_t dst_h = (uint16_t)((uint32_t)src_h * LCD_WIDTH / src_w);
    if (dst_h > LCD_HEIGHT) {
        dst_h = LCD_HEIGHT;
        dst_w = (uint16_t)((uint32_t)src_w * LCD_HEIGHT / src_h);
    }
    if (dst_w == 0) dst_w = 1;
    if (dst_h == 0) dst_h = 1;

    uint16_t *line = malloc(dst_w * sizeof(uint16_t));
    if (line == NULL) {
        return ESP_ERR_NO_MEM;
    }

    const int x0 = (LCD_WIDTH - dst_w) / 2;
    const int y0 = (LCD_HEIGHT - dst_h) / 2;
    ESP_LOGI(TAG, "Scaling %ux%u -> %ux%u at (%d, %d)", src_w, src_h, dst_w, dst_h, x0, y0);

    esp_err_t err = ESP_OK;
    for (uint16_t dy = 0; dy < dst_h; ++dy) {
        const uint16_t sy = (uint16_t)((uint32_t)dy * src_h / dst_h);
        const uint16_t *src_row = pixels + (uint32_t)sy * src_w;
        for (uint16_t dx = 0; dx < dst_w; ++dx) {
            const uint16_t sx = (uint16_t)((uint32_t)dx * src_w / dst_w);
            line[dx] = src_row[sx];
        }
        err = esp_lcd_panel_draw_bitmap(lcd_panel, x0, y0 + dy, x0 + dst_w, y0 + dy + 1, line);
        if (err != ESP_OK) {
            break;
        }
        err = esp_lcd_panel_io_tx_param(panel_io, -1, NULL, 0);
        if (err != ESP_OK) {
            break;
        }
    }
    free(line);
    return err;
}

static esp_err_t show_jpeg_data(const uint8_t *jpeg_data, uint32_t jpeg_size);

static esp_err_t show_jpeg(const char *path)
{
    uint8_t *jpeg_data = NULL;
    uint32_t jpeg_size = 0;
    ESP_RETURN_ON_ERROR(read_image(path, &jpeg_data, &jpeg_size), TAG, "Image file read failed");
    esp_err_t err = show_jpeg_data(jpeg_data, jpeg_size);
    free(jpeg_data);
    return err;
}

static esp_err_t show_jpeg_data(const uint8_t *jpeg_data, uint32_t jpeg_size)
{
    if (jpeg_size == 0) {
        return ESP_ERR_INVALID_SIZE;
    }
    uint8_t *jpeg_copy = malloc(jpeg_size);
    if (jpeg_copy == NULL) {
        return ESP_ERR_NO_MEM;
    }
    memcpy(jpeg_copy, jpeg_data, jpeg_size);

    esp_jpeg_image_cfg_t jpeg_config = {
        .indata = jpeg_copy,
        .indata_size = jpeg_size,
        .out_format = JPEG_IMAGE_FORMAT_RGB565,
        .flags = {.swap_color_bytes = 1},
    };
    esp_jpeg_image_output_t image_info = {0};
    esp_jpeg_image_scale_t chosen_scale = JPEG_IMAGE_SCALE_1_8;
    for (int scale = JPEG_IMAGE_SCALE_0; scale <= JPEG_IMAGE_SCALE_1_8; ++scale) {
        jpeg_config.out_scale = (esp_jpeg_image_scale_t)scale;
        esp_err_t err = esp_jpeg_get_image_info(&jpeg_config, &image_info);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "Unsupported JPEG (must be baseline SOF0, not progressive)");
            free(jpeg_copy);
            return err;
        }
        chosen_scale = (esp_jpeg_image_scale_t)scale;
        const uint16_t scale_divisor = (uint16_t)(1U << scale);
        if (image_info.width / scale_divisor <= LCD_WIDTH &&
            image_info.height / scale_divisor <= LCD_HEIGHT) {
            break;
        }
    }
    jpeg_config.out_scale = chosen_scale;

    if (image_info.output_len == 0 || image_info.output_len > 128U * 1024U) {
        ESP_LOGE(TAG, "Decoded JPEG buffer too large (%u bytes)", (unsigned)image_info.output_len);
        free(jpeg_copy);
        return ESP_ERR_INVALID_SIZE;
    }

    uint8_t *pixels = malloc(image_info.output_len);
    if (pixels == NULL) {
        free(jpeg_copy);
        return ESP_ERR_NO_MEM;
    }
    jpeg_config.outbuf = pixels;
    jpeg_config.outbuf_size = (uint32_t)image_info.output_len;

    esp_err_t err = esp_jpeg_decode(&jpeg_config, &image_info);
    free(jpeg_copy);
    if (err == ESP_OK) {
        err = draw_rgb565_fit((const uint16_t *)pixels, image_info.width, image_info.height);
    }
    free(pixels);
    return err;
}

typedef struct {
    uint8_t *data;
    size_t length;
    size_t capacity;
    bool too_large;
} http_image_buffer_t;

static esp_err_t http_event_handler(esp_http_client_event_t *event)
{
    if (event->event_id != HTTP_EVENT_ON_DATA || event->data_len <= 0) {
        return ESP_OK;
    }

    http_image_buffer_t *buffer = (http_image_buffer_t *)event->user_data;
    size_t needed = buffer->length + (size_t)event->data_len;
    if (needed > BACKEND_IMAGE_MAX_BYTES) {
        buffer->too_large = true;
        return ESP_ERR_INVALID_SIZE;
    }
    if (needed > buffer->capacity) {
        size_t new_capacity = buffer->capacity == 0 ? 4096 : buffer->capacity;
        while (new_capacity < needed) {
            new_capacity *= 2;
        }
        uint8_t *resized = realloc(buffer->data, new_capacity);
        if (resized == NULL) {
            buffer->too_large = true;
            return ESP_ERR_NO_MEM;
        }
        buffer->data = resized;
        buffer->capacity = new_capacity;
    }
    memcpy(buffer->data + buffer->length, event->data, (size_t)event->data_len);
    buffer->length = needed;
    return ESP_OK;
}

static void wifi_event_handler(void *arg, esp_event_base_t event_base,
                               int32_t event_id, void *event_data)
{
    static int retry_count;
    if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_DISCONNECTED) {
        if (retry_count < 10) {
            retry_count++;
            esp_wifi_connect();
        } else {
            xEventGroupSetBits(wifi_event_group, WIFI_FAIL_BIT);
        }
    } else if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
        retry_count = 0;
        xEventGroupSetBits(wifi_event_group, WIFI_CONNECTED_BIT);
    }
}

static esp_err_t init_wifi(void)
{
    ESP_RETURN_ON_ERROR(nvs_flash_init(), TAG, "NVS initialization failed");
    ESP_RETURN_ON_ERROR(esp_netif_init(), TAG, "Network initialization failed");
    ESP_RETURN_ON_ERROR(esp_event_loop_create_default(), TAG, "Event loop creation failed");

    esp_netif_create_default_wifi_sta();
    wifi_init_config_t wifi_init_config = WIFI_INIT_CONFIG_DEFAULT();
    ESP_RETURN_ON_ERROR(esp_wifi_init(&wifi_init_config), TAG, "Wi-Fi initialization failed");

    wifi_event_group = xEventGroupCreate();
    ESP_RETURN_ON_ERROR(
        esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_event_handler, NULL),
        TAG, "Wi-Fi event handler registration failed");
    ESP_RETURN_ON_ERROR(
        esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, wifi_event_handler, NULL),
        TAG, "IP event handler registration failed");

    wifi_config_t wifi_config = {0};
    strlcpy((char *)wifi_config.sta.ssid, CONFIG_WIFI_SSID, sizeof(wifi_config.sta.ssid));
    strlcpy((char *)wifi_config.sta.password, CONFIG_WIFI_PASSWORD,
            sizeof(wifi_config.sta.password));
    wifi_config.sta.threshold.authmode = WIFI_AUTH_WPA2_PSK;

    ESP_RETURN_ON_ERROR(esp_wifi_set_mode(WIFI_MODE_STA), TAG, "Wi-Fi mode setup failed");
    ESP_RETURN_ON_ERROR(esp_wifi_set_config(WIFI_IF_STA, &wifi_config),
                        TAG, "Wi-Fi credentials setup failed");
    ESP_RETURN_ON_ERROR(esp_wifi_start(), TAG, "Wi-Fi start failed");

    EventBits_t bits = xEventGroupWaitBits(wifi_event_group,
                                           WIFI_CONNECTED_BIT | WIFI_FAIL_BIT,
                                           pdFALSE, pdFALSE, pdMS_TO_TICKS(30000));
    if ((bits & WIFI_CONNECTED_BIT) == 0) {
        return ESP_ERR_TIMEOUT;
    }
    ESP_LOGI(TAG, "Wi-Fi connected");
    return ESP_OK;
}

static esp_err_t fetch_latest_photo(void)
{
    if (CONFIG_BACKEND_URL[0] == '\0' || CONFIG_DEVICE_TOKEN[0] == '\0') {
        ESP_LOGW(TAG, "Backend URL or device token is not configured");
        return ESP_ERR_INVALID_ARG;
    }

    http_image_buffer_t buffer = {0};
    esp_http_client_config_t config = {
        .url = CONFIG_BACKEND_URL,
        .method = HTTP_METHOD_GET,
        .event_handler = http_event_handler,
        .user_data = &buffer,
        .timeout_ms = 15000,
        .buffer_size = 4096,
        .buffer_size_tx = 1024,
        .crt_bundle_attach = esp_crt_bundle_attach,
    };
    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (client == NULL) {
        return ESP_FAIL;
    }

    char authorization[512];
    snprintf(authorization, sizeof(authorization), "Bearer %s", CONFIG_DEVICE_TOKEN);
    esp_http_client_set_header(client, "Authorization", authorization);
    esp_http_client_set_header(client, "Accept", "image/jpeg");
    if (photo_etag[0] != '\0') {
        esp_http_client_set_header(client, "If-None-Match", photo_etag);
    }

    esp_err_t err = esp_http_client_perform(client);
    int status = esp_http_client_get_status_code(client);
    char *etag = NULL;
    if (err == ESP_OK) {
        esp_http_client_get_header(client, "ETag", &etag);
        if (status == 304) {
            ESP_LOGI(TAG, "Latest photo is unchanged");
        } else if (status == 200) {
            if (buffer.too_large) {
                err = ESP_ERR_INVALID_SIZE;
            } else if (buffer.length == 0) {
                err = ESP_ERR_INVALID_SIZE;
            } else {
                err = show_jpeg_data(buffer.data, (uint32_t)buffer.length);
                if (err == ESP_OK && etag != NULL) {
                    strlcpy(photo_etag, etag, sizeof(photo_etag));
                }
            }
        } else {
            ESP_LOGW(TAG, "Backend returned HTTP %d", status);
            err = ESP_FAIL;
        }
    } else {
        ESP_LOGE(TAG, "Latest photo request failed: %s", esp_err_to_name(err));
    }

    esp_http_client_cleanup(client);
    free(buffer.data);
    return err;
}

void app_main(void)
{
    const esp_vfs_spiffs_conf_t spiffs_config = {
        .base_path = "/spiffs",
        .partition_label = "storage",
        .max_files = 4,
        .format_if_mount_failed = false,
    };
    ESP_ERROR_CHECK(esp_vfs_spiffs_register(&spiffs_config));
    ESP_LOGI(TAG, "SPIFFS mounted");
    ESP_ERROR_CHECK(init_lcd());
    ESP_ERROR_CHECK(fill_lcd(0x0000));

    esp_err_t err = show_jpeg(IMAGE_PATH);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Could not display image: %s", esp_err_to_name(err));
    } else {
        ESP_LOGI(TAG, "Fallback image displayed");
    }

    if (CONFIG_WIFI_SSID[0] == '\0') {
        ESP_LOGW(TAG, "Wi-Fi SSID is not configured");
        return;
    }

    err = init_wifi();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Wi-Fi connection failed: %s", esp_err_to_name(err));
        return;
    }

    for (;;) {
        err = fetch_latest_photo();
        if (err == ESP_OK) {
            ESP_LOGI(TAG, "Latest photo refresh completed");
        } else if (err != ESP_ERR_INVALID_ARG) {
            ESP_LOGW(TAG, "Latest photo refresh failed: %s", esp_err_to_name(err));
        }
        vTaskDelay(pdMS_TO_TICKS(CONFIG_PHOTO_POLL_INTERVAL_MS));
    }
}
