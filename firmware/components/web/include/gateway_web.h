#pragma once
#include "cJSON.h"
#include "esp_http_server.h"
void web_status_diagnostics(cJSON *status);
esp_err_t gw_web_start_http(void);
esp_err_t gw_web_start_https(const char *cert, const char *key);
bool web_is_http(httpd_req_t *r);
void gw_web_auth_init(void);
bool gw_web_reset_usb(void);
