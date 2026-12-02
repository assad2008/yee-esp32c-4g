#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "cJSON.h"
#include "esp_err.h"
void cloud_diagnostics(cJSON *out);
void cloud_start(void);
int cloud_last_ack(void);
const char *cloud_health(void);
bool cloud_cellular_allowed(void);
esp_err_t cloud_set_cellular_allowed(bool allowed);
cJSON *cloud_config_load(void);
bool cloud_config_valid(const cJSON *cfg);
esp_err_t cloud_config_save(const cJSON *cfg);
void cloud_notify_config(void);
