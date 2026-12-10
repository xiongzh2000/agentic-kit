#ifndef APP_CONFIG_H
#define APP_CONFIG_H

/* Tuya device license triple (fill with real values from Tuya IoT platform).
 * Used for BLE provisioning + token activation. NOT committed to git. */
#define TUYA_BLE_DEVICE_NAME "TYBLE"
#define TUYA_PRODUCT_KEY     "xxxxxxxxxxxxxxxx"
#define TUYA_UUID            "YOUR_TUYA_UUID"
#define TUYA_AUTH_KEY        "YOUR_TUYA_AUTH_KEY"

/* Region/env for the normal (already-provisioned) run path. */
#define IOT_REGION           AY
#define IOT_ENV              PROD

/* Waveshare ESP32-S3-Touch-LCD-3.5 -- I2C shared bus (ES8311, TCA9554, FT6336 touch) */
#define I2C_SDA_PIN          GPIO_NUM_8
#define I2C_SCL_PIN          GPIO_NUM_7

/* I2S → ES8311 DAC → speaker */
#define I2S_MCK_PIN          GPIO_NUM_12
#define I2S_BCK_PIN          GPIO_NUM_13
#define I2S_WS_PIN           GPIO_NUM_15
#define I2S_DOUT_PIN         GPIO_NUM_16  /* TX from ESP to ES8311 DIN (playback) */
#define I2S_DIN_PIN          GPIO_NUM_14  /* RX from ES8311 ADC to ESP (mic capture) */

/* BOOT button: press-and-hold to talk */
#define BOOT_BUTTON_GPIO     GPIO_NUM_0

/* Voice capture format (raw PCM for cloud ASR) */
#define MIC_SAMPLE_RATE      16000

/* TCA9554 I/O expander (0x20): pin1 = LCD hardware reset (toggle low→high) */
#define TCA9554_I2C_ADDR     0x20
#define TCA9554_OUTPUT_REG   0x01
#define TCA9554_CONFIG_REG   0x03
#define LCD_RST_BIT          (1 << 1)

/* ES8311 audio codec I2C address (8-bit form; esp_codec_dev does >>1 internally) */
#define ES8311_I2C_ADDR      0x30

/* LCD (ST7796, 320×480, SPI — CS=NC, RST via TCA9554 pin1, BL=GPIO6 active-high) */
#define LCD_HOST         SPI2_HOST
#define LCD_CLK_PIN      GPIO_NUM_5
#define LCD_MOSI_PIN     GPIO_NUM_1
#define LCD_DC_PIN       GPIO_NUM_3
#define LCD_RST_PIN      GPIO_NUM_NC  /* RST done via TCA9554 before lcd_init */
#define LCD_BL_PIN       GPIO_NUM_6   /* active-high: HIGH = backlight on */
#define LCD_H_RES        320
#define LCD_V_RES        480

/* Camera (OV2640/OV5640 DVP; SCCB shares I2C_NUM_0 via sccb_i2c_port=0) */
#define CAM_XCLK_PIN   38
#define CAM_PCLK_PIN   41
#define CAM_VSYNC_PIN  17
#define CAM_HREF_PIN   18
#define CAM_D0_PIN     45
#define CAM_D1_PIN     47
#define CAM_D2_PIN     48
#define CAM_D3_PIN     46
#define CAM_D4_PIN     42
#define CAM_D5_PIN     40
#define CAM_D6_PIN     39
#define CAM_D7_PIN     21

#endif /* APP_CONFIG_H */
