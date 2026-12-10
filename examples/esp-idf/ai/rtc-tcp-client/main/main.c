/*
 * ESP-IDF rtc-tcp-client example -- text chat demo with ES8311 audio output.
 *
 * Board: Waveshare ESP32-S3-Touch-LCD-3.5 (ES8311 DAC, ST7796 320x480 LCD, TCA9554 expander)
 */

#include <string.h>
#include <stdio.h>
#include <stdlib.h>

#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/task.h"
#include "freertos/ringbuf.h"

#include "esp_err.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_wifi.h"
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "driver/i2s_std.h"
#include "nvs_flash.h"

#include "esp_codec_dev.h"
#include "esp_codec_dev_defaults.h"
#include "driver/spi_master.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_st7796.h"
#include "lvgl.h"
#include "esp_lvgl_port.h"

#include "tuya_ai.h"
#include "iot_client.h"
#include "pal.h"

#include "iot_button.h"
#include "button_gpio.h"
#include "esp_camera.h"
#include "img_converters.h"
#include "esp_lcd_touch_ft5x06.h"
#include "axp2101.h"
#include "tuya_ble_nimble.h"
#include "nvs_creds.h"
#include "esp_bt.h"

#include "app_config.h"

#include "mbedtls/base64.h"

#define WIFI_CONNECTED_BIT  BIT0
#define AUDIO_RINGBUF_SIZE  (256 * 1024)  /* server sends full stream in burst, need big buffer */
#define AUDIO_SAMPLE_RATE   16000
#define MAX_WAIT_MS         60000

static const char *TAG = "app";
static EventGroupHandle_t s_wifi_event_group;

extern const pal_t *tai_pal_freertos(void);

const pal_t *get_default_pal(void)
{
    return tai_pal_freertos();
}

static volatile int g_done = 0;

/* AI response text accumulation (written from on_text callback) */
static char   g_response_text[2048];
static size_t g_response_len = 0;

/* Interaction state machine */
typedef enum {
    ST_IDLE, ST_RECORDING, ST_PHOTO_RECORDING, ST_THINKING, ST_RESPONDING
} app_state_t;
static volatile app_state_t g_state = ST_IDLE;
static volatile int         g_capture_on = 0;   /* button → mic task */
static tai_ctx_t           *g_ctx = NULL;        /* set once connected */

/* BLE provisioning result (filled by prov callback) */
static tuya_ble_wifi_creds_t g_prov_creds;
static volatile int          g_prov_done = 0;

/* Photo capture (touch button → mic task) */
static volatile int g_take_photo = 0;
static uint8_t     *g_photo_jpeg = NULL;
static size_t       g_photo_len  = 0;
static uint16_t     g_photo_w = 0, g_photo_h = 0;

/* On-screen preview thumbnail (JPEG decoded to RGB565) */
#define PREVIEW_W 160
#define PREVIEW_H 120
static uint8_t       *s_preview_rgb = NULL;
static lv_image_dsc_t s_preview_dsc;
static lv_obj_t      *s_preview_img = NULL;

/* Mic capture buffers: 20ms @16k. RX is stereo (channel=2); deinterleave to mono. */
#define MIC_FRAMES  (MIC_SAMPLE_RATE / 50)       /* 320 frames = 20ms */
static int16_t s_mic_stereo[MIC_FRAMES * 2];     /* interleaved L/R from ES8311 */
static int16_t s_mic_mono[MIC_FRAMES];           /* left channel → mono PCM */

/* -- LCD (ST7796, 320×480) ----------------------------------------------- */

static esp_lcd_panel_handle_t s_lcd = NULL;

/* RGB565 color helpers */
#define COLOR_BLACK   0x0000u
#define COLOR_NAVY    0x000Fu   /* dark navy for title bar */
#define COLOR_BLUE    0x001Fu
#define COLOR_GREEN   0x07E0u
#define COLOR_YELLOW  0xFFE0u
#define COLOR_CYAN    0x07FFu
#define COLOR_WHITE   0xFFFFu
#define COLOR_GRAY    0x7BEFu   /* medium gray for separators */

/* -- ES8311 audio (via esp_codec_dev) ------------------------------------ */

static i2s_chan_handle_t      s_i2s_tx    = NULL;
static i2s_chan_handle_t      s_i2s_rx    = NULL;
static i2c_master_bus_handle_t s_i2c_bus  = NULL;
static esp_codec_dev_handle_t  s_codec    = NULL;   /* output (DAC / speaker) */
static esp_codec_dev_handle_t  s_codec_in = NULL;   /* input  (ADC / mic)     */
static RingbufHandle_t         s_audio_buf = NULL;

static void i2c_scan(i2c_master_bus_handle_t bus)
{
    ESP_LOGI(TAG, "I2C scan:");
    for (uint8_t addr = 0x08; addr <= 0x77; addr++) {
        esp_err_t ret = i2c_master_probe(bus, addr, 50);
        if (ret == ESP_OK) {
            ESP_LOGI(TAG, "  found device at 0x%02X", addr);
        }
    }
    ESP_LOGI(TAG, "I2C scan done");
}

/* -- LVGL chat UI (CJK via font_puhui_16_4) ------------------------------ */

LV_FONT_DECLARE(font_puhui_16_4);

static lv_obj_t *s_status_label = NULL;
static lv_obj_t *s_user_label   = NULL;
static lv_obj_t *s_ai_label     = NULL;

static inline lv_color_t rgb565_to_lv(uint16_t c)
{
    uint8_t r = (uint8_t)(((c >> 11) & 0x1F) << 3);
    uint8_t g = (uint8_t)(((c >> 5)  & 0x3F) << 2);
    uint8_t b = (uint8_t)(( c        & 0x1F) << 3);
    return lv_color_make(r, g, b);
}

/* Photo button click: defer capture to mic task (avoid blocking LVGL). */
static void photo_btn_event_cb(lv_event_t *e)
{
    (void)e;
    if (g_state == ST_IDLE) g_take_photo = 1;
}

/* Build chat UI: status line + You / AI message areas + photo button. CJK-capable. */
static void ui_build(void)
{
    lvgl_port_lock(0);
    lv_obj_t *scr = lv_screen_active();
    lv_obj_set_style_bg_color(scr, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_set_style_text_font(scr, &font_puhui_16_4, 0);
    lv_obj_set_style_text_color(scr, lv_color_white(), 0);
    lv_obj_set_style_pad_all(scr, 0, 0);

    s_status_label = lv_label_create(scr);
    lv_label_set_long_mode(s_status_label, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(s_status_label, LCD_H_RES - 8);
    lv_obj_align(s_status_label, LV_ALIGN_TOP_LEFT, 4, 4);
    lv_label_set_text(s_status_label, "");

    s_user_label = lv_label_create(scr);
    lv_label_set_long_mode(s_user_label, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(s_user_label, LCD_H_RES - 8);
    lv_obj_align(s_user_label, LV_ALIGN_TOP_LEFT, 4, 30);
    lv_obj_set_style_text_color(s_user_label, lv_color_hex(0x00C8E8), 0);
    lv_label_set_text(s_user_label, "");

    /* Photo preview thumbnail (hidden until a photo is taken) */
    s_preview_img = lv_image_create(scr);
    lv_obj_align(s_preview_img, LV_ALIGN_TOP_MID, 0, 52);
    lv_obj_add_flag(s_preview_img, LV_OBJ_FLAG_HIDDEN);

    s_ai_label = lv_label_create(scr);
    lv_label_set_long_mode(s_ai_label, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(s_ai_label, LCD_H_RES - 8);
    lv_obj_set_height(s_ai_label, LCD_V_RES - 180 - 56);  /* below preview, above button */
    lv_obj_align(s_ai_label, LV_ALIGN_TOP_LEFT, 4, 180);
    lv_label_set_text(s_ai_label, "");

    /* Photo button (bottom): tap to take a photo, then hold BOOT to ask. */
    lv_obj_t *btn = lv_button_create(scr);
    lv_obj_set_size(btn, 140, 46);
    lv_obj_align(btn, LV_ALIGN_BOTTOM_MID, 0, -6);
    lv_obj_add_event_cb(btn, photo_btn_event_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *btn_lbl = lv_label_create(btn);
    lv_label_set_text(btn_lbl, "拍照提问");
    lv_obj_center(btn_lbl);

    lvgl_port_unlock();
}

/* Init FT6336 (FT5x06-compatible) touch and wire it into LVGL. */
static void touch_init(void)
{
    esp_lcd_panel_io_handle_t tp_io = NULL;
    esp_lcd_panel_io_i2c_config_t tp_io_cfg = ESP_LCD_TOUCH_IO_I2C_FT5x06_CONFIG();
    tp_io_cfg.scl_speed_hz = 400000;
    if (esp_lcd_new_panel_io_i2c(s_i2c_bus, &tp_io_cfg, &tp_io) != ESP_OK) {
        ESP_LOGE(TAG, "touch io init failed");
        return;
    }
    esp_lcd_touch_config_t tp_cfg = {
        .x_max = LCD_H_RES,
        .y_max = LCD_V_RES,
        .rst_gpio_num = GPIO_NUM_NC,
        .int_gpio_num = GPIO_NUM_NC,
        .flags = { .swap_xy = 0, .mirror_x = 1, .mirror_y = 0 },  /* match LCD mirror */
    };
    esp_lcd_touch_handle_t tp = NULL;
    if (esp_lcd_touch_new_i2c_ft5x06(tp_io, &tp_cfg, &tp) != ESP_OK) {
        ESP_LOGE(TAG, "touch controller init failed");
        return;
    }
    lvgl_port_touch_cfg_t touch_cfg = {
        .disp   = lv_display_get_default(),
        .handle = tp,
    };
    lvgl_port_add_touch(&touch_cfg);
    ESP_LOGI(TAG, "touch ready (FT6336)");
}

/* Update status line (color is an RGB565 COLOR_* constant). */
static void lcd_show_status(const char *msg, uint16_t color)
{
    if (!s_status_label) return;
    lvgl_port_lock(0);
    lv_obj_set_style_text_color(s_status_label, rgb565_to_lv(color), 0);
    lv_label_set_text(s_status_label, msg);
    lvgl_port_unlock();
}

/* Show the user's message (You area). */
static void lcd_show_user_msg(const char *msg)
{
    if (!s_user_label) return;
    lvgl_port_lock(0);
    lv_label_set_text_fmt(s_user_label, "You: %s", msg);
    lvgl_port_unlock();
}

/* Show AI response (AI area). */
static void lcd_show_response(const char *text)
{
    if (!s_ai_label) return;
    lvgl_port_lock(0);
    lv_label_set_text_fmt(s_ai_label, "AI: %s", text);
    lvgl_port_unlock();
}

static void lcd_init(void)
{
    /* Backlight: active-high (confirmed from Waveshare official example) */
    gpio_reset_pin(LCD_BL_PIN);
    gpio_set_direction(LCD_BL_PIN, GPIO_MODE_OUTPUT);
    gpio_set_level(LCD_BL_PIN, 1);
    ESP_LOGI(TAG, "LCD BL GPIO%d HIGH", LCD_BL_PIN);

    /* SPI bus — no MISO, no hardware CS (CS=NC on ST7796 board) */
    spi_bus_config_t bus_cfg = {
        .mosi_io_num     = LCD_MOSI_PIN,
        .miso_io_num     = -1,
        .sclk_io_num     = LCD_CLK_PIN,
        .quadwp_io_num   = -1,
        .quadhd_io_num   = -1,
        .max_transfer_sz = LCD_H_RES * sizeof(uint16_t),
    };
    ESP_ERROR_CHECK(spi_bus_initialize(LCD_HOST, &bus_cfg, SPI_DMA_CH_AUTO));

    /* Panel IO at 40 MHz (ST7796 supports up to 80 MHz) */
    esp_lcd_panel_io_handle_t io;
    esp_lcd_panel_io_spi_config_t io_cfg = {
        .cs_gpio_num        = -1,
        .dc_gpio_num        = LCD_DC_PIN,
        .pclk_hz            = 40 * 1000 * 1000,
        .lcd_cmd_bits       = 8,
        .lcd_param_bits     = 8,
        .spi_mode           = 0,
        .trans_queue_depth  = 10,
    };
    ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)LCD_HOST, &io_cfg, &io));

    /* ST7796 panel — RST done via TCA9554 in board_hw_init, so reset_gpio_num=-1 */
    esp_lcd_panel_dev_config_t panel_cfg = {
        .reset_gpio_num  = -1,
        .rgb_ele_order   = LCD_RGB_ELEMENT_ORDER_BGR,
        .bits_per_pixel  = 16,
    };
    ESP_ERROR_CHECK(esp_lcd_new_panel_st7796(io, &panel_cfg, &s_lcd));

    ESP_ERROR_CHECK(esp_lcd_panel_reset(s_lcd));
    ESP_ERROR_CHECK(esp_lcd_panel_init(s_lcd));
    ESP_ERROR_CHECK(esp_lcd_panel_invert_color(s_lcd, true));
    ESP_ERROR_CHECK(esp_lcd_panel_disp_on_off(s_lcd, true));

    /* Hand the panel to LVGL. rotation.mirror_x corrects the Waveshare 3.5"
     * reversed column axis; flags.swap_bytes does the RGB565 big-endian swap. */
    lv_init();
    lvgl_port_cfg_t port_cfg = ESP_LVGL_PORT_INIT_CONFIG();
    port_cfg.task_priority = 3;
    ESP_ERROR_CHECK(lvgl_port_init(&port_cfg));

    lvgl_port_display_cfg_t disp_cfg = {
        .io_handle     = io,
        .panel_handle  = s_lcd,
        .buffer_size   = LCD_H_RES * 10,   /* small internal DMA buffer (~6.4KB) */
        .double_buffer = false,
        .hres          = LCD_H_RES,
        .vres          = LCD_V_RES,
        .monochrome    = false,
        .rotation      = { .swap_xy = false, .mirror_x = true, .mirror_y = false },
        .color_format  = LV_COLOR_FORMAT_RGB565,
        .flags = { .buff_dma = true, .buff_spiram = false, .swap_bytes = true },
    };
    if (lvgl_port_add_disp(&disp_cfg) == NULL) {
        ESP_LOGE(TAG, "lvgl_port_add_disp failed");
        return;
    }
    ui_build();
    ESP_LOGI(TAG, "LCD + LVGL ready");
}

/* -- Camera (OV2640/OV5640, JPEG, SCCB shares I2C_NUM_0) ----------------- */

static void camera_init(void)
{
    camera_config_t config = {
        .ledc_channel = LEDC_CHANNEL_0,
        .ledc_timer   = LEDC_TIMER_0,
        .pin_d0 = CAM_D0_PIN, .pin_d1 = CAM_D1_PIN, .pin_d2 = CAM_D2_PIN,
        .pin_d3 = CAM_D3_PIN, .pin_d4 = CAM_D4_PIN, .pin_d5 = CAM_D5_PIN,
        .pin_d6 = CAM_D6_PIN, .pin_d7 = CAM_D7_PIN,
        .pin_xclk = CAM_XCLK_PIN, .pin_pclk = CAM_PCLK_PIN,
        .pin_vsync = CAM_VSYNC_PIN, .pin_href = CAM_HREF_PIN,
        .pin_sccb_sda = -1, .pin_sccb_scl = -1, .sccb_i2c_port = I2C_NUM_0,
        .pin_pwdn = -1, .pin_reset = -1,
        .xclk_freq_hz = 20000000,
        .frame_size   = FRAMESIZE_VGA,       /* 640x480 */
        .pixel_format = PIXFORMAT_JPEG,
        .grab_mode    = CAMERA_GRAB_WHEN_EMPTY,
        .fb_location  = CAMERA_FB_IN_PSRAM,
        .jpeg_quality = 12,
        .fb_count     = 1,
    };
    esp_err_t err = esp_camera_init(&config);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "camera init failed: 0x%x", err);
        return;
    }
    sensor_t *s = esp_camera_sensor_get();
    if (s && s->set_vflip) s->set_vflip(s, 1);
    ESP_LOGI(TAG, "camera ready (JPEG VGA)");
}

/* -- Early board init: I2C bus + TCA9554 LCD reset (must run before lcd_init) */
static void board_hw_init(void)
{
    i2c_master_bus_config_t i2c_cfg = {
        .i2c_port              = I2C_NUM_0,
        .sda_io_num            = I2C_SDA_PIN,
        .scl_io_num            = I2C_SCL_PIN,
        .clk_source            = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt     = 7,
        .flags.enable_internal_pullup = true,
    };
    ESP_ERROR_CHECK(i2c_new_master_bus(&i2c_cfg, &s_i2c_bus));
    i2c_scan(s_i2c_bus);

    /* TCA9554 @0x20: pin1 = LCD_RST.  Toggle low→high to hardware-reset ST7796. */
    i2c_device_config_t tca_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address  = TCA9554_I2C_ADDR,
        .scl_speed_hz    = 100000,
    };
    i2c_master_dev_handle_t tca;
    ESP_ERROR_CHECK(i2c_master_bus_add_device(s_i2c_bus, &tca_cfg, &tca));

    /* Configure pin1 as output (bit=0), others as inputs */
    uint8_t cmd[2];
    cmd[0] = TCA9554_CONFIG_REG; cmd[1] = (uint8_t)(~LCD_RST_BIT);
    ESP_ERROR_CHECK(i2c_master_transmit(tca, cmd, 2, 100));

    /* Assert reset (LOW) */
    cmd[0] = TCA9554_OUTPUT_REG; cmd[1] = 0x00;
    ESP_ERROR_CHECK(i2c_master_transmit(tca, cmd, 2, 100));
    vTaskDelay(pdMS_TO_TICKS(10));

    /* Release reset (HIGH) */
    cmd[1] = LCD_RST_BIT;
    ESP_ERROR_CHECK(i2c_master_transmit(tca, cmd, 2, 100));
    vTaskDelay(pdMS_TO_TICKS(100));

    i2c_master_bus_rm_device(tca);
    ESP_LOGI(TAG, "board_hw_init done (TCA9554 LCD reset complete)");
}

static void audio_init(void)
{
    /* I2C bus already created in board_hw_init; s_i2c_bus is valid */

    /* 1. I2S TX channel (GPIO config; esp_codec_dev will enable it) */
    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    chan_cfg.auto_clear = true;
    ESP_ERROR_CHECK(i2s_new_channel(&chan_cfg, &s_i2s_tx, &s_i2s_rx));

    i2s_std_config_t std_cfg = {
        .clk_cfg  = {
            .sample_rate_hz = AUDIO_SAMPLE_RATE,
            .clk_src        = I2S_CLK_SRC_DEFAULT,
            .mclk_multiple  = I2S_MCLK_MULTIPLE_256,
        },
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(
                        I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {
            .mclk = I2S_MCK_PIN,
            .bclk = I2S_BCK_PIN,
            .ws   = I2S_WS_PIN,
            .dout = I2S_DOUT_PIN,
            .din  = I2S_DIN_PIN,
        },
    };
    ESP_ERROR_CHECK(i2s_channel_init_std_mode(s_i2s_tx, &std_cfg));
    ESP_ERROR_CHECK(i2s_channel_init_std_mode(s_i2s_rx, &std_cfg));
    /* Note: do NOT call i2s_channel_enable() -- esp_codec_dev_open() does it */

    /* 4. esp_codec_dev interfaces */
    audio_codec_i2s_cfg_t i2s_data_cfg = {
        .port       = 0,
        .rx_handle  = s_i2s_rx,   /* full-duplex: mic capture path */
        .tx_handle  = s_i2s_tx,
    };
    const audio_codec_data_if_t *data_if = audio_codec_new_i2s_data(&i2s_data_cfg);
    assert(data_if);

    audio_codec_i2c_cfg_t i2c_ctrl_cfg = {
        .port       = I2C_NUM_0,
        .addr       = ES8311_I2C_ADDR,
        .bus_handle = s_i2c_bus,
    };
    const audio_codec_ctrl_if_t *ctrl_if = audio_codec_new_i2c_ctrl(&i2c_ctrl_cfg);
    assert(ctrl_if);

    const audio_codec_gpio_if_t *gpio_if = audio_codec_new_gpio();
    assert(gpio_if);

    /* 5. ES8311 codec */
    es8311_codec_cfg_t es8311_cfg = {
        .ctrl_if    = ctrl_if,
        .gpio_if    = gpio_if,
        .codec_mode = ESP_CODEC_DEV_WORK_MODE_BOTH,   /* DAC (speaker) + ADC (mic) */
        .pa_pin     = GPIO_NUM_NC,   /* no PA enable GPIO on this board */
        .use_mclk   = true,
        .hw_gain    = {.pa_voltage = 5.0f, .codec_dac_voltage = 3.3f},
    };
    const audio_codec_if_t *codec_if = es8311_codec_new(&es8311_cfg);
    if (!codec_if) {
        ESP_LOGE(TAG, "es8311_codec_new failed -- check I2C address/wiring");
        return;
    }

    esp_codec_dev_cfg_t dev_cfg = {
        .dev_type = ESP_CODEC_DEV_TYPE_OUT,
        .codec_if = codec_if,
        .data_if  = data_if,
    };
    s_codec = esp_codec_dev_new(&dev_cfg);
    if (!s_codec) {
        ESP_LOGE(TAG, "esp_codec_dev_new failed");
        return;
    }

    /* 6. Open codec: configures ES8311 registers + enables I2S */
    esp_codec_dev_sample_info_t fs = {
        .bits_per_sample = 16,
        .channel         = 2,   /* stereo — ES8311 outputs L+R, NS4150B on either side */
        .sample_rate     = AUDIO_SAMPLE_RATE,
    };
    esp_err_t err = esp_codec_dev_open(s_codec, &fs);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_codec_dev_open failed: %s", esp_err_to_name(err));
        return;
    }
    esp_codec_dev_set_out_vol(s_codec, 90);
    ESP_LOGI(TAG, "ES8311 ready: %d Hz mono 16-bit", AUDIO_SAMPLE_RATE);

    /* Input (mic) device: shares codec_if + data_if with output. */
    esp_codec_dev_cfg_t dev_cfg_in = {
        .dev_type = ESP_CODEC_DEV_TYPE_IN,
        .codec_if = codec_if,
        .data_if  = data_if,
    };
    s_codec_in = esp_codec_dev_new(&dev_cfg_in);
    if (s_codec_in) {
        esp_codec_dev_sample_info_t fs_in = {
            .bits_per_sample = 16,
            .channel         = 2,   /* match stereo I2S/TX to avoid slot reconfig; deinterleave to mono when sending */
            .sample_rate     = MIC_SAMPLE_RATE,
        };
        esp_err_t e = esp_codec_dev_open(s_codec_in, &fs_in);
        if (e == ESP_OK) {
            esp_codec_dev_set_in_gain(s_codec_in, 40.0);
            ESP_LOGI(TAG, "ES8311 mic ready: %d Hz mono", MIC_SAMPLE_RATE);
        } else {
            ESP_LOGE(TAG, "esp_codec_dev_open(IN) failed: %s", esp_err_to_name(e));
        }
    } else {
        ESP_LOGE(TAG, "esp_codec_dev_new(IN) failed");
    }
}

/* Stereo interleave buffer: max 2048 mono samples → 4096 stereo int16_t = 8 KB */
static int16_t s_stereo_buf[4096];

static void audio_play_task(void *arg)
{
    while (1) {
        size_t item_size = 0;
        void *item = xRingbufferReceiveUpTo(s_audio_buf, &item_size,
                                            pdMS_TO_TICKS(200), 4096);
        if (item) {
            if (s_codec) {
                /* Duplicate mono → stereo so both LOUT and ROUT carry audio */
                size_t samples = item_size / sizeof(int16_t);
                if (samples > 2048) samples = 2048;
                const int16_t *src = (const int16_t *)item;
                for (size_t i = 0; i < samples; i++) {
                    s_stereo_buf[i * 2]     = src[i];
                    s_stereo_buf[i * 2 + 1] = src[i];
                }
                esp_codec_dev_write(s_codec, s_stereo_buf,
                                    (int)(samples * 2 * sizeof(int16_t)));
            }
            vRingbufferReturnItem(s_audio_buf, item);
        }
    }
}

/* -- Mic capture + button (push-to-talk) -------------------------------- */

/* Show the captured JPEG as an on-screen thumbnail (decoded to RGB565). */
static void preview_show(void)
{
    if (!s_preview_img) return;
    if (!s_preview_rgb)
        s_preview_rgb = heap_caps_malloc(PREVIEW_W * PREVIEW_H * 2,
                                         MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_preview_rgb) return;
    /* 640x480 JPEG → /4 → 160x120 RGB565 */
    if (!jpg2rgb565(g_photo_jpeg, g_photo_len, s_preview_rgb, JPG_SCALE_4X)) {
        ESP_LOGW(TAG, "preview decode failed");
        return;
    }
    lvgl_port_lock(0);
    s_preview_dsc.header.magic  = LV_IMAGE_HEADER_MAGIC;
    s_preview_dsc.header.cf     = LV_COLOR_FORMAT_RGB565;
    s_preview_dsc.header.w      = PREVIEW_W;
    s_preview_dsc.header.h      = PREVIEW_H;
    s_preview_dsc.header.stride = PREVIEW_W * 2;
    s_preview_dsc.data          = s_preview_rgb;
    s_preview_dsc.data_size     = PREVIEW_W * PREVIEW_H * 2;
    lv_image_set_src(s_preview_img, &s_preview_dsc);
    lv_obj_invalidate(s_preview_img);      /* redraw with the new frame */
    lv_obj_clear_flag(s_preview_img, LV_OBJ_FLAG_HIDDEN);
    lvgl_port_unlock();
}

static void preview_hide(void)
{
    if (!s_preview_img) return;
    lvgl_port_lock(0);
    lv_obj_add_flag(s_preview_img, LV_OBJ_FLAG_HIDDEN);
    lvgl_port_unlock();
}

/* Capture a JPEG into PSRAM and enter photo-question mode. Runs in mic task. */
static void take_photo(void)
{
    if (g_state != ST_IDLE || !g_ctx) return;
    lcd_show_status("拍照中...", COLOR_YELLOW);
    /* Warm up: discard a few frames so OV5640 auto-exposure/gain converges. */
    for (int i = 0; i < 4; i++) {
        camera_fb_t *w = esp_camera_fb_get();
        if (w) esp_camera_fb_return(w);
    }
    camera_fb_t *fb = esp_camera_fb_get();
    if (!fb) { lcd_show_status("相机错误", COLOR_YELLOW); return; }
    if (g_photo_jpeg) { heap_caps_free(g_photo_jpeg); g_photo_jpeg = NULL; }
    g_photo_jpeg = heap_caps_malloc(fb->len, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (g_photo_jpeg) {
        memcpy(g_photo_jpeg, fb->buf, fb->len);
        g_photo_len = fb->len; g_photo_w = fb->width; g_photo_h = fb->height;
    }
    esp_camera_fb_return(fb);
    if (!g_photo_jpeg) { lcd_show_status("内存不足", COLOR_YELLOW); return; }
    g_response_len = 0; g_response_text[0] = '\0';
    lcd_show_user_msg("(已拍照)");
    lcd_show_response("");
    preview_show();
    lcd_show_status("已拍照，按住BOOT提问", COLOR_GREEN);
    g_state = ST_PHOTO_RECORDING;
    ESP_LOGI(TAG, "photo captured: %u bytes %ux%u",
             (unsigned)g_photo_len, g_photo_w, g_photo_h);
}

static void mic_capture_task(void *arg)
{
    (void)arg;
    while (1) {
        if (g_take_photo) { g_take_photo = 0; take_photo(); }
        if (g_capture_on && s_codec_in && g_ctx) {
            int r = esp_codec_dev_read(s_codec_in, s_mic_stereo, sizeof(s_mic_stereo));
            if (r == ESP_CODEC_DEV_OK) {
                /* deinterleave: take left channel → mono PCM for cloud ASR */
                for (int i = 0; i < MIC_FRAMES; i++) s_mic_mono[i] = s_mic_stereo[i * 2];
                if (g_state == ST_PHOTO_RECORDING)
                    tai_send_image_audio_chunk(g_ctx, (uint8_t *)s_mic_mono, sizeof(s_mic_mono));
                else
                    tai_send_audio_chunk(g_ctx, (uint8_t *)s_mic_mono, sizeof(s_mic_mono));
            }
        } else {
            vTaskDelay(pdMS_TO_TICKS(10));
        }
    }
}

static void on_button_press(void *arg, void *data)
{
    (void)arg; (void)data;
    if (!g_ctx) return;
    if (g_state == ST_IDLE) {
        g_response_len = 0; g_response_text[0] = '\0';
        preview_hide();
        lcd_show_user_msg("(录音中)");
        lcd_show_status("聆听中...", COLOR_GREEN);
        tai_send_audio_start(g_ctx, TAI_AUDIO_PCM, 1, 16, MIC_SAMPLE_RATE);
        g_state = ST_RECORDING;
        g_capture_on = 1;
    } else if (g_state == ST_PHOTO_RECORDING && g_photo_jpeg) {
        lcd_show_status("聆听中（看图）...", COLOR_GREEN);
        int rc = tai_send_image_audio_start(g_ctx, g_photo_jpeg, g_photo_len,
                                            TAI_IMG_JPEG, g_photo_w, g_photo_h,
                                            TAI_AUDIO_PCM, 1, 16, MIC_SAMPLE_RATE);
        if (rc != TAI_OK) {
            ESP_LOGE(TAG, "image_audio_start failed: %d", rc);
            lcd_show_status("图片发送失败", COLOR_YELLOW);
            return;
        }
        g_capture_on = 1;   /* stays ST_PHOTO_RECORDING; mic task uses image_audio_chunk */
    }
}

static void on_button_release(void *arg, void *data)
{
    (void)arg; (void)data;
    if (g_state != ST_RECORDING && g_state != ST_PHOTO_RECORDING) return;
    g_capture_on = 0;
    vTaskDelay(pdMS_TO_TICKS(30));   /* let the last in-flight chunk flush */
    if (g_state == ST_PHOTO_RECORDING) {
        tai_send_image_audio_end(g_ctx);
        if (g_photo_jpeg) { heap_caps_free(g_photo_jpeg); g_photo_jpeg = NULL; }
    } else {
        tai_send_audio_end(g_ctx);
    }
    lcd_show_status("思考中...", COLOR_YELLOW);
    g_state = ST_THINKING;
}

static void button_init(void)
{
    button_config_t cfg = {
        .type = BUTTON_TYPE_GPIO,
        .gpio_button_config = {
            .gpio_num     = BOOT_BUTTON_GPIO,
            .active_level = 0,   /* BOOT is active-low */
        },
    };
    button_handle_t btn = iot_button_create(&cfg);
    if (!btn) {
        ESP_LOGE(TAG, "button init failed");
        return;
    }
    iot_button_register_cb(btn, BUTTON_PRESS_DOWN, on_button_press, NULL);
    iot_button_register_cb(btn, BUTTON_PRESS_UP,   on_button_release, NULL);
    ESP_LOGI(TAG, "BOOT button ready (hold to talk)");
}

/* -- Callbacks ---------------------------------------------------------- */

/* Forward declarations for JSON helpers defined later in this file */
static char *json_get_object(const char *json, const char *key);
static int   json_get_string(const char *json, const char *key, char *out, size_t cap);

static void on_text(tai_ctx_t *ctx, const char *text, size_t len,
                    uint8_t stream_flag, void *ud)
{
    (void)ctx; (void)ud;
    if (len == 0) return;

    /* Each packet is a JSON object. Two kinds:
     *   ASR: {"bizType":"ASR",...,"data":{"text":"<你说的话>",...}}   → You area
     *   NLG: {"bizType":"NLG",...,"data":{"content":"<AI回答>",...}}  → AI area */
    char *tmp = (char *)malloc(len + 1);
    if (tmp) {
        memcpy(tmp, text, len);
        tmp[len] = '\0';
        char biz[16] = {0};
        json_get_string(tmp, "bizType", biz, sizeof(biz));
        char *data_obj = json_get_object(tmp, "data");
        free(tmp);
        if (data_obj) {
            if (strcmp(biz, "ASR") == 0) {
                /* ASR: each packet carries the full transcription so far. */
                char asr[256];
                if (json_get_string(data_obj, "text", asr, sizeof(asr)) == 0
                        && asr[0] != '\0') {
                    lcd_show_user_msg(asr);
                }
            } else {
                /* NLG: accumulate content, show incrementally in AI area. */
                char content[512];
                if (json_get_string(data_obj, "content", content, sizeof(content)) == 0
                        && content[0] != '\0') {
                    printf("%s", content);
                    fflush(stdout);
                    size_t clen = strlen(content);
                    if (g_response_len + clen < sizeof(g_response_text) - 1) {
                        memcpy(g_response_text + g_response_len, content, clen);
                        g_response_len += clen;
                        g_response_text[g_response_len] = '\0';
                    }
                    if (g_response_len == clen) {   /* first NLG chunk */
                        g_state = ST_RESPONDING;
                        lcd_show_status("回答中...", COLOR_GREEN);
                    }
                    lcd_show_response(g_response_text);
                }
            }
            free(data_obj);
        }
    }
    ESP_LOGI(TAG, "on_text: len=%zu flag=%u text_accum=%zu", len, stream_flag, g_response_len);

    if (stream_flag == TAI_STREAM_END || stream_flag == TAI_STREAM_ONE_SHOT) {
        printf("\n");
        lcd_show_status("已回复", COLOR_GREEN);
    }
}

static void on_audio(tai_ctx_t *ctx, const uint8_t *data, size_t len,
                     uint32_t sample_rate, uint16_t frame_duration, void *ud)
{
    (void)ctx; (void)sample_rate; (void)frame_duration; (void)ud;
    if (!data || len == 0 || !s_audio_buf) return;
    xRingbufferSend(s_audio_buf, data, len, pdMS_TO_TICKS(50));
}

static void on_event(tai_ctx_t *ctx, uint16_t event_type,
                     const uint8_t *data, size_t len, void *ud)
{
    (void)data; (void)len; (void)ud;
    if (event_type == TAI_EVT_END) {
        g_done = 1;
        g_state = ST_IDLE;
        lcd_show_status("按住BOOT说话 · 点按钮拍照", COLOR_CYAN);
    } else if (event_type == TAI_EVT_MCP_CMD) {
        tai_send_mcp_response(ctx,
            "{\"jsonrpc\":\"2.0\",\"id\":1,"
            "\"result\":{\"content\":[{\"type\":\"text\",\"text\":\"\"}]}}");
    }
}

static void on_disconnect(tai_ctx_t *ctx, uint16_t code, void *ud)
{
    (void)ctx; (void)ud;
    ESP_LOGW(TAG, "Disconnected: code=%u", (unsigned)code);
    g_done = 1;
}

/* -- Minimal JSON helpers ----------------------------------------------- */

static const char *json_find_value(const char *json, const char *key)
{
    if (!json || !key) return NULL;
    char search[128];
    snprintf(search, sizeof(search), "\"%s\"", key);
    const char *p = strstr(json, search);
    if (!p) return NULL;
    p += strlen(search);
    while (*p == ' ' || *p == ':' || *p == '\t') p++;
    return p;
}

static int json_get_string(const char *json, const char *key,
                           char *out, size_t cap)
{
    const char *p = json_find_value(json, key);
    if (!p || *p != '"') return -1;
    p++;
    const char *end = strchr(p, '"');
    if (!end) return -1;
    size_t len = (size_t)(end - p);
    if (len >= cap) len = cap - 1;
    memcpy(out, p, len);
    out[len] = '\0';
    return 0;
}

static int json_get_long(const char *json, const char *key, long *out)
{
    const char *p = json_find_value(json, key);
    if (!p) return -1;
    if (*p != '-' && (*p < '0' || *p > '9')) return -1;
    *out = strtol(p, NULL, 10);
    return 0;
}

static int json_array_first_string(const char *json, const char *key,
                                   char *out, size_t cap)
{
    const char *p = json_find_value(json, key);
    if (!p || *p != '[') return -1;
    p++;
    while (*p == ' ') p++;
    if (*p != '"') return -1;
    p++;
    const char *end = strchr(p, '"');
    if (!end) return -1;
    size_t len = (size_t)(end - p);
    if (len >= cap) len = cap - 1;
    memcpy(out, p, len);
    out[len] = '\0';
    return 0;
}

static char *json_get_object(const char *json, const char *key)
{
    const char *p = json_find_value(json, key);
    if (!p || *p != '{') return NULL;
    int depth = 0;
    const char *start = p, *q = p;
    while (*q) {
        if (*q == '{') depth++;
        else if (*q == '}' && --depth == 0) {
            size_t len = (size_t)(q - start + 1);
            char *obj = (char *)malloc(len + 1);
            if (obj) { memcpy(obj, start, len); obj[len] = '\0'; }
            return obj;
        }
        q++;
    }
    return NULL;
}

/* -- Base64 decode ------------------------------------------------------ */

static char *b64_decode(const char *encoded, size_t *out_len)
{
    size_t elen = strlen(encoded);
    size_t dlen = 0;
    if (mbedtls_base64_decode(NULL, 0, &dlen,
                               (const unsigned char *)encoded, elen) != MBEDTLS_ERR_BASE64_BUFFER_TOO_SMALL)
        return NULL;
    char *out = (char *)malloc(dlen + 1);
    if (!out) return NULL;
    if (mbedtls_base64_decode((unsigned char *)out, dlen, &dlen,
                               (const unsigned char *)encoded, elen) != 0) {
        free(out);
        return NULL;
    }
    out[dlen] = '\0';
    if (out_len) *out_len = dlen;
    return out;
}

/* -- Parse token -------------------------------------------------------- */

typedef struct {
    char     host[256];
    char     tls_sni[256];
    char     derived_client_id[256];
    char     agent_token[256];
    uint16_t port;
    long     biz_code;
    long     biz_tag;
} tai_conn_params_t;

static int parse_token(const char *raw_token, tai_conn_params_t *p)
{
    memset(p, 0, sizeof(*p));

    char *json = NULL;
    {
        size_t dl = 0;
        char *decoded = b64_decode(raw_token, &dl);
        if (decoded && dl > 0 && decoded[0] == '{') {
            json = decoded;
        } else {
            free(decoded);
            json = strdup(raw_token);
        }
    }
    if (!json) return -1;

    char *conn = json_get_object(json, "connect_conf");
    if (!conn) {
        ESP_LOGE(TAG, "parse_token: 'connect_conf' not found");
        free(json);
        return -1;
    }

    json_array_first_string(conn, "hosts", p->host, sizeof(p->host));

    if (json_array_first_string(conn, "domains", p->tls_sni, sizeof(p->tls_sni)) != 0)
        strncpy(p->tls_sni, p->host, sizeof(p->tls_sni) - 1);

    long port = 0;
    if (json_get_long(conn, "ecc_tls_port", &port) != 0)
        json_get_long(conn, "tcpport", &port);
    p->port = (port > 0) ? (uint16_t)port : 443;

    json_get_string(conn, "derived_client_id",
                    p->derived_client_id, sizeof(p->derived_client_id));
    free(conn);

    char *sess = json_get_object(json, "session_conf");
    if (sess) {
        json_get_string(sess, "agentToken",
                        p->agent_token, sizeof(p->agent_token));
        char *biz = json_get_object(sess, "bizConfig");
        if (biz) {
            json_get_long(biz, "bizCode", &p->biz_code);
            json_get_long(biz, "bizTag",  &p->biz_tag);
            free(biz);
        }
        free(sess);
    }

    free(json);

    if (p->host[0] == '\0') {
        ESP_LOGE(TAG, "parse_token: could not extract host");
        return -1;
    }
    return 0;
}

/* -- WiFi --------------------------------------------------------------- */

static void wifi_event_handler(void *arg, esp_event_base_t event_base,
                               int32_t event_id, void *event_data)
{
    if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_DISCONNECTED) {
        esp_wifi_connect();
    } else if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *event = (ip_event_got_ip_t *)event_data;
        ESP_LOGI(TAG, "Got IP: " IPSTR, IP2STR(&event->ip_info.ip));
        xEventGroupSetBits(s_wifi_event_group, WIFI_CONNECTED_BIT);
    }
}

static void wifi_init_sta(const char *ssid, const char *password)
{
    s_wifi_event_group = xEventGroupCreate();

    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));

    ESP_ERROR_CHECK(esp_event_handler_instance_register(
        WIFI_EVENT, ESP_EVENT_ANY_ID, &wifi_event_handler, NULL, NULL));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(
        IP_EVENT, IP_EVENT_STA_GOT_IP, &wifi_event_handler, NULL, NULL));

    wifi_config_t wifi_config = { 0 };
    strncpy((char *)wifi_config.sta.ssid, ssid, sizeof(wifi_config.sta.ssid) - 1);
    strncpy((char *)wifi_config.sta.password, password, sizeof(wifi_config.sta.password) - 1);
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wifi_config));
    ESP_ERROR_CHECK(esp_wifi_start());

    ESP_LOGI(TAG, "Connecting to WiFi...");
    xEventGroupWaitBits(s_wifi_event_group, WIFI_CONNECTED_BIT,
                        pdFALSE, pdFALSE, portMAX_DELAY);
    ESP_LOGI(TAG, "WiFi connected");
}

/* -- BLE provisioning --------------------------------------------------- */

static void on_prov_complete(const tuya_ble_wifi_creds_t *creds)
{
    memcpy(&g_prov_creds, creds, sizeof(g_prov_creds));
    g_prov_done = 1;
}

/* Run BLE provisioning: advertise, wait for Tuya app, connect WiFi, activate
 * with the BLE token, save creds to NVS, then reboot into run mode.
 * Does not return on success (esp_restart). */
static void run_ble_provisioning(void)
{
    lcd_show_status("请用涂鸦App配网", COLOR_WHITE);
    tuya_ble_prov_cfg_t prov_cfg = {
        .device_name = TUYA_BLE_DEVICE_NAME,
        .product_key = TUYA_PRODUCT_KEY,
        .uuid        = TUYA_UUID,
        .auth_key    = TUYA_AUTH_KEY,
        .cb          = on_prov_complete,
    };
    if (tuya_ble_nimble_start(&prov_cfg) != 0) {
        lcd_show_status("BLE启动失败", COLOR_YELLOW);
        ESP_LOGE(TAG, "tuya_ble_nimble_start failed");
        return;
    }
    ESP_LOGI(TAG, "BLE provisioning: waiting for Tuya app...");
    while (!g_prov_done) vTaskDelay(pdMS_TO_TICKS(100));
    tuya_ble_nimble_stop();
    vTaskDelay(pdMS_TO_TICKS(500));

    lcd_show_status("配网中...", COLOR_YELLOW);
    ESP_LOGI(TAG, "provisioned SSID=%s, connecting WiFi", g_prov_creds.ssid);
    wifi_init_sta(g_prov_creds.ssid, g_prov_creds.password);
    xEventGroupWaitBits(s_wifi_event_group, WIFI_CONNECTED_BIT,
                        pdFALSE, pdFALSE, portMAX_DELAY);

    lcd_show_status("激活中...", COLOR_YELLOW);
    iot_on_boarding_config_t ob = {
        .uuid = TUYA_UUID, .authkey = TUYA_AUTH_KEY, .product_key = TUYA_PRODUCT_KEY,
        .timeout_ms = 120000, .env = IOT_ENV, .mqtt_disable_tls = false,
    };
    iot_client_t *iot = iot_client_init_on_boarding_with_token(&ob, g_prov_creds.token);
    if (!iot) {
        lcd_show_status("激活失败，长按BOOT重试", COLOR_YELLOW);
        ESP_LOGE(TAG, "activation failed");
        while (1) vTaskDelay(pdMS_TO_TICKS(1000));
    }

    app_creds_t saved = { 0 };
    strncpy(saved.ssid,       g_prov_creds.ssid,     sizeof(saved.ssid) - 1);
    strncpy(saved.password,   g_prov_creds.password, sizeof(saved.password) - 1);
    strncpy(saved.devid,      iot->devid,            sizeof(saved.devid) - 1);
    strncpy(saved.secret_key, iot->secret_key,       sizeof(saved.secret_key) - 1);
    strncpy(saved.local_key,  iot->local_key,        sizeof(saved.local_key) - 1);
    app_creds_save(&saved);
    iot_client_deinit(iot);

    lcd_show_status("配网成功，重启中", COLOR_GREEN);
    ESP_LOGI(TAG, "provisioned; rebooting to run mode");
    vTaskDelay(pdMS_TO_TICKS(1500));
    esp_restart();
}

/* -- app_main ----------------------------------------------------------- */

void app_main(void)
{
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);

    /* Boot-time: hold BOOT (GPIO0) >2s to erase creds and re-provision. */
    gpio_set_direction(BOOT_BUTTON_GPIO, GPIO_MODE_INPUT);
    gpio_set_pull_mode(BOOT_BUTTON_GPIO, GPIO_PULLUP_ONLY);
    int held = 0;
    for (int i = 0; i < 20; i++) {          /* 20 × 100ms = 2s */
        if (gpio_get_level(BOOT_BUTTON_GPIO) != 0) break;   /* released */
        vTaskDelay(pdMS_TO_TICKS(100));
        held++;
    }
    if (held >= 20) {
        ESP_LOGW(TAG, "BOOT held at boot -> erase creds (re-provision)");
        app_creds_erase();
    }

    /* 0a. I2C bus + TCA9554 LCD reset (must run before lcd_init) */
    board_hw_init();
    /* 0a2. AXP2101 PMIC: enable camera power rails (before camera_init) */
    axp2101_init(s_i2c_bus);
    /* 0b. LCD init (ST7796 hardware reset already done via TCA9554) */
    lcd_init();

    /* 1. Init iot-sdk */
    iot_init_default();

    /* Load saved creds; if none → BLE provisioning (reboots into run mode). */
    app_creds_t creds = { 0 };
    if (!app_creds_load(&creds)) {
        run_ble_provisioning();
        return;   /* success reboots; failure stays inside run_ble_provisioning */
    }

    /* ---- Normal run path (already provisioned) ---- */
    /* BLE not used on this boot: release BOTH the BT controller AND the NimBLE
     * host BSS (~tens of KB internal) back to the heap so TLS/AI + camera DMA
     * have enough internal memory. esp_bt_mem_release frees more than the
     * controller-only variant. */
    esp_bt_mem_release(ESP_BT_MODE_BTDM);

    lcd_show_status("连接WiFi中...", COLOR_WHITE);
    wifi_init_sta(creds.ssid, creds.password);
    lcd_show_status("WiFi已连接", COLOR_GREEN);

    /* NOTE: audio/camera/touch are initialized AFTER TAI connects — their
     * internal-RAM DMA buffers would otherwise starve the TLS handshakes. */

    iot_client_config_t iot_cfg = {
        .devid            = {0},
        .secret_key       = {0},
        .local_key        = {0},
        .region           = IOT_REGION,
        .env              = IOT_ENV,
        .mqtt_disable_tls = false,
        .message_callback = NULL,
        .schema           = NULL,
        .schema_id        = NULL,
        .dp_state         = NULL,
    };
    strncpy(iot_cfg.devid,      creds.devid,      sizeof(iot_cfg.devid) - 1);
    strncpy(iot_cfg.secret_key, creds.secret_key, sizeof(iot_cfg.secret_key) - 1);
    strncpy(iot_cfg.local_key,  creds.local_key,  sizeof(iot_cfg.local_key) - 1);

    iot_client_t *iot = iot_client_init(&iot_cfg);
    if (!iot) {
        ESP_LOGE(TAG, "iot_client_init failed");
        lcd_show_status("激活信息失效，长按BOOT重配", COLOR_YELLOW);
        return;
    }

    /* 2. Fetch session token */
    char *token = (char *)calloc(1, 4096);
    if (!token) { iot_client_deinit(iot); return; }

    ESP_LOGI(TAG, "heap before session token: internal=%u B, psram=%u B, largest-internal=%u B",
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
    int rc = iot_client_get_session_token(iot, NULL, token, 4096);
    if (rc != 0 || token[0] == '\0') {
        ESP_LOGE(TAG, "iot_client_get_session_token failed: %d", rc);
        free(token); iot_client_deinit(iot);
        return;
    }
    ESP_LOGI(TAG, "Session token acquired");

    /* 3. Parse token */
    tai_conn_params_t cp;
    if (parse_token(token, &cp) != 0) {
        ESP_LOGE(TAG, "Token parse failed");
        free(token); iot_client_deinit(iot);
        return;
    }
    if (cp.biz_code == 0) cp.biz_code = 65537;
    if (cp.biz_tag  == 0) cp.biz_tag  = 119;

    ESP_LOGI(TAG, "TAI server: %s:%u (SNI: %s)", cp.host, cp.port, cp.tls_sni);

    /* 4. Build TAI context */
    const pal_t *pal = tai_pal_freertos();

    tai_config_t tai_cfg = {
        .host              = cp.host,
        .port              = cp.port,
        .tls_sni           = cp.tls_sni,
        .device_id         = cp.derived_client_id,
        .local_key         = creds.local_key,
        .protocol_version  = TAI_VER_21,
        .client_type       = TAI_CLIENT_DEVICE,
        .sign_level        = TAI_SIGN_HMAC_SHA256,
        .biz_code          = (uint32_t)cp.biz_code,
        .biz_tag           = (uint64_t)cp.biz_tag,
        .agent_token       = cp.agent_token,
        .pal               = pal,
        .on_text           = on_text,
        .on_audio          = on_audio,
        .on_event          = on_event,
        .on_disconnect     = on_disconnect,
    };
    size_t sz = tai_ctx_size();
    void *ctx_buf = heap_caps_malloc(sz, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!ctx_buf) {
        ESP_LOGE(TAG, "Failed to allocate %zu bytes for TAI context in PSRAM", sz);
        free(token); iot_client_deinit(iot);
        return;
    }

    tai_ctx_t *ctx = tai_ctx_init(ctx_buf, &tai_cfg);
    if (!ctx) {
        ESP_LOGE(TAG, "tai_ctx_init failed");
        pal->free(ctx_buf); free(token); iot_client_deinit(iot);
        return;
    }

    /* 5. Connect */
    ESP_LOGI(TAG, "Connecting to TAI server...");
    rc = tai_connect(ctx);
    if (rc != TAI_OK) {
        ESP_LOGE(TAG, "tai_connect failed: %d", rc);
        tai_ctx_deinit(ctx); pal->free(ctx_buf);
        free(token); iot_client_deinit(iot);
        return;
    }
    ESP_LOGI(TAG, "Connected");

    /* 6. Bring up peripherals now (TLS handshakes done → internal RAM freed).
     *    Audio DMA + camera + touch only needed once chatting starts. */
    s_audio_buf = xRingbufferCreate(AUDIO_RINGBUF_SIZE, RINGBUF_TYPE_BYTEBUF);
    assert(s_audio_buf);
    audio_init();
    camera_init();
    touch_init();
    xTaskCreate(audio_play_task, "audio_play", 4096, NULL, 5, NULL);

    /* 7. Ready — button-driven voice conversation (stays connected) */
    free(token);
    g_ctx = ctx;
    g_response_len = 0;
    g_response_text[0] = '\0';
    xTaskCreate(mic_capture_task, "mic_cap", 4096, NULL, 6, NULL);
    button_init();
    lcd_show_status("按住BOOT说话 · 点按钮拍照", COLOR_CYAN);
    ESP_LOGI(TAG, "Ready. Hold BOOT to talk / tap button for photo.");

    while (true) {
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}
