#pragma once
#include <stdbool.h>

typedef enum {
    GW_WIFI_HAS_IP = 1u << 0,
    GW_MODEM_RESPONDING = 1u << 1,
    GW_SMS_TX_READY = 1u << 2
} gw_status_flag_t;
typedef struct {
    bool wifi_has_ip;
    bool modem_responding;
    bool sms_tx_ready;
} gw_status_snapshot_t;

void gw_status_set(gw_status_flag_t field, bool on);
gw_status_snapshot_t gw_status_get(void);
