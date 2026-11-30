#include "wifi_manager.h"
#include "config_store.h"
#include "esp_event.h"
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
static int64_t ap_until, trial_until, retry_at;
static unsigned backoff;
static char hostname[32], last_result[32] = "idle";
static bool ap_on, online, await_disconnect, associated;
enum { OPEN = 1, TRIAL, UP, DOWN, ASSOCIATED };
static bool connected_to(const char *name)
{
    wifi_ap_record_t ap;
    return esp_wifi_sta_get_ap_info(&ap) == ESP_OK && !strncmp((char *)ap.ssid, name, 32);
}
static bool connect_wifi(const credentials_t *c)
{
    if (!*c->ssid)
        return false;
    wifi_config_t w = {0};
    memcpy(w.sta.ssid, c->ssid, strlen(c->ssid));
    memcpy(w.sta.password, c->pass, strlen(c->pass));
    w.sta.threshold.authmode = *c->pass ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
    return esp_wifi_set_config(WIFI_IF_STA, &w) == ESP_OK && esp_wifi_connect() == ESP_OK;
}
static void open_ap(void)
{
    wifi_config_t w = {0};
    strcpy((char *)w.ap.ssid, hostname);
    random_hex((char *)w.ap.password, 8);
    w.ap.authmode = WIFI_AUTH_WPA2_PSK;
    w.ap.max_connection = 2;
    w.ap.channel = 1;
    if (esp_wifi_set_mode(WIFI_MODE_APSTA) == ESP_OK && esp_wifi_set_config(WIFI_IF_AP, &w) == ESP_OK) {
        ap_on = true;
        ap_until = monotime() + 600;
        printf("\n4GWIFI SETUP  SSID=%s  PASS=%s  URL=https://192.168.4.1/setup  (10 min)\n", hostname,
               w.ap.password);
    }
}
static void close_ap(void)
{
    if (esp_wifi_set_mode(WIFI_MODE_STA) == ESP_OK)
        ap_on = false;
}
static void event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    int e = 0;
    if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP)
        e = UP;
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_CONNECTED)
        e = ASSOCIATED;
    if ((base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) ||
        (base == IP_EVENT && id == IP_EVENT_STA_LOST_IP))
        e = DOWN;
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
        connect_wifi(&saved);
    else
        open_ap();
    xSemaphoreGive(mutex);
    for (;;) {
        int e = 0;
        xQueueReceive(commands, &e, pdMS_TO_TICKS(500));
        xSemaphoreTake(mutex, portMAX_DELAY);
        int64_t now = monotime();
        if (e == OPEN)
            open_ap();
        if (e == TRIAL) {
            trial_until = now + 60;
            online = false;
            retry_at = 0;
            strcpy(last_result, "testing");
            associated = false;
            wifi_ap_record_t old;
            await_disconnect =
                esp_wifi_sta_get_ap_info(&old) == ESP_OK && esp_wifi_disconnect() == ESP_OK;
            if (!await_disconnect) {
                esp_wifi_disconnect();
                connect_wifi(&candidate);
            }
        }
        if (e == DOWN) {
            online = false;
            associated = false;
            if (await_disconnect) {
                await_disconnect = false;
                connect_wifi(&candidate);
            }
            if (!retry_at)
                retry_at = now + 1;
        }
        if (e == ASSOCIATED && !await_disconnect)
            associated = connected_to(trial_until ? candidate.ssid : saved.ssid);
        if (e == UP && associated && !await_disconnect) {
            esp_netif_ip_info_t ip = {0};
            if (esp_netif_get_ip_info(station, &ip) == ESP_OK && ip.ip.addr &&
                connected_to(trial_until ? candidate.ssid : saved.ssid)) {
                online = true;
                retry_at = 0;
                backoff = 1;
                printf("\n4GWIFI LAN https://%s.local/ IP=" IPSTR "\n", hostname, IP2STR(&ip.ip));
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
            if (strcmp(last_result, "save_failed"))
                strcpy(last_result, "rolled_back");
            trial_until = 0;
            online = false;
            associated = false;
            await_disconnect = false;
            esp_wifi_disconnect();
            connect_wifi(&saved);
            retry_at = now + 3;
        } else if (retry_at && now >= retry_at && !online && !await_disconnect) {
            esp_wifi_connect();
            backoff = backoff < 16 ? backoff * 2 + 1 : 32;
            retry_at = now + backoff;
        }
        if (ap_on && now >= ap_until)
            close_ap();
        gw_status_set(GW_WIFI_HAS_IP, online);
        xSemaphoreGive(mutex);
    }
}
bool wifi_open_setup(void)
{
    int e = OPEN;
    return commands && xQueueSend(commands, &e, 0) == pdPASS;
}
bool wifi_trial(const char *ssid, const char *pass)
{
    size_t n = strlen(ssid), k = strlen(pass);
    if (!n || n > 32 || k > 63 || (k && k < 8))
        return false;
    xSemaphoreTake(mutex, portMAX_DELAY);
    bool ok = !trial_until && strcmp(last_result, "starting");
    if (ok) {
        strcpy(candidate.ssid, ssid);
        strcpy(candidate.pass, pass);
        int e = TRIAL;
        ok = xQueueSend(commands, &e, 0) == pdPASS;
        if (ok)
            strcpy(last_result, "starting");
    }
    xSemaphoreGive(mutex);
    return ok;
}
bool wifi_is_ap(uint32_t local)
{
    esp_netif_ip_info_t ip = {0};
    return !local || !hotspot || esp_netif_get_ip_info(hotspot, &ip) != ESP_OK || local == ip.ip.addr;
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
cJSON *wifi_networks(void)
{
    cJSON *a = cJSON_CreateArray();
    wifi_scan_config_t scan = {0};
    if (esp_wifi_scan_start(&scan, true) != ESP_OK)
        return a;
    uint16_t n = 16;
    wifi_ap_record_t *ap = calloc(n, sizeof(*ap));
    if (ap && esp_wifi_scan_get_ap_records(&n, ap) == ESP_OK) {
        for (unsigned i = 0; i < n; i++)
            if (ap[i].ssid[0])
                cJSON_AddItemToArray(a, cJSON_CreateString((char *)ap[i].ssid));
    } else
        esp_wifi_clear_ap_list();
    free(ap);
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
