#include "wifi_manager.h"
#include "config_store.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "mdns.h"
#include "runtime_status.h"
#include "values.h"
#include <stdio.h>
#include <string.h>
typedef struct {
    char ssid[33], pass[65];
} credentials_t;
static credentials_t saved, candidate;
static QueueHandle_t commands;
static SemaphoreHandle_t mutex;
static esp_netif_t *station, *hotspot;
static int64_t ap_until, trial_until, retry_at, disconnect_until, ipv4_until;
static const int ipv4_wait_seconds = 30;
static unsigned backoff = 1;
static char hostname[32], last_result[32] = "idle";
static char ap_password[17];
static bool ap_on, online, connecting;
static const char *TAG = "gateway_wifi";
enum { OPEN = 1, TRIAL, USB_TRIAL, UP, DOWN, LOST_IP, ASSOCIATED };
static bool connected_to(const char *name)
{
    wifi_ap_record_t ap;
    return esp_wifi_sta_get_ap_info(&ap) == ESP_OK && !strncmp((char *)ap.ssid, name, 32);
}
static void schedule_retry(int64_t now)
{
    retry_at = now + backoff;
    backoff = backoff < 16 ? backoff * 2 + 1 : 32;
}
static void connect_wifi(const credentials_t *c, int64_t now)
{
    retry_at = 0;
    if (!*c->ssid)
        return;
    wifi_config_t w = {0};
    memcpy(w.sta.ssid, c->ssid, strlen(c->ssid));
    memcpy(w.sta.password, c->pass, strlen(c->pass));
    w.sta.threshold.authmode = *c->pass ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
    esp_err_t err = esp_wifi_set_config(WIFI_IF_STA, &w);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Cannot apply station configuration: %s", esp_err_to_name(err));
        schedule_retry(now);
        return;
    }
    err = esp_wifi_connect();
    if (err == ESP_OK) {
        connecting = true;
    } else {
        ESP_LOGW(TAG, "Cannot start station connection: %s", esp_err_to_name(err));
        schedule_retry(now);
    }
}
static void switch_wifi(const credentials_t *c, int64_t now)
{
    if (disconnect_until)
        return;

    wifi_ap_record_t current;
    if (connecting || esp_wifi_sta_get_ap_info(&current) == ESP_OK) {
        esp_err_t err = esp_wifi_disconnect();
        if (err != ESP_OK)
            ESP_LOGW(TAG, "Cannot stop the current station connection: %s", esp_err_to_name(err));
        disconnect_until = now + 2;
        return;
    }
    connect_wifi(c, now);
}
static bool close_ap(void)
{
    esp_err_t err = esp_wifi_set_mode(WIFI_MODE_STA);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Cannot stop setup AP: %s", esp_err_to_name(err));
        return false;
    }
    ap_until = 0;
    ap_on = false;
    return true;
}
static void report_ap(int64_t now)
{
    uint8_t channel = 0;
    wifi_second_chan_t secondary;
    esp_wifi_get_channel(&channel, &secondary);
    ap_until = now + 600;
    printf("\n4GWIFI SETUP  SSID=%s  PASS=%s  URL=https://192.168.4.1/setup  (10 min, channel %u)\n",
           hostname, ap_password, (unsigned)channel);
}
static void open_ap(int64_t now)
{
    if (ap_until && !ap_on)
        return;
    if (ap_on && esp_netif_is_netif_up(hotspot)) {
        report_ap(now);
        return;
    }

    wifi_config_t w = {0};
    w.ap.ssid_len = strlen(hostname);
    memcpy(w.ap.ssid, hostname, w.ap.ssid_len);
    random_hex(ap_password, 8);
    memcpy(w.ap.password, ap_password, sizeof(ap_password));
    w.ap.authmode = WIFI_AUTH_WPA2_PSK;
    w.ap.max_connection = 2;
    w.ap.channel = 1;
    esp_err_t err = esp_wifi_set_mode(WIFI_MODE_APSTA);
    if (err == ESP_OK) {
        err = esp_wifi_set_config(WIFI_IF_AP, &w);
        if (err != ESP_OK)
            close_ap();
    }
    if (err != ESP_OK) {
        printf("\nGW SETUP ERROR %s\n", esp_err_to_name(err));
        return;
    }
    ap_on = false;
    ap_until = now + 5;
}
static void event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    int e = 0;
    if (base == IP_EVENT) {
        if (id == IP_EVENT_STA_GOT_IP && data && ((ip_event_got_ip_t *)data)->esp_netif == station)
            e = UP;
        else if (id == IP_EVENT_STA_LOST_IP)
            e = LOST_IP;
    } else if (base == WIFI_EVENT) {
        if (id == WIFI_EVENT_STA_CONNECTED) {
            ESP_LOGI(TAG, "Associated with access point, waiting for IPv4");
            e = ASSOCIATED;
        } else if (id == WIFI_EVENT_STA_DISCONNECTED) {
            const wifi_event_sta_disconnected_t *disconnected = data;
            if (disconnected)
                ESP_LOGI(TAG, "Station disconnected, reason=%u", (unsigned)disconnected->reason);
            e = DOWN;
        }
    }
    if (e)
        xQueueSend(commands, &e, 0);
}
static bool save_wifi(void)
{
    cJSON *o = cJSON_CreateObject();
    setstr(o, "ssid", candidate.ssid);
    setstr(o, "pass", candidate.pass);
    char *json = cJSON_PrintUnformatted(o);
    bool ok = json && gw_config_write("station", json) == ESP_OK;
    free(json);
    cJSON_Delete(o);
    return ok;
}
static void network_task(void *unused)
{
    xSemaphoreTake(mutex, portMAX_DELAY);
    if (*saved.ssid)
        connect_wifi(&saved, monotime());
    else
        open_ap(monotime());
    xSemaphoreGive(mutex);
    for (;;) {
        int e = 0;
        xQueueReceive(commands, &e, pdMS_TO_TICKS(500));
        xSemaphoreTake(mutex, portMAX_DELAY);
        int64_t now = monotime();
        if (e == OPEN) {
            if (trial_until) {
                printf("\nGW SETUP ERROR WIFI_TRIAL_IN_PROGRESS\n");
            } else {
                open_ap(now);
                if (ap_until && !online) {
                    esp_wifi_disconnect();
                    connecting = false;
                    retry_at = 0;
                    disconnect_until = 0;
                    ipv4_until = 0;
                }
            }
        }
        if (e == USB_TRIAL && ap_until && !close_ap()) {
            strcpy(last_result, "setup_stop_failed");
            e = 0;
        }
        if (e == TRIAL || e == USB_TRIAL) {
            trial_until = now + 60;
            online = false;
            retry_at = 0;
            ipv4_until = 0;
            backoff = 1;
            strcpy(last_result, "testing");
            switch_wifi(&candidate, now);
        }
        const credentials_t *target = trial_until ? &candidate : &saved;
        bool wait_for_setup = ap_until && !trial_until && !online;
        if (e == DOWN) {
            online = false;
            connecting = false;
            ipv4_until = 0;
            if (disconnect_until) {
                disconnect_until = 0;
                connect_wifi(target, now);
            } else if (!wait_for_setup && !retry_at && *target->ssid) {
                schedule_retry(now);
            }
        }
        if (e == ASSOCIATED && !disconnect_until && connected_to(target->ssid)) {
            connecting = false;
            retry_at = 0;
            if (!trial_until && !online && !wait_for_setup)
                ipv4_until = now + ipv4_wait_seconds;
        }
        if (e == LOST_IP) {
            esp_netif_ip_info_t ip = {0};
            if (esp_netif_get_ip_info(station, &ip) == ESP_OK && !ip.ip.addr) {
                online = false;
                if (!ap_until && !trial_until && !disconnect_until && connected_to(target->ssid))
                    ipv4_until = now + ipv4_wait_seconds;
            }
        }
        bool ipv4_expired = ipv4_until && now >= ipv4_until;
        if ((e == UP || ipv4_expired) && !disconnect_until) {
            esp_netif_ip_info_t ip = {0};
            if (esp_netif_get_ip_info(station, &ip) == ESP_OK && ip.ip.addr &&
                connected_to(target->ssid)) {
                online = true;
                connecting = false;
                retry_at = 0;
                ipv4_until = 0;
                backoff = 1;
                printf("\n4GWIFI LAN http://" IPSTR "/ HTTPS=https://%s.local/\n", IP2STR(&ip.ip),
                       hostname);
                if (trial_until) {
                    if (save_wifi()) {
                        saved = candidate;
                        trial_until = 0;
                        strcpy(last_result, "connected");
                        if (ap_on)
                            ap_until = now + 8;
                    } else {
                        trial_until = now;
                        strcpy(last_result, "save_failed");
                    }
                }
            }
        }
        if (trial_until && now >= trial_until) {
            if (strcmp(last_result, "save_failed")) {
                ESP_LOGW(TAG, "Trial timed out: %s", connected_to(candidate.ssid)
                             ? "associated without a usable IPv4 address" : "not associated with the requested AP");
                strcpy(last_result, "rolled_back");
            }
            trial_until = 0;
            online = false;
            retry_at = 0;
            backoff = 1;
            switch_wifi(&saved, now);
            if (!*saved.ssid && !ap_until)
                open_ap(now);
        } else if (disconnect_until && now >= disconnect_until) {
            // Canceling a connection before association may not produce a disconnect event.
            disconnect_until = 0;
            connecting = false;
            switch_wifi(target, now);
        } else if (ipv4_expired && ipv4_until) {
            ipv4_until = 0;
            ESP_LOGW(TAG, "No station IPv4 address after %d seconds, reconnecting", ipv4_wait_seconds);
            switch_wifi(&saved, now);
        } else if (!wait_for_setup && retry_at && now >= retry_at && !online && !connecting && !disconnect_until) {
            retry_at = 0;
            if (!connected_to(target->ssid))
                connect_wifi(target, now);
        }
        if (ap_until && !ap_on && esp_netif_is_netif_up(hotspot)) {
            ap_on = true;
            report_ap(now);
        } else if (ap_until && now >= ap_until) {
            if (!ap_on)
                printf("\nGW SETUP ERROR AP_START_TIMEOUT\n");
            if (close_ap()) {
                if (!online && !trial_until && !connecting && !disconnect_until && *saved.ssid)
                    schedule_retry(now);
            } else {
                ap_until = now + 5;
            }
        }
        gw_status_set(GW_WIFI_HAS_IP, online);
        xSemaphoreGive(mutex);
    }
}
bool wifi_open_setup(void)
{
    int e = OPEN;
    return commands && xQueueSend(commands, &e, 0) == pdPASS;
}
static bool queue_trial(const char *ssid, const char *pass, int command)
{
    size_t n = strlen(ssid), k = strlen(pass);
    if (!n || n > 32 || k > 63 || (k && k < 8))
        return false;
    xSemaphoreTake(mutex, portMAX_DELAY);
    bool ok = !trial_until && strcmp(last_result, "starting");
    if (ok) {
        strcpy(candidate.ssid, ssid);
        strcpy(candidate.pass, pass);
        ok = xQueueSend(commands, &command, 0) == pdPASS;
        if (ok)
            strcpy(last_result, "starting");
    }
    xSemaphoreGive(mutex);
    return ok;
}
bool wifi_trial(const char *ssid, const char *pass)
{
    return queue_trial(ssid, pass, TRIAL);
}
bool wifi_trial_usb(const char *ssid, const char *pass)
{
    return queue_trial(ssid, pass, USB_TRIAL);
}
bool wifi_is_ap(uint32_t local)
{
    esp_netif_ip_info_t ip = {0};
    return !local || !hotspot || esp_netif_get_ip_info(hotspot, &ip) != ESP_OK || local == ip.ip.addr;
}
bool wifi_is_station_address(uint32_t local)
{
    esp_netif_ip_info_t ip = {0};
    return local && station && esp_netif_is_netif_up(station) &&
           esp_netif_get_ip_info(station, &ip) == ESP_OK && local == ip.ip.addr;
}
cJSON *wifi_status(void)
{
    cJSON *o = cJSON_CreateObject();
    xSemaphoreTake(mutex, portMAX_DELAY);
    setstr(o, "ssid", saved.ssid);
    setstr(o, "hostname", hostname);
    setstr(o, "trial", last_result);
    setflag(o, "wifi_has_ip", online);
    esp_netif_ip_info_t ip = {0};
    esp_netif_get_ip_info(station, &ip);
    char address[16];
    snprintf(address, sizeof(address), IPSTR, IP2STR(&ip.ip));
    setstr(o, "ip", address);
    setflag(o, "setup_open", ap_on);
    xSemaphoreGive(mutex);
    return o;
}
static enum { WIFI_SCAN_IDLE, WIFI_SCAN_RUNNING, WIFI_SCAN_READY } scan_state;
static int64_t scan_until;
static char scan_names[16][33];
static uint16_t scan_count;

static void scan_task(void *unused)
{
    const uint16_t limit = sizeof(scan_names) / sizeof(scan_names[0]);
    wifi_ap_record_t *ap = calloc(limit, sizeof(*ap));
    uint16_t count = limit;
    bool ok = ap && esp_wifi_scan_start(NULL, true) == ESP_OK;
    if (ok) {
        ok = esp_wifi_scan_get_ap_records(&count, ap) == ESP_OK;
        if (!ok)
            esp_wifi_clear_ap_list();
    }

    xSemaphoreTake(mutex, portMAX_DELAY);
    scan_count = 0;
    if (ok) {
        for (uint16_t i = 0; i < count; i++) {
            if (ap[i].ssid[0])
                snprintf(scan_names[scan_count++], sizeof(scan_names[0]), "%s", (char *)ap[i].ssid);
        }
    }
    scan_until = monotime() + (ok ? 20 : 3);
    scan_state = WIFI_SCAN_READY;
    xSemaphoreGive(mutex);
    free(ap);
    vTaskDelete(NULL);
}
cJSON *wifi_networks(bool *scanning)
{
    if (scanning)
        *scanning = false;
    cJSON *a = cJSON_CreateArray();
    if (!a)
        return NULL;
    xSemaphoreTake(mutex, portMAX_DELAY);
    if ((scan_state == WIFI_SCAN_IDLE || (scan_state == WIFI_SCAN_READY && monotime() >= scan_until)) &&
        !connecting && !trial_until && !disconnect_until && !ipv4_until && strcmp(last_result, "starting")) {
        if (xTaskCreate(scan_task, "gw_wifi_scan", 3072, NULL, 3, NULL) == pdPASS)
            scan_state = WIFI_SCAN_RUNNING;
    }
    for (uint16_t i = 0; i < scan_count; i++)
        cJSON_AddItemToArray(a, cJSON_CreateString(scan_names[i]));
    if (scanning)
        *scanning = scan_state == WIFI_SCAN_RUNNING;
    xSemaphoreGive(mutex);
    return a;
}
esp_err_t gw_wifi_start(void)
{
    mutex = xSemaphoreCreateMutex();
    commands = xQueueCreate(16, sizeof(int));
    if (!mutex || !commands)
        return ESP_ERR_NO_MEM;
    char *raw = gw_config_read_alloc("station", 512);
    cJSON *o = raw ? cJSON_Parse(raw) : NULL;
    free(raw);
    if (o) {
        snprintf(saved.ssid, sizeof(saved.ssid), "%s", strval(o, "ssid"));
        snprintf(saved.pass, sizeof(saved.pass), "%s", strval(o, "pass"));
        cJSON_Delete(o);
    } else {
        gw_config_read("wifi_ssid", saved.ssid, sizeof(saved.ssid));
        gw_config_read("wifi_pass", saved.pass, sizeof(saved.pass));
    }
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    station = esp_netif_create_default_wifi_sta();
    hotspot = esp_netif_create_default_wifi_ap();
    if (!station || !hotspot)
        return ESP_ERR_NO_MEM;
    uint8_t mac[6];
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    snprintf(hostname, sizeof(hostname), "4gwifi-%02x%02x", mac[4], mac[5]);
    esp_netif_set_hostname(station, hostname);
    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&init));
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, event, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, ESP_EVENT_ANY_ID, event, NULL));
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_start());
    if (mdns_init() == ESP_OK) {
        mdns_hostname_set(hostname);
        mdns_service_add(NULL, "_https", "_tcp", 443, NULL, 0);
    }
    esp_sntp_config_t sntp = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
    esp_netif_sntp_init(&sntp);
    return xTaskCreate(network_task, "gw_wifi", 5120, NULL, 4, NULL) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM;
}
