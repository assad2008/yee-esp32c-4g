#pragma once
#include <stdint.h>
#include "cJSON.h"
void cloud_diagnostics(cJSON *out);
void cloud_start(void);
int cloud_last_ack(void);
const char *cloud_health(void);
