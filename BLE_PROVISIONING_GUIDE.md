# Tuya Agentic-Kit BLE 配网流程说明

> 适用 SDK 版本：`agentic-kit_0.1.0`
> 参考实现：`examples/esp-idf/pair/pair-by-ble/`
> 协议实现：`modules/tuya-ble/`
>
> 文中代码行号基于上述版本，后续版本可能偏移，请以函数名为准定位。

---

## 一、这套流程解决什么问题

设备出厂时不知道用户家里的 WiFi，也还没有归属到任何用户账号。BLE 配网一次性解决这两件事：

1. **拿到 WiFi 凭据**——手机 App 通过蓝牙把 `ssid` / `password` 传给设备，设备得以上网；
2. **拿到绑定令牌（token）**——同一条蓝牙消息里附带云端下发的 token，设备上网后凭它向涂鸦云激活，完成"设备归属到这个用户账号"。

配网成功的标志是：设备拿到 `devid` / `secret_key` / `local_key` 三件套。这三个值是后续所有云端能力（MQTT 上下行、DP 上报、OTA、AI 会话）的凭证，需要持久化保存。

**适用场景**：设备带 BLE、无屏幕或有屏但无摄像头。若设备带摄像头，可改用"设备扫码配网"（`examples/posix/pair/scan-by-device/`），凭据来源等价。

---

## 二、前置条件

### 设备身份四要素

配网前设备必须已烧录以下参数（一机一密，产线写入）：

| 参数 | 含义 | 是否敏感 |
|---|---|---|
| `product_key` | 产品品类标识，同一款产品所有设备相同 | 否，会明文广播 |
| `uuid` | 设备唯一标识，每台不同 | 否 |
| `auth_key` | 32 字节设备密钥，每台不同 | **是，配网加密的根密钥** |
| `device_name` | BLE 广播名，≤5 字符 | 否 |

> **安全提示**：`auth_key` 是整个配网加密体系的根。一旦泄露，攻击者可完整解密该设备的配网通信。产线烧录后不应可读回，不应写入日志，不应随固件镜像分发。

参考 `examples/esp-idf/pair/pair-by-ble/main/app_config.h`（示例中为占位值，需替换为真实产线参数）。

### 软硬件依赖

- ESP-IDF v5.x，BLE 协议栈使用 NimBLE
- 芯片需同时具备 WiFi 与 BLE（如 ESP32 / ESP32-S3 / ESP32-C3）
- NVS 分区可用（BLE 与 WiFi 均依赖）

---

## 三、应用层流程

这是集成方需要自己编写的部分，参考实现见 `main.c`。

```
  ┌─────────────────────────────────────────────────────────────┐
  │ 1. nvs_flash_init() + iot_init_default()                    │
  │    初始化 NVS 与 SDK 运行时                                  │
  └─────────────────────────────────────────────────────────────┘
                              ↓
  ┌─────────────────────────────────────────────────────────────┐
  │ 2. tuya_ble_nimble_start(&prov_cfg)            main.c:243   │
  │    传入四要素 + 配网完成回调，设备开始 BLE 广播               │
  └─────────────────────────────────────────────────────────────┘
                              ↓
  ┌─────────────────────────────────────────────────────────────┐
  │ 3. 阻塞等待配网完成                             main.c:246   │
  │    xEventGroupWaitBits(PROV_DONE_BIT)                       │
  │                                                             │
  │    ← 期间 App 连接、握手、下发凭据（见第四章）                │
  │    ← 回调 on_tuya_ble_prov_complete()          main.c:131   │
  │       拿到 ssid / password / token                          │
  └─────────────────────────────────────────────────────────────┘
                              ↓
  ┌─────────────────────────────────────────────────────────────┐
  │ 4. tuya_ble_nimble_stop() + 延时 500ms         main.c:250   │
  │    关闭 BLE，释放射频给 WiFi                                 │
  └─────────────────────────────────────────────────────────────┘
                              ↓
  ┌─────────────────────────────────────────────────────────────┐
  │ 5. wifi_init_sta(ssid, password)               main.c:255   │
  │    连接 WiFi，等待 IP_EVENT_STA_GOT_IP                      │
  └─────────────────────────────────────────────────────────────┘
                              ↓
  ┌─────────────────────────────────────────────────────────────┐
  │ 6. iot_client_init_on_boarding_with_token()    main.c:175   │
  │    用 token 向云端激活                                       │
  │    → 返回 devid / secret_key / local_key（需持久化）          │
  └─────────────────────────────────────────────────────────────┘
```

### 两个必须注意的实现约束

**约束一：配网回调不可阻塞**

回调 `on_tuya_ble_prov_complete()` 运行在 NimBLE host 任务上下文中。在其中执行耗时操作会阻塞蓝牙协议栈，导致连接超时断开。

正确做法（示例即如此）：回调内只做 `memcpy` 拷贝凭据 + 置事件位，真正的连网与激活动作交回主任务执行。

```c
static void on_tuya_ble_prov_complete(const tuya_ble_wifi_creds_t *creds)
{
    memcpy(&s_wifi_creds, creds, sizeof(s_wifi_creds));   /* 只拷贝 */
    xEventGroupSetBits(s_prov_event_group, PROV_DONE_BIT); /* 只通知 */
}
```

**约束二：BLE 与 WiFi 的射频时序**

ESP32 系列的 BLE 与 WiFi 共用 2.4GHz 射频。同时运行虽然支持，但在配网这种时序敏感的场景下容易出现连接不稳。示例采取最稳妥的顺序：**先完整关闭 BLE，延时 500ms，再启动 WiFi**。

若产品形态要求配网期间保持 BLE 连接（例如需要向 App 实时回报连网进度），则需自行验证共存稳定性。

---

## 四、协议细节

以下为 SDK 内部实现，集成方通常无需修改，但排查问题时需要理解。

### 4.1 广播阶段

`build_adv_data()`（`tuya_ble_prov.c:577`）生成两份各不超过 31 字节的载荷：

| 载荷 | 触发方式 | 内容 |
|---|---|---|
| **adv_data** | 设备主动周期广播 | BLE flags + 涂鸦服务 UUID `0xFD50` + `product_key` |
| **rsp_data** | App 发起扫描请求时应答 | 加密后的 BLE ID + `device_name` + 涂鸦公司 ID `0x07D0` |

App 依靠 adv_data 中的 `product_key` 判断设备品类，依靠 rsp_data 中的 BLE ID 确认具体设备。

**BLE ID** 为 16 字节，由 `uuid` 推导：`uuid` 较短时直接使用，较长时经 `ble_id_compress()`（`:178`）压缩。

### 4.2 GATT 服务

- 服务 UUID：`0xFD50`
- 通知特征值：128 位自定义 UUID，设备通过 notify 上行
- App 写入的数据经胶水层 `tuya_ble_nimble.c:121` 送入 `tuya_ble_prov_on_data()`

### 4.3 握手与密钥推导

App 连接后的报文交互顺序：

| cmd | 名称 | 设备侧动作 | 加密方式 |
|---|---|---|---|
| `0x0000` | `QRY_DEV_INFO_REQ` | 生成 6 字节 `pair_rand` 返回给 App（`:312`） | key_11 |
| `0x0001` | `PAIR_REQ` | 校验 App 送来的 BLE ID 与本机一致，一致则置 `paired = true`（`:369`） | key_12 |
| `0x001E` | `RPT_NET_STAT_REQ` | 配对成功后设备主动上报网络状态（`:396`） | key_12 |
| `0x801B` | `DOWNLINK_TRANSPARENT_REQ` | **接收 WiFi 凭据**，解析后触发回调（`:400`） | key_12 |
| `0x801C` | `UPLINK_TRANSPARENT_REQ` | 凭据接收完毕，回 5 字节应答（`:465`） | key_12 |

加密密钥分两级推导，配对前后使用不同的密钥：

```
key_11 = MD5(auth_key ‖ uuid ‖ server_rand)
         └─ server_rand：App 下发的 16 字节随机数，同时用作 AES-CBC 的 IV
         └─ 用于配对完成前的报文（设备信息查询）

key_12 = MD5(key_11 ‖ pair_rand)
         └─ pair_rand：设备自己生成的 6 字节随机数
         └─ 用于配对完成后的全部报文（含 WiFi 凭据下发）
```

报文首字节为加密模式选择器：`0x00` 不加密、`0x0B` 使用 key_11、`0x0C` 使用 key_12。

### 4.4 WiFi 凭据格式

`handle_wifi_config()`（`:400`）接收的 `0x801B` 报文，payload 结构为：

```
[flag: 2 字节，须为 0x0000][subcmd: 2 字节，须为 0x0001][JSON 明文]
```

JSON 字段名如下，**注意密码字段名是 `pwd` 而非 `password`**：

```json
{
  "ssid":  "用户家 WiFi 名称",
  "pwd":   "WiFi 密码",
  "token": "云端绑定令牌"
}
```

字段长度上限（超出将被截断，定义于 `tuya_ble_prov.h`）：

| 字段 | 宏 | 上限 |
|---|---|---|
| `ssid` | `TUYA_BLE_SSID_MAX_LEN` | 64 字节 |
| `pwd` | `TUYA_BLE_PASSWORD_MAX_LEN` | 64 字节 |
| `token` | `TUYA_BLE_TOKEN_MAX_LEN` | **16 字节** |

`flag` 或 `subcmd` 不匹配时报文被丢弃并打印告警，不会触发回调。

### 4.5 三层嵌套的报文结构

调试时最容易混淆的是这三层，从内到外：

```
  Frame（明文协议单元）
  ┌──────┬────────┬─────┬──────────┬─────────┬───────┐
  │  sn  │ ack_sn │ cmd │ data_len │ payload │ CRC16 │
  └──────┴────────┴─────┴──────────┴─────────┴───────┘
   └─ 12 字节头部 ─────────────────┘
                        ↓ AES-CBC 加密
  Packet（实际发送单元）
  ┌───────────┬──────┬────────────────┐
  │ 加密模式  │ IV?  │ Frame 的密文    │
  └───────────┴──────┴────────────────┘
                        ↓ 按 BLE MTU 分片
  Trsmitr（链路传输单元）
  ┌───────────┬───────────┬─────────┬──────────┐
  │ SubPkgNum │ TotalLen? │ ver_seq │ 分片数据  │
  └───────────┴───────────┴─────────┴──────────┘
```

`tuya_ble_prov_on_data()`（`:677`）负责最外层重组：

- `SubPkgNum == 0` 表示首片，此时读取 `TotalLen` 得知完整长度
- 后续分片持续累积到 `rx_buf`
- 累积长度达到 `rx_total_len` 后，完整 Packet 交给 `tuya_ble_recv()` 解密

`rx_buf` 容量为 512 字节（`TUYA_BLE_RX_BUF_SIZE`），超出则清空缓冲并丢弃。

> **术语提醒**：Trsmitr 层的 `seq`（分片序号）与 Frame 层的 `sn`（消息序号）是两个独立计数器。日志中分别以 `[TRSMITR]` 与 `[PROTO]` 前缀区分，排查时请勿混淆。

---

## 五、产品化补充项

示例代码为演示最短路径，以下为产品量产前需自行补充的能力：

### 5.1 凭据持久化（必须）

示例未将任何凭据写入 NVS，重启后需重新配网。产品应持久化：

- **WiFi 凭据**（`ssid` / `password`）——开机优先尝试直连，失败再进入配网
- **激活产物**（`devid` / `secret_key` / `local_key`）——重启后直接复用，无需重新激活

> **注意**：激活产物在设备被解绑后即失效。用户在 App 中移除设备时，云端会通过 MQTT 下发
> 设备移除通知（protocol 11）。设备应注册 `iot_reset_callback_t` 回调（见
> `iot_client.h:116`）监听该事件，收到后清除本地保存的激活产物与 WiFi 凭据，并重新进入
> 配网状态。若未处理该通知，设备会持有已失效的凭证反复尝试连接。
>
> 该回调区分"远程解绑"与"恢复出厂"两种类型。另需注意回调内**不可**释放 MQTT 客户端或
> 调用断连接口——接收循环仍在使用该上下文，具体约束见 `iot_client.h` 中回调声明处的注释。

建议的开机逻辑：

```
开机
 ├─ NVS 中有激活产物？
 │   ├─ 有 → 连 WiFi → 直接 iot_client 正常初始化（跳过配网与激活）
 │   └─ 无 → 进入 BLE 配网流程
 └─ WiFi 连接连续失败 N 次 → 重新进入 BLE 配网
```

### 5.2 断连状态重置（必须）

App 中途断开时须调用 `tuya_ble_prov_reset_conn()`，清除 `paired` 标志与分片缓冲。否则上一次连接的半包数据会污染下一次连接。

示例在 NimBLE 的 GAP disconnect 事件中处理（`tuya_ble_nimble.c:191`），移植到其他 BLE 协议栈时须自行接线。

### 5.3 超时与失败回退（必须）

示例使用 `portMAX_DELAY` 无限等待，且 WiFi 断开后无限重连。这意味着：

- 用户输错 WiFi 密码 → 设备永久卡在重连，无任何反馈
- token 过期 → 激活失败后示例直接 `return`，设备变砖

产品应实现：

| 失败场景 | 建议处理 |
|---|---|
| 配网等待超时（如 3 分钟无 App 连接） | 停止广播进入低功耗，或按键唤醒重新广播 |
| WiFi 连接失败（密码错误 / AP 不存在） | 重新开启 BLE 广播，引导用户重新配网 |
| 激活失败（token 过期 / 网络异常） | 区分错误类型：网络问题重试，token 问题重新配网 |

> token 具有时效性，由云端在 App 发起配网时生成。设备若长时间未完成激活，需引导用户重新配网获取新 token。

### 5.4 用户反馈（建议）

配网是用户直接感知的环节，建议通过指示灯 / 蜂鸣器 / 屏幕区分以下状态：等待配网、已连接 App、正在连 WiFi、正在激活、配网成功、配网失败。

---

## 六、日志排查对照表

模块日志前缀说明：`[TRSMITR]` 分片层、`[RX]` 解密与帧校验层、`[PROTO]` 协议命令层、`[TX]` 发送层。

| 日志信息 | 层级 | 可能原因与排查方向 |
|---|---|---|
| `[TRSMITR] Failed to decode SubPkgNum` / `TotalLen` | 分片 | 报文头损坏，或 App 侧协议版本不匹配 |
| `[TRSMITR] RX buffer overflow` | 分片 | 单条报文超过 512 字节。检查 SSID / 密码是否异常长 |
| `[RX] Encrypted packet too short` | 解密 | 报文被截断，检查 BLE MTU 协商结果 |
| `[RX] Unsupported encrypt_mode=0x..` | 解密 | 加密模式选择器异常，通常为 App 与设备协议版本不一致 |
| `[RX] Decryption failed` | 解密 | **`auth_key` 或 `uuid` 与云端注册信息不一致**，最常见于产线烧录参数错误 |
| `[RX] CRC mismatch` | 帧校验 | 数据传输损坏，或分片重组错位 |
| `[RX] Frame too short` / `Invalid data_len` | 帧校验 | 帧头长度字段与实际不符 |
| `[RX] Unhandled CMD=0x....` | 协议 | 收到未实现的命令码，通常可忽略（App 版本较新） |
| `[PROTO] BLE ID mismatch in pair request!` | 协议 | App 连错设备，或 `uuid` 烧录错误导致 BLE ID 推导不一致 |
| `[PROTO] Transparent data too short` | 协议 | 凭据报文不完整 |
| `[PROTO] Unexpected transparent flag` / `Unhandled subcmd` | 协议 | 收到非 WiFi 配网的透传报文，通常可忽略 |
| `JSON parse failed` | 协议 | 凭据 JSON 格式错误，或解密结果不正确（先查上游解密日志） |
| `[TX] frame too large` | 发送 | 上行报文超出 1024 字节发送缓冲 |
| `Notify send failed` | 发送 | App 未订阅通知特征值，或连接已断开 |

**排查优先级建议**：若出现 `[RX] Decryption failed`，优先核对产线烧录的 `uuid` / `auth_key` 与涂鸦平台注册信息是否一致——这是配网失败最高频的原因，且会连带引发后续所有解析类报错。

---

## 七、参考文件清单

| 路径 | 说明 |
|---|---|
| `examples/esp-idf/pair/pair-by-ble/main/main.c` | 应用层完整参考实现 |
| `examples/esp-idf/pair/pair-by-ble/main/app_config.h` | 设备身份参数配置（需替换为产线参数） |
| `examples/esp-idf/pair/pair-by-ble/main/tuya_ble_nimble.c` | NimBLE 协议栈胶水层，移植到其他 BLE 栈时参考此文件 |
| `modules/tuya-ble/include/tuya_ble_prov.h` | 配网模块公开接口与长度上限定义 |
| `modules/tuya-ble/src/tuya_ble_prov.c` | 协议实现（广播、握手、密钥、凭据解析） |
| `modules/tuya-ble/CONTEXT.md` | 术语表与协议设计说明，修改模块前建议先阅读 |
| `modules/iot-client/include/iot_client.h` | 激活与云端交互接口 |
