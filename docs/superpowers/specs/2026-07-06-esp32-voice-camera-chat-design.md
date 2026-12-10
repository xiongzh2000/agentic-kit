# ESP32-S3 按键语音对话 + 触摸拍照（image+voice 多模态）设计

- **日期**: 2026-07-06
- **状态**: 已批准设计，待评审
- **目标平台**: Waveshare ESP32-S3-Touch-LCD-3.5（ST7796 320×480、ES8311、OV2640/OV5640、FT6336、AXP2101、TCA9554）
- **示例路径**: `examples/esp-idf/ai/rtc-tcp-client/`
- **参考实现**:
  - 小智 `xiaozhi-esp32/main/boards/waveshare/esp32-s3-touch-lcd-3.5/`（功能参考）
  - 官方 Demo `esp32/ESP32-S3-Touch-LCD-3.5-Demo/ESP-IDF/06_lvgl_camera/`（针脚与硬件权威参考）

## 1. 背景与目标

现有 demo（`main.c`）已实现：WiFi 连接、ES8311 语音播放、ST7796 LCD 聊天 UI（You/AI 分区、状态栏、on_text 增量显示）。当前只能发送硬编码文本，没有语音输入和拍照。

本次要实现小智式交互：

1. **按住 BOOT 键说话** → 松开 → 云端 ASR → 大模型 → TTS 回答（文字增量显示 + 语音播放）
2. **触摸屏拍照按钮** → 拍照 + 语音提问 → 图片和语音在同一事件发给云端 → 回答

## 2. 硬件针脚（官方 Demo 权威确认）

所有针脚与现有 `app_config.h` 一致，新增摄像头/麦克风/按键。

### 音频（ES8311 全双工）
| 信号 | GPIO | 说明 |
|------|------|------|
| MCLK | 12 | |
| BCLK | 13 | |
| WS/LRCK | 15 | |
| DOUT | 16 | ESP→ES8311 DAC（喇叭播放） |
| DIN | 14 | ES8311 ADC→ESP（**麦克风录音，新增**） |

- 全双工：`i2s_new_channel(&cfg, &tx, &rx)` 同一 I2S_NUM_0，TX/RX 共用 BCLK/WS/MCLK。
- 编解码：`es8311_codec_cfg.codec_mode = ESP_CODEC_DEV_WORK_MODE_BOTH`，两个 `esp_codec_dev` 句柄（IN + OUT），共用同一 codec_if / data_if。
- 采样：录音 16kHz 单声道 16-bit PCM（ASR 用）。

### 摄像头（esp32-camera 经典组件，DVP）
| 信号 | GPIO | | 信号 | GPIO |
|------|------|---|------|------|
| XCLK | 38 | | D0(Y2) | 45 |
| PCLK | 41 | | D1(Y3) | 47 |
| VSYNC | 17 | | D2(Y4) | 48 |
| HREF | 18 | | D3(Y5) | 46 |
| PWDN | -1 | | D4(Y6) | 42 |
| RESET | -1 | | D5(Y7) | 40 |
| SCCB SDA | -1（复用 I2C_NUM_0） | | D6(Y8) | 39 |
| SCCB SCL | -1（复用 I2C_NUM_0） | | D7(Y9) | 21 |

- **SCCB 复用主 I2C**：`pin_sccb_sda=-1, pin_sccb_scl=-1, sccb_i2c_port=0` —— 官方 Demo 确认可与 ES8311/TCA9554/FT6336 共用 I2C_NUM_0。
- XCLK 20MHz，LEDC timer0 / channel0（不与 GPIO6 背光冲突，背光用 gpio_set_level 非 LEDC）。
- 采集格式：**JPEG**（`PIXFORMAT_JPEG`，OV2640/OV5640 原生支持），`fb_location=CAMERA_FB_IN_PSRAM`，`fb_count=1`。
- `s->set_vflip(s, 1)`（官方 Demo 设置）。

### 触摸（FT6336）
- I2C 从设备，复用 I2C_NUM_0。
- 复用官方 Demo 的 `esp_lcd_touch_ft6336` 组件（拷入示例 components/）。

### 按键
- BOOT = GPIO0，用 `espressif/button`（`iot_button` + `button_gpio`）组件，监听按下/松开事件。

### 电源（AXP2101 —— 摄像头必需）
- **关键发现**：官方 camera demo 在 camera_init 之前调用 `esp_axp2101_port_init`。摄像头依赖 AXP2101（0x34）控制的电源轨。现有 agentic-kit 端口未初始化 AXP2101（LCD/音频不依赖它），因此**必须新增 AXP2101 最小初始化**。
- 实现：C 语言直接 I2C 寄存器写（不引入 XPowersLib C++ 库），使能摄像头所需电源轨（镜像官方 Demo：DC2-5、ALDO1-4、BLDO1-2、DLDO1-2 等），在 camera_init 前调用 + 100ms 延时。
- 具体所需轨在实现时对着真机验证（先使能官方 Demo 使能的超集，能拍照后再按需裁剪）。

## 3. 架构分层

### Part 1 — SDK 核心：image+audio 合并发送 API（TDD）

**位置**: `modules/rtc-tcp-client/`

现有 SDK 每个发送都是自包含事件（`EventStart → payloads → EventPayloadsEnd → EventEnd`）。已有 `tai_send_image_with_text`（文字+图片同事件），但**没有** image+实时语音合并的 API。新增流式三元组：

```c
/* 在一个事件里：EventStart → Image(OneShot) → Audio(START…MIDDLE…END)
 *              → EventPayloadsEnd → EventEnd */
int tai_send_image_audio_start(tai_ctx_t *ctx,
                               const uint8_t *img, size_t img_len,
                               uint8_t img_format, uint16_t w, uint16_t h,
                               uint8_t codec, uint8_t channels,
                               uint8_t bit_depth, uint32_t sample_rate);
int tai_send_image_audio_chunk(tai_ctx_t *ctx, const uint8_t *pcm, size_t len);
int tai_send_image_audio_end  (tai_ctx_t *ctx);
```

- 复用已有原语 `tai_proto_build_event_start / _image / _audio / _event_payloads_end / _event_end`。
- `_start`：EventStart + Image(ONE_SHOT) + 存音频参数（首个 audio chunk 带 START flag）。
- `_chunk`：首块 START + codec 参数，其余 MIDDLE。
- `_end`：Audio END + EventPayloadsEnd(data_id=AUDIO_UP) + EventEnd。
- `EventPayloadsEnd` 的 data_id 语义需实现时确认（图片与音频两路 data_id 如何收尾）。
- 单测加到 `modules/rtc-tcp-client/test/test_integration.c`，声明加到 `include/tuya_ai.h`。

### Part 2 — 设备示例：`examples/esp-idf/ai/rtc-tcp-client/main/`

| 模块 | 实现要点 |
|------|---------|
| AXP2101 | 新增最小 C 初始化，camera 前调用 |
| 麦克风 | ES8311 改全双工；新增 I2S RX + input codec 句柄；录音任务读 PCM |
| BOOT 按键 | iot_button，按下→开始录音，松开→结束发送 |
| 摄像头 | esp32-camera 初始化；拍照取 JPEG fb |
| 触摸 | FT6336 驱动 + 轮询任务；LCD 右下角画 📷 按钮，命中判定 |
| 状态机 | Idle / Recording / Thinking / Responding / PhotoRecording |
| UI | 复用现有 lcd_* 渲染；新增 📷 按钮绘制、状态提示 |

## 4. 交互流程与状态机

```
        ┌─────────── BOOT 按下 ──────────┐
        v                                │
     [Idle] ── 触摸📷 ──> [PhotoRecording] │
        │                    │            │
        │              (拍照+录音)         │
   (松开BOOT)              (松开BOOT)      │
        v                    v            │
   [Recording] ────────> [Thinking] <─────┘
        │(流式发PCM)         │
        └───────────────────>│
                             v
                       [Responding]
                    (on_text 增量显示 + on_audio 播放)
                             │ TAI_EVT_END
                             v
                          [Idle]
```

### LCD 状态映射
| 状态 | 状态栏 | You 区 | AI 区 |
|------|--------|--------|-------|
| Idle | "按住BOOT说话 · 点📷拍照问" | 上次问题 | 上次回答 |
| Recording | "🎤 聆听中…" | "(录音中)" | 清空 |
| PhotoRecording | "📷 已拍照，请说出问题…" | "(录音中)" | 清空 |
| Thinking | "思考中…" | ASR 文字（若云端回传） | 清空 |
| Responding | "回答中…" → "完成" | ASR 文字 | 增量文字 |

### 音频格式
原始 PCM 16kHz 单声道 16-bit（`TAI_AUDIO_PCM, ch=1, bit=16, rate=16000`），与 SDK 集成测试一致，无需 Opus 编码器。约 32KB/s，TLS 传输无压力。

## 5. 内存
- TAI ctx、JPEG 帧缓冲、音频缓冲均走 PSRAM（`MALLOC_CAP_SPIRAM`）。
- JPEG（VGA ~30-50KB）在 PSRAM；发送时 SDK 内部 get_send_buf 支持堆分配大缓冲。

## 6. 主要风险（实现时优先验证）

1. ~~平台是否支持 image+audio 同事件多模态~~ —— **已确认支持**（用户确认平台支持一事件内传 image+audio 多模态）。风险解除。
2. **AXP2101 电源轨**：不确定摄像头具体依赖哪几路。缓解：先使能官方 Demo 超集，拍到图后再裁剪。
3. **ES8311 全双工时钟**：TX/RX 同一 I2S 时钟；播放与录音不同时发生（半双工使用），风险低。
4. **摄像头与 LCD 共用 SPI/内存带宽**：拍照瞬间可能影响 LCD 刷新，可接受（拍照时 UI 静止）。

## 7. 实施阶段（每步可独立验证）

1. **SDK image+audio 合并 API + 单测**（posix，可先验证平台多模态支持）。
2. **设备：麦克风全双工 + BOOT 按住说话**（先跑通纯语音对话闭环）。
3. **设备：AXP2101 最小初始化 + 摄像头 JPEG 拍照**（串口 dump JPEG 验证）。
4. **设备：FT6336 触摸 + 📷 按钮 + image+audio 整合**。
5. **UI 状态机打磨**。

## 8. 安全约束（延续既有约定）
- ESP-IDF 编译/烧录命令**不提交 git**，仅存于 Claude 记忆（每人环境不同）。
- `app_config.h` 中的 WiFi / 设备凭据不入库（现状即如此，保持）。

## 9. 不做（YAGNI）
- 不做 Opus 编码（PCM 足够）。
- 不做本地唤醒词 / VAD（按键触发即可）。
- 不引入 LVGL（沿用现有自绘 UI + 手写触摸命中判定）。
- 不引入 XPowersLib（AXP2101 用最小 C 寄存器写）。
- 不做电池电量/休眠管理（demo 不需要）。
