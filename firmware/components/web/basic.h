#pragma once
#include "auth.h"
esp_err_t basic_page(httpd_req_t *r, bool ap, const char *notice);
cJSON *basic_decode(char *data);
bool web_asset_url(const char *url);

esp_err_t basic_confirm(httpd_req_t *r, const cJSON *in, const cJSON *preview, const char *csrf);
