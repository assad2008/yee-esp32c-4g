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
// Bare-QFN ESP32-C3 + PCB antenna boards can distort or brown-out TX bursts at 20 dBm;
// cap runtime TX power at 8.5 dBm (34 * 0.25 dBm) so auth/assoc frames transmit cleanly.
static const int8_t wifi_tx_power_qdbm = 34;
static unsigned backoff = 1;
static char hostname[32], last_result[32] = "idle";
static char ap_password[17];
static bool ap_on, online, connecting;
static wifi_mode_t radio_mode = WIFI_MODE_STA;
static const char *trial_stage = "idle";
static unsigned trial_reason;
static const char *TAG = "gateway_wifi";
enum { OPEN = 1, TRIAL, USB_TRIAL, UP, DOWN, LOST_IP, ASSOCIATED };
typedef struct {
    int kind;
    unsigned reason;
} wifi_message_t;
static void apply_bandwidth(wifi_mode_t mode)
{
    if (mode == WIFI_MODE_STA || mode == WIFI_MODE_APSTA) {
        esp_err_t err = esp_wifi_set_bandwidth(WIFI_IF_STA, WIFI_BW_HT20);
        if (err != ESP_OK)
            ESP_LOGW(TAG, "Cannot set station HT20 bandwidth: %s", esp_err_to_name(err));
    }
    if (mode == WIFI_MODE_AP || mode == WIFI_MODE_APSTA) {
        esp_err_t err = esp_wifi_set_bandwidth(WIFI_IF_AP, WIFI_BW_HT20);
        if (err != ESP_OK)
            ESP_LOGW(TAG, "Cannot set AP HT20 bandwidth: %s", esp_err_to_name(err));
    }
}
static esp_err_t set_mode(wifi_mode_t mode)
{
    if (mode == radio_mode)
        return ESP_OK;
    esp_err_t err = esp_wifi_set_mode(mode);
    if (err == ESP_OK) {
        radio_mode = mode;
        apply_bandwidth(mode);
    } else {
        ESP_LOGW(TAG, "Cannot select Wi-Fi mode %d: %s", (int)mode, esp_err_to_name(err));
    }
    return err;
}
static bool connected_to(const char *name)
{
    wifi_ap_record_t ap;
    return esp_wifi_sta_get_ap_info(&ap) == ESP_OK && !strncmp((char *)ap.ssid, name, 32);
}
static void schedule_retry(int64_t now)
{
    retry_at = now + backoff;
    unsigned cap = trial_until ? 4 : 32;
    unsigned next = backoff * 2 + 1;
    backoff = next < cap ? next : cap;
}
static void connect_wifi(const credentials_t *c, int64_t now)
{
    retry_at = 0;
    if (!*c->ssid)
        return;
    wifi_config_t w = {0};
    memcpy(w.sta.ssid, c->ssid, strlen(c->ssid));
    memcpy(w.sta.password, c->pass, strlen(c->pass));
    w.sta.scan_method = WIFI_ALL_CHANNEL_SCAN;
    w.sta.sort_method = WIFI_CONNECT_AP_BY_SIGNAL;
    w.sta.failure_retry_cnt = 2;
    w.sta.sae_pwe_h2e = WPA3_SAE_PWE_BOTH;
    w.sta.pmf_cfg.capable = true;
    w.sta.pmf_cfg.required = false;
    w.sta.threshold.authmode = *c->pass ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
    esp_err_t err = esp_wifi_set_config(WIFI_IF_STA, &w);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Cannot apply station configuration: %s", esp_err_to_name(err));
        schedule_retry(now);
        return;
    }
    esp_wifi_set_max_tx_power(wifi_tx_power_qdbm);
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
    esp_err_t err = set_mode(WIFI_MODE_STA);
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
    wifi_config_t active = {0};
    uint8_t bssid[6];
    uint8_t channel = 0;
    wifi_second_chan_t secondary;
    if (esp_wifi_get_config(WIFI_IF_AP, &active) != ESP_OK || active.ap.ssid_hidden ||
        strncmp((const char *)active.ap.ssid, hostname, sizeof(active.ap.ssid)) ||
        esp_wifi_get_mac(WIFI_IF_AP, bssid) != ESP_OK || esp_wifi_get_channel(&channel, &secondary) != ESP_OK) {
        printf("\nGW SETUP ERROR AP_CONFIG_MISMATCH\n");
        close_ap();
        return;
    }
    ap_until = now + 600;
    printf("\n4GWIFI SETUP  SSID=%s  PASS=%s  URL=http://192.168.4.1/setup  (10 min, channel %u, BSSID " MACSTR ")\n",
           hostname, ap_password, (unsigned)channel, MAC2STR(bssid));
}
static void open_ap(int64_t now)
{
    esp_err_t err = set_mode(online ? WIFI_MODE_APSTA : WIFI_MODE_AP);
    if (err != ESP_OK) {
        printf("\nGW SETUP ERROR %s\n", esp_err_to_name(err));
        return;
    }
    if (!online) {
        connecting = false;
        retry_at = disconnect_until = ipv4_until = 0;
    }
    if (ap_until) {
        if (ap_on && esp_netif_is_netif_up(hotspot))
            report_ap(now);
        return;
    }
    ap_on = false;
    ap_until = now + 5;
}
static void event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    wifi_message_t message = {0};
    if (base == IP_EVENT) {
        if (id == IP_EVENT_STA_GOT_IP && data && ((ip_event_got_ip_t *)data)->esp_netif == station)
            message.kind = UP;
        else if (id == IP_EVENT_STA_LOST_IP)
            message.kind = LOST_IP;
    } else if (base == WIFI_EVENT) {
        if (id == WIFI_EVENT_STA_CONNECTED) {
            ESP_LOGI(TAG, "Associated with access point, waiting for IPv4");
            message.kind = ASSOCIATED;
        } else if (id == WIFI_EVENT_STA_DISCONNECTED) {
            const wifi_event_sta_disconnected_t *disconnected = data;
            if (disconnected) {
                message.reason = disconnected->reason;
                ESP_LOGI(TAG, "Station disconnected, reason=%u, RSSI=%d",
                         message.reason, (int)disconnected->rssi);
            }
            message.kind = DOWN;
        }
    }
    if (message.kind)
        xQueueSend(commands, &message, 0);
}
static bool save_wifi(void)
{
    cJSON *o = cJSON_CreateObject();
    bool complete = o && cJSON_AddStringToObject(o, "ssid", candidate.ssid) &&
                    cJSON_AddStringToObject(o, "pass", candidate.pass);
    char *json = complete ? cJSON_PrintUnformatted(o) : NULL;
    bool ok = json && gw_config_write("station", json) == ESP_OK;
    free(json);
    cJSON_Delete(o);
    return ok;
}
static void network_task(void *unused)
{
    xSemaphoreTake(mutex, portMAX_DELAY);
    int64_t boot_recovery_at = *saved.ssid ? monotime() + 60 : 0;
    if (*saved.ssid)
        connect_wifi(&saved, monotime());
    else
        open_ap(monotime());
    xSemaphoreGive(mutex);
    for (;;) {
        wifi_message_t message = {0};
        xQueueReceive(commands, &message, pdMS_TO_TICKS(500));
        int e = message.kind;
        xSemaphoreTake(mutex, portMAX_DELAY);
        int64_t now = monotime();
        if (e == OPEN) {
            if (trial_until) {
                printf("\nGW SETUP ERROR WIFI_TRIAL_IN_PROGRESS\n");
            } else {
                open_ap(now);
                if (ap_until)
                    boot_recovery_at = 0;
            }
        }
        if (e == USB_TRIAL && ap_until && !close_ap()) {
            strcpy(last_result, "setup_stop_failed");
            e = 0;
        }
        if (e == TRIAL && ap_until && set_mode(WIFI_MODE_APSTA) != ESP_OK) {
            strcpy(last_result, "radio_failed");
            e = 0;
        }
        if (e == TRIAL || e == USB_TRIAL) {
            trial_until = now + 60;
            if (boot_recovery_at)
                boot_recovery_at = trial_until + 60;
            if (ap_until && ap_on && ap_until < trial_until + 8)
                ap_until = trial_until + 8;
            trial_reason = 0;
            trial_stage = "joining";
            online = false;
            retry_at = 0;
            ipv4_until = 0;
            backoff = 1;
            strcpy(last_result, "testing");
            switch_wifi(&candidate, now);
        }
        const credentials_t *target = trial_until ? &candidate : &saved;
        if (e == DOWN && radio_mode != WIFI_MODE_AP) {
            online = false;
            connecting = false;
            ipv4_until = 0;
            if (disconnect_until) {
                disconnect_until = 0;
                connect_wifi(target, now);
            } else if (ap_until && !trial_until) {
                open_ap(now);
            } else if (!retry_at && *target->ssid) {
                if (trial_until) {
                    trial_reason = message.reason;
                    trial_stage = "joining";
                }
                schedule_retry(now);
            }
        }
        if (e == ASSOCIATED && !disconnect_until && connected_to(target->ssid)) {
            connecting = false;
            retry_at = 0;
            if (trial_until) {
                trial_stage = "dhcp";
                trial_reason = 0;
            } else if (!online)
                ipv4_until = now + ipv4_wait_seconds;
        }
        if (e == LOST_IP) {
            esp_netif_ip_info_t ip = {0};
            if (esp_netif_get_ip_info(station, &ip) == ESP_OK && !ip.ip.addr) {
                online = false;
                if (!trial_until && !disconnect_until && connected_to(target->ssid))
                    ipv4_until = now + ipv4_wait_seconds;
            }
        }
        bool ipv4_expired = ipv4_until && now >= ipv4_until;
        if ((e == UP || ipv4_expired) && !disconnect_until) {
            esp_netif_ip_info_t ip = {0};
            if (esp_netif_get_ip_info(station, &ip) == ESP_OK && ip.ip.addr &&
                connected_to(target->ssid)) {
                online = true;
                boot_recovery_at = 0;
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
                        trial_stage = "online";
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
            if (*saved.ssid) {
                if (ap_on)
                    ap_until = now + 600;
                switch_wifi(&saved, now);
            } else {
                open_ap(now);
            }
        } else if (disconnect_until && now >= disconnect_until) {
            // Canceling a connection before association may not produce a disconnect event.
            disconnect_until = 0;
            connecting = false;
            switch_wifi(target, now);
        } else if (ipv4_expired && ipv4_until) {
            ipv4_until = 0;
            ESP_LOGW(TAG, "No station IPv4 address after %d seconds, reconnecting", ipv4_wait_seconds);
            if (ap_until)
                open_ap(now);
            else
                switch_wifi(&saved, now);
        } else if (radio_mode != WIFI_MODE_AP && retry_at && now >= retry_at && !online && !connecting && !disconnect_until) {
            retry_at = 0;
            if (!connected_to(target->ssid))
                connect_wifi(target, now);
        }
        if (boot_recovery_at && now >= boot_recovery_at && !online && !trial_until && !ap_until) {
            open_ap(now);
            if (ap_until)
                boot_recovery_at = 0;
            else
                boot_recovery_at = now + 60;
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
    wifi_message_t message = {.kind = OPEN};
    return commands && xQueueSend(commands, &message, 0) == pdPASS;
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
        wifi_message_t message = {.kind = command};
        ok = xQueueSend(commands, &message, 0) == pdPASS;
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
    return local && hotspot && esp_netif_is_netif_up(hotspot) &&
           esp_netif_get_ip_info(hotspot, &ip) == ESP_OK && local == ip.ip.addr;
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
    setstr(o, "trial_stage", trial_stage);
    setnum(o, "trial_reason", trial_reason);
    setflag(o, "wifi_has_ip", online);
    esp_netif_ip_info_t ip = {0};
    esp_netif_get_ip_info(station, &ip);
    char address[16];
    snprintf(address, sizeof(address), IPSTR, IP2STR(&ip.ip));
    if (!online)
        strcpy(address, "0.0.0.0");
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
    // Serialize the radio scan with mode changes and connection attempts.
    xSemaphoreTake(mutex, portMAX_DELAY);
    bool ap_only = radio_mode == WIFI_MODE_AP;
    bool idle = !connecting && !trial_until && !disconnect_until && !ipv4_until && strcmp(last_result, "starting");
    bool ok = ap && idle && (!ap_only || set_mode(WIFI_MODE_APSTA) == ESP_OK) &&
              esp_wifi_scan_start(NULL, true) == ESP_OK;
    if (ok) {
        ok = esp_wifi_scan_get_ap_records(&count, ap) == ESP_OK;
        if (!ok)
            esp_wifi_clear_ap_list();
    }

    if (ap_only)
        set_mode(WIFI_MODE_AP);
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
    commands = xQueueCreate(16, sizeof(wifi_message_t));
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
    // Configure the protected, visible SSID before the driver can transmit any beacons.
    wifi_config_t setup = {0};
    setup.ap.ssid_len = strlen(hostname);
    memcpy(setup.ap.ssid, hostname, setup.ap.ssid_len);
    random_hex(ap_password, 8);
    memcpy(setup.ap.password, ap_password, sizeof(ap_password));
    setup.ap.authmode = WIFI_AUTH_WPA2_PSK;
    setup.ap.channel = 1;
    setup.ap.max_connection = 2;
    setup.ap.beacon_interval = 100;
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_AP));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &setup));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_start());
    esp_err_t tune_err = esp_wifi_set_country_code("CN", true);
    if (tune_err != ESP_OK)
        ESP_LOGW(TAG, "Cannot set Wi-Fi country: %s", esp_err_to_name(tune_err));
    apply_bandwidth(WIFI_MODE_STA);
    tune_err = esp_wifi_set_ps(WIFI_PS_NONE);
    if (tune_err != ESP_OK)
        ESP_LOGW(TAG, "Cannot disable Wi-Fi power save: %s", esp_err_to_name(tune_err));
    tune_err = esp_wifi_set_max_tx_power(wifi_tx_power_qdbm);
    if (tune_err != ESP_OK)
        ESP_LOGW(TAG, "Cannot cap Wi-Fi TX power: %s", esp_err_to_name(tune_err));
    int8_t actual_power = 0;
    if (esp_wifi_get_max_tx_power(&actual_power) == ESP_OK && actual_power >= 0)
        ESP_LOGI(TAG, "Wi-Fi radio ready: CN(1-13), HT20, PS=none, max_tx=%d.%02d dBm",
                 (int)(actual_power / 4), (int)((actual_power % 4) * 25));
    if (mdns_init() == ESP_OK) {
        mdns_hostname_set(hostname);
        mdns_service_add(NULL, "_https", "_tcp", 443, NULL, 0);
    }
    esp_sntp_config_t sntp = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
    esp_netif_sntp_init(&sntp);
    return xTaskCreate(network_task, "gw_wifi", 5120, NULL, 4, NULL) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM;
}
