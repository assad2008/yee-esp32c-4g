#pragma once
#include "cJSON.h"

void scheduler_start(void);
cJSON *scheduler_page(void);
int scheduler_create(const cJSON *body, cJSON **reply);
int scheduler_update(const char *id, const cJSON *body, cJSON **reply);
int scheduler_cancel(const char *id);
