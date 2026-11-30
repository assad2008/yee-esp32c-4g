#pragma once
#include <stdbool.h>

typedef struct {
    const bool *synchronized;
    bool (*read_test)(void);
    bool (*scan_bank)(const char *bank, bool read_test_ok);
    bool (*stored_notice)(void);
    bool (*verify_direct)(void);
} gw_rx_probe_t;

// Returns a static status code. A failed notification setup still permits polling a verified bank.
const char *gw_probe_rx_mode(const gw_rx_probe_t *probe);
