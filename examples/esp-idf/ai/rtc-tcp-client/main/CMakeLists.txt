idf_component_register(
    SRCS
        "main.c"
        "axp2101.c"
        "tuya_ble_nimble.c"
        "nvs_creds.c"
    INCLUDE_DIRS
        "."
    REQUIRES
        nvs_flash esp_wifi esp_netif esp_event agentic_kit
        esp_ringbuf esp_driver_i2s esp_driver_i2c esp_driver_gpio esp_driver_spi
        espressif__esp_codec_dev esp_lcd esp_lcd_st7796 button esp32-camera
        esp_lcd_touch_ft5x06 bt
)
