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
