# ESP32-S3 按键语音对话 + 触摸拍照 Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 在 Waveshare ESP32-S3-Touch-LCD-3.5 上实现小智式交互：按住 BOOT 键说话（ASR→大模型→TTS），触摸屏拍照按钮拍照+语音提问，图片和语音在同一 TAI 事件发给云端。

**Architecture:** 两部分。Part 1 在 SDK（`modules/rtc-tcp-client`）新增 image+audio 合并发送 API，走严格 TDD（posix loopback 测试）。Part 2 扩展 ESP-IDF 示例（`examples/esp-idf/ai/rtc-tcp-client`）：ES8311 全双工麦克风、BOOT 按键、AXP2101 电源、esp32-camera JPEG 拍照、FT6336 触摸 📷 按钮、交互状态机；通过烧录真机观察验证。

**Tech Stack:** C99、ESP-IDF v5.4、FreeRTOS、esp_codec_dev(ES8311)、esp32-camera、iot_button、esp_lcd_touch(FT6336)、TAI tRTC-over-TLS。

**参考实现（只读，勿改）:**
- 官方硬件 Demo: `/Users/xiongzhenhua/gitlab/embedded/esp32/ESP32-S3-Touch-LCD-3.5-Demo/ESP-IDF/06_lvgl_camera/`
- 小智功能参考: `/Users/xiongzhenhua/gitlab/embedded/xiaozhi-esp32/main/boards/waveshare/esp32-s3-touch-lcd-3.5/`

**Spec:** `docs/superpowers/specs/2026-07-06-esp32-voice-camera-chat-design.md`

**烧录/编译命令:** 存于 Claude 记忆 `ref_esp_idf_build_command.md`（不入库）。凡"Flash & verify"步骤均指用该命令编译烧录并看串口。

---

## File Structure

**Part 1 — SDK（修改现有文件）:**
- `modules/rtc-tcp-client/include/tuya_ai.h` — 新增 3 个函数声明
- `modules/rtc-tcp-client/src/tai_client.c` — 新增 `tai_send_image_audio_start/chunk/end` 实现
- `modules/rtc-tcp-client/test/test_integration.c` — 新增 `test_image_audio_query`

**Part 2 — 设备示例（新增/修改）:**
- `examples/esp-idf/ai/rtc-tcp-client/main/app_config.h` — 新增摄像头/麦克风/按键/AXP 针脚宏
- `examples/esp-idf/ai/rtc-tcp-client/main/axp2101.h` / `axp2101.c` — 新增最小 AXP2101 电源初始化
- `examples/esp-idf/ai/rtc-tcp-client/main/main.c` — 全双工音频、按键、相机、触摸、状态机
- `examples/esp-idf/ai/rtc-tcp-client/main/CMakeLists.txt` — 新增组件依赖
- `examples/esp-idf/ai/rtc-tcp-client/main/idf_component.yml` — 新增 esp32-camera / button / esp_lcd_touch 托管组件

---

# Phase 1 — SDK: image+audio 合并发送 API（TDD）

## Task 1: 新增 `tai_send_image_audio_*` 声明与实现 — ✅ DONE (commit c4643ad, 79 assertions pass, full suite 100%)

**Files:**
- Modify: `modules/rtc-tcp-client/include/tuya_ai.h`（在 `tai_send_image_with_text` 声明后，约 254 行）
- Modify: `modules/rtc-tcp-client/src/tai_client.c`（在 `tai_send_image_with_text` 实现后，约 853 行）

**设计要点（关键）：** `tai_send_image_audio_chunk`/`_end` 与现有 `tai_send_audio_chunk`/`tai_send_audio_end` 逻辑完全相同（同样的 START/MIDDLE flag 处理、同样的 `EventPayloadsEnd(AUDIO_UP)+EventEnd` 收尾）。因此只有 `_start` 需要新逻辑（EventStart + Image(ONE_SHOT) + 存音频参数并保持 event 打开），chunk/end 直接委托给现有函数。事件结构：`EventStart → Image(OneShot) → Audio(START…MIDDLE…END) → EventPayloadsEnd(AUDIO_UP) → EventEnd`。

- [ ] **Step 1: Write the failing test**

在 `modules/rtc-tcp-client/test/test_integration.c` 的 `test_image_query()` 函数之后（约 585 行，`test_disconnect_eof` 之前）新增：

```c
/* image + streamed audio in one event (multimodal). With one chunk:
 * EventStart + Image(OneShot) + Audio(START) + Audio(END)
 * + EventPayloadsEnd + EventEnd = 6 packets. */
static void test_image_audio_query(void)
{
    printf("\n[test_image_audio_query]\n");
    reset_server_state();

    tai_ctx_t *ctx = make_connected_ctx();
    CHECK(ctx != NULL);
    CHECK_EQ_INT(tai_connect(ctx), TAI_OK);

    uint8_t tx[32768];
    (void)tai_loopback_pop_sent(tx, sizeof(tx));

    uint8_t img[4096];
    for (size_t i = 0; i < sizeof(img); i++) img[i] = (uint8_t)(i & 0xFF);
    uint8_t chunk[320];
    memset(chunk, 0x42, sizeof(chunk));

    CHECK_EQ_INT(tai_send_image_audio_start(ctx, img, sizeof(img),
                                            TAI_IMG_JPEG, 640, 480,
                                            TAI_AUDIO_PCM, 1, 16, 16000), TAI_OK);
    CHECK_EQ_INT(tai_send_image_audio_chunk(ctx, chunk, sizeof(chunk)), TAI_OK);
    CHECK_EQ_INT(tai_send_image_audio_end(ctx), TAI_OK);

    sleep_ms(20);
    size_t txn = tai_loopback_pop_sent(tx, sizeof(tx));
    captured_pkt_t pkts[16];
    int np = decode_captured(tx, txn, 32, pkts, 16);

    /* EventStart + Image + Audio(START) + Audio(END) + EventPayloadsEnd + EventEnd = 6
     * (single chunk carries START; end sends one Audio(END)). */
    CHECK_EQ_INT(np, 6);
    CHECK_EQ_INT(pkts[0].pkt_type, TAI_PKT_EVENT);
    CHECK_EQ_INT(pkts[1].pkt_type, TAI_PKT_IMAGE);
    CHECK_EQ_INT(pkts[2].pkt_type, TAI_PKT_AUDIO);
    CHECK_EQ_INT(pkts[3].pkt_type, TAI_PKT_AUDIO);
    CHECK_EQ_INT(pkts[4].pkt_type, TAI_PKT_EVENT);
    CHECK_EQ_INT(pkts[5].pkt_type, TAI_PKT_EVENT);

    tai_disconnect(ctx);
    tai_ctx_deinit(ctx);
    free(ctx);
    printf("  OK\n");
}
```

并在 `main()`（约 616 行）的 `test_image_query();` 之后加一行：

```c
    test_image_audio_query();
```

> 注：`make_connected_ctx`、`reset_server_state`、`decode_captured`、`captured_pkt_t`、`TAI_PKT_*`、`CHECK_EQ_INT` 均为该测试文件既有辅助，参照 `test_image_query` 用法。若 `make_connected_ctx` 名称不同，复用 `test_image_query` 里创建 ctx 的同款代码。

- [ ] **Step 2: Run test to verify it fails (compile error: undefined function)**

```sh
cmake -S . -B build >/dev/null && cmake --build build --target tai_integration_tests 2>&1 | tail -20
```
Expected: 编译失败，`undefined reference to tai_send_image_audio_start`（或声明缺失）。

- [ ] **Step 3: Add declarations to header**

在 `modules/rtc-tcp-client/include/tuya_ai.h` 的 `tai_send_image_with_text(...)` 声明之后（约 254 行）新增：

```c
/* Send an image + streamed audio in ONE event (multimodal query):
 *   EventStart -> Image(OneShot) -> Audio(START..MIDDLE..END)
 *   -> EventPayloadsEnd -> EventEnd
 * Usage: _start(img+audio params) -> _chunk(pcm) x N -> _end().
 * chunk/end share tai_send_audio_chunk/_end semantics. */
int tai_send_image_audio_start(tai_ctx_t *ctx,
                               const uint8_t *img_data, size_t img_len,
                               uint8_t img_format, uint16_t width, uint16_t height,
                               uint8_t codec, uint8_t channels,
                               uint8_t bit_depth, uint32_t sample_rate);
int tai_send_image_audio_chunk(tai_ctx_t *ctx, const uint8_t *pcm, size_t len);
int tai_send_image_audio_end  (tai_ctx_t *ctx);
```

- [ ] **Step 4: Implement in tai_client.c**

在 `modules/rtc-tcp-client/src/tai_client.c` 的 `tai_send_image_with_text` 实现之后（约 853 行，文件内 `tai_send_image_with_text` 的闭合 `}` 之后）新增：

```c
/* =========================================================================
 * tai_send_image_audio_start / _chunk / _end
 *
 * Image + streamed audio in one event:
 *   EventStart -> Image(OneShot) -> Audio(START..MIDDLE..END)
 *   -> EventPayloadsEnd -> EventEnd
 * ========================================================================= */
int tai_send_image_audio_start(tai_ctx_t *ctx,
                               const uint8_t *img_data, size_t img_len,
                               uint8_t img_format, uint16_t width, uint16_t height,
                               uint8_t codec, uint8_t channels,
                               uint8_t bit_depth, uint32_t sample_rate)
{
    if (!ctx || !ctx->connected || !img_data) return TAI_ERR_ARGS;
    TAI_LOGI(ctx->pal, TAG, "image_audio_start: img=%zu bytes %ux%u codec=%u",
             img_len, width, height, codec);
    ctx_lock(ctx);

    int app_len, rc, heap = 0;
    size_t need = 256 + 8 + img_len;
    uint8_t *app_buf = get_send_buf(ctx, need, &heap);
    size_t app_buf_size = heap ? need : sizeof(ctx->tx_app_buf);
    if (!app_buf) { ctx_unlock(ctx); return TAI_ERR_MEM; }

    /* EventStart */
    app_len = tai_proto_build_event_start(ctx, ctx->tx_app_buf,
                                           sizeof(ctx->tx_app_buf));
    if (app_len < 0) { put_send_buf(ctx, app_buf, heap); ctx_unlock(ctx); return app_len; }
    rc = send_app(ctx, ctx->tx_app_buf, (size_t)app_len);
    if (rc != TAI_OK) { put_send_buf(ctx, app_buf, heap); ctx_unlock(ctx); return rc; }
    ctx->event_open = 1;

    /* Image OneShot */
    app_len = tai_proto_build_image(ctx, TAI_DATA_ID_IMAGE_UP, TAI_STREAM_ONE_SHOT,
                                     img_format, width, height,
                                     img_data, img_len, app_buf, app_buf_size);
    if (app_len < 0) { put_send_buf(ctx, app_buf, heap); ctx_unlock(ctx); return app_len; }
    rc = send_app(ctx, app_buf, (size_t)app_len);
    put_send_buf(ctx, app_buf, heap);
    if (rc != TAI_OK) { ctx_unlock(ctx); return rc; }

    /* Store audio params — first chunk sends with START flag (same as audio_start) */
    ctx->audio_codec       = codec;
    ctx->audio_channels    = channels;
    ctx->audio_bit_depth   = bit_depth;
    ctx->audio_sample_rate = sample_rate;
    ctx->audio_started     = 0;

    ctx_unlock(ctx);
    return TAI_OK;
}

/* chunk/end are identical to the plain audio streaming path. */
int tai_send_image_audio_chunk(tai_ctx_t *ctx, const uint8_t *pcm, size_t len)
{
    return tai_send_audio_chunk(ctx, pcm, len);
}

int tai_send_image_audio_end(tai_ctx_t *ctx)
{
    return tai_send_audio_end(ctx);
}
```

- [ ] **Step 5: Run test to verify it passes**

```sh
cmake --build build --target tai_integration_tests 2>&1 | tail -5 && ctest --test-dir build -R tai_integration_tests --output-on-failure 2>&1 | tail -20
```
Expected: `test_image_audio_query  OK`，全部 passed。

- [ ] **Step 6: Run full test suite (no regressions)**

```sh
ctest --test-dir build --output-on-failure 2>&1 | tail -15
```
Expected: 所有测试 passed（含既有 tai_integration_tests / tai_unit_tests）。

- [ ] **Step 7: Commit**

```sh
git add modules/rtc-tcp-client/include/tuya_ai.h modules/rtc-tcp-client/src/tai_client.c modules/rtc-tcp-client/test/test_integration.c
git commit -m "feat(rtc-tcp-client): add tai_send_image_audio_* (image+audio one-event multimodal)"
```

---

# Phase 2 — 设备：全双工麦克风 + BOOT 按住说话

> 本阶段目标：跑通纯语音对话闭环（按住 BOOT 说话 → 松开 → 云端回答文字+语音）。拍照留待 Phase 3/4。所有验证靠烧录真机 + 串口日志。

## Task 2: 新增音频输入针脚 + 按键宏

**Files:**
- Modify: `examples/esp-idf/ai/rtc-tcp-client/main/app_config.h`

- [ ] **Step 1: 添加麦克风 DIN 与 BOOT 按键宏**

在 `app_config.h` 的 `I2S_DOUT_PIN` 定义之后新增：

```c
#define I2S_DIN_PIN          GPIO_NUM_14  /* ES8311 ADC DOUT → ESP DIN (mic capture) */

/* BOOT button: press-and-hold to talk */
#define BOOT_BUTTON_GPIO     GPIO_NUM_0

/* Voice capture format (raw PCM for cloud ASR) */
#define MIC_SAMPLE_RATE      16000
```

- [ ] **Step 2: Commit**

```sh
git add examples/esp-idf/ai/rtc-tcp-client/main/app_config.h
git commit -m "feat(esp32-example): add mic DIN + BOOT button pin config"
```

## Task 3: ES8311 改全双工（新增 I2S RX + input codec 句柄）

**Files:**
- Modify: `examples/esp-idf/ai/rtc-tcp-client/main/main.c`（`audio_init` 与全局句柄）

**参考:** 官方 `esp_es8311_port.cpp`：`i2s_new_channel(&cfg,&tx,&rx)`，codec_mode `ESP_CODEC_DEV_WORK_MODE_BOTH`，两个 `esp_codec_dev`（OUT + IN），共用 codec_if/data_if。

- [ ] **Step 1: 新增全局输入句柄**

在 `main.c` 现有 `static esp_codec_dev_handle_t s_codec = NULL;` 之后新增：

```c
static i2s_chan_handle_t      s_i2s_rx     = NULL;
static esp_codec_dev_handle_t s_codec_in   = NULL;
```

- [ ] **Step 2: 改 I2S 通道为全双工**

在 `audio_init()` 中，将现有：
```c
    ESP_ERROR_CHECK(i2s_new_channel(&chan_cfg, &s_i2s_tx, NULL));
```
改为：
```c
    ESP_ERROR_CHECK(i2s_new_channel(&chan_cfg, &s_i2s_tx, &s_i2s_rx));
```
并在现有 `i2s_channel_init_std_mode(s_i2s_tx, &std_cfg)` 之后，为 RX 增加 DIN 引脚并初始化：
```c
    std_cfg.gpio_cfg.din = I2S_DIN_PIN;
    ESP_ERROR_CHECK(i2s_channel_init_std_mode(s_i2s_tx, &std_cfg));
    ESP_ERROR_CHECK(i2s_channel_init_std_mode(s_i2s_rx, &std_cfg));
```
（删除原先单独的 `i2s_channel_init_std_mode(s_i2s_tx, &std_cfg);` 那一行，避免重复调用。确保 `std_cfg.gpio_cfg.din = I2S_DIN_PIN;` 在两次 init 之前设置。）

- [ ] **Step 3: codec 改 BOTH 模式 + 新增 input dev**

在 `audio_init()` 中，将 `es8311_cfg.codec_mode = ESP_CODEC_DEV_WORK_MODE_DAC;` 改为：
```c
    .codec_mode = ESP_CODEC_DEV_WORK_MODE_BOTH,
```
在现有 output `esp_codec_dev_new` + `esp_codec_dev_open` 之后新增 input dev：
```c
    esp_codec_dev_cfg_t dev_cfg_in = {
        .dev_type = ESP_CODEC_DEV_TYPE_IN,
        .codec_if = codec_if,
        .data_if  = data_if,
    };
    s_codec_in = esp_codec_dev_new(&dev_cfg_in);
    if (s_codec_in) {
        esp_codec_dev_sample_info_t fs_in = {
            .bits_per_sample = 16,
            .channel         = 1,
            .sample_rate     = MIC_SAMPLE_RATE,
        };
        esp_codec_dev_open(s_codec_in, &fs_in);
        esp_codec_dev_set_in_gain(s_codec_in, 40.0);
        ESP_LOGI(TAG, "ES8311 mic ready: %d Hz mono", MIC_SAMPLE_RATE);
    } else {
        ESP_LOGE(TAG, "esp_codec_dev_new(IN) failed");
    }
```

- [ ] **Step 4: Flash & verify（麦克风采集）**

临时在 `app_main` 连接前加一段自检（读 1 秒麦克风、打印字节数），用记忆里的命令编译烧录，串口应打印读到的字节数 > 0。验证后删除自检代码。
Expected: 串口出现 `ES8311 mic ready: 16000 Hz mono`，自检读到 32000 字节/秒。

- [ ] **Step 5: Commit**

```sh
git add examples/esp-idf/ai/rtc-tcp-client/main/main.c
git commit -m "feat(esp32-example): ES8311 full-duplex, add mic input codec (16kHz mono)"
```

## Task 4: 引入 iot_button 组件 + BOOT 按住说话

**Files:**
- Modify: `examples/esp-idf/ai/rtc-tcp-client/main/idf_component.yml`（不存在则创建）
- Modify: `examples/esp-idf/ai/rtc-tcp-client/main/CMakeLists.txt`
- Modify: `examples/esp-idf/ai/rtc-tcp-client/main/main.c`

- [ ] **Step 1: 声明 button 托管组件**

创建/修改 `main/idf_component.yml`：
```yaml
dependencies:
  espressif/button: "^3.2.0"
  espressif/esp32-camera: "^2.0.9"
```
（camera 本阶段先声明，Phase 3 用。）

- [ ] **Step 2: 新增录音状态与任务**

在 `main.c` 顶部（全局区）新增：
```c
#include "iot_button.h"
#include "button_gpio.h"

typedef enum { ST_IDLE, ST_RECORDING, ST_PHOTO_RECORDING, ST_THINKING, ST_RESPONDING } app_state_t;
static volatile app_state_t g_state = ST_IDLE;
static volatile int g_capture_on = 0;   /* set by button, read by mic task */
static tai_ctx_t *g_ctx = NULL;         /* set after tai_connect */
static int16_t s_mic_buf[MIC_SAMPLE_RATE / 50]; /* 20ms @16k = 320 samples */
```

- [ ] **Step 3: 麦克风流式发送任务**

在 `audio_play_task` 之后新增：
```c
static void mic_capture_task(void *arg)
{
    (void)arg;
    while (1) {
        if (g_capture_on && s_codec_in && g_ctx) {
            int r = esp_codec_dev_read(s_codec_in, s_mic_buf, sizeof(s_mic_buf));
            if (r == ESP_CODEC_DEV_OK)
                tai_send_image_audio_chunk(g_ctx, (uint8_t *)s_mic_buf, sizeof(s_mic_buf));
            /* 注：纯语音也用 image_audio_chunk（== audio_chunk），便于 Phase4 复用。
               纯语音在 button 回调里用 tai_send_audio_start 开启；见 Task 5。 */
        } else {
            vTaskDelay(pdMS_TO_TICKS(10));
        }
    }
}
```

> 修正：纯语音场景 chunk 用 `tai_send_audio_chunk`。为兼顾两种场景，改用一个函数指针或按状态选择。见 Task 5 Step 2 统一处理。

- [ ] **Step 4: Commit**

```sh
git add examples/esp-idf/ai/rtc-tcp-client/main/idf_component.yml examples/esp-idf/ai/rtc-tcp-client/main/main.c
git commit -m "chore(esp32-example): add button/camera managed components + mic task skeleton"
```

## Task 5: BOOT 按键回调 + 纯语音对话闭环

**Files:**
- Modify: `examples/esp-idf/ai/rtc-tcp-client/main/main.c`

- [ ] **Step 1: 统一 chunk 发送（按状态选 API）**

将 `mic_capture_task` 中的发送改为按状态选择：
```c
            if (r == ESP_CODEC_DEV_OK) {
                if (g_state == ST_PHOTO_RECORDING)
                    tai_send_image_audio_chunk(g_ctx, (uint8_t *)s_mic_buf, sizeof(s_mic_buf));
                else
                    tai_send_audio_chunk(g_ctx, (uint8_t *)s_mic_buf, sizeof(s_mic_buf));
            }
```

- [ ] **Step 2: BOOT 按键：按下开始、松开结束**

新增按键初始化函数（放在 `audio_init` 附近）：
```c
static void on_button_press(void *arg, void *data)
{
    (void)arg; (void)data;
    if (g_state != ST_IDLE || !g_ctx) return;
    g_response_len = 0; g_response_text[0] = '\0';
    lcd_show_user_msg("(recording)");
    lcd_show_status("Listening...", COLOR_GREEN);
    tai_send_audio_start(g_ctx, TAI_AUDIO_PCM, 1, 16, MIC_SAMPLE_RATE);
    g_state = ST_RECORDING;
    g_capture_on = 1;
}

static void on_button_release(void *arg, void *data)
{
    (void)arg; (void)data;
    if (g_state != ST_RECORDING) return;
    g_capture_on = 0;
    vTaskDelay(pdMS_TO_TICKS(30));   /* let last chunk flush */
    tai_send_audio_end(g_ctx);
    lcd_show_status("Thinking...", COLOR_YELLOW);
    g_state = ST_THINKING;
}

static void button_init(void)
{
    button_config_t btn_cfg = { 0 };
    button_gpio_config_t gpio_cfg = {
        .gpio_num = BOOT_BUTTON_GPIO,
        .active_level = 0,          /* BOOT is active-low */
    };
    button_handle_t btn = NULL;
    iot_button_new_gpio_device(&btn_cfg, &gpio_cfg, &btn);
    iot_button_register_cb(btn, BUTTON_PRESS_DOWN, NULL, on_button_press, NULL);
    iot_button_register_cb(btn, BUTTON_PRESS_UP,   NULL, on_button_release, NULL);
}
```

> 若 `iot_button_new_gpio_device` API 名随版本不同，参照官方 `06_lvgl_camera/main/main.cpp` 里的 button 用法调整（该 demo 用 `iot_button` 建 GPIO0 按钮）。

- [ ] **Step 3: 回答完成后回到 IDLE**

在 `on_event` 的 `TAI_EVT_END` 分支中，除 `g_done=1` 外新增状态复位：
```c
    if (event_type == TAI_EVT_END) {
        g_done = 1;
        g_state = ST_IDLE;
        lcd_show_status("Hold BOOT to talk", COLOR_CYAN);
    }
```
并在 `on_text` 首个 chunk 到达时置 `g_state = ST_RESPONDING;`。

- [ ] **Step 4: 改造 app_main 为持续对话循环**

将 `app_main` 中原先"发送硬编码 greeting + 等待 g_done + 关闭"的一段（约 869-905 行）替换为：
```c
    g_ctx = ctx;
    xTaskCreate(mic_capture_task, "mic_cap", 4096, NULL, 6, NULL);
    button_init();
    lcd_show_status("Hold BOOT to talk", COLOR_CYAN);
    /* 常驻：按键驱动对话，不再主动断开 */
    while (true) vTaskDelay(pdMS_TO_TICKS(1000));
```
（删除末尾原有的 tai_disconnect/deinit/free 收尾与旧的 while(true)。）

- [ ] **Step 5: 更新 CMakeLists REQUIRES**

在 `main/CMakeLists.txt` 的 `REQUIRES` 里追加 `button`：
```
        espressif__esp_codec_dev esp_lcd esp_lcd_st7796 button
```

- [ ] **Step 6: Flash & verify（纯语音闭环）**

编译烧录。按住 BOOT 说一句英文，松开。
Expected:
- LCD 状态：Listening... → Thinking... → 回答中 → Hold BOOT to talk
- 串口 `audio_start` / `audio_end` 日志
- AI 区显示回答文字，喇叭播放 TTS

- [ ] **Step 7: Commit**

```sh
git add examples/esp-idf/ai/rtc-tcp-client/main/main.c examples/esp-idf/ai/rtc-tcp-client/main/CMakeLists.txt
git commit -m "feat(esp32-example): BOOT push-to-talk voice chat loop"
```

---

# Phase 3 — 设备：AXP2101 电源 + 摄像头 JPEG 拍照

## Task 6: 最小 AXP2101 电源初始化

**Files:**
- Create: `examples/esp-idf/ai/rtc-tcp-client/main/axp2101.h`
- Create: `examples/esp-idf/ai/rtc-tcp-client/main/axp2101.c`
- Modify: `examples/esp-idf/ai/rtc-tcp-client/main/main.c`（board_hw_init 后调用）
- Modify: `examples/esp-idf/ai/rtc-tcp-client/main/CMakeLists.txt`（SRCS 加 axp2101.c）

**依据:** 官方 `esp_axp2101_port.cpp` 使能 DC2-5、ALDO1-4、BLDO1-2、DLDO1-2；摄像头依赖这些电源轨。用 C 直接写寄存器（enable 寄存器：DCDC=0x80，LDO 组=0x90/0x91），先使能超集保证能拍照。

- [ ] **Step 1: 写头文件**

`axp2101.h`：
```c
#pragma once
#include "driver/i2c_master.h"
/* Minimal AXP2101 init: enable power rails required by the camera. */
void axp2101_init(i2c_master_bus_handle_t bus);
```

- [ ] **Step 2: 写实现**

`axp2101.c`：
```c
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

void axp2101_init(i2c_master_bus_handle_t bus)
{
    i2c_device_config_t cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address  = AXP2101_ADDR,
        .scl_speed_hz    = 100000,
    };
    i2c_master_dev_handle_t dev = NULL;
    if (i2c_master_bus_add_device(bus, &cfg, &dev) != ESP_OK) {
        ESP_LOGE(TAG, "add device failed");
        return;
    }
    /* Voltages (mirror official demo): ALDO1-4=3.3V, BLDO1=1.5V, BLDO2=2.8V,
       DLDO1/2=3.3V, DC3=3.3V. Reg map per AXP2101 datasheet. */
    wr(dev, 0x92, (3300 - 500) / 100);   /* ALDO1 3.3V */
    wr(dev, 0x93, (3300 - 500) / 100);   /* ALDO2 3.3V */
    wr(dev, 0x94, (3300 - 500) / 100);   /* ALDO3 3.3V */
    wr(dev, 0x95, (3300 - 500) / 100);   /* ALDO4 3.3V */
    wr(dev, 0x96, (1500 - 500) / 100);   /* BLDO1 1.5V */
    wr(dev, 0x97, (2800 - 500) / 100);   /* BLDO2 2.8V */
    /* Enable: LDO group reg 0x90 bits — ALDO1..4=b0..3, BLDO1=b4, BLDO2=b5 */
    wr(dev, 0x90, 0x3F);
    /* DLDO1 enable is reg 0x90 bit? — official enables DLDO1/2 via 0x91 */
    wr(dev, 0x91, 0x03);
    vTaskDelay(pdMS_TO_TICKS(50));
    ESP_LOGI(TAG, "AXP2101 rails enabled");
    i2c_master_bus_rm_device(dev);
}
```

> 若拍照仍失败（camera init 0x105/ESP_ERR），对照官方 `esp_axp2101_port.cpp` 的确切寄存器/位补齐（尤其 DC3 reg 0x83、enable reg 0x80）。这是 spec 风险#2，实现时真机迭代。

- [ ] **Step 3: main.c 调用 + CMake**

`main.c`：`#include "axp2101.h"`；在 `board_hw_init();` 之后、`lcd_init();` 之前加 `axp2101_init(s_i2c_bus);`。
`CMakeLists.txt` SRCS 改为：
```
    SRCS "main.c" "axp2101.c"
```

- [ ] **Step 4: Flash & verify**

编译烧录，LCD/音频功能应不受影响（回归）。串口出现 `AXP2101 rails enabled`。
Expected: 语音对话仍正常（AXP2101 不破坏现有功能）。

- [ ] **Step 5: Commit**

```sh
git add examples/esp-idf/ai/rtc-tcp-client/main/axp2101.h examples/esp-idf/ai/rtc-tcp-client/main/axp2101.c examples/esp-idf/ai/rtc-tcp-client/main/main.c examples/esp-idf/ai/rtc-tcp-client/main/CMakeLists.txt
git commit -m "feat(esp32-example): minimal AXP2101 power init for camera rails"
```

## Task 7: esp32-camera 初始化 + JPEG 拍照自检

**Files:**
- Modify: `examples/esp-idf/ai/rtc-tcp-client/main/app_config.h`（相机针脚）
- Modify: `examples/esp-idf/ai/rtc-tcp-client/main/main.c`（camera_init + 拍照函数）
- Modify: `examples/esp-idf/ai/rtc-tcp-client/main/CMakeLists.txt`（REQUIRES 加 esp32-camera）

**依据:** 官方 `esp_camera_port.cpp`（针脚见 spec §2）。SCCB 复用 I2C_NUM_0（`sccb_i2c_port=0`, `pin_sccb_sda/scl=-1`）。用 JPEG。

- [ ] **Step 1: app_config.h 相机针脚**

在 `app_config.h` LCD 段之后新增：
```c
/* Camera (OV2640/OV5640 DVP; SCCB shares I2C_NUM_0) */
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
```

- [ ] **Step 2: camera_init 函数**

`main.c` 顶部 `#include "esp_camera.h"`；新增：
```c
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
        .frame_size = FRAMESIZE_VGA,      /* 640x480 */
        .pixel_format = PIXFORMAT_JPEG,
        .grab_mode = CAMERA_GRAB_WHEN_EMPTY,
        .fb_location = CAMERA_FB_IN_PSRAM,
        .jpeg_quality = 12,
        .fb_count = 1,
    };
    esp_err_t err = esp_camera_init(&config);
    if (err != ESP_OK) { ESP_LOGE(TAG, "camera init failed 0x%x", err); return; }
    sensor_t *s = esp_camera_sensor_get();
    if (s) s->set_vflip(s, 1);
    ESP_LOGI(TAG, "camera ready (JPEG VGA)");
}
```

- [ ] **Step 3: CMake REQUIRES + app_main 调用**

`CMakeLists.txt` REQUIRES 追加 `esp32-camera`。
`app_main`：在 `audio_init();` 之后加 `camera_init();`。

- [ ] **Step 4: 拍照自检**

在 `camera_init` 后临时加自检：
```c
    camera_fb_t *fb = esp_camera_fb_get();
    if (fb) { ESP_LOGI(TAG, "captured JPEG %u bytes %ux%u", fb->len, fb->width, fb->height); esp_camera_fb_return(fb); }
```

- [ ] **Step 5: Flash & verify**

编译烧录。
Expected: 串口 `camera ready (JPEG VGA)` + `captured JPEG NNNNN bytes 640x480`（NNNNN 约 20000-60000）。验证后删自检。

- [ ] **Step 6: Commit**

```sh
git add examples/esp-idf/ai/rtc-tcp-client/main/app_config.h examples/esp-idf/ai/rtc-tcp-client/main/main.c examples/esp-idf/ai/rtc-tcp-client/main/CMakeLists.txt
git commit -m "feat(esp32-example): esp32-camera JPEG capture (VGA, SCCB shares I2C0)"
```

---

# Phase 4 — 设备：FT6336 触摸 + 📷 按钮 + image+audio 整合

## Task 8: FT6336 触摸初始化 + 触摸读取任务

**Files:**
- Modify: `examples/esp-idf/ai/rtc-tcp-client/main/idf_component.yml`（加 esp_lcd_touch_ft5x06）
- Modify: `examples/esp-idf/ai/rtc-tcp-client/main/main.c`
- Modify: `examples/esp-idf/ai/rtc-tcp-client/main/CMakeLists.txt`

**依据:** FT6336 与 FT5x06 I2C 协议兼容，用 `espressif/esp_lcd_touch_ft5x06`（地址 0x38）。复用 I2C_NUM_0。触摸坐标需与显示方向（mirror_x）对齐。

- [ ] **Step 1: 声明触摸组件**

`idf_component.yml` dependencies 追加：
```yaml
  espressif/esp_lcd_touch_ft5x06: "^1.0.7"
```

- [ ] **Step 2: 触摸初始化**

`main.c` 顶部：
```c
#include "esp_lcd_touch_ft5x06.h"
```
全局：`static esp_lcd_touch_handle_t s_touch = NULL;`
新增函数：
```c
static void touch_init(void)
{
    esp_lcd_panel_io_handle_t tp_io = NULL;
    esp_lcd_panel_io_i2c_config_t io_cfg = ESP_LCD_TOUCH_IO_I2C_FT5x06_CONFIG();
    io_cfg.scl_speed_hz = 400000;
    if (esp_lcd_new_panel_io_i2c((esp_lcd_i2c_bus_handle_t)s_i2c_bus, &io_cfg, &tp_io) != ESP_OK) {
        ESP_LOGE(TAG, "touch io failed"); return;
    }
    esp_lcd_touch_config_t cfg = {
        .x_max = LCD_H_RES, .y_max = LCD_V_RES,
        .rst_gpio_num = GPIO_NUM_NC, .int_gpio_num = GPIO_NUM_NC,
        .flags = { .mirror_x = 1, .mirror_y = 0 },  /* match LCD mirror */
    };
    if (esp_lcd_touch_new_i2c_ft5x06(tp_io, &cfg, &s_touch) != ESP_OK) {
        ESP_LOGE(TAG, "touch init failed"); return;
    }
    ESP_LOGI(TAG, "touch ready");
}

/* Returns 1 and sets *x,*y if a touch point is present. */
static int touch_get(uint16_t *x, uint16_t *y)
{
    if (!s_touch) return 0;
    esp_lcd_touch_read_data(s_touch);
    uint16_t tx[1], ty[1]; uint8_t cnt = 0;
    bool pressed = esp_lcd_touch_get_coordinates(s_touch, tx, ty, NULL, &cnt, 1);
    if (pressed && cnt > 0) { *x = tx[0]; *y = ty[0]; return 1; }
    return 0;
}
```

- [ ] **Step 3: CMake REQUIRES + app_main 调用**

REQUIRES 追加 `esp_lcd_touch_ft5x06`。`app_main` 在 `camera_init();` 后加 `touch_init();`。

- [ ] **Step 4: Flash & verify（触摸坐标）**

临时在某任务里打印 `touch_get` 坐标。
Expected: 触摸屏幕串口打印坐标；左上角约 (0,0)，右下约 (320,480)，方向与显示一致（若镜像相反，调 `mirror_x`）。验证后删打印。

- [ ] **Step 5: Commit**

```sh
git add examples/esp-idf/ai/rtc-tcp-client/main/idf_component.yml examples/esp-idf/ai/rtc-tcp-client/main/main.c examples/esp-idf/ai/rtc-tcp-client/main/CMakeLists.txt
git commit -m "feat(esp32-example): FT6336 touch init + coordinate read"
```

## Task 9: 📷 按钮绘制 + 拍照+语音整合发送

**Files:**
- Modify: `examples/esp-idf/ai/rtc-tcp-client/main/main.c`

**布局:** 在状态栏区域右侧画一个 📷 按钮（ASCII 字体无 emoji，用文字 `[PHOTO]`）。按钮矩形放在标题栏右下或状态行右侧固定区。这里放在屏幕右下角固定按钮：`x=LCD_H_RES-64, y=LCD_V_RES-24, w=64, h=24`。

- [ ] **Step 1: 画按钮 + 命中判定**

新增：
```c
#define BTN_PHOTO_X  (LCD_H_RES - 72)
#define BTN_PHOTO_Y  (LCD_V_RES - 22)
#define BTN_PHOTO_W  72
#define BTN_PHOTO_H  22

static void draw_photo_button(void)
{
    lcd_fill_rect(BTN_PHOTO_X, BTN_PHOTO_Y, BTN_PHOTO_W, BTN_PHOTO_H, COLOR_NAVY);
    lcd_draw_string(BTN_PHOTO_X + 8, BTN_PHOTO_Y + 3, "PHOTO", COLOR_WHITE, COLOR_NAVY);
}

static int in_photo_button(uint16_t x, uint16_t y)
{
    return x >= BTN_PHOTO_X && x < BTN_PHOTO_X + BTN_PHOTO_W &&
           y >= BTN_PHOTO_Y && y < BTN_PHOTO_Y + BTN_PHOTO_H;
}
```
在 `lcd_draw_frame()` 末尾调用 `draw_photo_button();`。

- [ ] **Step 2: 拍照+语音流程**

新增：捕获 JPEG，用 `tai_send_image_audio_start` 开事件发图片，然后进入 `ST_PHOTO_RECORDING`（复用 BOOT 松开结束逻辑；但拍照后需要用户按住 BOOT 说话）。交互定义：**点 PHOTO 按钮 → 拍照并显示"已拍照，按住BOOT问" → 用户按住 BOOT 说话 → 松开发送**。

```c
static uint8_t *g_photo_jpeg = NULL;   /* pending JPEG, freed after send */
static size_t   g_photo_len = 0;
static uint16_t g_photo_w = 0, g_photo_h = 0;

static void take_photo(void)
{
    if (g_state != ST_IDLE || !g_ctx) return;
    camera_fb_t *fb = esp_camera_fb_get();
    if (!fb) { lcd_show_status("Camera error", COLOR_YELLOW); return; }
    /* copy JPEG out of the frame buffer so we can return fb immediately */
    g_photo_jpeg = heap_caps_malloc(fb->len, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (g_photo_jpeg) {
        memcpy(g_photo_jpeg, fb->buf, fb->len);
        g_photo_len = fb->len; g_photo_w = fb->width; g_photo_h = fb->height;
    }
    esp_camera_fb_return(fb);
    if (!g_photo_jpeg) { lcd_show_status("OOM", COLOR_YELLOW); return; }
    g_response_len = 0; g_response_text[0] = '\0';
    lcd_show_user_msg("(photo taken)");
    lcd_show_status("Hold BOOT to ask about photo", COLOR_GREEN);
    g_state = ST_PHOTO_RECORDING;  /* waiting for BOOT press to start audio */
}
```

- [ ] **Step 3: BOOT 回调支持拍照分支**

修改 `on_button_press`：
```c
static void on_button_press(void *arg, void *data)
{
    (void)arg; (void)data;
    if (!g_ctx) return;
    if (g_state == ST_IDLE) {
        g_response_len = 0; g_response_text[0] = '\0';
        lcd_show_user_msg("(recording)");
        lcd_show_status("Listening...", COLOR_GREEN);
        tai_send_audio_start(g_ctx, TAI_AUDIO_PCM, 1, 16, MIC_SAMPLE_RATE);
        g_state = ST_RECORDING;
        g_capture_on = 1;
    } else if (g_state == ST_PHOTO_RECORDING && g_photo_jpeg) {
        lcd_show_status("Listening (photo)...", COLOR_GREEN);
        tai_send_image_audio_start(g_ctx, g_photo_jpeg, g_photo_len,
                                   TAI_IMG_JPEG, g_photo_w, g_photo_h,
                                   TAI_AUDIO_PCM, 1, 16, MIC_SAMPLE_RATE);
        g_capture_on = 1;   /* stays in ST_PHOTO_RECORDING; mic task uses image_audio_chunk */
    }
}
```
修改 `on_button_release` 处理两种结束：
```c
static void on_button_release(void *arg, void *data)
{
    (void)arg; (void)data;
    if (g_state != ST_RECORDING && g_state != ST_PHOTO_RECORDING) return;
    g_capture_on = 0;
    vTaskDelay(pdMS_TO_TICKS(30));
    if (g_state == ST_PHOTO_RECORDING) {
        tai_send_image_audio_end(g_ctx);
        if (g_photo_jpeg) { heap_caps_free(g_photo_jpeg); g_photo_jpeg = NULL; }
    } else {
        tai_send_audio_end(g_ctx);
    }
    lcd_show_status("Thinking...", COLOR_YELLOW);
    g_state = ST_THINKING;
}
```

- [ ] **Step 4: 触摸任务触发拍照**

新增触摸轮询任务并在 app_main 启动：
```c
static void touch_task(void *arg)
{
    (void)arg;
    int was_down = 0;
    while (1) {
        uint16_t x, y;
        int down = touch_get(&x, &y);
        if (down && !was_down && in_photo_button(x, y))
            take_photo();
        was_down = down;
        vTaskDelay(pdMS_TO_TICKS(40));
    }
}
```
`app_main` 在 `button_init();` 后加 `xTaskCreate(touch_task, "touch", 4096, NULL, 5, NULL);`。

- [ ] **Step 5: Flash & verify（完整拍照+语音）**

编译烧录。点屏幕右下 PHOTO 按钮 → 显示"Hold BOOT to ask about photo" → 按住 BOOT 说"这是什么？" → 松开。
Expected:
- 串口 `image_audio_start: img=NNNNN bytes 640x480`
- AI 区显示与图片相关的回答，喇叭播放
- 状态回到 IDLE

- [ ] **Step 6: Commit**

```sh
git add examples/esp-idf/ai/rtc-tcp-client/main/main.c
git commit -m "feat(esp32-example): touch PHOTO button + image+audio multimodal send"
```

---

# PIVOT (2026-07-06): 改用 LVGL + CJK 中文字库

**背景:** Phase 2 真机验证时发现 AI 回复是中文(agent 是中文儿童教育角色),而原自绘 8×16 字库只支持 ASCII,中文全渲染成空格 → 屏幕空白。语音正常。

**决定(用户):** 弃用自绘 UI,改用 LVGL + CJK 字库,UI 参照 xiaozhi。

**技术栈(对齐 xiaozhi):**
- `lvgl/lvgl ~9.5.0` + `esp_lvgl_port ~2.7.2`：`lvgl_port_add_disp` 接管现有 ST7796 `panel_io`/`panel`,`swap_bytes=1`(取代手动字节交换)
- `78/xiaozhi-fonts ~1.6.0`：提供 `font_puhui_16_4` 等带中文 LVGL 字体
- 触摸:`espressif/esp_lcd_touch_ft5x06` 经 `lvgl_port_add_touch`(Phase 4)
- 不照搬 xiaozhi 的 C++ Display/Theme 体系,写精简 C 版 LVGL UI

**取代:** 原 `lcd_*` 自绘函数(font8x16.h、lcd_draw_char/string/text_wrap/frame/show_*)全部废弃;保留 `lcd_init` 里 ST7796 panel 创建部分(交给 LVGL)。`on_text`/按键/状态机逻辑不变,只把 `lcd_show_status/user_msg/response` 改为更新 LVGL label。Phase 5 原"自绘 UI 打磨"作废。

**新子任务(LVGL 转换):**
- L1: ✅ 加组件(lvgl/esp_lvgl_port/xiaozhi-fonts)+ sdkconfig(LV_USE_IMGFONT、LV_FONT_FMT_TXT_LARGE、自定义 3MB app 分区)。lcd_init 接 LVGL(`lvgl_port_add_disp`,mirror_x + swap_bytes)。
- L2: ✅ 精简 LVGL 聊天 UI(状态/You/AI label),`lcd_show_*` 改写为 LVGL label 更新(`lvgl_port_lock/unlock`)。
- L3: ✅ on_text 按 bizType 分流:ASR→data.text→You 区;NLG→data.content→AI 区。**真机验证:中文对话完整显示(commit 8cf91eb)**。
- L4: ✅ (Phase 4)FT6336 触摸(lvgl_port_add_touch)+ LVGL「拍照提问」按钮 + 拍照预览(jpg2rgb565)+ 曝光预热帧。

## 完成状态（2026-07-06）

全部真机验证通过。关键修复记录:
- **大图传不出去**:SDK 发图时内部临时分配 ~2× 图片大小的缓冲,走内部 DRAM(被 LVGL/相机占满)会失败 → 图片包被跳过、audio_started 未复位。修复:`pal_freertos.c` 大分配(≥4KB)走 PSRAM(commit 5fd6c40)。
- **灰图**:OV5640 首帧曝光未收敛 → 拍照前丢弃 4 帧预热。
- **i2c CONFLICT 重启循环**:`esp_lcd_new_panel_io_i2c` 的 bus 句柄不能 cast 成 `esp_lcd_i2c_bus_handle_t`(破坏 _Generic 分发选到旧版 i2c 驱动),直接传 `i2c_master_bus_handle_t`。
- **LVGL + 中文字库**:需 `CONFIG_LV_USE_IMGFONT=y` + `CONFIG_LV_FONT_FMT_TXT_LARGE=y`;CJK 字库 `font_puhui_16_4` 约 900KB → 自定义 3MB app 分区。
- 提交序列:095803a(mic)→ d8c7ab5(按键对话)→ 8cf91eb(LVGL中文)→ 24d132b(相机)→ 5fd6c40(触摸拍照+图片语音)。

---

# Phase 5 — UI/状态机打磨（作废，由上方 LVGL 转换取代）

## Task 10: 状态提示与 UI 完善

**Files:**
- Modify: `examples/esp-idf/ai/rtc-tcp-client/main/main.c`

- [ ] **Step 1: on_text 首包置状态 + ASR 文字（若有）**

在 `on_text` 中，首个 content 到达时：
```c
    if (g_state == ST_THINKING) {
        g_state = ST_RESPONDING;
        lcd_show_status("Answering...", COLOR_CYAN);
    }
```
若云端回传的 JSON `bizType` 为 `"ASR"`（用户识别文字），显示到 You 区；`"NLG"` 显示到 AI 区。（在 on_text 解析 data 对象时读取顶层 bizType 字段区分。）

- [ ] **Step 2: 空闲提示统一**

确认所有回到 IDLE 的路径都调用：
```c
    lcd_show_status("Hold BOOT to talk", COLOR_CYAN);
```
并保证 `draw_photo_button()` 在每次 `lcd_draw_frame()`/状态刷新后仍可见（若状态行覆盖到按钮区，把 PHOTO 按钮移到不与状态行重叠的位置，或状态刷新后重绘按钮）。

- [ ] **Step 3: Flash & verify（全流程回归）**

编译烧录，完整走一遍：纯语音对话 ×1，拍照+语音 ×1，连续多轮。
Expected: 两种交互都稳定，状态提示正确，多轮不卡死，PHOTO 按钮常驻可见。

- [ ] **Step 4: Commit**

```sh
git add examples/esp-idf/ai/rtc-tcp-client/main/main.c
git commit -m "feat(esp32-example): polish state machine + status UI for voice/photo chat"
```

---

# Self-Review 记录

- **Spec 覆盖:** §3 Part1 API → Task 1；Part2 麦克风 → Task 3；按键 → Task 5；AXP2101 → Task 6；相机 → Task 7；触摸 → Task 8；📷+整合 → Task 9；状态机/UI → Task 10。全部覆盖。
- **音频格式:** 全程 PCM 16k mono 16-bit（Task 2/3/5/9 一致）。
- **API 命名一致:** `tai_send_image_audio_start/chunk/end`（Task 1 定义，Task 9 使用一致）；`take_photo`/`draw_photo_button`/`in_photo_button`/`touch_get`（Task 8/9 一致）。
- **风险落位:** 平台多模态已确认；AXP 轨(Task6 Step2 备注真机迭代)；EventPayloadsEnd data_id 用 AUDIO_UP（沿用 audio_end，Task1）；SCCB 共用 I2C0（Task7 已确认）。
- **待实现时确认的 API 细节:** `iot_button_new_gpio_device`、`esp_lcd_touch_new_i2c_ft5x06`、`esp_codec_dev_read` 返回码——均给了官方 demo 参照回退。
