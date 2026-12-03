#pragma once
#include "esp_http_server.h"
#include "values.h"
esp_err_t basic_page(httpd_req_t *r, const char *notice);
cJSON *basic_decode(char *data);
bool web_asset_url(const char *url);
