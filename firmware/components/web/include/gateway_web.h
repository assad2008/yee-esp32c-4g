#pragma once
#include "cJSON.h"
#include "esp_http_server.h"
void web_status_diagnostics(cJSON *status);
esp_err_t gw_web_start(const char *cert, const char *key);
void gw_web_auth_init(void);
bool gw_web_reset_usb(void);
