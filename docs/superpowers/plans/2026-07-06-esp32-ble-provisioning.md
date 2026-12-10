# ESP32-S3 BLE 配网(涂鸦三元组) Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development or superpowers:executing-plans. Steps use checkbox (`- [ ]`) syntax.
> **注意:** 本功能涉及 BLE/NVS/WiFi,无法在 posix 跑单测。每个 Task 的验证靠"编译 + 烧录真机 + 看串口/用涂鸦App"。助手负责编译并给出烧录命令;用户配合烧录与 App 配网。

**Goal:** 在现有语音+拍照 demo 上增加涂鸦 BLE 配网:首次用涂鸦 App 经 BLE 下发 WiFi+token 激活设备,凭据存 NVS 后重启;之后开机直接联网运行,开机长按 BOOT 可清除重配。

**Architecture:** 配网与运行分离靠重启切换。开机读 NVS:有凭据走正常运行路径(现有语音+拍照),无凭据走 BLE 配网路径(NimBLE GATT → 涂鸦 App → 激活 → 存 NVS → esp_restart)。复用 `examples/esp-idf/pair/pair-by-ble` 的 `tuya_ble_nimble.c` 与 `iot_client_init_on_boarding_with_token`。

**Tech Stack:** ESP-IDF v5.4、NimBLE(CONFIG_BT_NIMBLE)、`modules/tuya-ble` 协议层、iot-client token 激活、NVS。

**Spec:** `docs/superpowers/specs/2026-07-06-esp32-ble-provisioning-design.md`
**编译/烧录命令:** 存于 Claude 记忆 `ref_esp_idf_build_command.md`(不入库)。

**参考(只读):** `examples/esp-idf/pair/pair-by-ble/main/{main.c,tuya_ble_nimble.c,tuya_ble_nimble.h,sdkconfig.defaults}`

---

## File Structure

- `examples/esp-idf/ai/rtc-tcp-client/main/tuya_ble_nimble.c` `.h` — 从 pair-by-ble 复制(NimBLE GATT 服务器)
- `examples/esp-idf/ai/rtc-tcp-client/main/nvs_creds.c` `.h`(新) — NVS 存取 wifi+设备凭据
- `examples/esp-idf/ai/rtc-tcp-client/main/app_config.h` — 加 TUYA_* 三元组 + region/env 常量,删 WIFI_*/DEFAULT_*
- `examples/esp-idf/ai/rtc-tcp-client/main/main.c` — wifi_init_sta 加参数;app_main 双路径 + BLE 配网 + 开机长按检测
- `examples/esp-idf/ai/rtc-tcp-client/main/CMakeLists.txt` — SRCS 加两个 .c;REQUIRES 加 `bt`
- `examples/esp-idf/ai/rtc-tcp-client/sdkconfig.defaults` — BT/NimBLE + 16MB flash
- `examples/esp-idf/ai/rtc-tcp-client/partitions.csv` — factory app 扩到 5MB

---

## Task 1: NimBLE 构建管线(先让 BLE 栈进包,不改运行逻辑)

**Files:**
- Create: `examples/esp-idf/ai/rtc-tcp-client/main/tuya_ble_nimble.c`(从参考复制)
- Create: `examples/esp-idf/ai/rtc-tcp-client/main/tuya_ble_nimble.h`(从参考复制)
- Modify: `examples/esp-idf/ai/rtc-tcp-client/main/CMakeLists.txt`
- Modify: `examples/esp-idf/ai/rtc-tcp-client/sdkconfig.defaults`
- Modify: `examples/esp-idf/ai/rtc-tcp-client/partitions.csv`

- [ ] **Step 1: 复制 NimBLE 文件**

```sh
cd /Users/xiongzhenhua/gitlab/embedded/agentic-kit/examples/esp-idf
cp pair/pair-by-ble/main/tuya_ble_nimble.c ai/rtc-tcp-client/main/tuya_ble_nimble.c
cp pair/pair-by-ble/main/tuya_ble_nimble.h ai/rtc-tcp-client/main/tuya_ble_nimble.h
```

- [ ] **Step 2: CMakeLists 加源文件与 bt 依赖**

`main/CMakeLists.txt` — SRCS 增加 `tuya_ble_nimble.c`;REQUIRES 末尾加 `bt`:
```
    SRCS
        "main.c"
        "axp2101.c"
        "tuya_ble_nimble.c"
    INCLUDE_DIRS
        "."
    REQUIRES
        nvs_flash esp_wifi esp_netif esp_event agentic_kit
        esp_ringbuf esp_driver_i2s esp_driver_i2c esp_driver_gpio esp_driver_spi
        espressif__esp_codec_dev esp_lcd esp_lcd_st7796 button esp32-camera
        esp_lcd_touch_ft5x06 bt
```

- [ ] **Step 3: sdkconfig 开 BT/NimBLE + 16MB flash**

`sdkconfig.defaults` 追加(在现有内容末尾):
```
# BLE (NimBLE) for Tuya provisioning
CONFIG_BT_ENABLED=y
CONFIG_BT_NIMBLE_ENABLED=y
CONFIG_BTDM_CTRL_MODE_BLE_ONLY=y
CONFIG_BT_NIMBLE_HOST_TASK_STACK_SIZE=8192
# 16MB flash (chip confirmed 16MB) for BLE + LVGL + camera + CJK font
CONFIG_ESPTOOLPY_FLASHSIZE_16MB=y
```
并把现有的 `CONFIG_ESPTOOLPY_FLASHSIZE_4MB=y` 那一行删除(避免与 16MB 冲突)。

- [ ] **Step 4: 扩大 app 分区到 5MB**

覆盖 `partitions.csv`:
```
# Name,   Type, SubType, Offset,   Size
nvs,      data, nvs,     0x9000,   0x6000
phy_init, data, phy,     0xf000,   0x1000
factory,  app,  factory, 0x10000,  0x500000
```
(0x10000 + 0x500000 = 0x510000 ≈ 5.06MB,16MB flash 内充裕。)

- [ ] **Step 5: 编译(助手执行),确认 BLE 栈链接、体积在 5MB 内**

Run（助手）:
```sh
export PATH="/Users/xiongzhenhua/.espressif/tools/xtensa-esp-elf/esp-14.2.0_20241119/xtensa-esp-elf/bin:$PATH"
export IDF_PATH="/Users/xiongzhenhua/gitlab/embedded/TuyaOpen/platform/ESP32/esp-idf"
rm -f examples/esp-idf/ai/rtc-tcp-client/sdkconfig
~/.espressif/python_env/idf5.4_py3.14_env/bin/python3.14 "$IDF_PATH/tools/idf.py" \
  -C examples/esp-idf/ai/rtc-tcp-client build
```
Expected: `Project build complete`;`rtc_tcp_client.bin binary size 0x...` < 0x500000;含 `espressif__esp_nimble` / `bt` 组件。

- [ ] **Step 6: Flash & verify（用户烧录）—— 现有功能不回归**

烧录(整片重刷,分区变了)。开机后:LVGL 中文 UI 正常、按住 BOOT 说话仍能对话、拍照仍可用。BLE 此时未启用(app_main 未改),不影响。
Expected: 语音+拍照与之前一致;串口无 BT 相关崩溃。

- [ ] **Step 7: Commit**

```sh
git add examples/esp-idf/ai/rtc-tcp-client/main/tuya_ble_nimble.c \
        examples/esp-idf/ai/rtc-tcp-client/main/tuya_ble_nimble.h \
        examples/esp-idf/ai/rtc-tcp-client/main/CMakeLists.txt \
        examples/esp-idf/ai/rtc-tcp-client/sdkconfig.defaults \
        examples/esp-idf/ai/rtc-tcp-client/partitions.csv \
        examples/esp-idf/ai/rtc-tcp-client/dependencies.lock
git commit -m "chore(esp32-example): add NimBLE build plumbing (bt, 16MB flash, 5MB app partition)"
```

---

## Task 2: NVS 凭据存取模块

**Files:**
- Create: `examples/esp-idf/ai/rtc-tcp-client/main/nvs_creds.h`
- Create: `examples/esp-idf/ai/rtc-tcp-client/main/nvs_creds.c`
- Modify: `examples/esp-idf/ai/rtc-tcp-client/main/CMakeLists.txt`

- [ ] **Step 1: 写头文件**

`nvs_creds.h`:
```c
#pragma once
#include <stdbool.h>

/* Persisted provisioning result. All strings NUL-terminated. */
typedef struct {
    char ssid[65];
    char password[65];
    char devid[32];
    char secret_key[32];
    char local_key[32];
} app_creds_t;

/* Load saved creds. Returns true if a complete set was found. */
bool app_creds_load(app_creds_t *out);
/* Save creds (overwrites). Returns true on success. */
bool app_creds_save(const app_creds_t *in);
/* Erase all saved creds (for re-provisioning). */
void app_creds_erase(void);
```

- [ ] **Step 2: 写实现**

`nvs_creds.c`:
```c
#include "nvs_creds.h"
#include <string.h>
#include "nvs.h"
#include "nvs_flash.h"
#include "esp_log.h"

#define NS "tuyacreds"
static const char *TAG = "creds";

static bool get_str(nvs_handle_t h, const char *k, char *out, size_t cap)
{
    size_t len = cap;
    if (nvs_get_str(h, k, out, &len) != ESP_OK) { out[0] = '\0'; return false; }
    return out[0] != '\0';
}

bool app_creds_load(app_creds_t *out)
{
    memset(out, 0, sizeof(*out));
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READONLY, &h) != ESP_OK) return false;
    bool ok = get_str(h, "ssid",   out->ssid,       sizeof(out->ssid))
           && get_str(h, "devid",  out->devid,      sizeof(out->devid))
           && get_str(h, "secret", out->secret_key, sizeof(out->secret_key))
           && get_str(h, "lkey",   out->local_key,  sizeof(out->local_key));
    get_str(h, "pass", out->password, sizeof(out->password)); /* password may be empty (open wifi) */
    nvs_close(h);
    ESP_LOGI(TAG, "load: %s (ssid=%s devid=%s)", ok ? "found" : "none", out->ssid, out->devid);
    return ok;
}

bool app_creds_save(const app_creds_t *in)
{
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READWRITE, &h) != ESP_OK) return false;
    esp_err_t e = ESP_OK;
    e |= nvs_set_str(h, "ssid",   in->ssid);
    e |= nvs_set_str(h, "pass",   in->password);
    e |= nvs_set_str(h, "devid",  in->devid);
    e |= nvs_set_str(h, "secret", in->secret_key);
    e |= nvs_set_str(h, "lkey",   in->local_key);
    if (e == ESP_OK) e |= nvs_commit(h);
    nvs_close(h);
    ESP_LOGI(TAG, "save: %s", e == ESP_OK ? "ok" : "fail");
    return e == ESP_OK;
}

void app_creds_erase(void)
{
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READWRITE, &h) != ESP_OK) return;
    nvs_erase_all(h);
    nvs_commit(h);
    nvs_close(h);
    ESP_LOGW(TAG, "creds erased");
}
```

- [ ] **Step 3: CMakeLists 加 nvs_creds.c**

`main/CMakeLists.txt` SRCS 增加 `"nvs_creds.c"`(放在 tuya_ble_nimble.c 后)。

- [ ] **Step 4: 编译验证(助手)**

Run: 同 Task 1 Step 5 的 build 命令(不必删 sdkconfig)。
Expected: `Project build complete`,无未定义引用。

- [ ] **Step 5: Commit**

```sh
git add examples/esp-idf/ai/rtc-tcp-client/main/nvs_creds.c \
        examples/esp-idf/ai/rtc-tcp-client/main/nvs_creds.h \
        examples/esp-idf/ai/rtc-tcp-client/main/CMakeLists.txt
git commit -m "feat(esp32-example): add NVS credential store (wifi + devid/secret/localkey)"
```

---

## Task 3: app_config.h 三元组 + 常量

**Files:**
- Modify: `examples/esp-idf/ai/rtc-tcp-client/main/app_config.h`

- [ ] **Step 1: 用三元组替换硬编码 WiFi/设备凭据**

将 `app_config.h` 顶部这几行:
```c
#define WIFI_SSID            "YOUR_WIFI_SSID"
#define WIFI_PASSWORD        "YOUR_WIFI_PASSWORD"

#define DEFAULT_DEVID        "6c4e10a8eb1a1312844wxh"
#define DEFAULT_SECRET_KEY   "l*-f@WZdY)5_SvkU"
#define DEFAULT_LOCAL_KEY    "<U9>^YO#F@[RQ/`J"
```
替换为:
```c
/* Tuya device license triple (fill with real values from Tuya IoT platform). */
#define TUYA_BLE_DEVICE_NAME "TYBLE"
#define TUYA_PRODUCT_KEY     "xxxxxxxxxxxxxxxx"
#define TUYA_UUID            "YOUR_TUYA_UUID"
#define TUYA_AUTH_KEY        "YOUR_TUYA_AUTH_KEY"

/* Region/env for the normal (already-provisioned) run path. */
#define IOT_REGION           AY
#define IOT_ENV              PROD
```
> 用户后续填入真实 PRODUCT_KEY/UUID/AUTH_KEY。此文件不入库(现状即如此)。

- [ ] **Step 2: 编译验证(助手)** —— 预期此步会因 main.c 仍引用旧宏而报错;这是预期的,下个 Task 修 main.c。故本 Task 不单独编译,直接进 Task 4 一起编译。

- [ ] **Step 3: Commit(与 Task 4 一起提交,见 Task 4 Step 8)**

---

## Task 4: app_main 双路径 + BLE 配网流程

**Files:**
- Modify: `examples/esp-idf/ai/rtc-tcp-client/main/main.c`

**说明:** 这是核心 Task。改 4 处:(a) include;(b) wifi_init_sta 加参数;(c) 新增 BLE 配网函数;(d) app_main 拆双路径 + 开机长按检测。

- [ ] **Step 1: 加 include 与全局**

`main.c` 顶部 include 区(在 `#include "axp2101.h"` 后)加:
```c
#include "tuya_ble_nimble.h"
#include "nvs_creds.h"
#include "esp_random.h"
```
在 `g_ctx` 等全局附近加:
```c
/* BLE provisioning result (filled by prov callback) */
static tuya_ble_wifi_creds_t g_prov_creds;
static volatile int g_prov_done = 0;
```

- [ ] **Step 2: wifi_init_sta 改为接收 ssid/password**

把现有函数签名 `static void wifi_init_sta(void)` 改为
`static void wifi_init_sta(const char *ssid, const char *password)`,
并把内部
```c
        .ssid = WIFI_SSID,
        .password = WIFI_PASSWORD,
```
改为运行时拷贝(替换那段 wifi_config 初始化):
```c
    wifi_config_t wifi_config = { 0 };
    strncpy((char *)wifi_config.sta.ssid, ssid, sizeof(wifi_config.sta.ssid) - 1);
    strncpy((char *)wifi_config.sta.password, password, sizeof(wifi_config.sta.password) - 1);
```
(若原函数用了指定初始化器 `.sta = {...}`,整体替换为上面按字段拷贝的写法。)

- [ ] **Step 3: 新增 BLE 配网回调 + 流程函数**

在 wifi_init_sta 之后新增:
```c
static void on_prov_complete(const tuya_ble_wifi_creds_t *creds)
{
    memcpy(&g_prov_creds, creds, sizeof(g_prov_creds));
    g_prov_done = 1;
}

/* Run BLE provisioning: advertise, wait for app, connect WiFi, activate,
 * save creds to NVS, then reboot. Does not return on success (restarts). */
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
        return;
    }
    ESP_LOGI(TAG, "BLE provisioning: waiting for Tuya app...");
    while (!g_prov_done) vTaskDelay(pdMS_TO_TICKS(100));
    tuya_ble_nimble_stop();
    vTaskDelay(pdMS_TO_TICKS(500));

    lcd_show_status("配网中...", COLOR_YELLOW);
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
```
> 注:`s_wifi_event_group` / `WIFI_CONNECTED_BIT` 为现有全局;`iot_client_init_on_boarding_with_token`、`iot_on_boarding_config_t`、`iot_client_deinit` 见 `iot_client.h`。

- [ ] **Step 4: 开机长按 BOOT 检测(擦除重配)**

在 app_main 顶部 `nvs_flash_init()` 成功之后、`board_hw_init()` 之前加:
```c
    /* Boot-time: hold BOOT (GPIO0) >2s to erase creds and re-provision. */
    gpio_set_direction(BOOT_BUTTON_GPIO, GPIO_MODE_INPUT);
    gpio_set_pull_mode(BOOT_BUTTON_GPIO, GPIO_PULLUP_ONLY);
    int held = 0;
    for (int i = 0; i < 20; i++) {           /* 20 × 100ms = 2s */
        if (gpio_get_level(BOOT_BUTTON_GPIO) != 0) break;  /* released */
        vTaskDelay(pdMS_TO_TICKS(100));
        held++;
    }
    if (held >= 20) {
        ESP_LOGW(TAG, "BOOT held at boot -> erase creds");
        app_creds_erase();
    }
```

- [ ] **Step 5: app_main 双路径**

现有 app_main 中,从 `board_hw_init();` 到 `iot_client_init(&iot_cfg)` 的一段是硬编码流程。改造为:先做 board/axp/lcd 初始化(两路径共用),再分支。

具体:保留
```c
    board_hw_init();
    axp2101_init(s_i2c_bus);
    lcd_init();
```
其后,把原来的
```c
    lcd_show_status("连接WiFi中...", COLOR_WHITE);
    wifi_init_sta();
    lcd_show_status("WiFi已连接", COLOR_GREEN);
```
及后续 `iot_init_default(); iot_client_config_t iot_cfg = {...}; memcpy(...DEFAULT_*...); iot_client_init(&iot_cfg)` 一段,替换为:
```c
    iot_init_default();

    app_creds_t creds = { 0 };
    if (!app_creds_load(&creds)) {
        /* 无凭据 → BLE 配网(成功后 esp_restart,不返回) */
        run_ble_provisioning();
        /* 理论不会到这:失败已在函数内停留 */
        return;
    }

    /* 有凭据 → 正常运行路径 */
    lcd_show_status("连接WiFi中...", COLOR_WHITE);
    wifi_init_sta(creds.ssid, creds.password);
    lcd_show_status("WiFi已连接", COLOR_GREEN);

    iot_client_config_t iot_cfg = {
        .region = IOT_REGION,
        .env    = IOT_ENV,
        .mqtt_disable_tls = false,
        .message_callback = NULL,
        .schema = NULL, .schema_id = NULL, .dp_state = NULL,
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
```
其余(audio_init/camera_init/touch_init、session token、TAI 连接、按键任务等)保持不变。注意:原来 `audio_init()` 等在 wifi 之后;确认它们仍在分支之后被调用(正常路径内)。若原顺序是 `wifi → audio → iot`,现在是 `wifi → iot → audio`,顺序无依赖,保持能编译即可;必要时把 audio/camera/touch 初始化移到 iot_client_init 成功之后、session token 之前。

- [ ] **Step 6: 删除对旧宏的残留引用**

全局搜索 main.c 里的 `WIFI_SSID`/`WIFI_PASSWORD`/`DEFAULT_DEVID`/`DEFAULT_SECRET_KEY`/`DEFAULT_LOCAL_KEY`,应只剩 TAI 配置里用 local_key 的地方——把 TAI 配置里的 `.local_key = DEFAULT_LOCAL_KEY` 改为 `.local_key = creds.local_key`。确保无残留旧宏。

- [ ] **Step 7: 编译验证(助手)**

Run: build 命令。Expected: `Project build complete`,无未定义符号、无残留旧宏报错。

- [ ] **Step 8: Commit**

```sh
git add examples/esp-idf/ai/rtc-tcp-client/main/main.c \
        examples/esp-idf/ai/rtc-tcp-client/main/app_config.h
git commit -m "feat(esp32-example): BLE provisioning path + NVS-backed run path (Tuya triple)"
```

---

## Task 5: 真机验证(用户 + 助手)

**无代码改动,纯验证。** 需要用户填入真实三元组并用涂鸦智能 App。

- [ ] **Step 1: 填三元组**

用户在 `app_config.h` 填真实 `TUYA_PRODUCT_KEY` / `TUYA_UUID` / `TUYA_AUTH_KEY`(涂鸦 IoT 平台设备 license)。助手重新编译。

- [ ] **Step 2: 首次配网(无凭据)**

擦除后烧录(或首次烧录)。开机 LCD 显示"请用涂鸦App配网",串口 `BLE provisioning: waiting for Tuya app...`。用**涂鸦智能 App** → 添加设备 → 扫到 BLE 设备 → 输入 WiFi → 配网。
Expected 串口: `on_prov_complete` 收到 ssid → `配网中...` → WiFi 连上 → `激活中...` → `Activation ... devid=...` → `save: ok` → `配网成功，重启中` → 重启。

- [ ] **Step 3: 重启后正常运行(有凭据)**

重启后 LCD 应显示"连接WiFi中..." →"WiFi已连接",串口 `creds: load: found`,直接进入语音+拍照(不再进 BLE 配网)。
Expected: 无 BLE 广播;按住 BOOT 说话正常;拍照正常。

- [ ] **Step 4: 开机长按 BOOT 重配**

断电,按住板上 BOOT 键再上电,保持 >2s。串口 `BOOT held at boot -> erase creds`,重新进入"请用涂鸦App配网"。松开后可重新配网。
Expected: 凭据被擦除,回到配网态。

- [ ] **Step 5: Commit(标记完成)**

```sh
git commit --allow-empty -m "test(esp32-example): BLE provisioning verified end-to-end on device"
```

---

# 完成状态（2026-07-08）

全部真机验证通过:涂鸦 App 发现设备→下发 WiFi+token→激活(devid=6c1e6da…)→存 NVS→重启→免配网直接运行语音+拍照。开机长按 BOOT 擦除重配 OK。

**追加(不在原计划内)—— NimBLE 引入后内部 RAM 不足的再平衡(commit e608f39):**
NimBLE(bt 组件)占大量内部 SRAM,配网后重启的 AI 会话 TLS OOM、相机 DMA 分不到、LCD SPI 队列失败。组合修复:
- `esp_bt_mem_release(ESP_BT_MODE_BTDM)`(正常路径,释放控制器+host BSS)
- `CONFIG_SPIRAM_TRY_ALLOCATE_WIFI_LWIP=y` + `CONFIG_MBEDTLS_DYNAMIC_BUFFER=y` + 关硬件 AES/SHA(软件加密走 PSRAM)
- LVGL 缓冲用小块内部 DMA(`LCD_H_RES*10`)
- audio/camera/touch 推迟到 TAI 连接后初始化
结果:session token 前内部 RAM ~72KB,一切稳定。详见记忆 [[project-esp32-lcd-chat-ui]]。

**注意:** `app_config.h` 含真实涂鸦三元组,**未提交**(git 历史保持占位符,真实值仅本地)。

---

# Self-Review 记录

- **Spec 覆盖:** 双路径→Task4;NimBLE 管线→Task1;NVS→Task2;三元组→Task3;开机长按重配→Task4 Step4;真机验证→Task5;flash 16MB+5MB 分区→Task1;LCD 状态→Task4(lcd_show_status 中文)。全覆盖。
- **一致性:** `app_creds_t`/`app_creds_load/save/erase`(Task2 定义,Task4 使用一致);`tuya_ble_prov_cfg_t`/`tuya_ble_nimble_start/stop`(参考头文件);`iot_client_init_on_boarding_with_token`/`iot_on_boarding_config_t`(iot_client.h 确认字段 uuid/authkey/product_key/timeout_ms/env);`wifi_init_sta(ssid,password)` 签名改动在 Task4 Step2 定义、Step3/5 使用一致。
- **占位符:** 三元组用 xxxx 占位是**设计要求**(用户填真实值 + 不入库),非计划缺陷。
- **风险:** 首次配网依赖真实 license+涂鸦 App(Task5 前置);BLE+WiFi 仅配网瞬间共存(参考例子已验证)。
- **无法 posix 单测:** BLE/NVS/WiFi 皆硬件相关,验证靠真机(与前几个 Phase 一致)。
