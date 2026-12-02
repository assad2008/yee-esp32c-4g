#pragma once
#include "esp_err.h"
#include "values.h"
#include "storage_capacity.h"
const char *record_capacity(cJSON *status);
const char *record_write_error(void);
// Hold the shared lock over complete read/check/write transactions.
esp_err_t records_init(void);
void records_lock(void);
void records_unlock(void);
bool records_ready(void);
cJSON *record_get(int slot);
int record_find(const char *id);
int record_slots(void);
unsigned record_seq(int slot);
int record_kind(int slot);
unsigned record_bytes(int kind);
bool record_save(int kind, cJSON *row);
bool record_drop(int slot);
enum { GW_IN = 1, GW_OUT = 2, GW_AUDIT = 4, GW_SCHED = 6, GW_RUN = 7 };
