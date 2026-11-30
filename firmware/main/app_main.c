#include "board_profile.h"
#include "cloud_client.h"
#include "config_store.h"
#include "driver/usb_serial_jtag.h"
#include "driver/usb_serial_jtag_vfs.h"
#include "esp_log.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "gateway_web.h"
#include "mailbox.h"
#include "modem_probe.h"
#include "records.h"
#include "wifi_manager.h"
#include <stdio.h>
#include <string.h>
static bool configure_cloud(cJSON *o)
{
    const char *url = strval(o, "url"), *id = strval(o, "device_id"), *token = strval(o, "token"),
               *history = strval(o, "history_url");
    if (strncmp(url, "https://", 8) || strlen(url) > 160 || url[strlen(url) - 1] == '/' ||
        strchr(url + 8, '/') || strpbrk(url, "@?# \r\n") || !*id || strlen(id) > 64 ||
        strlen(token) < 16 || strlen(token) > 220 || strpbrk(token, "\r\n") ||
        (*history &&
         (strncmp(history, "https://", 8) || strlen(history) > 160 || strpbrk(history, "@?# \r\n"))))
        return false;
    char *json = cJSON_PrintUnformatted(o);
    bool ok = json && gw_config_write("cloud_v1", json) == ESP_OK;
    free(json);
    return ok;
}
static void console_line(char *line)
{
    if (!strcmp(line, "info")) {
        cJSON *s = wifi_status();
        printf("\nGW HOST %s.local\n", strval(s, "hostname"));
        cJSON_Delete(s);
    } else if (!strncmp(line, "wifi ", 5)) {
        cJSON *o = cJSON_Parse(line + 5);
        bool ok = o && wifi_trial_usb(strval(o, "ssid"), strval(o, "password"));
        cJSON_Delete(o);
        printf("\nGW WIFI %s\n", ok ? "STARTED" : "INVALID");
    } else if (!strcmp(line, "wifi-status")) {
        cJSON *s = wifi_status();
        printf("\nGW TRIAL %s %s %s %d\n", strval(s, "trial"), strval(s, "ip"),
               strval(s, "trial_stage"), numval(s, "trial_reason"));
        cJSON_Delete(s);
    } else if (!strcmp(line, "setup")) {
        if (!wifi_open_setup())
            printf("\nGW SETUP ERROR BUSY\n");
    } else if (!strcmp(line, "recover-admin CONFIRM")) {
        if (gw_web_reset_usb()) {
            printf("\nGW RECOVERY OK\n");
            fflush(stdout);
            vTaskDelay(pdMS_TO_TICKS(250));
            esp_restart();
        }
    } else if (!strncmp(line, "cloud ", 6)) {
        cJSON *o = cJSON_Parse(line + 6);
        printf("\nGW CLOUD %s\n", o && configure_cloud(o) ? "OK" : "INVALID");
        cJSON_Delete(o);
    } else if (!strncmp(line, "tls ", 4)) {
        cJSON *o = cJSON_Parse(line + 4);
        bool ok = o && strstr(strval(o, "cert"), "BEGIN CERTIFICATE") &&
                  strstr(strval(o, "key"), "PRIVATE KEY-----");
        if (ok)
            ok = gw_config_write("tls_pair", line + 4) == ESP_OK;
        cJSON_Delete(o);
        printf("\nGW TLS %s\n", ok ? "OK" : "INVALID");
        fflush(stdout);
        if (ok) {
            vTaskDelay(pdMS_TO_TICKS(350));
            esp_restart();
        }
    }
}
static void console_task(void *arg)
{
    char *line = malloc(3900);
    if (!line) {
        vTaskDelete(NULL);
        return;
    }
    size_t n = 0;
    bool discard = false;
    unsigned char bytes[64];
    for (;;) {
        int got = usb_serial_jtag_read_bytes(bytes, sizeof(bytes), pdMS_TO_TICKS(200));
        for (int i = 0; i < got; i++) {
            int c = bytes[i];
            if (c == '\n' || c == '\r') {
                if (n && !discard) {
                    line[n] = 0;
                    console_line(line);
                }
                memset(line, 0, n);
                n = 0;
                discard = false;
            } else if (n < 3899 && c >= 32)
                line[n++] = c;
            else
                discard = true;
        }
    }
}
void app_main(void)
{
    usb_serial_jtag_driver_config_t usb = {.tx_buffer_size = 1024, .rx_buffer_size = 4096};
    bool usb_ready = usb_serial_jtag_driver_install(&usb) == ESP_OK;
    if (usb_ready)
        usb_serial_jtag_vfs_use_driver();
    ESP_ERROR_CHECK(gw_config_init());
    esp_err_t fs = records_init();
    if (fs != ESP_OK)
        ESP_LOGE("gateway", "SMS storage in maintenance: %s", esp_err_to_name(fs));
    if (fs == ESP_ERR_NO_MEM)
        return;
    ESP_ERROR_CHECK(gw_wifi_start());
    boot_id();
    gw_web_auth_init();
    mailbox_recover();
    if (gw_modem_probe_start(&gw_board_v51) != ESP_OK)
        ESP_LOGE("gateway", "Modem unavailable");
    if (usb_ready)
        xTaskCreate(console_task, "gw_usb", 5120, NULL, 4, NULL);
    esp_err_t http = gw_web_start_http();
    if (http != ESP_OK)
        ESP_LOGE("gateway", "Cannot start LAN HTTP: %s", esp_err_to_name(http));
    char *raw = gw_config_read_alloc("tls_pair", 3950);
    cJSON *tls = raw ? cJSON_Parse(raw) : NULL;
    free(raw);
    static char *cert, *key;
    cert = tls ? strdup(strval(tls, "cert")) : gw_config_read_alloc("tls_cert", 8192);
    key = tls ? strdup(strval(tls, "key")) : gw_config_read_alloc("tls_key", 8192);
    cJSON_Delete(tls);
    if (cert && *cert && key && *key) {
        esp_err_t https = gw_web_start_https(cert, key);
        if (https != ESP_OK)
            ESP_LOGW("gateway", "Cannot start HTTPS: %s", esp_err_to_name(https));
    }
    cloud_start();
}
