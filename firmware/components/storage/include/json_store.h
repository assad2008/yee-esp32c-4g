#pragma once
#include "cJSON.h"
#include <stdbool.h>

cJSON *gw_json_load(const char *path);
bool gw_json_save(const char *path, const cJSON *root);
