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

int main(void)
{
    printf("test_parse_role\n");        test_parse_role();
    printf("test_parse_role_list\n"); test_parse_role_list();
    printf("test_parse_lang_and_timbre\n"); test_parse_lang_and_timbre();
    if (g_fail) { printf("FAILED\n"); return 1; }
    printf("ALL PASS\n");
    return 0;
}
