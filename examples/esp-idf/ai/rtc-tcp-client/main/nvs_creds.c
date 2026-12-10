#include "nvs_creds.h"
#include <string.h>
#include "nvs.h"
#include "nvs_flash.h"
#include "esp_log.h"

#define NS "tuyacreds"
static const char *TAG = "creds";

static bool get_str(nvs_handle_t h, const char *k, char *out, size_t cap)
{
    size_t len = cap;
    if (nvs_get_str(h, k, out, &len) != ESP_OK) { out[0] = '\0'; return false; }
    return out[0] != '\0';
}

bool app_creds_load(app_creds_t *out)
{
    memset(out, 0, sizeof(*out));
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READONLY, &h) != ESP_OK) return false;
    bool ok = get_str(h, "ssid",   out->ssid,       sizeof(out->ssid))
           && get_str(h, "devid",  out->devid,      sizeof(out->devid))
           && get_str(h, "secret", out->secret_key, sizeof(out->secret_key))
           && get_str(h, "lkey",   out->local_key,  sizeof(out->local_key));
    get_str(h, "pass", out->password, sizeof(out->password)); /* may be empty (open wifi) */
    nvs_close(h);
    ESP_LOGI(TAG, "load: %s (ssid=%s devid=%s)", ok ? "found" : "none", out->ssid, out->devid);
    return ok;
}

bool app_creds_save(const app_creds_t *in)
{
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READWRITE, &h) != ESP_OK) return false;
    esp_err_t e = ESP_OK;
    e |= nvs_set_str(h, "ssid",   in->ssid);
    e |= nvs_set_str(h, "pass",   in->password);
    e |= nvs_set_str(h, "devid",  in->devid);
    e |= nvs_set_str(h, "secret", in->secret_key);
    e |= nvs_set_str(h, "lkey",   in->local_key);
    if (e == ESP_OK) e |= nvs_commit(h);
    nvs_close(h);
    ESP_LOGI(TAG, "save: %s", e == ESP_OK ? "ok" : "fail");
    return e == ESP_OK;
}

void app_creds_erase(void)
{
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READWRITE, &h) != ESP_OK) return;
    nvs_erase_all(h);
    nvs_commit(h);
    nvs_close(h);
    ESP_LOGW(TAG, "creds erased");
}
