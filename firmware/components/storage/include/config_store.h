#pragma once
#include "esp_err.h"
#include <stddef.h>
esp_err_t gw_config_init(void);
esp_err_t gw_config_read(const char *key, char *value, size_t capacity);
char *gw_config_read_alloc(const char *key, size_t max_bytes);
esp_err_t gw_config_write(const char *key, const char *value);
