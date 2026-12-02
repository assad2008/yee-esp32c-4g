#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    GW_AT_LINE, GW_AT_OK, GW_AT_ERROR, GW_AT_PROMPT, GW_AT_REFERENCE,
    GW_AT_STORED_NOTICE, GW_AT_DIRECT_HEADER, GW_AT_DIRECT_PDU,
    GW_AT_REPORT_HEADER, GW_AT_REPORT_PDU, GW_AT_INVALID_PDU, GW_AT_OVERFLOW,
    GW_AT_CELLULAR_URC
} gw_at_kind_t;

typedef enum {
    GW_SIM_UNKNOWN, GW_SIM_READY, GW_SIM_PIN_REQUIRED, GW_SIM_PUK_REQUIRED
} gw_sim_state_t;

// The callback consumes a borrowed, NUL-terminated line before it returns.
typedef void (*gw_at_listener_t)(gw_at_kind_t kind, const char *line, void *context);
typedef struct {
    char line[512];
    size_t used;
    bool discard_line;
    bool prompt_space;
    gw_at_kind_t next_pdu;
} gw_at_stream_t;

void gw_at_feed(gw_at_stream_t *stream, const uint8_t *bytes, size_t size,
                gw_at_listener_t listener, void *context);
gw_sim_state_t gw_at_sim_state(const char *line);
// Extracts the subscriber number from a +CNUM response line.
bool gw_at_cnum_number(const char *line, char *number, size_t size);
