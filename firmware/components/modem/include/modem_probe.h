#pragma once
#include "board_profile.h"
#include "cJSON.h"
#include "esp_err.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>
void gw_modem_identity(cJSON *out);

void gw_modem_refresh(void);
unsigned gw_modem_rx_errors(void);
// Starts the only modem UART owner.
esp_err_t gw_modem_probe_start(const gw_board_profile_t *board);

// Synchronous socket operations for the cloud task. The modem task owns UART1.
bool gw_modem_cellular_ready(void);
bool gw_modem_cellular_open(const char *host, uint16_t port);
int gw_modem_cellular_send(const unsigned char *data, size_t length);
// A zero-length read means no data is buffered yet. A negative value means failure.
int gw_modem_cellular_read(unsigned char *data, size_t length);
void gw_modem_cellular_close(void);
time_t gw_modem_cellular_time(void);
