#pragma once
#include "esp_http_server.h"
#include "values.h"
void auth_init(void);
bool auth_claimed(void);
bool auth_claim(const char *code, const char *password);
bool auth_change(const char *old, const char *password);
bool auth_login(httpd_req_t *r, const char *password);
void auth_logout(httpd_req_t *r);
const char *auth_session(httpd_req_t *r);
const char *auth_machine(httpd_req_t *r);
cJSON *auth_keys(void);
cJSON *auth_issue(const char *owner);
bool auth_revoke(const char *id);
bool auth_throttled(void);
bool auth_reset_usb(void);
