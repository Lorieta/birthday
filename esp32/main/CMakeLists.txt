idf_component_register(
    SRCS "main.c"
    INCLUDE_DIRS "."
    REQUIRES esp_driver_gpio esp_driver_spi esp_lcd esp_lcd_st7735 esp_jpeg spiffs esp_wifi esp_netif esp_event nvs_flash esp_http_client esp-tls
)
