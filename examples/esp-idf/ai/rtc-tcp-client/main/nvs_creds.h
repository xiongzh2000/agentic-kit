#pragma once
#include <stdbool.h>

/* Persisted provisioning result. All strings NUL-terminated. */
typedef struct {
    char ssid[65];
    char password[65];
    char devid[32];
    char secret_key[32];
    char local_key[32];
} app_creds_t;

/* Load saved creds. Returns true if a complete set was found. */
bool app_creds_load(app_creds_t *out);
/* Save creds (overwrites). Returns true on success. */
bool app_creds_save(const app_creds_t *in);
/* Erase all saved creds (for re-provisioning). */
void app_creds_erase(void);
