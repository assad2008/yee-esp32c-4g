#pragma once
#include "cJSON.h"
#include "esp_err.h"
#include <stdbool.h>
#include <stdint.h>
esp_err_t gw_wifi_start(void);
bool wifi_open_setup(void);
bool wifi_trial(const char *ssid, const char *password);
bool wifi_trial_usb(const char *ssid, const char *password);
bool wifi_is_ap(uint32_t local_address);
bool wifi_is_station_address(uint32_t local_address);
cJSON *wifi_status(void);
cJSON *wifi_networks(bool *scanning);
