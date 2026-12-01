#pragma once
#include <stddef.h>
#include <time.h>

int gw_cellular_decode_read(const char *line, unsigned char *out, size_t capacity);
time_t gw_cellular_parse_ntp(const char *line);
