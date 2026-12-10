# iot-client 角色管理层（iot_role）Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 将 TuyaOpen 的 `ai_agent_role` 角色管理后端迁移进 agentic-kit 的 iot-client，作为编译期开关 `AK_ENABLE_ROLE_MGMT`（默认 OFF）的能力。

**Architecture:** 仿照 `iot_dp` 分层。`iot_role.c`（业务，10 个云端 API）调用唯一网络 seam `atop_business_post()`（封装已有 `atop_base_request()`），数据经 `iot_role_codec.c`（JSON↔struct，仅依赖 cJSON）解析。持久化交给应用层（JSON dump/restore）。`iot_role.c` 不直接依赖网络/时间，便于离线单测（mock `atop_business_post`）。

**Tech Stack:** C99、cJSON（内置）、CMake、CTest。错误码用仓内实际名：`OPRT_OK` / `OPRT_INVALID_PARAMETER` / `OPRT_MALLOC_FAILED` / `OPRT_COMMUNICATION_ERROR` / `OPRT_INVALID_RESULT`（注意：spec 草稿用了 TuyaOpen 风格码名 `OPRT_INVALID_PARM` 等，本计划已校正为仓内实际码名）。

---

## 文件结构

| 文件 | 职责 | 动作 |
|------|------|------|
| `modules/iot-client/include/iot_role.h` | 公开类型 + API 声明，整体 `#ifdef AK_ENABLE_ROLE_MGMT` 守卫 | Create |
| `modules/iot-client/src/iot_role_codec.h` | codec 私有声明（仅 cJSON + pal） | Create |
| `modules/iot-client/src/iot_role_codec.c` | JSON↔struct（迁移自 `ai_agent_role_codec.c`，calloc→pal->malloc+memset） | Create |
| `modules/iot-client/src/iot_role.c` | 10 个 API + 缓存序列化（迁移自 `ai_agent_role.c`） | Create |
| `modules/iot-client/src/atop.h` | 新增内部声明 `atop_business_post()` | Modify |
| `modules/iot-client/src/atop.c` | 新增 `atop_business_post()` 实现 | Modify |
| `modules/iot-client/test/iot_role_test.c` | 单测（codec 纯函数 + mock atop 的 API 测试） | Create |
| `CMakeLists.txt` | `option(AK_ENABLE_ROLE_MGMT)` + 条件源 + 测试目标 | Modify |
| `examples/esp-idf/components/agentic_kit/CMakeLists.txt` | 条件加入两个源 + 定义 | Modify |
| `CHANGELOG.md` | 记录新能力 | Modify |

**网络 seam 约定**：`atop_business_post(const pal_t *pal, iot_client_t *c, const char *api, const char *version, const char *body, cJSON **out_result)` —— 成功时 `*out_result` 为 caller 拥有的 cJSON（用 `cJSON_Delete` 释放），失败/无响应时为 NULL。

---

## Task 1: 创建公开头文件 `iot_role.h`

**Files:**
- Create: `modules/iot-client/include/iot_role.h`

- [ ] **Step 1: 写头文件**

```c
#ifndef __IOT_ROLE_H__
#define __IOT_ROLE_H__

#include <stdbool.h>
#include <stddef.h>
#include "iot_client.h"   /* iot_client_t, IOT_API, OPRT_* */

#ifdef AK_ENABLE_ROLE_MGMT

#ifdef __cplusplus
extern "C" {
#endif

#define IOT_ROLE_ID_LEN     40
#define IOT_ROLE_NAME_LEN   64
#define IOT_ROLE_DESC_LEN   160
#define IOT_ROLE_URL_LEN    256
#define IOT_ROLE_LANG_LEN   16
#define IOT_ROLE_LANGNM_LEN 40

typedef enum {
    IOT_ROLE_BIND_CUSTOM   = 0, /* 自定义角色 */
    IOT_ROLE_BIND_TEMPLATE = 1, /* 模板角色(只读) */
    IOT_ROLE_BIND_SINGLE   = 2, /* 单角色场景默认 */
} iot_role_bind_type_e;

typedef struct {
    char   role_id[IOT_ROLE_ID_LEN];
    char   template_id[IOT_ROLE_ID_LEN];
    int    bind_role_type;
    char   role_name[IOT_ROLE_NAME_LEN];
    char   role_desc[IOT_ROLE_DESC_LEN];
    char   role_img_url[IOT_ROLE_URL_LEN];
    char   use_lang_code[IOT_ROLE_LANG_LEN];
    char   use_lang_name[IOT_ROLE_LANGNM_LEN];
    char   use_timbre_id[IOT_ROLE_ID_LEN];
    char   use_timbre_name[IOT_ROLE_NAME_LEN];
    double speed;
} iot_role_info_t;

typedef struct {
    iot_role_info_t *items;   /* SDK 分配(pal->malloc); 用 iot_role_list_free 释放 */
    int              count;
} iot_role_list_t;

typedef struct {
    char lang_code[IOT_ROLE_LANG_LEN];
    char lang_name[IOT_ROLE_LANGNM_LEN];
    bool has_default;
} iot_lang_info_t;

typedef struct {
    char voice_id[IOT_ROLE_ID_LEN];
    char voice_name[IOT_ROLE_NAME_LEN];
    char support_langs[IOT_ROLE_LANGNM_LEN]; /* 逗号拼接的支持语种 */
} iot_timbre_info_t;

/* 编辑意图: 指针为 NULL / set_speed=false 表示该字段不改 */
typedef struct {
    const char *role_name;
    const char *use_lang_code;
    const char *use_timbre_id;
    bool        set_speed;
    double      speed;
} iot_role_edit_t;

/* ---- 查询 ---- */
IOT_API int  iot_role_get_bind(iot_client_t *c, iot_role_info_t *out);
IOT_API int  iot_role_init_binding(iot_client_t *c, iot_role_info_t *out);
IOT_API int  iot_role_template_list(iot_client_t *c, iot_role_list_t *out);
IOT_API int  iot_role_custom_page(iot_client_t *c, int page_no, int page_size, iot_role_list_t *out);
IOT_API int  iot_role_lang_list(iot_client_t *c, iot_lang_info_t **items, int *count);
IOT_API int  iot_role_timbre_list(iot_client_t *c, const char *lang, iot_timbre_info_t **items, int *count);
IOT_API void iot_role_list_free(iot_client_t *c, iot_role_list_t *list);

/* ---- 变更 ---- */
IOT_API int  iot_role_bind(iot_client_t *c, int bind_type, const char *role_id);
IOT_API int  iot_role_create_from_template(iot_client_t *c, const char *tpl_id,
                                           const iot_role_edit_t *edit, bool need_bind,
                                           char *out_id, size_t sz);
IOT_API int  iot_role_update(iot_client_t *c, const char *role_id, const iot_role_edit_t *edit);
IOT_API int  iot_role_delete(iot_client_t *c, const char *role_id);
IOT_API int  iot_role_apply_edit(iot_client_t *c, const iot_role_info_t *cur,
                                 const iot_role_edit_t *edit, char *out_id, size_t sz);

/* ---- 本地缓存(持久化交给 app) ---- */
/* dump: 当前绑定角色 → JSON 串(*out_json 由 caller 用 pal->free 释放) */
IOT_API int  iot_role_cache_dump_json(const iot_role_info_t *info, char **out_json);
/* restore: JSON 串 → 角色结构 */
IOT_API int  iot_role_cache_restore_json(const char *json, iot_role_info_t *out);

#ifdef __cplusplus
}
#endif

#endif /* AK_ENABLE_ROLE_MGMT */
#endif /* __IOT_ROLE_H__ */
```

- [ ] **Step 2: 验证编译可包含**

Run: `printf '#define AK_ENABLE_ROLE_MGMT\n#include "iot_role.h"\nint main(void){return sizeof(iot_role_info_t)>0?0:1;}\n' > /tmp/r.c && cc -I modules/iot-client/include -I modules/iot-client/src -I pal -I common -I third_party/cJSON -fsyntax-only /tmp/r.c`
Expected: 无错误（exit 0）。若报 `iot_client.h` 缺符号，确认 include 路径。

- [ ] **Step 3: Commit**

```bash
git add modules/iot-client/include/iot_role.h
git commit -m "feat(iot-role): add public iot_role.h types and API declarations"
```

---

## Task 2: codec 头文件 + `iot_role_codec_parse_role`（TDD）

**Files:**
- Create: `modules/iot-client/src/iot_role_codec.h`
- Create: `modules/iot-client/src/iot_role_codec.c`
- Create: `modules/iot-client/test/iot_role_test.c`

- [ ] **Step 1: 写 codec 头文件**

```c
#ifndef __IOT_ROLE_CODEC_H__
#define __IOT_ROLE_CODEC_H__

#include "cJSON.h"
#include "pal.h"
#include "iot_role.h"

#ifdef AK_ENABLE_ROLE_MGMT

typedef enum { IOT_ROLE_PLAN_FORK, IOT_ROLE_PLAN_UPDATE } iot_role_plan_e;

/* copy-on-write 决策: 模板(1)→FORK, 其他(0/2)→UPDATE */
iot_role_plan_e iot_role_codec_plan_edit(int cur_bind_type);

/* 解析单个角色对象。成功 0, 失败 -1 */
int iot_role_codec_parse_role(const cJSON *result, iot_role_info_t *out);

/* 解析角色数组(list 接口不带 bindRoleType, 用 default_bind_type 盖戳)。
   成功 0(*items 由 pal->malloc 分配, caller 用 pal->free 释放); 失败 -1 */
int iot_role_codec_parse_role_list(const pal_t *pal, const cJSON *result,
                                   int default_bind_type, iot_role_info_t **items, int *count);

/* 解析语言数组。成功 0(*items 由 pal->malloc 分配); 失败 -1 */
int iot_role_codec_parse_lang_list(const pal_t *pal, const cJSON *result,
                                   iot_lang_info_t **items, int *count);

/* 解析音色数组/分页对象。成功 0(*items 由 pal->malloc 分配); 失败 -1 */
int iot_role_codec_parse_timbre_list(const pal_t *pal, const cJSON *result,
                                     iot_timbre_info_t **items, int *count);

/* 构造 create-from-template / update 请求体(同形, 以 roleId 为主键)。
   返回 cJSON 分配的串(caller 用 cJSON_free 释放), 失败 NULL */
char *iot_role_codec_build_edit_body(const char *role_id, const iot_role_edit_t *edit, bool need_bind);

#endif /* AK_ENABLE_ROLE_MGMT */
#endif /* __IOT_ROLE_CODEC_H__ */
```

- [ ] **Step 2: 写失败测试（test harness + parse_role）**

创建 `modules/iot-client/test/iot_role_test.c`：

```c
/* iot_role_test.c — codec 纯函数 + mock-atop 的 API 单测。
 * 直接编译 iot_role.c + iot_role_codec.c, 不链接 tuya_iot_client,
 * 由本文件提供 atop_business_post 的 mock 实现。*/
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cJSON.h"
#include "pal.h"
#include "iot_role.h"
#include "iot_role_codec.h"

/* --- 最小 pal: codec/iot_role 只用 malloc/free --- */
static void *t_malloc(size_t n) { return malloc(n); }
static void  t_free(void *p)    { free(p); }
static const pal_t g_test_pal = { .malloc = t_malloc, .free = t_free };

static int g_fail = 0;
#define CHECK(cond, msg) do { if (!(cond)) { printf("  FAIL: %s\n", msg); g_fail = 1; } } while (0)

static void test_parse_role(void)
{
    const char *j = "{\"roleId\":\"r1\",\"templateId\":\"t1\",\"bindRoleType\":1,"
                    "\"roleName\":\"小助手\",\"roleDesc\":\"desc\",\"roleImgUrl\":\"http://x\","
                    "\"useLangCode\":\"zh\",\"useLangName\":\"中文\","
                    "\"useTimbreId\":\"v1\",\"useTimbreName\":\"音色\",\"speed\":1.25}";
    cJSON *o = cJSON_Parse(j);
    iot_role_info_t r;
    int rc = iot_role_codec_parse_role(o, &r);
    CHECK(rc == 0, "parse_role rc");
    CHECK(strcmp(r.role_id, "r1") == 0, "role_id");
    CHECK(strcmp(r.template_id, "t1") == 0, "template_id");
    CHECK(r.bind_role_type == 1, "bind_role_type");
    CHECK(strcmp(r.use_lang_code, "zh") == 0, "use_lang_code");
    CHECK(strcmp(r.use_timbre_id, "v1") == 0, "use_timbre_id");
    CHECK(r.speed > 1.24 && r.speed < 1.26, "speed");
    cJSON_Delete(o);
}

int main(void)
{
    printf("test_parse_role\n");        test_parse_role();
    if (g_fail) { printf("FAILED\n"); return 1; }
    printf("ALL PASS\n");
    return 0;
}
```

- [ ] **Step 3: 临时构建跑测试（先确认失败）**

Run: `cc -DAK_ENABLE_ROLE_MGMT -I modules/iot-client/include -I modules/iot-client/src -I pal -I common -I third_party/cJSON modules/iot-client/test/iot_role_test.c modules/iot-client/src/iot_role_codec.c third_party/cJSON/cJSON.c -o /tmp/rt 2>&1 | head`
Expected: 链接/编译失败 —— `iot_role_codec.c` 尚不存在或 `iot_role_codec_parse_role` 未定义。

- [ ] **Step 4: 写 codec 实现（parse_role + 静态助手 + plan_edit）**

创建 `modules/iot-client/src/iot_role_codec.c`：

```c
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "iot_role_codec.h"

iot_role_plan_e iot_role_codec_plan_edit(int cur_bind_type)
{
    return (cur_bind_type == IOT_ROLE_BIND_TEMPLATE) ? IOT_ROLE_PLAN_FORK : IOT_ROLE_PLAN_UPDATE;
}

static void cp_str(char *dst, size_t cap, const cJSON *o, const char *key)
{
    const cJSON *it = cJSON_GetObjectItemCaseSensitive(o, key);
    if (cJSON_IsString(it) && it->valuestring) {
        strncpy(dst, it->valuestring, cap - 1);
        dst[cap - 1] = '\0';
    } else {
        dst[0] = '\0';
    }
}

int iot_role_codec_parse_role(const cJSON *result, iot_role_info_t *out)
{
    if (!result || !out) {
        return -1;
    }
    memset(out, 0, sizeof(*out));
    cp_str(out->role_id, sizeof(out->role_id), result, "roleId");
    cp_str(out->template_id, sizeof(out->template_id), result, "templateId");
    const cJSON *bt = cJSON_GetObjectItemCaseSensitive(result, "bindRoleType");
    out->bind_role_type = cJSON_IsNumber(bt) ? bt->valueint : 0;
    cp_str(out->role_name, sizeof(out->role_name), result, "roleName");
    cp_str(out->role_desc, sizeof(out->role_desc), result, "roleDesc");
    cp_str(out->role_img_url, sizeof(out->role_img_url), result, "roleImgUrl");
    cp_str(out->use_lang_code, sizeof(out->use_lang_code), result, "useLangCode");
    cp_str(out->use_lang_name, sizeof(out->use_lang_name), result, "useLangName");
    cp_str(out->use_timbre_id, sizeof(out->use_timbre_id), result, "useTimbreId");
    cp_str(out->use_timbre_name, sizeof(out->use_timbre_name), result, "useTimbreName");
    const cJSON *sp = cJSON_GetObjectItemCaseSensitive(result, "speed");
    out->speed = cJSON_IsNumber(sp) ? sp->valuedouble : 1.0;
    return 0;
}
```

- [ ] **Step 5: 跑测试确认通过**

Run: `cc -DAK_ENABLE_ROLE_MGMT -I modules/iot-client/include -I modules/iot-client/src -I pal -I common -I third_party/cJSON modules/iot-client/test/iot_role_test.c modules/iot-client/src/iot_role_codec.c third_party/cJSON/cJSON.c -o /tmp/rt && /tmp/rt`
Expected: `ALL PASS`

- [ ] **Step 6: Commit**

```bash
git add modules/iot-client/src/iot_role_codec.h modules/iot-client/src/iot_role_codec.c modules/iot-client/test/iot_role_test.c
git commit -m "feat(iot-role): codec parse_role + plan_edit with tests"
```

---

## Task 3: codec `parse_role_list`（数组 + 分页对象）（TDD）

**Files:**
- Modify: `modules/iot-client/src/iot_role_codec.c`
- Test: `modules/iot-client/test/iot_role_test.c`

- [ ] **Step 1: 加失败测试**

在 `iot_role_test.c` 的 `main` 前加：

```c
static void test_parse_role_list(void)
{
    /* 直接数组(模板列表) */
    const char *arr = "[{\"roleId\":\"a\"},{\"roleId\":\"b\"}]";
    cJSON *o1 = cJSON_Parse(arr);
    iot_role_info_t *items = NULL; int n = 0;
    int rc = iot_role_codec_parse_role_list(&g_test_pal, o1, IOT_ROLE_BIND_TEMPLATE, &items, &n);
    CHECK(rc == 0 && n == 2, "list array count");
    CHECK(items && strcmp(items[0].role_id, "a") == 0, "list[0]");
    CHECK(items && items[1].bind_role_type == IOT_ROLE_BIND_TEMPLATE, "list stamp");
    if (items) t_free(items);
    cJSON_Delete(o1);

    /* 分页对象(自定义列表), 数组在 datas 下 */
    const char *page = "{\"pageNo\":1,\"totalCount\":1,\"datas\":[{\"roleId\":\"c\"}]}";
    cJSON *o2 = cJSON_Parse(page);
    items = NULL; n = 0;
    rc = iot_role_codec_parse_role_list(&g_test_pal, o2, IOT_ROLE_BIND_CUSTOM, &items, &n);
    CHECK(rc == 0 && n == 1, "page count");
    CHECK(items && strcmp(items[0].role_id, "c") == 0, "page[0]");
    if (items) t_free(items);
    cJSON_Delete(o2);
}
```

在 `main` 中加调用：`printf("test_parse_role_list\n"); test_parse_role_list();`

- [ ] **Step 2: 跑测试确认失败**

Run: `cc -DAK_ENABLE_ROLE_MGMT -I modules/iot-client/include -I modules/iot-client/src -I pal -I common -I third_party/cJSON modules/iot-client/test/iot_role_test.c modules/iot-client/src/iot_role_codec.c third_party/cJSON/cJSON.c -o /tmp/rt 2>&1 | head`
Expected: 链接失败 —— `iot_role_codec_parse_role_list` 未定义。

- [ ] **Step 3: 实现 parse_role_list（加到 iot_role_codec.c）**

```c
/* 从 result 取出数组: 直接数组, 或分页对象里的数组字段, 或第一个数组子节点 */
static const cJSON *find_array(const cJSON *result)
{
    if (cJSON_IsArray(result)) {
        return result;
    }
    static const char *keys[] = {"datas", "list", "records", "rows", "content", "data", "items"};
    for (size_t ki = 0; ki < sizeof(keys) / sizeof(keys[0]); ki++) {
        const cJSON *c = cJSON_GetObjectItemCaseSensitive(result, keys[ki]);
        if (cJSON_IsArray(c)) {
            return c;
        }
    }
    const cJSON *c = NULL;
    cJSON_ArrayForEach(c, result) {
        if (cJSON_IsArray(c)) {
            return c;
        }
    }
    return NULL;
}

int iot_role_codec_parse_role_list(const pal_t *pal, const cJSON *result,
                                   int default_bind_type, iot_role_info_t **items, int *count)
{
    if (!pal || !result || !items || !count) {
        return -1;
    }
    *items = NULL;
    *count = 0;
    const cJSON *jarr = find_array(result);
    if (!jarr) {
        return -1;
    }
    int n = cJSON_GetArraySize(jarr);
    if (n <= 0) {
        return 0;
    }
    iot_role_info_t *arr = (iot_role_info_t *)pal->malloc((size_t)n * sizeof(iot_role_info_t));
    if (!arr) {
        return -1;
    }
    memset(arr, 0, (size_t)n * sizeof(iot_role_info_t));
    int idx = 0;
    const cJSON *e = NULL;
    cJSON_ArrayForEach(e, jarr) {
        if (iot_role_codec_parse_role(e, &arr[idx]) == 0) {
            arr[idx].bind_role_type = default_bind_type; /* list 接口不带, 盖戳 */
            idx++;
        }
    }
    *items = arr;
    *count = idx;
    return 0;
}
```

- [ ] **Step 4: 跑测试确认通过**

Run: `cc -DAK_ENABLE_ROLE_MGMT -I modules/iot-client/include -I modules/iot-client/src -I pal -I common -I third_party/cJSON modules/iot-client/test/iot_role_test.c modules/iot-client/src/iot_role_codec.c third_party/cJSON/cJSON.c -o /tmp/rt && /tmp/rt`
Expected: `ALL PASS`

- [ ] **Step 5: Commit**

```bash
git add modules/iot-client/src/iot_role_codec.c modules/iot-client/test/iot_role_test.c
git commit -m "feat(iot-role): codec parse_role_list (array + paginated) with tests"
```

---

## Task 4: codec `parse_lang_list` + `parse_timbre_list`（TDD）

**Files:**
- Modify: `modules/iot-client/src/iot_role_codec.c`
- Test: `modules/iot-client/test/iot_role_test.c`

- [ ] **Step 1: 加失败测试**

在 `iot_role_test.c` 加：

```c
static void test_parse_lang_and_timbre(void)
{
    const char *langs = "[{\"langCode\":\"zh\",\"langName\":\"中文\",\"hasDefault\":true},"
                        "{\"langCode\":\"en\",\"langName\":\"English\"}]";
    cJSON *o1 = cJSON_Parse(langs);
    iot_lang_info_t *li = NULL; int ln = 0;
    int rc = iot_role_codec_parse_lang_list(&g_test_pal, o1, &li, &ln);
    CHECK(rc == 0 && ln == 2, "lang count");
    CHECK(li && strcmp(li[0].lang_code, "zh") == 0 && li[0].has_default, "lang[0]");
    CHECK(li && !li[1].has_default, "lang[1] no default");
    if (li) t_free(li);
    cJSON_Delete(o1);

    const char *tim = "{\"datas\":[{\"voiceId\":\"v1\",\"voiceName\":\"音色1\","
                      "\"supportLangs\":[\"zh\",\"en\"]}]}";
    cJSON *o2 = cJSON_Parse(tim);
    iot_timbre_info_t *ti = NULL; int tn = 0;
    rc = iot_role_codec_parse_timbre_list(&g_test_pal, o2, &ti, &tn);
    CHECK(rc == 0 && tn == 1, "timbre count");
    CHECK(ti && strcmp(ti[0].voice_id, "v1") == 0, "timbre[0] id");
    CHECK(ti && strcmp(ti[0].support_langs, "zh,en") == 0, "timbre supportLangs join");
    if (ti) t_free(ti);
    cJSON_Delete(o2);
}
```

在 `main` 加：`printf("test_parse_lang_and_timbre\n"); test_parse_lang_and_timbre();`

- [ ] **Step 2: 跑测试确认失败**

Run: `cc -DAK_ENABLE_ROLE_MGMT -I modules/iot-client/include -I modules/iot-client/src -I pal -I common -I third_party/cJSON modules/iot-client/test/iot_role_test.c modules/iot-client/src/iot_role_codec.c third_party/cJSON/cJSON.c -o /tmp/rt 2>&1 | head`
Expected: 链接失败 —— 两个函数未定义。

- [ ] **Step 3: 实现两个解析函数（加到 iot_role_codec.c）**

```c
int iot_role_codec_parse_lang_list(const pal_t *pal, const cJSON *result,
                                   iot_lang_info_t **items, int *count)
{
    if (!pal || !result || !items || !count) {
        return -1;
    }
    *items = NULL;
    *count = 0;
    if (!cJSON_IsArray(result)) {
        return -1;
    }
    int n = cJSON_GetArraySize(result);
    if (n <= 0) {
        return 0;
    }
    iot_lang_info_t *arr = (iot_lang_info_t *)pal->malloc((size_t)n * sizeof(iot_lang_info_t));
    if (!arr) {
        return -1;
    }
    memset(arr, 0, (size_t)n * sizeof(iot_lang_info_t));
    int idx = 0;
    const cJSON *e = NULL;
    cJSON_ArrayForEach(e, result) {
        cp_str(arr[idx].lang_code, sizeof(arr[idx].lang_code), e, "langCode");
        cp_str(arr[idx].lang_name, sizeof(arr[idx].lang_name), e, "langName");
        const cJSON *hd = cJSON_GetObjectItemCaseSensitive(e, "hasDefault");
        arr[idx].has_default = cJSON_IsTrue(hd) ? true : false;
        idx++;
    }
    *items = arr;
    *count = idx;
    return 0;
}

int iot_role_codec_parse_timbre_list(const pal_t *pal, const cJSON *result,
                                     iot_timbre_info_t **items, int *count)
{
    if (!pal || !result || !items || !count) {
        return -1;
    }
    *items = NULL;
    *count = 0;
    const cJSON *jarr = find_array(result);
    if (!jarr) {
        return -1;
    }
    int n = cJSON_GetArraySize(jarr);
    if (n <= 0) {
        return 0;
    }
    iot_timbre_info_t *arr = (iot_timbre_info_t *)pal->malloc((size_t)n * sizeof(iot_timbre_info_t));
    if (!arr) {
        return -1;
    }
    memset(arr, 0, (size_t)n * sizeof(iot_timbre_info_t));
    int idx = 0;
    const cJSON *e = NULL;
    cJSON_ArrayForEach(e, jarr) {
        cp_str(arr[idx].voice_id, sizeof(arr[idx].voice_id), e, "voiceId");
        cp_str(arr[idx].voice_name, sizeof(arr[idx].voice_name), e, "voiceName");
        arr[idx].support_langs[0] = '\0';
        const cJSON *sl = cJSON_GetObjectItemCaseSensitive(e, "supportLangs");
        if (cJSON_IsArray(sl)) {
            size_t pos = 0;
            const cJSON *s = NULL;
            cJSON_ArrayForEach(s, sl) {
                if (cJSON_IsString(s) && s->valuestring) {
                    int w = snprintf(arr[idx].support_langs + pos, sizeof(arr[idx].support_langs) - pos,
                                     "%s%s", pos ? "," : "", s->valuestring);
                    if (w > 0) {
                        pos += (size_t)w;
                    }
                    if (pos >= sizeof(arr[idx].support_langs) - 1) {
                        break;
                    }
                }
            }
        }
        if (arr[idx].voice_id[0]) {
            idx++;
        }
    }
    *items = arr;
    *count = idx;
    return 0;
}
```

- [ ] **Step 4: 跑测试确认通过**

Run: `cc -DAK_ENABLE_ROLE_MGMT -I modules/iot-client/include -I modules/iot-client/src -I pal -I common -I third_party/cJSON modules/iot-client/test/iot_role_test.c modules/iot-client/src/iot_role_codec.c third_party/cJSON/cJSON.c -o /tmp/rt && /tmp/rt`
Expected: `ALL PASS`

- [ ] **Step 5: Commit**

```bash
git add modules/iot-client/src/iot_role_codec.c modules/iot-client/test/iot_role_test.c
git commit -m "feat(iot-role): codec parse_lang_list + parse_timbre_list with tests"
```

---

## Task 5: codec `build_edit_body`（TDD）

**Files:**
- Modify: `modules/iot-client/src/iot_role_codec.c`
- Test: `modules/iot-client/test/iot_role_test.c`

- [ ] **Step 1: 加失败测试**

```c
static int body_has(const char *body, const char *needle) { return strstr(body, needle) != NULL; }

static void test_build_edit_body(void)
{
    /* 只改 role_name + speed, lang/timbre 不改; need_bind=true */
    iot_role_edit_t e = { .role_name = "新名字", .use_lang_code = NULL,
                          .use_timbre_id = NULL, .set_speed = true, .speed = 1.5 };
    char *b = iot_role_codec_build_edit_body("r1", &e, true);
    CHECK(b != NULL, "body not null");
    CHECK(b && body_has(b, "\"roleId\":\"r1\""), "has roleId");
    CHECK(b && body_has(b, "\"roleName\":\"新名字\""), "has roleName");
    CHECK(b && body_has(b, "\"speed\":\"1.50\""), "speed is string");
    CHECK(b && body_has(b, "\"needBind\":true"), "has needBind");
    CHECK(b && !body_has(b, "useLangCode"), "no useLangCode when NULL");
    CHECK(b && !body_has(b, "useTimbreId"), "no useTimbreId when NULL");
    if (b) cJSON_free(b);

    /* plan_edit 决策 */
    CHECK(iot_role_codec_plan_edit(IOT_ROLE_BIND_TEMPLATE) == IOT_ROLE_PLAN_FORK, "template→fork");
    CHECK(iot_role_codec_plan_edit(IOT_ROLE_BIND_CUSTOM) == IOT_ROLE_PLAN_UPDATE, "custom→update");
}
```

在 `main` 加：`printf("test_build_edit_body\n"); test_build_edit_body();`

- [ ] **Step 2: 跑测试确认失败**

Run: `cc -DAK_ENABLE_ROLE_MGMT -I modules/iot-client/include -I modules/iot-client/src -I pal -I common -I third_party/cJSON modules/iot-client/test/iot_role_test.c modules/iot-client/src/iot_role_codec.c third_party/cJSON/cJSON.c -o /tmp/rt 2>&1 | head`
Expected: 链接失败 —— `iot_role_codec_build_edit_body` 未定义。

- [ ] **Step 3: 实现 build_edit_body（加到 iot_role_codec.c）**

```c
char *iot_role_codec_build_edit_body(const char *role_id, const iot_role_edit_t *edit, bool need_bind)
{
    if (!role_id) {
        return NULL;
    }
    cJSON *o = cJSON_CreateObject();
    if (!o) {
        return NULL;
    }
    cJSON_AddStringToObject(o, "roleId", role_id);
    if (edit) {
        if (edit->role_name) {
            cJSON_AddStringToObject(o, "roleName", edit->role_name);
        }
        if (edit->use_lang_code) {
            cJSON_AddStringToObject(o, "useLangCode", edit->use_lang_code);
        }
        if (edit->use_timbre_id) {
            cJSON_AddStringToObject(o, "useTimbreId", edit->use_timbre_id);
        }
        if (edit->set_speed) {
            char sp[16];
            snprintf(sp, sizeof(sp), "%.2f", edit->speed); /* speed 在接口里是 String */
            cJSON_AddStringToObject(o, "speed", sp);
        }
    }
    if (need_bind) {
        cJSON_AddBoolToObject(o, "needBind", true);
    }
    char *s = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    return s; /* caller: cJSON_free */
}
```

- [ ] **Step 4: 跑测试确认通过**

Run: `cc -DAK_ENABLE_ROLE_MGMT -I modules/iot-client/include -I modules/iot-client/src -I pal -I common -I third_party/cJSON modules/iot-client/test/iot_role_test.c modules/iot-client/src/iot_role_codec.c third_party/cJSON/cJSON.c -o /tmp/rt && /tmp/rt`
Expected: `ALL PASS`

- [ ] **Step 5: Commit**

```bash
git add modules/iot-client/src/iot_role_codec.c modules/iot-client/test/iot_role_test.c
git commit -m "feat(iot-role): codec build_edit_body with tests"
```

---

## Task 6: 网络 seam `atop_business_post`

**Files:**
- Modify: `modules/iot-client/src/atop.h`
- Modify: `modules/iot-client/src/atop.c`

- [ ] **Step 1: 在 atop.h 加声明**

在 `atop.h` 的 `#endif` 之前加：

```c
#include "cJSON.h"

/**
 * @brief Generic ATOP business-API POST (post-activation).
 *
 * Fills an atop_base_request from the client's credentials (devid/secret_key/
 * cacert; host/port default to IOT_DEFAULT_HOST/PORT) and posts @p body to the
 * named business @p api. On success *out_result is a caller-owned cJSON
 * (free with cJSON_Delete); on failure it is set to NULL.
 *
 * @return OPRT_OK on success; OPRT_INVALID_PARAMETER / OPRT_COMMUNICATION_ERROR otherwise.
 */
int atop_business_post(const pal_t *pal, iot_client_t *c,
                       const char *api, const char *version,
                       const char *body, cJSON **out_result);
```

- [ ] **Step 2: 在 atop.c 实现（参照 atop_ai_token_get 的 atop_base_request 用法）**

在 `atop.c` 文件末尾加：

```c
int atop_business_post(const pal_t *pal, iot_client_t *c,
                       const char *api, const char *version,
                       const char *body, cJSON **out_result)
{
    if (!pal || !c || !api || !body || !out_result) {
        return OPRT_INVALID_PARAMETER;
    }
    *out_result = NULL;
    if (c->devid[0] == '\0' || c->secret_key[0] == '\0') {
        return OPRT_INVALID_PARAMETER;
    }

    uint32_t timestamp = (uint32_t)time(NULL);
    atop_base_request_t req = {
        .devid     = c->devid,
        .key       = c->secret_key,
        .path      = "/d.json",
        .timestamp = timestamp,
        .api       = api,
        .version   = version ? version : "1.0",
        .data      = (void *)body,
        .datalen   = strlen(body),
        .user_data = NULL,
        .host      = NULL,   /* defaults to IOT_DEFAULT_HOST in atop_base */
        .port      = 0,      /* defaults to IOT_DEFAULT_PORT */
        .cacert    = c->cacert,
    };

    atop_base_response_t resp = {0};
    int rt = atop_base_request(pal, &req, &resp);
    if (rt != OPRT_OK) {
        log_error("role atop post '%s' err: %d", api, rt);
        atop_base_response_free(pal, &resp);
        return rt;
    }
    /* 把 result 的所有权移交给 caller, 避免 _free 释放它 */
    *out_result = resp.result;
    resp.result = NULL;
    atop_base_response_free(pal, &resp);
    return OPRT_OK;
}
```

注意：确认 `atop.c` 顶部已包含 `time.h`、`log.h`、`atop_base.h`、`cJSON.h`（`atop_ai_token_get` 已用 `time()` 与 cJSON，通常已包含；缺则补 `#include`）。

- [ ] **Step 3: 验证编译（语法）**

Run: `cc -I modules/iot-client/include -I modules/iot-client/src -I pal -I common -I third_party/cJSON -I third_party/coreHTTP/source/include -fsyntax-only modules/iot-client/src/atop.c 2>&1 | head`
Expected: 无错误（或仅与未变更代码无关的既有告警）。

- [ ] **Step 4: Commit**

```bash
git add modules/iot-client/src/atop.h modules/iot-client/src/atop.c
git commit -m "feat(iot-role): add atop_business_post generic ATOP seam"
```

---

## Task 7: `iot_role.c` 查询 API（TDD，mock atop）

**Files:**
- Create: `modules/iot-client/src/iot_role.c`
- Test: `modules/iot-client/test/iot_role_test.c`

- [ ] **Step 1: 在测试文件加 mock atop + 查询 API 测试**

在 `iot_role_test.c` 顶部（pal 之后）加 mock：

```c
#include "atop.h"   /* atop_business_post 声明 */

/* --- mock atop_business_post: 记录调用, 返回预置 result --- */
static const char *g_last_api;
static char        g_last_body[512];
static cJSON      *g_next_result;   /* 测试预置; mock 移交所有权给被测代码 */
static int         g_next_rc = OPRT_OK;

int atop_business_post(const pal_t *pal, iot_client_t *c, const char *api,
                       const char *version, const char *body, cJSON **out_result)
{
    (void)pal; (void)c; (void)version;
    g_last_api = api;
    g_last_body[0] = '\0';
    if (body) { snprintf(g_last_body, sizeof(g_last_body), "%s", body); }
    if (g_next_rc != OPRT_OK) { *out_result = NULL; return g_next_rc; }
    *out_result = g_next_result;
    g_next_result = NULL;
    return OPRT_OK;
}
```

加测试：

```c
static void test_query_api(void)
{
    iot_client_t c; memset(&c, 0, sizeof(c)); c.pal = &g_test_pal;

    /* get_bind: mock 返回一个角色对象 */
    g_next_result = cJSON_Parse("{\"roleId\":\"rb\",\"bindRoleType\":2}");
    g_next_rc = OPRT_OK;
    iot_role_info_t r;
    int rc = iot_role_get_bind(&c, &r);
    CHECK(rc == OPRT_OK, "get_bind rc");
    CHECK(strcmp(g_last_api, "thing.ai.agent.role.get-bind-role") == 0, "get_bind api");
    CHECK(strcmp(r.role_id, "rb") == 0, "get_bind role_id");

    /* template_list: mock 返回数组 */
    g_next_result = cJSON_Parse("[{\"roleId\":\"t1\"},{\"roleId\":\"t2\"}]");
    iot_role_list_t list;
    rc = iot_role_template_list(&c, &list);
    CHECK(rc == OPRT_OK && list.count == 2, "template_list count");
    CHECK(strcmp(g_last_api, "thing.ai.agent.role.role-template.list") == 0, "template api");
    CHECK(list.items[0].bind_role_type == IOT_ROLE_BIND_TEMPLATE, "template stamp");
    iot_role_list_free(&c, &list);
    CHECK(list.items == NULL && list.count == 0, "list_free clears");

    /* custom_page: 校验 body 带分页参数 */
    g_next_result = cJSON_Parse("{\"datas\":[{\"roleId\":\"c1\"}]}");
    rc = iot_role_custom_page(&c, 2, 10, &list);
    CHECK(rc == OPRT_OK && list.count == 1, "custom_page count");
    CHECK(body_has(g_last_body, "\"pageNo\":2") && body_has(g_last_body, "\"pageSize\":10"), "page body");
    iot_role_list_free(&c, &list);

    /* 通信失败 → 透传错误码 */
    g_next_rc = OPRT_COMMUNICATION_ERROR;
    rc = iot_role_get_bind(&c, &r);
    CHECK(rc == OPRT_COMMUNICATION_ERROR, "get_bind propagates err");
    g_next_rc = OPRT_OK;

    /* 空参 */
    CHECK(iot_role_get_bind(NULL, &r) == OPRT_INVALID_PARAMETER, "null client");
}
```

在 `main` 加：`printf("test_query_api\n"); test_query_api();`

- [ ] **Step 2: 跑测试确认失败**

Run: `cc -DAK_ENABLE_ROLE_MGMT -I modules/iot-client/include -I modules/iot-client/src -I pal -I common -I third_party/cJSON modules/iot-client/test/iot_role_test.c modules/iot-client/src/iot_role_codec.c modules/iot-client/src/iot_role.c third_party/cJSON/cJSON.c common/log.c -o /tmp/rt 2>&1 | head`
Expected: 失败 —— `iot_role.c` 不存在 / 查询 API 未定义。

- [ ] **Step 3: 创建 iot_role.c（查询 API + list_free）**

```c
#include <string.h>
#include <stdio.h>
#include "iot_role.h"

#ifdef AK_ENABLE_ROLE_MGMT

#include "cJSON.h"
#include "log.h"
#include "atop.h"
#include "iot_role_codec.h"

/* 对象类响应 → iot_role_info_t */
static int call_role(iot_client_t *c, const char *api, const char *body, iot_role_info_t *out)
{
    cJSON *res = NULL;
    int rc = atop_business_post(c->pal, c, api, "1.0", body, &res);
    if (rc != OPRT_OK) {
        return rc;
    }
    if (!res) {
        return OPRT_COMMUNICATION_ERROR;
    }
    rc = (iot_role_codec_parse_role(res, out) == 0) ? OPRT_OK : OPRT_INVALID_RESULT;
    cJSON_Delete(res);
    return rc;
}

/* 数组类响应 → iot_role_list_t */
static int call_role_list(iot_client_t *c, const char *api, const char *body,
                          int default_bind_type, iot_role_list_t *out)
{
    out->items = NULL;
    out->count = 0;
    cJSON *res = NULL;
    int rc = atop_business_post(c->pal, c, api, "1.0", body, &res);
    if (rc != OPRT_OK) {
        return rc;
    }
    if (!res) {
        return OPRT_COMMUNICATION_ERROR;
    }
    rc = (iot_role_codec_parse_role_list(c->pal, res, default_bind_type, &out->items, &out->count) == 0)
             ? OPRT_OK : OPRT_INVALID_RESULT;
    cJSON_Delete(res);
    return rc;
}

int iot_role_get_bind(iot_client_t *c, iot_role_info_t *out)
{
    if (!c || !out) {
        return OPRT_INVALID_PARAMETER;
    }
    return call_role(c, "thing.ai.agent.role.get-bind-role", "{\"requestLang\":\"zh\"}", out);
}

int iot_role_init_binding(iot_client_t *c, iot_role_info_t *out)
{
    if (!c || !out) {
        return OPRT_INVALID_PARAMETER;
    }
    return call_role(c, "thing.ai.agent.role.initialize-agent-role-binding", "{\"requestLang\":\"zh\"}", out);
}

int iot_role_template_list(iot_client_t *c, iot_role_list_t *out)
{
    if (!c || !out) {
        return OPRT_INVALID_PARAMETER;
    }
    return call_role_list(c, "thing.ai.agent.role.role-template.list", "{\"requestLang\":\"zh\"}",
                          IOT_ROLE_BIND_TEMPLATE, out);
}

int iot_role_custom_page(iot_client_t *c, int page_no, int page_size, iot_role_list_t *out)
{
    if (!c || !out) {
        return OPRT_INVALID_PARAMETER;
    }
    char body[64];
    snprintf(body, sizeof(body), "{\"pageNo\":%d,\"pageSize\":%d,\"requestLang\":\"zh\"}", page_no, page_size);
    return call_role_list(c, "thing.ai.agent.role.custom-role.page", body, IOT_ROLE_BIND_CUSTOM, out);
}

int iot_role_lang_list(iot_client_t *c, iot_lang_info_t **items, int *count)
{
    if (!c || !items || !count) {
        return OPRT_INVALID_PARAMETER;
    }
    *items = NULL;
    *count = 0;
    cJSON *res = NULL;
    int rc = atop_business_post(c->pal, c, "thing.ai.agent.config.languages.list", "1.0",
                                "{\"requestLang\":\"zh\"}", &res);
    if (rc != OPRT_OK) {
        return rc;
    }
    if (!res) {
        return OPRT_COMMUNICATION_ERROR;
    }
    rc = (iot_role_codec_parse_lang_list(c->pal, res, items, count) == 0) ? OPRT_OK : OPRT_INVALID_RESULT;
    cJSON_Delete(res);
    return rc;
}

int iot_role_timbre_list(iot_client_t *c, const char *lang, iot_timbre_info_t **items, int *count)
{
    if (!c || !items || !count) {
        return OPRT_INVALID_PARAMETER;
    }
    *items = NULL;
    *count = 0;
    char body[96];
    if (lang && lang[0]) {
        snprintf(body, sizeof(body), "{\"pageNo\":1,\"pageSize\":50,\"lang\":\"%s\",\"requestLang\":\"zh\"}", lang);
    } else {
        snprintf(body, sizeof(body), "{\"pageNo\":1,\"pageSize\":50,\"requestLang\":\"zh\"}");
    }
    cJSON *res = NULL;
    int rc = atop_business_post(c->pal, c, "thing.ai.timbre.market.page", "1.0", body, &res);
    if (rc != OPRT_OK) {
        return rc;
    }
    if (!res) {
        return OPRT_COMMUNICATION_ERROR;
    }
    rc = (iot_role_codec_parse_timbre_list(c->pal, res, items, count) == 0) ? OPRT_OK : OPRT_INVALID_RESULT;
    cJSON_Delete(res);
    return rc;
}

void iot_role_list_free(iot_client_t *c, iot_role_list_t *list)
{
    if (c && list && list->items) {
        c->pal->free(list->items);
        list->items = NULL;
        list->count = 0;
    }
}

#endif /* AK_ENABLE_ROLE_MGMT */
```

- [ ] **Step 4: 跑测试确认通过**

Run: `cc -DAK_ENABLE_ROLE_MGMT -I modules/iot-client/include -I modules/iot-client/src -I pal -I common -I third_party/cJSON modules/iot-client/test/iot_role_test.c modules/iot-client/src/iot_role_codec.c modules/iot-client/src/iot_role.c third_party/cJSON/cJSON.c common/log.c -o /tmp/rt && /tmp/rt`
Expected: `ALL PASS`

- [ ] **Step 5: Commit**

```bash
git add modules/iot-client/src/iot_role.c modules/iot-client/test/iot_role_test.c
git commit -m "feat(iot-role): query APIs (get_bind/lists/timbre) with mock-atop tests"
```

---

## Task 8: `iot_role.c` 变更 API（TDD，mock atop）

**Files:**
- Modify: `modules/iot-client/src/iot_role.c`
- Test: `modules/iot-client/test/iot_role_test.c`

- [ ] **Step 1: 加失败测试**

```c
static void test_mutate_api(void)
{
    iot_client_t c; memset(&c, 0, sizeof(c)); c.pal = &g_test_pal;

    /* bind */
    g_next_result = cJSON_Parse("{\"ok\":true}");
    int rc = iot_role_bind(&c, IOT_ROLE_BIND_TEMPLATE, "r1");
    CHECK(rc == OPRT_OK, "bind rc");
    CHECK(strcmp(g_last_api, "thing.ai.agent.role.bind-with-role") == 0, "bind api");
    CHECK(body_has(g_last_body, "\"roleId\":\"r1\"") && body_has(g_last_body, "\"bindRoleType\":1"), "bind body");

    /* create_from_template: result 是字符串 roleId */
    g_next_result = cJSON_CreateString("newid");
    char out_id[IOT_ROLE_ID_LEN] = {0};
    iot_role_edit_t e = { .role_name = "x" };
    rc = iot_role_create_from_template(&c, "tpl1", &e, true, out_id, sizeof(out_id));
    CHECK(rc == OPRT_OK, "create rc");
    CHECK(strcmp(g_last_api, "thing.ai.agent.role.custom-role.create-from-template") == 0, "create api");
    CHECK(strcmp(out_id, "newid") == 0, "create out_id");

    /* update */
    g_next_result = cJSON_Parse("{\"ok\":true}");
    rc = iot_role_update(&c, "r1", &e);
    CHECK(rc == OPRT_OK && strcmp(g_last_api, "thing.ai.agent.role.custom-role.update") == 0, "update api");

    /* delete */
    g_next_result = cJSON_Parse("{\"ok\":true}");
    rc = iot_role_delete(&c, "r1");
    CHECK(rc == OPRT_OK && strcmp(g_last_api, "thing.ai.agent.role.custom-role.delete") == 0, "delete api");

    /* apply_edit: 模板 → fork(create-from-template) */
    g_next_result = cJSON_CreateString("forkid");
    iot_role_info_t cur; memset(&cur, 0, sizeof(cur));
    strcpy(cur.role_id, "tpl1"); cur.bind_role_type = IOT_ROLE_BIND_TEMPLATE;
    rc = iot_role_apply_edit(&c, &cur, &e, out_id, sizeof(out_id));
    CHECK(rc == OPRT_OK && strcmp(g_last_api, "thing.ai.agent.role.custom-role.create-from-template") == 0, "apply fork");
    CHECK(strcmp(out_id, "forkid") == 0, "apply fork out_id");

    /* apply_edit: 自定义 → update, out_id 回原 id */
    g_next_result = cJSON_Parse("{\"ok\":true}");
    memset(&cur, 0, sizeof(cur)); strcpy(cur.role_id, "cust1"); cur.bind_role_type = IOT_ROLE_BIND_CUSTOM;
    rc = iot_role_apply_edit(&c, &cur, &e, out_id, sizeof(out_id));
    CHECK(rc == OPRT_OK && strcmp(g_last_api, "thing.ai.agent.role.custom-role.update") == 0, "apply update");
    CHECK(strcmp(out_id, "cust1") == 0, "apply update out_id");
}
```

在 `main` 加：`printf("test_mutate_api\n"); test_mutate_api();`

- [ ] **Step 2: 跑测试确认失败**

Run: `cc -DAK_ENABLE_ROLE_MGMT -I modules/iot-client/include -I modules/iot-client/src -I pal -I common -I third_party/cJSON modules/iot-client/test/iot_role_test.c modules/iot-client/src/iot_role_codec.c modules/iot-client/src/iot_role.c third_party/cJSON/cJSON.c common/log.c -o /tmp/rt 2>&1 | head`
Expected: 失败 —— 变更 API 未定义。

- [ ] **Step 3: 实现变更 API（加到 iot_role.c，`#endif` 之前）**

```c
int iot_role_bind(iot_client_t *c, int bind_type, const char *role_id)
{
    if (!c || !role_id) {
        return OPRT_INVALID_PARAMETER;
    }
    char body[96];
    snprintf(body, sizeof(body), "{\"bindRoleType\":%d,\"roleId\":\"%s\"}", bind_type, role_id);
    cJSON *res = NULL;
    int rc = atop_business_post(c->pal, c, "thing.ai.agent.role.bind-with-role", "1.0", body, &res);
    if (res) {
        cJSON_Delete(res);
    }
    if (rc != OPRT_OK) {
        return rc;
    }
    return res ? OPRT_OK : OPRT_COMMUNICATION_ERROR;
}

int iot_role_create_from_template(iot_client_t *c, const char *tpl_id,
                                  const iot_role_edit_t *edit, bool need_bind,
                                  char *out_id, size_t sz)
{
    if (!c || !tpl_id) {
        return OPRT_INVALID_PARAMETER;
    }
    char *body = iot_role_codec_build_edit_body(tpl_id, edit, need_bind);
    if (!body) {
        return OPRT_MALLOC_FAILED;
    }
    cJSON *res = NULL;
    int rc = atop_business_post(c->pal, c, "thing.ai.agent.role.custom-role.create-from-template",
                                "1.0", body, &res);
    cJSON_free(body);
    if (rc != OPRT_OK) {
        return rc;
    }
    if (!res) {
        return OPRT_COMMUNICATION_ERROR;
    }
    if (out_id && sz && cJSON_IsString(res) && res->valuestring) {
        strncpy(out_id, res->valuestring, sz - 1);
        out_id[sz - 1] = '\0';
    }
    cJSON_Delete(res);
    return OPRT_OK;
}

int iot_role_update(iot_client_t *c, const char *role_id, const iot_role_edit_t *edit)
{
    if (!c || !role_id) {
        return OPRT_INVALID_PARAMETER;
    }
    char *body = iot_role_codec_build_edit_body(role_id, edit, false);
    if (!body) {
        return OPRT_MALLOC_FAILED;
    }
    cJSON *res = NULL;
    int rc = atop_business_post(c->pal, c, "thing.ai.agent.role.custom-role.update", "1.0", body, &res);
    cJSON_free(body);
    if (res) {
        cJSON_Delete(res);
    }
    if (rc != OPRT_OK) {
        return rc;
    }
    return res ? OPRT_OK : OPRT_COMMUNICATION_ERROR;
}

int iot_role_delete(iot_client_t *c, const char *role_id)
{
    if (!c || !role_id) {
        return OPRT_INVALID_PARAMETER;
    }
    char body[64];
    snprintf(body, sizeof(body), "{\"roleId\":\"%s\"}", role_id);
    cJSON *res = NULL;
    int rc = atop_business_post(c->pal, c, "thing.ai.agent.role.custom-role.delete", "1.0", body, &res);
    if (res) {
        cJSON_Delete(res);
    }
    if (rc != OPRT_OK) {
        return rc;
    }
    return res ? OPRT_OK : OPRT_COMMUNICATION_ERROR;
}

int iot_role_apply_edit(iot_client_t *c, const iot_role_info_t *cur,
                        const iot_role_edit_t *edit, char *out_id, size_t sz)
{
    if (!c || !cur) {
        return OPRT_INVALID_PARAMETER;
    }
    if (iot_role_codec_plan_edit(cur->bind_role_type) == IOT_ROLE_PLAN_FORK) {
        return iot_role_create_from_template(c, cur->role_id, edit, true, out_id, sz);
    }
    int rc = iot_role_update(c, cur->role_id, edit);
    if (rc == OPRT_OK && out_id && sz) {
        strncpy(out_id, cur->role_id, sz - 1);
        out_id[sz - 1] = '\0';
    }
    return rc;
}
```

- [ ] **Step 4: 跑测试确认通过**

Run: `cc -DAK_ENABLE_ROLE_MGMT -I modules/iot-client/include -I modules/iot-client/src -I pal -I common -I third_party/cJSON modules/iot-client/test/iot_role_test.c modules/iot-client/src/iot_role_codec.c modules/iot-client/src/iot_role.c third_party/cJSON/cJSON.c common/log.c -o /tmp/rt && /tmp/rt`
Expected: `ALL PASS`

- [ ] **Step 5: Commit**

```bash
git add modules/iot-client/src/iot_role.c modules/iot-client/test/iot_role_test.c
git commit -m "feat(iot-role): mutation APIs (bind/create/update/delete/apply_edit) with tests"
```

---

## Task 9: `iot_role.c` 缓存序列化（TDD）

**Files:**
- Modify: `modules/iot-client/src/iot_role.c`
- Test: `modules/iot-client/test/iot_role_test.c`

- [ ] **Step 1: 加失败测试**

```c
static void test_cache_json(void)
{
    iot_role_info_t in; memset(&in, 0, sizeof(in));
    strcpy(in.role_id, "rc"); strcpy(in.role_name, "缓存角色");
    in.bind_role_type = 2; in.speed = 1.5; strcpy(in.use_lang_code, "zh");

    char *json = NULL;
    int rc = iot_role_cache_dump_json(&in, &json);
    CHECK(rc == OPRT_OK && json != NULL, "dump rc");

    iot_role_info_t out; memset(&out, 0, sizeof(out));
    rc = iot_role_cache_restore_json(json, &out);
    CHECK(rc == OPRT_OK, "restore rc");
    CHECK(strcmp(out.role_id, "rc") == 0, "restore role_id");
    CHECK(strcmp(out.role_name, "缓存角色") == 0, "restore role_name");
    CHECK(out.bind_role_type == 2, "restore bind_type");
    CHECK(out.speed > 1.49 && out.speed < 1.51, "restore speed");
    CHECK(strcmp(out.use_lang_code, "zh") == 0, "restore lang");
    if (json) free(json);   /* dump 用 cJSON 分配; 见实现说明 */

    /* 损坏输入 */
    rc = iot_role_cache_restore_json("not json", &out);
    CHECK(rc != OPRT_OK, "restore bad json fails");
}
```

在 `main` 加：`printf("test_cache_json\n"); test_cache_json();`

> 说明：`dump_json` 用 `cJSON_PrintUnformatted` 分配，文档约定 caller 用 `pal->free` 释放。cJSON 默认分配器即 libc `malloc`，测试里用 `free()` 释放等价、安全。

- [ ] **Step 2: 跑测试确认失败**

Run: `cc -DAK_ENABLE_ROLE_MGMT -I modules/iot-client/include -I modules/iot-client/src -I pal -I common -I third_party/cJSON modules/iot-client/test/iot_role_test.c modules/iot-client/src/iot_role_codec.c modules/iot-client/src/iot_role.c third_party/cJSON/cJSON.c common/log.c -o /tmp/rt 2>&1 | head`
Expected: 失败 —— 缓存函数未定义。

- [ ] **Step 3: 实现缓存序列化（加到 iot_role.c，`#endif` 之前）**

```c
int iot_role_cache_dump_json(const iot_role_info_t *info, char **out_json)
{
    if (!info || !out_json) {
        return OPRT_INVALID_PARAMETER;
    }
    *out_json = NULL;
    cJSON *o = cJSON_CreateObject();
    if (!o) {
        return OPRT_MALLOC_FAILED;
    }
    cJSON_AddStringToObject(o, "roleId", info->role_id);
    cJSON_AddStringToObject(o, "templateId", info->template_id);
    cJSON_AddNumberToObject(o, "bindRoleType", info->bind_role_type);
    cJSON_AddStringToObject(o, "roleName", info->role_name);
    cJSON_AddStringToObject(o, "roleDesc", info->role_desc);
    cJSON_AddStringToObject(o, "roleImgUrl", info->role_img_url);
    cJSON_AddStringToObject(o, "useLangCode", info->use_lang_code);
    cJSON_AddStringToObject(o, "useLangName", info->use_lang_name);
    cJSON_AddStringToObject(o, "useTimbreId", info->use_timbre_id);
    cJSON_AddStringToObject(o, "useTimbreName", info->use_timbre_name);
    cJSON_AddNumberToObject(o, "speed", info->speed);
    char *s = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    if (!s) {
        return OPRT_MALLOC_FAILED;
    }
    *out_json = s; /* caller frees (pal->free) */
    return OPRT_OK;
}

int iot_role_cache_restore_json(const char *json, iot_role_info_t *out)
{
    if (!json || !out) {
        return OPRT_INVALID_PARAMETER;
    }
    cJSON *o = cJSON_Parse(json);
    if (!o) {
        return OPRT_INVALID_RESULT;
    }
    int rc = (iot_role_codec_parse_role(o, out) == 0) ? OPRT_OK : OPRT_INVALID_RESULT;
    cJSON_Delete(o);
    return rc;
}
```

- [ ] **Step 4: 跑测试确认通过**

Run: `cc -DAK_ENABLE_ROLE_MGMT -I modules/iot-client/include -I modules/iot-client/src -I pal -I common -I third_party/cJSON modules/iot-client/test/iot_role_test.c modules/iot-client/src/iot_role_codec.c modules/iot-client/src/iot_role.c third_party/cJSON/cJSON.c common/log.c -o /tmp/rt && /tmp/rt`
Expected: `ALL PASS`

- [ ] **Step 5: Commit**

```bash
git add modules/iot-client/src/iot_role.c modules/iot-client/test/iot_role_test.c
git commit -m "feat(iot-role): role cache JSON dump/restore with tests"
```

---

## Task 10: CMake 接线（option + 条件源 + 测试目标）

**Files:**
- Modify: `CMakeLists.txt`

- [ ] **Step 1: 加 option（在现有 option 块后）**

在 `option(AGENTIC_KIT_BUILD_EXAMPLES ...)` 之后加：

```cmake
option(AK_ENABLE_ROLE_MGMT "Enable AI role management layer (iot_role)" OFF)
```

- [ ] **Step 2: 条件把源加入 iot-client + 定义宏**

在 `add_library(tuya_iot_client STATIC ${IOT_CLIENT_SOURCES})` **之后**、`target_include_directories(tuya_iot_client ...)` 之前加：

```cmake
if(AK_ENABLE_ROLE_MGMT)
    target_sources(tuya_iot_client PRIVATE
        "${IOT_CLIENT_DIR}/src/iot_role.c"
        "${IOT_CLIENT_DIR}/src/iot_role_codec.c"
    )
    target_compile_definitions(tuya_iot_client PUBLIC AK_ENABLE_ROLE_MGMT)
endif()
```

- [ ] **Step 3: 加测试目标（在 `agentic_kit_add_iot_test(iot_dp_test ...)` 之后）**

注意：`iot_role_test` 自带 mock `atop_business_post`，故 **不** 用 `agentic_kit_add_iot_test`（那会链接 `tuya_iot_client` 导致符号冲突），而是独立编译被测源：

```cmake
    if(AK_ENABLE_ROLE_MGMT)
        add_executable(iot_role_test
            "${IOT_CLIENT_DIR}/src/iot_role.c"
            "${IOT_CLIENT_DIR}/src/iot_role_codec.c"
            "${IOT_CLIENT_TESTS_DIR}/iot_role_test.c"
        )
        target_include_directories(iot_role_test PRIVATE
            "${IOT_CLIENT_DIR}/include"
            "${IOT_CLIENT_DIR}/src"
            "${cjson_source_dir}"
            "${PAL_DIR}"
            "${COMMON_DIR}"
        )
        target_compile_definitions(iot_role_test PRIVATE AK_ENABLE_ROLE_MGMT)
        target_link_libraries(iot_role_test PRIVATE
            ${AGENTIC_KIT_CJSON_TARGET}
            agentic_kit_common
        )
        add_test(NAME iot_role_test COMMAND iot_role_test)
    endif()
```

- [ ] **Step 4: 验证 OFF（默认）构建通过、不含角色符号**

Run:
```bash
rm -rf build && cmake -S . -B build >/dev/null && cmake --build build 2>&1 | tail -5
nm build/modules/iot-client/libtuya_iot_client.a 2>/dev/null | grep -c iot_role_get_bind || true
```
Expected: 构建成功；grep 计数为 `0`（默认 OFF 不含角色符号）。

- [ ] **Step 5: 验证 ON 构建 + 测试通过**

Run:
```bash
rm -rf build && cmake -S . -B build -DAK_ENABLE_ROLE_MGMT=ON >/dev/null && cmake --build build 2>&1 | tail -5
cd build && ctest -R iot_role_test --output-on-failure; cd ..
```
Expected: 构建成功；`iot_role_test` PASS（`100% tests passed`）。

- [ ] **Step 6: Commit**

```bash
git add CMakeLists.txt
git commit -m "build(iot-role): add AK_ENABLE_ROLE_MGMT option, sources, and ctest target"
```

---

## Task 11: ESP-IDF 组件接线

**Files:**
- Modify: `examples/esp-idf/components/agentic_kit/CMakeLists.txt`

- [ ] **Step 1: 查看现有 AK_SRCS 与定义块**

Run: `grep -nE "AK_SRCS|iot_dp.c|target_compile_definitions|CONFIG_AK_|AK_ENABLE" examples/esp-idf/components/agentic_kit/CMakeLists.txt`
Expected: 看到 `AK_SRCS` 含 `iot_dp.c` 一行、以及 `target_compile_definitions(${COMPONENT_LIB} PRIVATE ...)` 块。

- [ ] **Step 2: 条件加入两个源 + 定义**

在 `idf_component_register(...)` 之后（`AK_SRCS` 定义之后、注册之前的位置取决于现有结构；若 `AK_SRCS` 是普通变量，在其 append 处加），加入：

```cmake
if(AK_ENABLE_ROLE_MGMT)
    target_sources(${COMPONENT_LIB} PRIVATE
        ${AK_DIR}/modules/iot-client/src/iot_role.c
        ${AK_DIR}/modules/iot-client/src/iot_role_codec.c
    )
    target_compile_definitions(${COMPONENT_LIB} PRIVATE AK_ENABLE_ROLE_MGMT)
endif()
```

> 说明：ESP-IDF 工程里 `AK_ENABLE_ROLE_MGMT` 可由顶层工程 `set(AK_ENABLE_ROLE_MGMT ON)` 或 sdkconfig 映射开启。默认未定义即 OFF，行为与现状一致。

- [ ] **Step 3: 验证（语法/CMake 解析）**

Run: `grep -n "AK_ENABLE_ROLE_MGMT\|iot_role" examples/esp-idf/components/agentic_kit/CMakeLists.txt`
Expected: 出现新加的条件块。（完整 ESP-IDF 构建需 idf.py 环境，不在本步强制；确保 CMake 语法正确即可。）

- [ ] **Step 4: Commit**

```bash
git add examples/esp-idf/components/agentic_kit/CMakeLists.txt
git commit -m "build(iot-role): wire iot_role sources into ESP-IDF component (gated)"
```

---

## Task 12: 文档（CHANGELOG）

**Files:**
- Modify: `CHANGELOG.md`

- [ ] **Step 1: 在 `## [Unreleased]`（无则新建于顶部 `## [0.2.0]` 之上）的 `### Added` 加条目**

```markdown
## [Unreleased]

### Added

- **IoT Client — AI role management layer** (`modules/iot-client/include/iot_role.h`),
  gated behind the `AK_ENABLE_ROLE_MGMT` compile-time option (default OFF). Migrated
  from TuyaOpen's `ai_agent_role` backend; runs over the existing ATOP/HTTPS transport
  via the internal `atop_business_post()` seam — no new crypto path, threads, or timers.
  - Query: bound role, init-binding, template list, paginated custom list, language list,
    timbre (voice) list.
  - Mutate: bind, create-from-template, update, delete, and copy-on-write `apply_edit`.
  - Local cache via app-owned JSON (`iot_role_cache_dump_json` / `iot_role_cache_restore_json`),
    consistent with the DP layer's persistence convention. No LVGL UI is migrated.
```

- [ ] **Step 2: 验证渲染（无语法破坏）**

Run: `head -40 CHANGELOG.md`
Expected: 新条目位于 Added 下，Markdown 结构正常。

- [ ] **Step 3: Commit**

```bash
git add CHANGELOG.md
git commit -m "docs(iot-role): document AI role management layer in CHANGELOG"
```

---

## Task 13: 全量回归 + 收尾

- [ ] **Step 1: 默认（OFF）全量测试**

Run: `rm -rf build && cmake -S . -B build >/dev/null && cmake --build build >/dev/null && cd build && ctest --output-on-failure; cd ..`
Expected: 全部既有测试 PASS，无 `iot_role_test`（因 OFF）。

- [ ] **Step 2: 开关（ON）全量测试**

Run: `rm -rf build && cmake -S . -B build -DAK_ENABLE_ROLE_MGMT=ON >/dev/null && cmake --build build >/dev/null && cd build && ctest --output-on-failure; cd ..`
Expected: 全部测试 PASS，含 `iot_role_test`。

- [ ] **Step 3: 确认无内存泄漏路径（人工核对）**

核对清单：
- 每个返回列表的 API，调用方文档已写明 `iot_role_list_free`（角色列表）/ `pal->free`（lang/timbre 裸数组）。
- `create_from_template`/`update` 的 body 在 `atop_business_post` 后立即 `cJSON_free`。
- 所有 `atop_business_post` 的 `*out_result` 在解析后 `cJSON_Delete`。

- [ ] **Step 4: 最终确认提交历史整洁**

Run: `git log --oneline master..HEAD`
Expected: 一串语义清晰的 `feat/build/docs(iot-role): ...` 提交。

---

## Self-Review 记录

- **Spec 覆盖**：§4 全部 10 个 API + 缓存 → Task 7/8/9；§5 atop_business_post → Task 6；§6 持久化 JSON → Task 9；§7 编译期开关 → Task 10/11；§8 错误码/内存 → 贯穿各 Task（错误码名已校正为仓内实际名）；§9 测试 6 项 → Task 2-5（codec）+ 7/8（API mock）+ 10（开关 ON/OFF 构建）。
- **占位符**：无 TBD/TODO；每个代码步均含完整代码。
- **类型一致性**：`iot_role_codec_*` 签名在 Task 2 头文件定义，Task 3/4/5/7 调用一致；`atop_business_post` 签名 Task 6 定义、Task 7/8 mock 与调用一致；错误码统一 `OPRT_*`（仓内实际名）。
- **已知偏差**：spec 用 TuyaOpen 风格错误码名（`OPRT_INVALID_PARM` 等），计划改用仓内实际名（`OPRT_INVALID_PARAMETER` 等）——已在标题与 Self-Review 标注。
