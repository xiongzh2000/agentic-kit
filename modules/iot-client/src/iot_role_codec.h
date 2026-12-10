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
