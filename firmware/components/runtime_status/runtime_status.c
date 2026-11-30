#include "runtime_status.h"
#include "freertos/FreeRTOS.h"

static portMUX_TYPE guard = portMUX_INITIALIZER_UNLOCKED;
static unsigned flags;

void gw_status_set(gw_status_flag_t field, bool on)
{
    portENTER_CRITICAL(&guard);
    if (on) flags |= (unsigned)field;
    else flags &= ~(unsigned)field;
    portEXIT_CRITICAL(&guard);
}

gw_status_snapshot_t gw_status_get(void)
{
    portENTER_CRITICAL(&guard);
    unsigned value = flags;
    portEXIT_CRITICAL(&guard);
    return (gw_status_snapshot_t){
        .wifi_has_ip = (value & GW_WIFI_HAS_IP) != 0,
        .modem_responding = (value & GW_MODEM_RESPONDING) != 0,
        .sms_tx_ready = (value & GW_SMS_TX_READY) != 0,
    };
}
