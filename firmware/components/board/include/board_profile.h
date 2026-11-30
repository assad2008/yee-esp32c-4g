#pragma once

typedef struct {
    const char *name;
    int modem_uart;
    int tx_gpio;
    int rx_gpio;
    int enable_gpio;
    int enable_level;
    int baud_rate;
} gw_board_profile_t;

extern const gw_board_profile_t gw_board_v51;
