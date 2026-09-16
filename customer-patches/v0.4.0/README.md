# agentic-kit v0.4.0 — TLS 断线排查补丁与操作说明

> 针对现象：设备与 AI 云对话中随机断开，日志
> `[tls] read failed: -0x7200` → `[client] worker: recv error -3` → `transport disconnected (detail=3)`
>
> 适用版本：**agentic-kit tag v0.4.0（未做本地修改）**。其他版本请勿直接使用。

---

## 一、这三个补丁分别是什么

| 文件 | 作用 | 默认是否生效 | 建议 |
|---|---|---|---|
| `0001-diag-tls-…patch` | **诊断**：TLS 读失败时，把出错那条记录的原始 5 字节头打出来 | **否**，需加编译定义 `TLS_DIAG_RECORD_HDR` | 必打 |
| `0002-fix-rtc-tcp-client-…patch` | **缓解**：小帧（≤512B）合并成单次 TLS 写，TLS 记录数和锁争抢降到 1/3；并在单次 `tls_write` 超过 500ms 时打日志。附带调整一处集成测试用例（`test_integration.c`，不影响固件） | 是 | 必打 |
| `0003-feat-common-…patch` | **裁决工具**：导出 TLS 会话密钥，配合 Wireshark 解密抓包 | **否**，应用不调用相关函数则不导出任何内容 | 步骤一二不能定论时再用 |

三个补丁**互相独立**，可以单独打任意一个，也可以按 0001 → 0002 → 0003 顺序全部打上。

---

## 二、如何打补丁

在 agentic-kit 仓库根目录（确认 `git describe --tags` 输出 `v0.4.0`，`git status` 干净）：

```sh
# 方式 A：保留提交记录（推荐）
git am 0001-*.patch 0002-*.patch 0003-*.patch

# 方式 B：只改工作区、不建提交
git apply 0001-*.patch 0002-*.patch 0003-*.patch
```

只想打其中一个，把不需要的文件名去掉即可。

打完后请务必 **`idf.py fullclean`** 再重新编译，避免旧目标文件残留。

---

## 三、复测步骤——请一次只动一个变量

前几轮排查中，"配置改了又改回去、同时动了多项"导致有效信息丢失。这一轮请严格按顺序、**每一步只改一项**，
每步复测都在**中国连美区**（能稳定复现的场景）下进行，每次记录：

- 跑了多长时间
- 断了几次、每次的时间点
- 每次的完整错误行（`[tls]` / `[tls-diag]` / `[client]` 三行）

### 步骤 1：打 0001，开诊断，复现一次拿证据

打上 0001 后，需要让编译定义 `TLS_DIAG_RECORD_HDR` **作用到 agentic-kit 组件里的 `common/tls.c`**。
注意：在贵司自己的 `main` 组件里写 `target_compile_definitions(${COMPONENT_LIB} ...)` 是**不够的**，
那只影响 `main`，不影响 agentic-kit 组件。任选下面一种：

```cmake
# 方式 A（推荐，对所有组件生效）：工程顶层 CMakeLists.txt，
# 放在 include(project.cmake) 之后、project() 之前
cmake_minimum_required(VERSION 3.16)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
idf_build_set_property(COMPILE_OPTIONS "-DTLS_DIAG_RECORD_HDR" APPEND)
project(your_project)
```

```cmake
# 方式 B（精确）：agentic-kit 组件自己的 CMakeLists.txt
# （即调用 idf_component_register 把 common/tls.c 编进去的那个文件），在其末尾加：
target_compile_definitions(${COMPONENT_LIB} PRIVATE TLS_DIAG_RECORD_HDR)
```

编译完成后可以验证是否生效：`grep -c TLS_DIAG_RECORD_HDR build/compile_commands.json` 应大于 0，
且对应的条目是 `common/tls.c`。

复现后，`[tls] read failed: -0x7200` 下面会多出一行，形如：

```
[tls-diag] err=-0x7200 hdr=17 03 03 40 00 reclen=16384 in_left=5 in_msglen=0 in_msgtype=23
```

**请把这一行原样发回**。它的含义：

| 字段 | 含义 |
|---|---|
| `hdr[0]` | 记录类型：`17`=应用数据，`15`=告警，`16`=握手。**其它值 = 垃圾** |
| `hdr[1..2]` | TLS 版本，正常应为 `03 03`（TLS 1.2）。**不是 03 03 = 流已错位** |
| `hdr[3..4]` / `reclen` | 记录长度（大端）。正常 ≤ 16384 |
| `in_left` | mbedTLS 已读入多少字节 |

三种形态对应三个完全不同的方向，这一行出来后排查就不用再猜：

- `17 03 03` + 长度合理 → 记录头是好的，问题出在解密之后（指向加解密路径）
- `17 03 03` + 长度异常大 → 长度/缓冲限制问题
- 前三字节是垃圾 → TCP 流错位（指向并发/时序问题）

### 步骤 2：只关硬件 AES/SHA，其它不动，复测

**这一步不打新补丁、不改代码，只改配置。** 贵司当前配置：

```
CONFIG_MBEDTLS_HARDWARE_AES=y
CONFIG_MBEDTLS_HARDWARE_SHA=y
CONFIG_MBEDTLS_AES_USE_INTERRUPT=y
```

改为：

```
CONFIG_MBEDTLS_HARDWARE_AES=n
CONFIG_MBEDTLS_HARDWARE_SHA=n
```

> **注意 ESP-IDF 的一个坑**：`sdkconfig.defaults` 只在 `sdkconfig` 文件**不存在**时生效。
> 工程里已有 `sdkconfig` 的话，改 `defaults` 完全无效且不会报错。
> 请直接改 `sdkconfig`（或用 `idf.py menuconfig`：Component config → mbedTLS → 取消 Hardware AES / SHA），
> 改完 **`grep MBEDTLS_HARDWARE sdkconfig`** 确认生效，再 `idf.py fullclean` 重编。

说明：我们所有已稳定运行的 ESP32-S3 方案均关闭了这两项。它是贵司配置与稳定配置之间最显著的差异，
零成本、可单独验证，值得作为独立变量试一次。

### 步骤 3：打 0002（小帧合并），复测

这一步是缓解措施，同时也是验证手段：如果打上后断线频率**显著下降**，说明"发送侧 TLS 记录过多、
争抢锁饿死接收线程"这个方向是对的。

打上后正常运行时可能会看到新日志 `tls_write SLOW: xxx ms for N bytes (tx stalled?)`，
这表示单次 TLS 写耗时超过 500ms（发送阻塞）。**出现也请一并发回**，它和断线时间的对应关系很有价值。

### 步骤 4（仅当 1–3 仍不能定论）：打 0003，抓包解密

这一步需要搭抓包环境，工作量较大，前三步能定论就不必做。

**开启方式**（ESP32 没有文件系统，用串口方式）：在**第一次 TLS 连接之前**调用一次：

```c
#include "tls.h"

static void keylog_to_uart(void *ctx, const char *line)
{
    (void)ctx;
    printf("%s", line);   /* line 自带换行 */
}

/* 放在 iot_init / tai_connect 之前 */
tls_set_keylog_handler(keylog_to_uart, NULL);
```

**抓包**：在路由器镜像口，或让设备连 PC 开的热点，在 PC 上 `tcpdump -i <网卡> -w capture.pcap host a1.tuyaus.com`。

**回传**：`capture.pcap` + 串口里以 `CLIENT_RANDOM` 开头的全部行（保存为 `keylog.txt`）。
我们用 Wireshark 加载 keylog 解密后，能直接看到出错那条记录在线路上的样子，从而区分
"服务端发出时就是坏的"还是"线路上是好的、设备端读错了"。

> **安全提醒**：keylog 导出的就是会话密钥本身，拿到它可以解密该设备这段时间的全部流量。
> **只在测试设备、debug 固件上开**；排查结束后删除文件、去掉那行调用。

---

## 四、每一步请回传的内容

| 步骤 | 回传 |
|---|---|
| 1 | `[tls-diag]` 行 + 断线前后各 200 行日志 + 运行时长 / 断线次数 |
| 2 | 改后的 `grep MBEDTLS_HARDWARE sdkconfig` 输出 + 运行时长 / 断线次数 + 若断线则 `[tls-diag]` 行 |
| 3 | 运行时长 / 断线次数 + 所有 `tls_write SLOW` 行 + 若断线则 `[tls-diag]` 行 |
| 4 | `capture.pcap` + `keylog.txt` + 对应时间段日志 |

另外无论哪一步，若断线时能附上 `heap_caps_get_free_size(MALLOC_CAP_INTERNAL)` 和
`heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)` 的值会更好，但不是必须。

---

## 五、已排除项（无需再试）

以下方向已在前几轮实测排除，请不要再花时间：

- **内存不足**：全程无 `alloc failed` / `-0x7F00`，内部 RAM 连续块 17KB 对 4.4KB 需求余量充足
- **mbedTLS 缓冲放 PSRAM**（`CONFIG_MBEDTLS_EXTERNAL_MEM_ALLOC`）：改为内部 RAM 后实测仍复现，与本问题无关
- **`IN_CONTENT_LEN` 过小**：实为默认值 16384
- **TLS 1.3 相关**：全程协商为 TLS 1.2

`CONFIG_MBEDTLS_EXTERNAL_MEM_ALLOC` 保持贵司当前设置即可，本轮不需要再动它。
