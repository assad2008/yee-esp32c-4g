#pragma once
#include "cJSON.h"

cJSON *library_page(void);
int library_create(const char *kind, const cJSON *body, cJSON **reply);
int library_update(const char *kind, const char *id, const cJSON *body, cJSON **reply);
int library_delete(const char *kind, const char *id);
int library_import(const cJSON *data);
void library_touch(const char *phone);
