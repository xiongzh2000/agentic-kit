/*
 * ESP-IDF rtc-tcp-client example -- text chat demo with ES8311 audio output.
 *
 * Board: 立创实战派 ESP32-S3 (ES8311 DAC + NS4150B amp, PA via PCA9557)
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
#include "esp_lcd_panel_vendor.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_io_spi.h"

#include "tuya_ai.h"
#include "iot_client.h"
#include "pal.h"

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

/* -- LCD (ST7789, 240×240) ----------------------------------------------- */

static esp_lcd_panel_handle_t s_lcd = NULL;

/* RGB565 color helpers */
#define COLOR_BLACK   0x0000u
#define COLOR_BLUE    0x001Fu
#define COLOR_GREEN   0x07E0u
#define COLOR_YELLOW  0xFFE0u
#define COLOR_CYAN    0x07FFu
#define COLOR_WHITE   0xFFFFu

/* -- ES8311 audio (via esp_codec_dev) ------------------------------------ */

static i2s_chan_handle_t      s_i2s_tx    = NULL;
static i2c_master_bus_handle_t s_i2c_bus  = NULL;
static esp_codec_dev_handle_t  s_codec    = NULL;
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

static void pca9557_enable_pa(i2c_master_bus_handle_t bus)
{
    i2c_device_config_t cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address  = PCA9557_I2C_ADDR,
        .scl_speed_hz    = 100000,
    };
    i2c_master_dev_handle_t dev;
    ESP_ERROR_CHECK(i2c_master_bus_add_device(bus, &cfg, &dev));

    /* Set IO0, IO1, IO2 as outputs (0=output), bits 3-7 as inputs */
    uint8_t set_outputs[2] = {PCA9557_CONFIG_REG, 0xF8};
    ESP_ERROR_CHECK(i2c_master_transmit(dev, set_outputs, 2, -1));

    /* PA_EN(bit1)=1, LCD_CS(bit0)=0 (active-low, stays selected), DVP_PWDN(bit2)=0 */
    uint8_t set_levels[2] = {PCA9557_OUTPUT_REG, PA_EN_BIT};
    ESP_ERROR_CHECK(i2c_master_transmit(dev, set_levels, 2, -1));

    i2c_master_bus_rm_device(dev);
    ESP_LOGI(TAG, "PCA9557: PA enabled");
}

/* -- LCD helpers --------------------------------------------------------- */

static void lcd_fill(uint16_t color)
{
    if (!s_lcd) return;
    /* Swap bytes: esp_lcd sends big-endian, ST7789 needs big-endian RGB565 */
    uint16_t be = (color >> 8) | (color << 8);
    static uint16_t line[LCD_H_RES];
    for (int i = 0; i < LCD_H_RES; i++) line[i] = be;
    for (int y = 0; y < LCD_V_RES; y++)
        esp_lcd_panel_draw_bitmap(s_lcd, 0, y, LCD_H_RES, y + 1, line);
}

static void lcd_init(void)
{
    /* Backlight on GPIO42. Docs say active-low but plain LOW didn't work.
     * Testing HIGH here — if board uses NPN transistor (common), HIGH = on. */
    gpio_reset_pin(LCD_BL_PIN);
    gpio_set_direction(LCD_BL_PIN, GPIO_MODE_OUTPUT);
    gpio_set_level(LCD_BL_PIN, 1);
    ESP_LOGI(TAG, "LCD BL GPIO%d HIGH", LCD_BL_PIN);
    vTaskDelay(pdMS_TO_TICKS(50));

    /* SPI bus (LCD_CLK / LCD_MOSI only; no MISO, no hardware CS — CS via PCA9557) */
    spi_bus_config_t bus_cfg = {
        .mosi_io_num     = LCD_MOSI_PIN,
        .miso_io_num     = -1,
        .sclk_io_num     = LCD_CLK_PIN,
        .quadwp_io_num   = -1,
        .quadhd_io_num   = -1,
        .max_transfer_sz = LCD_H_RES * sizeof(uint16_t),
    };
    ESP_ERROR_CHECK(spi_bus_initialize(LCD_HOST, &bus_cfg, SPI_DMA_CH_AUTO));

    /* Panel IO (CS=-1 because CS is permanently pulled low by PCA9557) */
    esp_lcd_panel_io_handle_t io;
    esp_lcd_panel_io_spi_config_t io_cfg = {
        .cs_gpio_num        = -1,
        .dc_gpio_num        = LCD_DC_PIN,
        .pclk_hz            = 20 * 1000 * 1000,
        .lcd_cmd_bits       = 8,
        .lcd_param_bits     = 8,
        .spi_mode           = 0,
        .trans_queue_depth  = 10,
    };
    ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)LCD_HOST, &io_cfg, &io));

    /* ST7789 panel device (RST not connected on this board) */
    esp_lcd_panel_dev_config_t panel_cfg = {
        .reset_gpio_num = -1,
        .rgb_endian     = LCD_RGB_ENDIAN_RGB,
        .bits_per_pixel = 16,
    };
    ESP_ERROR_CHECK(esp_lcd_new_panel_st7789(io, &panel_cfg, &s_lcd));

    ESP_ERROR_CHECK(esp_lcd_panel_reset(s_lcd));
    ESP_ERROR_CHECK(esp_lcd_panel_init(s_lcd));
    ESP_ERROR_CHECK(esp_lcd_panel_invert_color(s_lcd, true));
    ESP_ERROR_CHECK(esp_lcd_panel_disp_on_off(s_lcd, true));

    lcd_fill(COLOR_BLACK);   /* with invert_color=true this shows as white */
    ESP_LOGI(TAG, "LCD ready");
}

/* -- Early board init: I2C bus + PCA9557 (must run before lcd_init) ------- */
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
    pca9557_enable_pa(s_i2c_bus);  /* LCD_CS=0, PA_EN=1 */
}

static void audio_init(void)
{
    /* I2C bus already created in board_hw_init; s_i2c_bus is valid */

    /* 1. I2S TX channel (GPIO config; esp_codec_dev will enable it) */
    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    chan_cfg.auto_clear = true;
    ESP_ERROR_CHECK(i2s_new_channel(&chan_cfg, &s_i2s_tx, NULL));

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
            .din  = I2S_GPIO_UNUSED,
        },
    };
    ESP_ERROR_CHECK(i2s_channel_init_std_mode(s_i2s_tx, &std_cfg));
    /* Note: do NOT call i2s_channel_enable() -- esp_codec_dev_open() does it */

    /* 4. esp_codec_dev interfaces */
    audio_codec_i2s_cfg_t i2s_data_cfg = {
        .port       = 0,
        .rx_handle  = NULL,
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
        .codec_mode = ESP_CODEC_DEV_WORK_MODE_DAC,
        .pa_pin     = GPIO_NUM_NC,   /* PA is via PCA9557, not direct GPIO */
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

/* -- Callbacks ---------------------------------------------------------- */

static void on_text(tai_ctx_t *ctx, const char *text, size_t len,
                    uint8_t stream_flag, void *ud)
{
    (void)ctx; (void)ud;
    printf("%.*s", (int)len, text);
    fflush(stdout);
    if (stream_flag == TAI_STREAM_END || stream_flag == TAI_STREAM_ONE_SHOT)
        printf("\n");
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

static void wifi_init_sta(void)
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

    wifi_config_t wifi_config = {
        .sta = {
            .ssid = WIFI_SSID,
            .password = WIFI_PASSWORD,
        },
    };
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wifi_config));
    ESP_ERROR_CHECK(esp_wifi_start());

    ESP_LOGI(TAG, "Connecting to WiFi...");
    xEventGroupWaitBits(s_wifi_event_group, WIFI_CONNECTED_BIT,
                        pdFALSE, pdFALSE, portMAX_DELAY);
    ESP_LOGI(TAG, "WiFi connected");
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

    /* 0a. I2C bus + PCA9557 (LCD_CS=0 must happen before lcd_init) */
    board_hw_init();

    /* 0b. LCD init (PCA9557 already set CS=0, so ST7789 receives commands) */
    lcd_init();                 /* shows blue = booting */

    wifi_init_sta();
    lcd_fill(COLOR_GREEN);      /* green = WiFi connected */

    /* 0c. Audio ring buffer + ES8311 codec + playback task */
    s_audio_buf = xRingbufferCreate(AUDIO_RINGBUF_SIZE, RINGBUF_TYPE_BYTEBUF);
    assert(s_audio_buf);
    audio_init();
    xTaskCreate(audio_play_task, "audio_play", 4096, NULL, 5, NULL);

    /* 1. Init iot-sdk */
    iot_init_default();

    iot_client_config_t iot_cfg = {
        .devid            = {0},
        .secret_key       = {0},
        .local_key        = {0},
        .region           = AY,
        .env              = PROD,
        .mqtt_disable_tls = false,
        .message_callback = NULL,
        .schema           = NULL,   /* restart path: fill from persisted storage if used */
        .schema_id        = NULL,
        .dp_state         = NULL,
    };
    memcpy((char *)iot_cfg.devid,      DEFAULT_DEVID,      strlen(DEFAULT_DEVID));
    memcpy((char *)iot_cfg.secret_key, DEFAULT_SECRET_KEY, strlen(DEFAULT_SECRET_KEY));
    memcpy((char *)iot_cfg.local_key,  DEFAULT_LOCAL_KEY,  strlen(DEFAULT_LOCAL_KEY));

    iot_client_t *iot = iot_client_init(&iot_cfg);
    if (!iot) {
        ESP_LOGE(TAG, "iot_client_init failed");
        return;
    }

    /* 2. Fetch session token */
    char *token = (char *)calloc(1, 4096);
    if (!token) { iot_client_deinit(iot); return; }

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
        .local_key         = DEFAULT_LOCAL_KEY,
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

    /* 6. Send text query */
    lcd_fill(COLOR_YELLOW);     /* yellow = waiting for AI */
    const char *greeting = "Hello, AI! This is an ESP32 chat demo.";
    ESP_LOGI(TAG, "Sending: \"%s\"", greeting);
    printf("Response: ");
    fflush(stdout);

    rc = tai_send_text(ctx, greeting, strlen(greeting));
    if (rc != TAI_OK) {
        ESP_LOGE(TAG, "tai_send_text failed: %d", rc);
        tai_disconnect(ctx); tai_ctx_deinit(ctx); pal->free(ctx_buf);
        free(token); iot_client_deinit(iot);
        return;
    }

    /* 7. Wait for response + audio playback */
    int waited = 0;
    while (!g_done && waited < MAX_WAIT_MS) {
        vTaskDelay(pdMS_TO_TICKS(100));
        waited += 100;
    }

    if (!g_done)
        ESP_LOGW(TAG, "Timed out after %d s", MAX_WAIT_MS / 1000);
    else
        ESP_LOGI(TAG, "Response complete");
    lcd_fill(COLOR_CYAN);       /* cyan = done, audio draining */

    /* 8. Shutdown */
    tai_disconnect(ctx);
    tai_ctx_deinit(ctx);
    pal->free(ctx_buf);
    free(token);
    iot_client_deinit(iot);

    ESP_LOGI(TAG, "Done");

    while (true) {
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}
