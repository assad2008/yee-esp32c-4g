#include "config_store.h"
#include "nvs.h"
#include "nvs_flash.h"
#include <stdlib.h>

esp_err_t gw_config_init(void)
{
    return nvs_flash_init(); // A damaged or newer partition is preserved for recovery.
}

esp_err_t gw_config_read(const char *key, char *value, size_t capacity)
{
    if (!key || !value || capacity == 0)
        return ESP_ERR_INVALID_ARG;
    value[0] = 0;
    nvs_handle_t handle;
    esp_err_t err = nvs_open("gw_config", NVS_READONLY, &handle);
    if (err == ESP_OK) {
        err = nvs_get_str(handle, key, value, &capacity);
        nvs_close(handle);
    }
    if (err != ESP_OK)
        value[0] = 0;
    return err;
}

char *gw_config_read_alloc(const char *key, size_t max_bytes)
{
    nvs_handle_t handle;
    if (!key || !max_bytes || nvs_open("gw_config", NVS_READONLY, &handle) != ESP_OK)
        return NULL;
    size_t length = 0;
    char *value = NULL;
    if (nvs_get_str(handle, key, NULL, &length) == ESP_OK && length > 1 && length <= max_bytes) {
        value = malloc(length);
        if (value && nvs_get_str(handle, key, value, &length) != ESP_OK) {
            free(value);
            value = NULL;
        }
    }
    nvs_close(handle);
    return value;
}
esp_err_t gw_config_write(const char *key, const char *value)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open("gw_config", NVS_READWRITE, &h);
    if (err != ESP_OK)
        return err;
    err = nvs_set_str(h, key, value);
    if (err == ESP_OK)
        err = nvs_commit(h);
    nvs_close(h);
    return err;
}
