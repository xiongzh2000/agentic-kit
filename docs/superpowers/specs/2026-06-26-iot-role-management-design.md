# 设计：iot-client 角色管理层（`iot_role`）

- **状态**：已批准设计，待写实现计划
- **日期**：2026-06-26
- **作者**：xiong
- **来源**：将 TuyaOpen `apps/tuya.ai/ai_components/ai_agent` 的角色管理后端迁移到 agentic-kit

## 1. 背景与目标

agentic-kit 当前能连接 Tuya AI 平台做语音/文本/图像对话，但没有 **AI 角色（人设）管理**能力。TuyaOpen 在 T5 等自研芯片上通过 `ai_agent_role` 模块实现了完整的角色 CRUD（绑定、模板/自定义列表、语种/音色、创建/编辑/删除、本地缓存），其 UI 层（`app_role_ui.c`）基于 LVGL，不可移植；但**后端逻辑只依赖 ATOP + cJSON**，可移植。

目标：把该后端迁移进 agentic-kit，作为 **可编译期开关** 的能力，让接入设备能管理 AI 角色。

### 非目标

- 不迁移 LVGL UI（agentic-kit 是 headless SDK）。
- 不引入新的网络/加密通道、线程或定时器（复用 iot-client 现有 ATOP/HTTPS）。
- SDK 不负责持久化存储（沿用 DP 层"app 决定存哪/何时存"约定）。

## 2. 决策摘要（来自 brainstorming）

| 决策点 | 结论 |
|--------|------|
| 迁移范围 | **完整 CRUD**（查询 + 变更 + 缓存全套，共 10 个云端 API + 序列化） |
| 开关机制 | **编译期开关** `AK_ENABLE_ROLE_MGMT`（默认 OFF），关闭时不参与编译/链接 |
| 模块归属与命名 | **方案 A**：放入 `iot-client`，命名 `iot_role_*` / `iot_role_info_t` / `IOT_API`，仿照 `iot_dp` |
| 持久化 | app 负责，SDK 仅提供 JSON 序列化（`iot_role_cache_dump_json` / `restore_json`） |

## 3. 架构与文件布局

```
modules/iot-client/
  include/iot_role.h        # 公开 API + 类型（守卫在 #ifdef AK_ENABLE_ROLE_MGMT）
  src/iot_role.c            # 业务逻辑（10 个 API），迁移自 ai_agent_role.c
  src/iot_role_codec.c      # JSON↔struct，迁移自 ai_agent_role_codec.c
  src/iot_role_codec.h      # codec 私有头
  src/atop.c / atop.h       # 新增内部 helper atop_business_post()
  test/iot_role_test.c      # 单元测试（codec 纯函数 + mock ATOP）
```

数据流：

```
app → iot_role_*(client, ...) → atop_business_post(client, api, body)
                                     └→ atop_base_request()  [已有] → 云端
                                ← cJSON result → iot_role_codec 解析 → iot_role_info_t
```

与 TuyaOpen 的关键差异：角色 API 需要设备凭证（devid/key/host/cacert）。TuyaOpen 全局隐式获取；agentic-kit 显式从 `iot_client_t` 取——因此每个 `iot_role_*` 的第一个参数是 `iot_client_t *client`（与 `iot_dp` 一致）。

## 4. 公开 API（`iot_role.h`）

类型沿用 TuyaOpen 结构但改前缀：`iot_role_info_t`、`iot_role_list_t`、`iot_lang_info_t`、`iot_timbre_info_t`、`iot_role_edit_t`，枚举 `IOT_ROLE_BIND_CUSTOM/TEMPLATE/SINGLE`。字段与 `air_role_info_t` 一一对应（role_id / template_id / bind_role_type / role_name / role_desc / role_img_url / use_lang_code / use_lang_name / use_timbre_id / use_timbre_name / speed）。返回 `int`（OPRT_* 错误码）。全部加 `IOT_API`。

```c
/* 查询 */
IOT_API int iot_role_get_bind(iot_client_t *c, iot_role_info_t *out);
IOT_API int iot_role_init_binding(iot_client_t *c, iot_role_info_t *out);
IOT_API int iot_role_template_list(iot_client_t *c, iot_role_list_t *out);
IOT_API int iot_role_custom_page(iot_client_t *c, int page_no, int page_size, iot_role_list_t *out);
IOT_API int iot_role_lang_list(iot_client_t *c, iot_lang_info_t **items, int *count);
IOT_API int iot_role_timbre_list(iot_client_t *c, const char *lang, iot_timbre_info_t **items, int *count);
IOT_API void iot_role_list_free(iot_client_t *c, iot_role_list_t *list);   /* pal->free */

/* 变更 */
IOT_API int iot_role_bind(iot_client_t *c, int bind_type, const char *role_id);
IOT_API int iot_role_create_from_template(iot_client_t *c, const char *tpl_id,
                                          const iot_role_edit_t *edit, bool need_bind,
                                          char *out_id, size_t sz);
IOT_API int iot_role_update(iot_client_t *c, const char *role_id, const iot_role_edit_t *edit);
IOT_API int iot_role_delete(iot_client_t *c, const char *role_id);
IOT_API int iot_role_apply_edit(iot_client_t *c, const iot_role_info_t *cur,
                                const iot_role_edit_t *edit, char *out_id, size_t sz);

/* 本地缓存（持久化交给 app）*/
IOT_API int iot_role_cache_dump_json(const iot_role_info_t *info, char **out_json);
IOT_API int iot_role_cache_restore_json(const char *json, iot_role_info_t *out);
```

### 云端 API 映射（原样保留 API 名）

| `iot_role_*` | 云端 API | body |
|--------------|----------|------|
| get_bind | `thing.ai.agent.role.get-bind-role` | `{"requestLang":"zh"}` |
| init_binding | `thing.ai.agent.role.initialize-agent-role-binding` | `{"requestLang":"zh"}` |
| template_list | `thing.ai.agent.role.role-template.list` | `{"requestLang":"zh"}` |
| custom_page | `thing.ai.agent.role.custom-role.page` | `{"pageNo":N,"pageSize":N,"requestLang":"zh"}` |
| lang_list | `thing.ai.agent.config.languages.list` | `{"requestLang":"zh"}` |
| timbre_list | `thing.ai.timbre.market.page` | `{"pageNo":1,"pageSize":50,[lang],"requestLang":"zh"}` |
| bind | `thing.ai.agent.role.bind-with-role` | `{"bindRoleType":N,"roleId":"..."}` |
| create_from_template | `thing.ai.agent.role.custom-role.create-from-template` | edit body |
| update | `thing.ai.agent.role.custom-role.update` | edit body |
| delete | `thing.ai.agent.role.custom-role.delete` | `{"roleId":"..."}` |

`apply_edit` 是 copy-on-write 组合：当前角色为模板 → `create_from_template(need_bind=true)`；否则 → `update`。无独立云端 API。

## 5. 传输层对接（atop 通用入口）

agentic-kit 已有底层 `atop_base_request(pal, atop_base_request_t*, atop_base_response_t*)`，`atop_base_request_t` 含 `api/version/data(body)/key/devid/host/port/cacert/timestamp`，响应 `atop_base_response_t.result` 为 `cJSON*`。这正是 TuyaOpen `atop_service_comm_post_simple` 的等价物。

新增内部 helper（在 `atop.c`/`atop.h`，**私有**，不进公开 `iot_client.h`）：

```c
int atop_business_post(const pal_t *pal, iot_client_t *c,
                       const char *api, const char *version,
                       const char *body, cJSON **out_result);
```

职责：从 `client` 取凭证填 `atop_base_request_t` → 调 `atop_base_request()` → 把 `response.result` 移交给 `*out_result`（caller 负责 `cJSON_Delete`）。`iot_role.c` 所有云端调用收敛到它，等价替换原 `air_call_role` / `air_call_role_list` 中的 `atop_service_comm_post_simple` 那一行。

## 6. 持久化（缓存）

TuyaOpen 把当前绑定角色 `memcpy` 进 `tal_kv`（KV flash）。agentic-kit 无统一 KV，且 DP 层已确立约定：**SDK 不碰存储，提供 JSON 序列化，app 决定存哪/何时存**。

因此角色缓存改为：
- `iot_role_cache_dump_json(info, &json)` → app 把 json 存进自己的 NVS/文件。
- 开机/无网时 app 读回 → `iot_role_cache_restore_json(json, &info)`。

比原版 `memcpy struct` 更安全：跨版本/跨架构不会因 struct 布局变化而损坏；与 DP 层风格统一。

## 7. 配置开关与构建（编译期）

- **根 `CMakeLists.txt`**：`option(AK_ENABLE_ROLE_MGMT "Enable AI role management" OFF)`；开启时 `target_compile_definitions(... AK_ENABLE_ROLE_MGMT)` 并把 `iot_role.c` / `iot_role_codec.c` 加入 iot-client 源。
- **ESP-IDF** `components/agentic_kit/CMakeLists.txt`：条件加入这两个源 + 定义。
- **源码守卫**：`iot_role.h` 公开声明与 `iot_role.c`/`iot_role_codec.c` 实现整体包在 `#ifdef AK_ENABLE_ROLE_MGMT` 内；关闭时头文件可被包含、无符号、不报错。
- **默认 OFF**：不影响现有固件体积，需要者显式开启。

## 8. 错误处理、内存所有权

**错误处理**：沿用 agentic-kit 现有返回码语义：`OPRT_INVALID_PARM`（空参）、`OPRT_MALLOC_FAILED`（分配失败）、`OPRT_MID_HTTP_GET_RESP_ERROR`（无响应）、`OPRT_COM_ERROR`（解析/业务失败）。`OPRT_OK` 成功。

**内存所有权**：
- 列表类（`template_list` / `custom_page` / `lang_list` / `timbre_list`）：`items` 由 SDK `pal->malloc` 分配，**caller 用 `iot_role_list_free()`（列表）或 `pal->free()`（lang/timbre 裸数组）释放**——文档明确写清。
- 原版用裸 `malloc/free`；迁移后统一走 `pal->malloc/free`，与全仓一致（codec 内部分配也走 pal）。
- codec 构造的请求 body 用 cJSON 分配，调用后即 `cJSON_free`。
- `dump_json` 返回的字符串由 caller `pal->free`。

## 9. 测试

`test/iot_role_test.c`，纳入 ctest（仅 `AK_ENABLE_ROLE_MGMT` 开启时编译）：

1. **codec 纯函数**（无网络）：喂样例 JSON `result` → 校验 `iot_role_info_t` 各字段（驼峰键 `roleId`/`bindRoleType`/`useLangCode`/`useTimbreId` 等映射正确）。
2. **列表解析**：数组 result → items/count，default_bind_type 盖戳逻辑。
3. **`build_edit_body`**：字段为 NULL / `set_speed=false` 时不出现在 body；need_bind 标志。
4. **`apply_edit` copy-on-write 决策**：模板（type=1）→ FORK；自定义（0/2）→ UPDATE。
5. **mock ATOP**：link-time mock `atop_base_request`，验证传入的 api 名 / body 拼装正确（参照现有 `test/mock/atop_mock.py` 套路）。
6. **关闭开关构建**：`AK_ENABLE_ROLE_MGMT=OFF` 时全仓仍编译通过、无未定义符号。

## 10. 迁移规模参考

| 源文件（TuyaOpen） | 行数 | 目标 |
|-------------------|------|------|
| `ai_agent_role.c` | 273 | `iot_role.c` |
| `ai_agent_role_codec.c` | 242 | `iot_role_codec.c` |
| `ai_agent_role_types.h` | 62 | 并入 `iot_role.h` |
| `ai_agent_role.h` + `_codec.h` | 40 + ~30 | `iot_role.h` + `iot_role_codec.h` |

依赖替换：`atop_service_comm_post_simple`→`atop_business_post`；`tal_kv`→app JSON 持久化；`tal_api`/`tuya_cloud_types`→`pal_t`+`log.h`+int 码；`cJSON`→内置（不变）。
