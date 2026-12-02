#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#define GW_MAX_PARTS 3
typedef struct {
    bool gsm;
    unsigned count;
    char hex[GW_MAX_PARTS][360];
    unsigned tpdu[GW_MAX_PARTS];
} gw_pdus_t;
typedef struct {
    char sender[96], text[512], carrier_at[21];
    unsigned ref, ref_bits, total, part, dcs;
} gw_deliver_t;
typedef struct {
    int mr, status;
    char delivered_at[21];
} gw_status_t;
bool gw_phone(const char *input, char normalized[18]);
// NULL on success, otherwise a stable API error code.
const char *gw_encode(const char *phone, const char *utf8, uint8_t ref, gw_pdus_t *out);
bool gw_decode(const char *hex, gw_deliver_t *out);
bool gw_status_decode(const char *hex, gw_status_t *out);
