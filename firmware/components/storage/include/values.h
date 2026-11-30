#pragma once
#include "cJSON.h"
#include <stdbool.h>
#include <stdint.h>
const char *strval(const cJSON *o, const char *key);
int numval(const cJSON *o, const char *key);
bool flag(const cJSON *o, const char *key);
void setstr(cJSON *o, const char *k, const char *s);
void setnum(cJSON *o, const char *k, double n);
void setflag(cJSON *o, const char *k, bool v);
void random_hex(char *out, size_t bytes);
void hex_bytes(char *out, const unsigned char *in, size_t bytes);
bool fixed_equal(const char *a, const char *b);
void hash_fields(char out[65], const char **fields, size_t count);
int64_t monotime(void);
int64_t utc_now(void);
const char *boot_id(void);
