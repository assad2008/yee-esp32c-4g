#pragma once
#include "board_profile.h"
#include "cJSON.h"
#include "esp_err.h"
void gw_modem_identity(cJSON *out);

void gw_modem_refresh(void);
unsigned gw_modem_rx_errors(void);
// Starts the only modem UART owner.
esp_err_t gw_modem_probe_start(const gw_board_profile_t *board);
