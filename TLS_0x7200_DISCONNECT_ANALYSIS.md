# ESP32-S3 上 TLS `-0x7200` 断线问题排查报告

> 适用现象：设备与 AI 云通话过程中随机断开，日志出现
> `[tls] read failed: -0x7200` → `[client] worker: recv error -3` → `transport disconnected (detail=3)`
>
> 环境：ESP32-S3 + PSRAM，ESP-IDF v5.x，agentic-kit rtc-tcp-client

---

## 一、结论先行

**根因**：ESP-IDF 的 `CONFIG_MBEDTLS_EXTERNAL_MEM_ALLOC=y` 把 mbedTLS 的收发缓冲分配到了
PSRAM。在这一代 ESP32-S3 板子上，PSRAM 作为**高并发写入目标**（网络栈持续搬运数据进来）
时会出现数据损坏，表现为 TLS 层读到内容已损坏的记录，报 `INVALID_RECORD`。

**处方**：把 mbedTLS 的内存分配模式改回内部 RAM。

```diff
- CONFIG_MBEDTLS_EXTERNAL_MEM_ALLOC=y
+ CONFIG_MBEDTLS_INTERNAL_MEM_ALLOC=y
```

改完 `idf.py fullclean` 重新编译烧录即可，**不需要改动任何业务代码，也不需要改 SDK**。

**为什么连国内不出、连美区才出**：PSRAM 损坏是根因（必要条件），跨境链路是概率放大器。
详见第四节——这一节的机理是推断，但第五节给出的验证方法可以直接证实或推翻它。

---

## 二、错误链路解读

三条日志是同一件事在三个层次的表述：

```
21:04:21 [E] [tls] read failed: -0x7200                          ← mbedTLS 层
21:04:21 [E] [client] worker: recv error -3                      ← SDK worker 线程
W (290777) TuyaProtocol: Tuya transport disconnected (detail=3)  ← 应用层 on_disconnect 回调
```

| 值 | 含义 | 定义位置 |
|---|---|---|
| `-0x7200` | `MBEDTLS_ERR_SSL_INVALID_RECORD`——**收到的 TLS 记录非法** | `mbedtls/include/mbedtls/ssl.h` |
| `-3` | `TAI_ERR_NET` | `tuya_ai.h` |
| `detail=3` | `TAI_TRANSPORT_NET_ERROR` | `tuya_ai.h` |

传导路径：mbedTLS 读到坏记录 → SDK 的 `tls_read()` 对任何非 `WANT_*`/`TIMEOUT` 的错误统一
返回网络错误 → `ctx_io_recv()` 转成 `TAI_ERR_NET` → 接收 worker 判定传输故障并拆链，触发
`on_disconnect(reason=TRANSPORT, detail=NET_ERROR)`。

**这里要特别说明 SDK 的设计意图**：agentic-kit 的接收路径是**刻意 fail-fast** 的。校验失败、
解码失败、坏帧一律立即断开连接交给应用重连，**绝不尝试丢弃字节重新同步**——因为 TCP 是可靠
有序流，一旦出现本不该出现的坏数据，说明底层已经不可信，继续读只会读到更多垃圾。

所以：**断线是结果，不是原因。** SDK 这里没有 bug 可查，真正要回答的问题是"为什么 TLS 流上
出现了非法记录"。

---

## 三、为什么定位到 PSRAM

### 3.1 关键判据：两个错误码代表两种完全不同的故障

我们在另一款 ESP32-S3 语音产品上，针对同类断线做过三轮上板实测，把 TLS 缓冲的三种存放
策略全部跑了一遍：

| TLS 缓冲策略 | 实测表现 |
|---|---|
| 动态 + 内部 RAM | 高峰期 `-0x7F00`（**ALLOC_FAILED**，内存不够）偶发断线 |
| **动态 + PSRAM**（`EXTERNAL_MEM_ALLOC`） | **高并发写时数据损坏 `-0x7200`（INVALID_RECORD）** |
| 静态缓冲（关 `DYNAMIC_BUFFER`） | 常驻缓冲占满内部 RAM，第三条 TLS 握手直接失败 `-0x2880` |

**同一个"断线"现象，换了缓冲的存放位置，错误码形态跟着换。** 这个对应关系是这次定性的
关键依据：

- `-0x7F00`（ALLOC_FAILED）= **内存不够**
- `-0x7200`（INVALID_RECORD）= **数据损坏**

两者根因不同，处方也完全相反，不能混为一谈。

### 3.2 贵司日志反证"不是内存不足"

从提供的日志中提取的内存数据：

```
free_internal = 43299        largest_internal = 19444        free_spiram = 4651744
```

- 最大连续内部块 **19.4KB**，而 mbedTLS 动态缓冲单次申请约 **4.4KB**——余量 4.4 倍
- 整份日志中**没有任何一条** `alloc failed` 或 `-0x7F00`

这两点合起来说明内部 RAM 是够用的。顺带一提，这个 19.4KB 的水平与我们内部方案**做完
WiFi 缓冲收敛之后**的实测值（19.5KB）几乎一致，说明贵司已经做过等价的内存优化。

日志中 `minimal sram: 203` 是历史最低水位（通常出现在启动瞬间的某个峰值），稳态是 34–65KB，
不构成问题。

### 3.3 这个配置项的作用链路

`CONFIG_MBEDTLS_EXTERNAL_MEM_ALLOC` 是 **ESP-IDF `components/mbedtls` 的 Kconfig 选项**，
不属于 agentic-kit（SDK 刻意不设置、不覆盖 mbedTLS 的全局配置，分配器和记录长度归集成方
所有）。它在整个 IDF 里只有一处消费点：

```c
/* esp-idf/components/mbedtls/port/esp_mem.c */
void *esp_mbedtls_mem_calloc(size_t n, size_t size)
{
#ifdef CONFIG_MBEDTLS_INTERNAL_MEM_ALLOC
    return heap_caps_calloc(n, size, MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT);
#elif CONFIG_MBEDTLS_EXTERNAL_MEM_ALLOC
    return heap_caps_calloc(n, size, MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);   /* ← PSRAM */
#...
}
```

IDF 通过 `mbedtls_platform_set_calloc_free()` 把它装进 mbedTLS，之后 **mbedTLS 内部所有
分配都走 PSRAM**——包括 TLS 的入站记录缓冲 `in_buf`（默认最大 16KB），也就是网络栈会持续
高频写入的那块内存。

---

## 四、为什么国内不复现、中国连美区才复现

这一节是**机理推断**，不是实测结论，但它与观察到的现象自洽。

PSRAM 数据损坏是**概率性**的，触发条件是"高并发/高频次的写入"。链路质量直接决定了
mbedTLS 对 `in_buf` 的写入次数：

| | 国内连国内 | 中国连美区 |
|---|---|---|
| RTT | 低（几十毫秒） | 高（200ms+） |
| 丢包 / 重传 | 少 | 明显增多 |
| 一条 TLS 记录被拆成的 TCP 段数 | 少 | **多** |
| mbedTLS 为拼齐一条记录调用 `f_recv` 的次数 | 少 | **多** |
| 对 PSRAM 上 `in_buf` 的增量写入次数 | 少 | **多** |

跨境链路上，一条 TLS 记录往往要经过很多次零碎的 TCP 段才能收齐，每一次都是对 PSRAM 缓冲的
一次增量写入。写入次数上升一个数量级，命中 PSRAM 损坏的概率也随之上升。

**国内不是免疫，只是概率低。** 我们内部方案在国内网络下同样复现过 `-0x7200`，触发场景是
TTS 长回答的大流量下行高峰——同样是把写入密度推高的场景。

这也与贵司日志的时间点吻合：两次断线（21:04:21、21:05:56）都发生在 **TTS 大段播放的中途**，
且当时下行队列持续处于打满状态（`decode_queue=60`），不是在空闲期断的。

---

## 五、验证方法（可证实也可推翻上述判断）

改配置后请**在中国连美区**这个能稳定复现的场景下复测，然后对照下表看错误码怎么变：

| 复测结果 | 说明 | 下一步 |
|---|---|---|
| **不再断线** | PSRAM 是根因，跨境只是放大器 | 收工 |
| 仍断，但错误码变成 **`-0x7F00`** | 根因确已转移为内部 RAM 不足 | 按第六节收敛 WiFi 缓冲 |
| 仍断，错误码仍是 **`-0x7200`** | PSRAM 不是唯一原因 | 需进一步查跨境链路本身（MTU、中间设备），请联系我们 |

**"错误码跟着配置变"本身就是最硬的证据**——比任何推理都可靠。请务必记录复测时的完整错误码。

建议同时打开分段内存观测，在三个时刻各打一次点，便于后续判断：

```c
/* 分别在 UI 初始化后、WiFi 连上后、云端连接建立后各调一次 */
ESP_LOGI(TAG, "internal free=%u largest=%u",
         heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
         heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
```

只在最后量一次是看不出是谁吃掉内存的——这是我们踩过的坑。

---

## 六、如果关掉后出现 `-0x7F00`（内存不足）

说明内部 RAM 确实吃紧。**不要退回 PSRAM 方案**，正确做法是把内部 RAM 腾出来。

我们的实测发现：**WiFi 协议栈会吃掉约 114KB 内部 RAM**，默认的 16 个静态 TX 缓冲常驻内部
DMA 内存是大头。收敛之后最大连续块从 7.7KB 提升到 19.5KB（需求量的 4.4 倍）：

```
CONFIG_ESP_WIFI_DYNAMIC_TX_BUFFER=y        # 静态改动态，可落 PSRAM
CONFIG_ESP_WIFI_DYNAMIC_TX_BUFFER_NUM=16
CONFIG_ESP_WIFI_STATIC_RX_BUFFER_NUM=6     # 默认 16
CONFIG_ESP_WIFI_DYNAMIC_RX_BUFFER_NUM=16   # 默认 32
CONFIG_ESP_WIFI_RX_BA_WIN=6                # 默认 16（语音场景以小包为主）
CONFIG_SPIRAM_TRY_ALLOCATE_WIFI_LWIP=y
```

> 注意区分：让 **WiFi/lwIP 缓冲**落 PSRAM 是安全的（这些是驱动自己管理的 DMA 描述符），
> 让 **mbedTLS 缓冲**落 PSRAM 才是有问题的。两者不是一回事。

另外建议一并确认（我们的方案均为关闭状态）：

```
CONFIG_MBEDTLS_HARDWARE_AES=n    # 硬件加速器的 per-op 内部 DMA 缓冲在内存压力下会失败
CONFIG_MBEDTLS_HARDWARE_SHA=n
CONFIG_MBEDTLS_DYNAMIC_BUFFER=y  # 握手完成后释放握手缓冲
```

还可按需下调入站记录长度以减小 `in_buf`（默认 16384）：

```
CONFIG_MBEDTLS_ASYMMETRIC_CONTENT_LEN=y
CONFIG_MBEDTLS_SSL_IN_CONTENT_LEN=8192   # 默认 16384
CONFIG_MBEDTLS_SSL_OUT_CONTENT_LEN=4096  # 默认 4096
```

---

## 七、常见疑问：证书放 PSRAM 不是更合适吗？放内部 RAM 会不会很占内存？

这是最容易产生的疑问，但其中有一个概念混淆，且前提不成立。

### 7.1 这个配置管的不是"证书放哪里"

`CONFIG_MBEDTLS_EXTERNAL_MEM_ALLOC` 不是"证书存放位置"开关，它替换的是 **mbedTLS 的全局
内存分配器**——mbedTLS 内部**每一次** `calloc` 都会改走 PSRAM。这里面混着两类性质完全
相反的内存：

| mbedTLS 分配的内存 | 生命周期 | 访问模式 | 放 PSRAM |
|---|---|---|---|
| 证书解析结构 | 握手期间 | 写一次，之后只读 | 安全 |
| **TLS 记录缓冲 `in_buf` / `out_buf`** | **整个会话常驻** | **网络栈持续高频增量写入** | **危险** |

出问题的是第二类。这个开关是全局的，**无法只把证书放 PSRAM 而把收发缓冲留在内部 RAM**，
所以开启它等于为了第一类的收益，把第二类一起拖进了危险区。

### 7.2 证书本来就不在 RAM 里，收益并不存在

如果使用的是 ESP-IDF 的 `esp_crt_bundle`（日志中出现 `esp-x509-crt-bundle: Certificate
validated` 即是），那么证书 bundle 是**编译进 flash 的只读数据**：

```c
/* esp_crt_bundle.c —— 编译进 flash 的 rodata */
extern const uint8_t x509_crt_imported_bundle_bin_start[] asm("_binary_x509_crt_bundle_start");

/* 初始化只保存指针，没有任何拷贝动作 */
s_crt_bundle = x509_bundle;
```

验签流程也不需要把证书搬进 RAM：

```c
cert_t cert = esp_crt_find_cert(child->issuer_raw.p, ...);        /* 在 flash 上二分查找 */
ret = esp_crt_check_signature(child, esp_crt_get_key(cert), ...); /* 直接用 flash 上的公钥验签 */
```

全程没有 `mbedtls_x509_crt_parse_der`，**没有任何一张 CA 被加载进 RAM**。bundle 是预排序
的，按 issuer 二分查找后就地取公钥验签——这正是 crt_bundle 相比传统
`mbedtls_ssl_conf_ca_chain()` 的核心优势（后者才需要把整条 CA 链解析成 RAM 中的
`mbedtls_x509_crt` 链表）。

**结论：证书占用的 RAM 本来就是 0，这个配置开不开都一样。**

### 7.3 放回内部 RAM 实际占多少

我们在同类 ESP32-S3 方案上的实测（TAI + MQTT **两条 TLS 同时在手**的稳态）：

| 指标 | 实测值 |
|---|---|
| 内部 RAM free | 37.9 – 42 KB |
| 最大连续块 | 14.3 – 19.5 KB |
| mbedTLS 动态缓冲单次申请 | **约 4.4 KB** |

对照贵司日志中的实际数字：

```
free_internal = 43299        largest_internal = 19444
```

处于同一档甚至更宽裕。19.4KB 的连续块对 4.4KB 的申请有 **4.4 倍余量**，且整份日志中没有
任何 `alloc failed`。也就是说，当前从 PSRAM 方案省下的那部分内部 RAM 并非必需，却因此换来
了断线。

### 7.4 若仍需压缩内部 RAM 占用，正确的做法

判断原则一句话：**读多写少的可以挪 PSRAM；网络栈 / DMA 高频写入的目标必须留在内部 RAM。**

按此原则，安全且有效的手段：

```
CONFIG_MBEDTLS_DYNAMIC_BUFFER=y          # 握手缓冲用完即释放，省得最多
CONFIG_MBEDTLS_ASYMMETRIC_CONTENT_LEN=y
CONFIG_MBEDTLS_SSL_IN_CONTENT_LEN=8192   # 默认 16384，直接减小 in_buf 一半
CONFIG_MBEDTLS_SSL_OUT_CONTENT_LEN=4096  # 默认 4096
CONFIG_SPIRAM_TRY_ALLOCATE_WIFI_LWIP=y   # WiFi / lwIP 缓冲挪 PSRAM——这个是安全的
```

以及把 LVGL 等 UI 组件的堆挪到 PSRAM（UI 是典型的读多写少场景）。这几项合计腾出的内部 RAM
远多于把 mbedTLS 挪走，且完全不触碰高频写入路径。

> 再次强调区分：让 **WiFi / lwIP 缓冲**落 PSRAM 是安全的（驱动自管的 DMA 描述符，访问模式
> 与 TLS 缓冲不同）；让 **mbedTLS 收发缓冲**落 PSRAM 才是本次问题的根因。

---

## 八、附：日志中发现的一个独立问题（与断线无关）

排查过程中注意到下行音频包的长度异常，与 TLS 断线是**两件独立的事**，但建议一并处理。

正常情况下每条下行音频回调都是 `len=80`，但日志中出现了：

```
len=3600   →  45 × 80，整除
len=3920   →  49 × 80，整除
len=3540   →  44.25 × 80，不整除
len=2140   →  26.75 × 80，不整除    ← 这条伴随 partial=20
```

`partial` 不为 0 的情况**只出现在这些非整数倍的包上**。

**说明**：服务端有时会把多个音频帧合并成一个大包下发，且**不保证长度是单帧的整数倍**。
从协议角度这是完全合法的（单包 4096 字节以内不分片），SDK 会原样透传。

**建议**：解码侧不要假设"一次 `on_audio` 回调 = 一帧 opus"。正确做法是把每次回调的数据
追加进环形缓冲，再按帧边界取出解码，残留字节留到下次。否则会产生杂音或丢字。

---

## 九、配置速查

改动优先级从高到低：

| 配置项 | 建议值 | 说明 |
|---|---|---|
| `CONFIG_MBEDTLS_EXTERNAL_MEM_ALLOC` | **改为 n** | 本次问题的根因 |
| `CONFIG_MBEDTLS_INTERNAL_MEM_ALLOC` | **y** | 替代上者 |
| `CONFIG_MBEDTLS_DYNAMIC_BUFFER` | y | 握手后释放缓冲 |
| `CONFIG_MBEDTLS_HARDWARE_AES` | n | 内存压力下 DMA 会失败 |
| `CONFIG_MBEDTLS_HARDWARE_SHA` | n | 同上 |
| `CONFIG_ESP_WIFI_DYNAMIC_TX_BUFFER` | y | 仅在出现 `-0x7F00` 时需要 |
| `CONFIG_ESP_WIFI_STATIC_RX_BUFFER_NUM` | 6 | 同上 |
| `CONFIG_ESP_WIFI_DYNAMIC_RX_BUFFER_NUM` | 16 | 同上 |
| `CONFIG_ESP_WIFI_RX_BA_WIN` | 6 | 同上 |
| `CONFIG_SPIRAM_TRY_ALLOCATE_WIFI_LWIP` | y | 同上 |

修改后请执行 `idf.py fullclean` 再重新编译，避免旧配置残留。

---

## 十、补充说明：另一种正常的"重连"

排查时请注意区分一种**正常现象**：服务端会对空闲会话做例行轮换，此时设备会收到
`reason=1`（ConnectionClose）、`code=200` 的正常关闭，期间 ping/pong 全部正常。这种情况
应当**静默重连**，不要在 UI 上提示"连接异常"，否则容易被误读为设备故障。

本次贵司日志中的两次断线均为 `detail=3`（`TAI_TRANSPORT_NET_ERROR`），且间隔 95 秒，
**不是**会话轮换，是真实故障。
