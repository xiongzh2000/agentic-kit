#include "axp2101.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define AXP2101_ADDR   0x34
static const char *TAG = "axp2101";

static void wr(i2c_master_dev_handle_t d, uint8_t reg, uint8_t val)
{
    uint8_t b[2] = { reg, val };
    i2c_master_transmit(d, b, 2, 100);
}

/* Enable camera power rails, mirroring the Waveshare official demo
 * (esp_axp2101_port.cpp). Voltages: ALDO1-4=3.3V, BLDO1=1.5V, BLDO2=2.8V,
 * DLDO1/2=3.3V; enable ALDO1-4 + BLDO1-2 (reg 0x90) and DLDO1-2 (reg 0x91). */
void axp2101_init(i2c_master_bus_handle_t bus)
{
    i2c_device_config_t cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address  = AXP2101_ADDR,
        .scl_speed_hz    = 100000,
    };
    i2c_master_dev_handle_t dev = NULL;
    if (i2c_master_bus_add_device(bus, &cfg, &dev) != ESP_OK) {
        ESP_LOGE(TAG, "add device 0x%02X failed", AXP2101_ADDR);
        return;
    }

    wr(dev, 0x92, (uint8_t)((3300 - 500) / 100));   /* ALDO1 3.3V */
    wr(dev, 0x93, (uint8_t)((3300 - 500) / 100));   /* ALDO2 3.3V */
    wr(dev, 0x94, (uint8_t)((3300 - 500) / 100));   /* ALDO3 3.3V */
    wr(dev, 0x95, (uint8_t)((3300 - 500) / 100));   /* ALDO4 3.3V */
    wr(dev, 0x96, (uint8_t)((1500 - 500) / 100));   /* BLDO1 1.5V */
    wr(dev, 0x97, (uint8_t)((2800 - 500) / 100));   /* BLDO2 2.8V */
    /* LDO enable reg 0x90: ALDO1..4 = bits0..3, BLDO1 = bit4, BLDO2 = bit5 */
    wr(dev, 0x90, 0x3F);
    /* DLDO1/2 enable reg 0x91 */
    wr(dev, 0x91, 0x03);
    vTaskDelay(pdMS_TO_TICKS(50));

    i2c_master_bus_rm_device(dev);
    ESP_LOGI(TAG, "AXP2101 camera rails enabled");
}
