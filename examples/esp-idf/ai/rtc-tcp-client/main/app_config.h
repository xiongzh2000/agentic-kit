#ifndef APP_CONFIG_H
#define APP_CONFIG_H

#define WIFI_SSID            "YOUR_WIFI_SSID"
#define WIFI_PASSWORD        "YOUR_WIFI_PASSWORD"

#define DEFAULT_DEVID        "6c4e10a8eb1a1312844wxh"
#define DEFAULT_SECRET_KEY   "l*-f@WZdY)5_SvkU"
#define DEFAULT_LOCAL_KEY    "<U9>^YO#F@[RQ/`J"

/* 立创实战派 ESP32-S3 -- I2C shared bus (ES8311, PCA9557, QMI8658, touch) */
#define I2C_SDA_PIN          GPIO_NUM_1
#define I2C_SCL_PIN          GPIO_NUM_2

/* I2S → ES8311 DAC → NS4150B amp → speaker */
#define I2S_MCK_PIN          GPIO_NUM_38
#define I2S_BCK_PIN          GPIO_NUM_14
#define I2S_WS_PIN           GPIO_NUM_13
#define I2S_DOUT_PIN         GPIO_NUM_45

/* PCA9557 I/O expander (0x19): bit0=LCD_CS, bit1=PA_EN, bit2=DVP_PWDN */
#define PCA9557_I2C_ADDR     0x19
#define PCA9557_OUTPUT_REG   0x01
#define PCA9557_CONFIG_REG   0x03
#define PA_EN_BIT            (1 << 1)

/* ES8311 audio codec I2C address -- pass as 8-bit (esp_codec_dev does >>1 internally) */
#define ES8311_I2C_ADDR      0x30

/* LCD (ST7789, 240×240, SPI — CS via PCA9557 IO0) */
#define LCD_HOST         SPI2_HOST
#define LCD_CLK_PIN      GPIO_NUM_41
#define LCD_MOSI_PIN     GPIO_NUM_40
#define LCD_DC_PIN       GPIO_NUM_39
#define LCD_RST_PIN      GPIO_NUM_NC  /* RST not connected on this board */
#define LCD_BL_PIN       GPIO_NUM_42  /* active-low: LOW=backlight on */
#define LCD_H_RES        240
#define LCD_V_RES        240

/* GC0308 camera DVP pins (for future edu_camera demo) */
#define CAM_D0_PIN           GPIO_NUM_16
#define CAM_D1_PIN           GPIO_NUM_18
#define CAM_D2_PIN           GPIO_NUM_8
#define CAM_D3_PIN           GPIO_NUM_17
#define CAM_D4_PIN           GPIO_NUM_15
#define CAM_D5_PIN           GPIO_NUM_6
#define CAM_D6_PIN           GPIO_NUM_4
#define CAM_D7_PIN           GPIO_NUM_9
#define CAM_XCLK_PIN         GPIO_NUM_5
#define CAM_PCLK_PIN         GPIO_NUM_7
#define CAM_VSYNC_PIN        GPIO_NUM_3
#define CAM_HREF_PIN         GPIO_NUM_46
#define CAM_SIOD_PIN         GPIO_NUM_1  /* shared I2C bus */
#define CAM_SIOC_PIN         GPIO_NUM_2  /* shared I2C bus */

#endif /* APP_CONFIG_H */
