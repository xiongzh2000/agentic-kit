idf_component_register(
    SRCS
        "main.c"
    INCLUDE_DIRS
        "."
    REQUIRES
        nvs_flash esp_wifi esp_netif esp_event agentic_kit
        esp_ringbuf esp_driver_i2s esp_driver_i2c esp_driver_gpio esp_driver_spi
        espressif__esp_codec_dev esp_lcd
)
