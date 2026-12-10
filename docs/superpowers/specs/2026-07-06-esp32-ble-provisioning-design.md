# ESP32-S3 BLE 配网(涂鸦三元组)设计

- **日期**: 2026-07-06
- **状态**: 已批准设计,待评审
- **目标平台**: Waveshare ESP32-S3-Touch-LCD-3.5(BLE 5.0 内置)
- **示例路径**: `examples/esp-idf/ai/rtc-tcp-client/`(现有语音+拍照 demo,在其上增加配网)
- **参考实现**:
  - `examples/esp-idf/pair/pair-by-ble/`(NimBLE GATT 配网,权威参考)
  - `modules/tuya-ble/`(涂鸦 BLE 配网协议层,已存在)
  - `iot_client_init_on_boarding_with_token()`(token 激活)
  - 小智 `xiaozhi-esp32` 配网 UX(参考交互流程)

## 1. 背景与目标

现有 demo 用硬编码 WiFi(`WIFI_SSID/PASSWORD`)和设备凭据(`DEFAULT_DEVID/SECRET_KEY/LOCAL_KEY`)。目标:改用 **涂鸦 BLE 配网** —— 用设备 license 三元组 `TUYA_UUID / TUYA_AUTH_KEY / TUYA_PRODUCT_KEY`,通过涂鸦智能 App 经 BLE 下发 WiFi 凭据并激活设备,产出 devid/secret/localkey,保存后正常运行语音+拍照功能。

SDK 能力齐备:`modules/tuya-ble`(协议层)、`examples/esp-idf/pair/pair-by-ble`(NimBLE GATT 服务器 `tuya_ble_nimble.c`)、`iot_client_init_on_boarding_with_token(uuid/authkey/product_key, token)`(token 激活)。

## 2. 核心设计:配网与运行分离,靠重启切换

BLE(NimBLE)+ WiFi + LVGL + 相机 + TAI 会话同时运行内存紧张。因此**首次配网成功后保存凭据并 esp_restart() 重启**;之后开机检测到已存凭据则跳过 BLE、直接联网运行 AI。BLE 仅在配网那一次启用,彻底避免 BLE 与 AI 会话争内部 RAM。

## 3. 两条开机路径

```
app_main:
  nvs_flash_init()
  board_hw_init()            // I2C(触摸/音频/相机 SCCB 需要)
  axp2101_init()             // 相机电源(两条路径都要,LCD 也在其后)
  lcd_init()                 // LVGL UI
  读 GPIO0(BOOT) 原始电平,持续 >2s 为低? → nvs_creds_erase()（重配网）

  if (nvs_creds_load(&saved) == OK):        // ---- 正常运行路径 ----
      lcd_show_status("连接WiFi中...")
      wifi_init_sta(saved.ssid, saved.password)
      iot_client_init({devid,secret_key,local_key = saved})   // 现有 iot_client_init
      audio_init(); camera_init(); touch_init()
      → iot_client_get_session_token → TAI → 语音+拍照(现有全部功能)

  else:                                      // ---- BLE 配网路径 ----
      lcd_show_status("请用涂鸦App配网")
      tuya_ble_nimble_start({device_name, product_key=TUYA_PRODUCT_KEY,
                             uuid=TUYA_UUID, auth_key=TUYA_AUTH_KEY, cb})
      等待 PROV_DONE(cb 收到 wifi_creds: ssid/password/token)
      tuya_ble_nimble_stop()
      lcd_show_status("配网中...")
      wifi_init_sta(creds.ssid, creds.password); 等待连上
      lcd_show_status("激活中...")
      iot = iot_client_init_on_boarding_with_token({uuid,authkey,product_key}, creds.token)
      if iot: 读 iot->devid/local_key/secret_key
              nvs_creds_save(ssid, password, devid, secret_key, local_key)
              lcd_show_status("配网成功，重启中")
              esp_restart()
      else:   lcd_show_status("激活失败"); 停留/可长按重配
```

## 4. 组件

| 文件 | 职责 / 改动 |
|------|------------|
| `main/tuya_ble_nimble.c` `.h` | 从 pair-by-ble 复制。NimBLE GATT 服务器,封装 `tuya_ble_prov`。API:`tuya_ble_nimble_start(cfg)` / `tuya_ble_nimble_stop()` |
| `main/nvs_creds.c` `.h`(新) | NVS 存取:`nvs_creds_save/load/erase`。字段:wifi ssid、wifi password、devid、secret_key、local_key。namespace 如 `"tuyacreds"` |
| `main/app_config.h` | 新增 `TUYA_BLE_DEVICE_NAME`、`TUYA_PRODUCT_KEY`、`TUYA_UUID`、`TUYA_AUTH_KEY`(用户填真实值);删除硬编码 `WIFI_SSID/PASSWORD`、`DEFAULT_DEVID/SECRET_KEY/LOCAL_KEY`(改由 NVS 提供) |
| `main/main.c` | app_main 加两条路径分支;BLE 配网流程;GPIO0 boot 长按检测;NVS 读写。现有 wifi_init_sta 改为接收 ssid/password 参数 |
| `main/CMakeLists.txt` | SRCS 加 `tuya_ble_nimble.c`、`nvs_creds.c`;REQUIRES 加 `bt` |
| `sdkconfig.defaults` | 加 `CONFIG_BT_ENABLED=y`、`CONFIG_BT_NIMBLE_ENABLED=y`、`CONFIG_BTDM_CTRL_MODE_BLE_ONLY=y`、`CONFIG_BT_NIMBLE_HOST_TASK_STACK_SIZE=8192`;flash 升 16MB(`CONFIG_ESPTOOLPY_FLASHSIZE_16MB=y`);app 分区扩到 ~5MB |
| `partitions.csv` | factory app 扩到 5MB(16MB flash 内);nvs 保持/略增 |

## 5. 激活配置(iot_on_boarding_config_t)

```c
iot_on_boarding_config_t ob = {
    .uuid = TUYA_UUID, .authkey = TUYA_AUTH_KEY, .product_key = TUYA_PRODUCT_KEY,
    .timeout_ms = 120000, .env = PROD, .mqtt_disable_tls = false,
};
iot = iot_client_init_on_boarding_with_token(&ob, creds.token);
// 成功后 iot->devid / iot->local_key / iot->secret_key 可用
```

正常运行路径复用现有 `iot_client_init(iot_client_config_t)`,devid/secret_key/local_key 从 NVS 填入(替换原 DEFAULT_* 宏)。

## 6. LCD 状态(LVGL,复用现有 lcd_show_status)

配网态文案:`请用涂鸦App配网` → `配网中...` → `激活中...` → `配网成功，重启中`;失败 `激活失败，长按BOOT重试`。正常态沿用现有 `连接WiFi中...` 等。

## 7. 重新配网

开机时(button_init 之前)直接读 GPIO0 原始电平,若持续按住 >2s 判定重配,调 `nvs_creds_erase()` 后进入配网路径。运行期 BOOT 仍作按住说话,互不冲突(boot 检测只在开机一次性做)。

## 8. 内存/Flash

- 二进制:当前 ~2.44MB + NimBLE ~0.4MB ≈ 2.9MB。16MB flash + 5MB app 分区,充裕。
- BLE 与 AI 不同时运行(配网后重启),内部 RAM 不叠加冲突。
- 配网瞬间 BLE-only 控制器 + WiFi STA 共存(ESP32-S3 支持);拿到凭据立即 `tuya_ble_nimble_stop()` 再连 WiFi(参考例子顺序)。

## 9. 主要风险

1. **需真实三元组 + 涂鸦 App**:首次配网依赖可用设备 license 与涂鸦智能 App。缓解:app_config.h 占位,用户填真实值后测试。
2. **flash 升 16MB**:芯片启动日志确认为 16MB(`Detected size(16384k)`),安全。
3. **BLE+WiFi 共存瞬间**:参考例子已验证该顺序可行。

## 10. 实施阶段

1. 复制 `tuya_ble_nimble.c/.h`;CMakeLists + sdkconfig(BT + 16MB flash + 5MB 分区)编译通过(BLE 栈链接)。
2. `nvs_creds.c/.h`:save/load/erase。
3. app_main 双路径:无凭据 → BLE 配网 → 激活 → 存 NVS → 重启。真机首次配网(涂鸦 App)验证。
4. 有凭据 → 正常运行路径(NVS 凭据 → wifi + iot_client → TAI),验证重启后免配网直接跑语音+拍照。
5. 开机长按 BOOT 擦除重配,验证。

## 11. 安全约束(延续)

- ESP-IDF 编译/烧录命令不入库(Claude 记忆)。
- `app_config.h` 里的三元组/凭据不入库(现状即如此)。

## 12. 不做(YAGNI)

- 不做配网超时自动重启、多 WiFi 记忆、BLE OTA。
- 不做二维码/AP 配网(只 BLE)。
- 不在同一次启动里 BLE 配网后直接跑 AI(靠重启切换,简单可靠)。
