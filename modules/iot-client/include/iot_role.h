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
