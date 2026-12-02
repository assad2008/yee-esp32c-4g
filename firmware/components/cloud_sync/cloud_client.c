#include "cloud_client.h"
#include "cellular_https.h"
#include "config_store.h"
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_tls_errors.h"
#include <strings.h>
#include <errno.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "mailbox.h"
#include "modem_probe.h"
#include "nvs.h"
#include "runtime_status.h"
#include "sync_receipt.h"
#include <stdio.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>
static int ack;
static const char *health = "unconfigured";
static const char *transport = "none";
static TaskHandle_t cloud_task;

static bool optional_cloud_url(const char *url)
{
    return !*url || (!strncmp(url, "https://", 8) && strlen(url) > 8 && strlen(url) <= 160 &&
                     !strpbrk(url, "@?# \r\n"));
}

cJSON *cloud_config_load(void)
{
    char *raw = gw_config_read_alloc("cloud_v1", 2048);
    cJSON *cfg = raw ? cJSON_Parse(raw) : NULL;
    free(raw);
    if (!cJSON_IsObject(cfg)) {
        cJSON_Delete(cfg);
        return NULL;
    }
    return cfg;
}

bool cloud_config_valid(const cJSON *cfg)
{
    if (!cJSON_IsObject(cfg))
        return false;
    const char *url = strval(cfg, "url"), *device = strval(cfg, "device_id"),
               *token = strval(cfg, "token");
    return !strncmp(url, "https://", 8) && strlen(url) <= 160 &&
           url[strlen(url) - 1] != '/' && !strchr(url + 8, '/') &&
           !strpbrk(url, "@?# \r\n") && *device && strlen(device) <= 64 &&
           strlen(token) >= 16 && strlen(token) <= 220 && !strpbrk(token, "\r\n") &&
           optional_cloud_url(strval(cfg, "history_url")) &&
           optional_cloud_url(strval(cfg, "admin_url")) &&
           optional_cloud_url(strval(cfg, "api_url"));
}

esp_err_t cloud_config_save(const cJSON *cfg)
{
    if (!cloud_config_valid(cfg))
        return ESP_ERR_INVALID_ARG;
    char *json = cJSON_PrintUnformatted(cfg);
    esp_err_t err = json ? gw_config_write("cloud_v1", json) : ESP_ERR_NO_MEM;
    free(json);
    return err;
}

void cloud_notify_config(void)
{
    if (cloud_task)
        xTaskNotifyGive(cloud_task);
}

bool cloud_cellular_allowed(void)
{
    char value[2];
    return gw_config_read("cellular_sync", value, sizeof(value)) == ESP_OK && value[0] == '1';
}

esp_err_t cloud_set_cellular_allowed(bool allowed)
{
    esp_err_t err = gw_config_write("cellular_sync", allowed ? "1" : "0");
    if (err == ESP_OK && cloud_task)
        xTaskNotifyGive(cloud_task);
    return err;
}
int cloud_last_ack(void)
{
    return __atomic_load_n(&ack, __ATOMIC_RELAXED);
}
const char *cloud_health(void)
{
    return __atomic_load_n(&health, __ATOMIC_RELAXED);
}
static void report(const char *s)
{
    __atomic_store_n(&health, s, __ATOMIC_RELAXED);
}
typedef struct {
    const char *error;
    int http, retry_after;
} attempt_t;
static attempt_t last_failure;
static int64_t retry_until, failed_at;
static char failed_message[33];
void cloud_diagnostics(cJSON *out)
{
    setstr(out, "cloud_transport", __atomic_load_n(&transport, __ATOMIC_RELAXED));
    records_lock();
    setstr(out, "cloud_last_error", last_failure.error ? last_failure.error : "");
    setstr(out, "cloud_error_message_id", failed_message);
    setnum(out, "cloud_last_http", last_failure.http);
    setnum(out, "cloud_error_at", failed_at);
    int64_t remaining = retry_until - monotime();
    setnum(out, "cloud_retry_in", remaining > 0 ? remaining : 0);
    records_unlock();
}
typedef struct {
    attempt_t *attempt;
    char bytes[1024];
    size_t n;
    bool overflow;
} response_t;
static esp_err_t event(esp_http_client_event_t *e)
{
    response_t *r = e->user_data;
    if (e->event_id == HTTP_EVENT_ON_HEADER && e->header_key && e->header_value &&
        !strcasecmp(e->header_key, "Retry-After"))
        r->attempt->retry_after = gw_retry_after(e->header_value, utc_now());
    if (e->event_id == HTTP_EVENT_ON_DATA) {
        if (e->data_len < 0 || r->n + (size_t)e->data_len >= sizeof(r->bytes)) {
            r->overflow = true;
            return ESP_FAIL;
        }
        memcpy(r->bytes + r->n, e->data, e->data_len);
        r->n += e->data_len;
    }
    return ESP_OK;
}
static cJSON *post(const char *base, const char *token, bool state, bool cellular, cJSON *body, attempt_t *attempt)
{
    char url[240], auth[290];
    snprintf(url, sizeof(url), "%s/device/v1/inbox%s", base, state ? "/state" : "");
    snprintf(auth, sizeof(auth), "Bearer %s", token);
    response_t r = {.attempt = attempt};
    char *raw = cJSON_PrintUnformatted(body);
    if (!raw) {
        attempt->error = "local_memory";
        return NULL;
    }
    if (cellular) {
        const char *error = gw_cellular_https_post(url, auth, raw, r.bytes, sizeof(r.bytes),
                                                  &attempt->http, &attempt->retry_after);
        free(raw);
        cJSON *result = error ? NULL : cJSON_ParseWithOpts(r.bytes, NULL, true);
        attempt->error = error && attempt->http < 400 ? error :
            gw_sync_http_error(attempt->http, strval(cJSON_GetObjectItem(result, "error"), "code"));
        return result;
    }
    esp_http_client_config_t cfg = {.url = url,
                                    .method = HTTP_METHOD_POST,
                                    .timeout_ms = 8000,
                                    .disable_auto_redirect = true,
                                    .crt_bundle_attach = esp_crt_bundle_attach,
                                    .event_handler = event,
                                    .user_data = &r,
                                    .buffer_size = 1024};
    esp_http_client_handle_t h = esp_http_client_init(&cfg);
    cJSON *result = NULL;
    if (h) {
        esp_http_client_set_header(h, "Content-Type", "application/json");
        esp_http_client_set_header(h, "Authorization", auth);
        esp_http_client_set_post_field(h, raw, strlen(raw));
        esp_err_t err = esp_http_client_perform(h);
        int status = esp_http_client_get_status_code(h);
        attempt->http = status > 0 ? status : 0;
        if (err == ESP_OK && !r.overflow) {
            result = cJSON_Parse(r.bytes);
            attempt->error = gw_sync_http_error(status, strval(cJSON_GetObjectItem(result, "error"), "code"));
        } else {
            int tls_code = 0, flags = 0;
            esp_err_t tls = esp_http_client_get_and_clear_last_tls_error(h, &tls_code, &flags);
            if (status >= 400) attempt->error = gw_sync_http_error(status, "");
            else if (r.overflow) attempt->error = "invalid_receipt";
            else if (tls == ESP_ERR_ESP_TLS_CANNOT_RESOLVE_HOSTNAME) attempt->error = "dns_failed";
            else if (flags || tls_code) attempt->error = "tls_failed";
            else if (err == ESP_ERR_TIMEOUT || err == ESP_ERR_HTTP_EAGAIN ||
                     esp_http_client_get_errno(h) == ETIMEDOUT) attempt->error = "network_timeout";
            else attempt->error = "connect_failed";
        }
    } else attempt->error = "local_memory";
    if (h)
        esp_http_client_cleanup(h);
    free(raw);
    return result;
}
static cJSON *content(cJSON *r, const char *device, char hash[65])
{
    cJSON *m = cJSON_CreateObject();
    char v[12], a[12], b[12], ts[25];
    int ver = numval(r, "content_version"), total = numval(r, "parts_total"),
        got = numval(r, "parts_received");
    snprintf(v, sizeof(v), "%d", ver);
    snprintf(a, sizeof(a), "%d", total);
    snprintf(b, sizeof(b), "%d", got);
    time_t t = numval(r, "created");
    if (t) {
        struct tm tm;
        gmtime_r(&t, &tm);
        strftime(ts, sizeof(ts), "%Y-%m-%dT%H:%M:%SZ", &tm);
        setstr(m, "received_at", ts);
    } else
        cJSON_AddNullToObject(m, "received_at");
    const char *fields[] = {device,
                            strval(r, "id"),
                            v,
                            strval(r, "sender"),
                            strval(r, "text"),
                            t ? ts : NULL,
                            t ? "ntp" : "unknown",
                            strval(r, "assembly_state"),
                            a,
                            b, strval(r, "carrier_at")};
    bool has_carrier = *fields[10] != 0;
    if (has_carrier) {
        setstr(m, "carrier_at", fields[10]);
        if (strcmp(strval(m, "carrier_at"), fields[10])) {
            cJSON_Delete(m);
            return NULL;
        }
    }
    hash_fields(hash, fields, has_carrier ? 11 : 10);
    setstr(m, "message_id", fields[1]);
    setnum(m, "content_version", ver);
    setstr(m, "sender", fields[3]);
    setstr(m, "body", fields[4]);
    setstr(m, "time_source", fields[6]);
    setstr(m, "assembly_state", fields[7]);
    setnum(m, "parts_total", total);
    setnum(m, "parts_received", got);
    return m;
}
static bool sync_one(cJSON *r, const char *base, const char *device, const char *token, bool cellular,
                     attempt_t *attempt)
{
    bool state = flag(r, "deleted") || flag(r, "synced");
    const char *id = strval(r, "id");
    char hash[65] = "";
    cJSON *m;
    if (state) {
        m = cJSON_CreateObject();
        setstr(m, "message_id", id);
        setstr(m, "action", flag(r, "deleted") ? "delete" : flag(r, "dirty") ? "read" : "get");
        setflag(m, "read", flag(r, "read"));
        setnum(m, "base_state_version", numval(r, "state_version"));
    } else
        m = content(r, device, hash);
    if (!m) {
        attempt->error = "local_memory";
        return false;
    }
    setstr(m, "device_id", device);
    if (strcmp(strval(m, "device_id"), device)) {
        cJSON_Delete(m);
        attempt->error = "local_memory";
        return false;
    }
    cJSON *res = post(base, token, state, cellular, m, attempt);
    int status = attempt->http;
    cJSON_Delete(m);
    bool ok = false;
    if ((status == 200 || status == 409) && res && !strcmp(id, strval(res, "message_id"))) {
        records_lock();
        cJSON *cur = record_get(record_find(id));
        const char *type = strval(res, "status");
        bool change = false;
        if (!strcmp(type, "stale")) attempt->error = "stale_version";
        if (cur && !strcmp(type, "deleted")) {
            if (!flag(cur, "deleted") || flag(cur, "dirty") || !flag(cur, "synced")) {
                setflag(cur, "deleted", true);
                mailbox_forget_text(cur);
                setflag(cur, "synced", true);
                setflag(cur, "dirty", false);
                change = true;
            }
            ok = true;
        } else if (cur && !strcmp(type, "stored") && !state) {
            gw_content_ref_t expected = {id, numval(cur, "content_version"), hash},
                             received = {strval(res, "message_id"), numval(res, "content_version"),
                                         strval(res, "content_hash")};
            if (gw_sync_accept_stored(&expected, &received)) {
                setflag(cur, "synced", true);
                change = true;
                ok = true;
            }
        } else if (cur && state && !strcmp(type, "state") &&
                   numval(cur, "mutation") == numval(r, "mutation") && !flag(cur, "deleted")) {
            bool read = flag(res, "read");
            int version = numval(res, "state_version");
            change = flag(cur, "dirty") || flag(cur, "read") != read ||
                     numval(cur, "state_version") != version;
            setflag(cur, "dirty", false);
            setflag(cur, "read", read);
            setnum(cur, "state_version", version);
            ok = true;
        }
        if (change) {
            ok = record_save(GW_IN, cur);
            if (!ok) attempt->error = "ack_write_failed";
        }
        cJSON_Delete(cur);
        records_unlock();
    }
    cJSON_Delete(res);
    if (ok)
        __atomic_store_n(&ack, (int)utc_now(), __ATOMIC_RELAXED);
    return ok;
}
static void sync_task(void *arg)
{
    int cursor = 0, delay = 1;
    int64_t wifi_reconcile = 0, cellular_reconcile = 0, server_retry_at = 0;
    for (;;) {
        int64_t due = monotime() + delay;
        for (;;) {
            int64_t remaining = due - monotime();
            if (remaining <= 0) break;
            if (ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS((remaining > 30 ? 30 : remaining) * 1000)) &&
                monotime() >= server_retry_at)
                break;
        }
        char config_probe[1];
        // A configured but unreadable record still needs its pending cloud deletions.
        bool local_only = gw_config_read("cloud_v1", config_probe, sizeof(config_probe)) ==
                          ESP_ERR_NVS_NOT_FOUND;
        records_lock();
        mailbox_collect(local_only);
        records_unlock();
        char base[170], token[225], device[65];
        cJSON *cfg = cloud_config_load();
        snprintf(base, sizeof(base), "%s", strval(cfg, "url"));
        snprintf(device, sizeof(device), "%s", strval(cfg, "device_id"));
        snprintf(token, sizeof(token), "%s", strval(cfg, "token"));
        cJSON_Delete(cfg);
        if (!*device || !*token || strncmp(base, "https://", 8)) {
            __atomic_store_n(&transport, "none", __ATOMIC_RELAXED);
            report("unconfigured");
            delay = 15;
            continue;
        }
        bool wifi = gw_status_get().wifi_has_ip;
        bool allowed = !wifi && cloud_cellular_allowed();
        bool cellular = allowed && gw_modem_cellular_ready();
        int64_t *reconcile = cellular ? &cellular_reconcile : &wifi_reconcile;
        __atomic_store_n(&transport, wifi ? "wifi" : cellular ? "cellular" : "none", __ATOMIC_RELAXED);
        if ((!wifi && !cellular) || (wifi && !utc_now())) {
            report(wifi ? "waiting_clock" : allowed ? "waiting_cellular" : "waiting_network");
            delay = 5;
            continue;
        }
        records_lock();
        int n = record_slots();
        cJSON *item = NULL;
        for (int j = 0; j < n; j++) {
            int i = (cursor + j) % n;
            if (record_kind(i) != GW_IN)
                continue;
            cJSON *r = record_get(i);
            if (!r)
                continue;
            if (!strcmp(strval(r, "assembly_state"), "incomplete") && !flag(r, "deleted") &&
                !strcmp(strval(r, "boot"), boot_id()) && monotime() - numval(r, "tick") < 300) {
                cJSON_Delete(r);
                continue;
            }
            if (flag(r, "dirty") || !flag(r, "synced") ||
                (!flag(r, "deleted") && monotime() >= *reconcile)) {
                item = r;
                cursor = (i + 1) % n;
                if (flag(r, "synced") && !flag(r, "dirty"))
                    *reconcile = monotime() + (cellular ? 300 : 15);
                break;
            }
            cJSON_Delete(r);
        }
        records_unlock();
        if (!item) {
            delay = 3;
            report("idle");
            continue;
        }
        attempt_t attempt = {.error = "invalid_receipt"};
        bool clock_ready = utc_now() != 0;
        if (cellular && !clock_ready && (gw_status_get().wifi_has_ip || !cloud_cellular_allowed())) {
            delay = 1;
            cJSON_Delete(item);
            continue;
        }
        if (cellular && !clock_ready) {
            time_t now = gw_modem_cellular_time();
            if (now && !utc_now()) {
                struct timeval value = {.tv_sec = now};
                settimeofday(&value, NULL);
            }
            clock_ready = utc_now() != 0;
        }
        if (!clock_ready)
            attempt.error = "cellular_clock_failed";
        bool ok = clock_ready && sync_one(item, base, device, token, cellular, &attempt);
        if (!ok && !strcmp(attempt.error, "network_changed")) {
            delay = 1;
            cJSON_Delete(item);
            continue;
        }
        delay = ok ? 1 : delay < 60 ? delay * 2 : 120;
        if (!ok && attempt.retry_after > delay) delay = attempt.retry_after;
        server_retry_at = !ok && attempt.retry_after > 0 ? monotime() + attempt.retry_after : 0;
        records_lock();
        retry_until = ok ? 0 : monotime() + delay;
        if (!ok) {
            last_failure = attempt;
            failed_at = utc_now();
            snprintf(failed_message, sizeof(failed_message), "%.32s", strval(item, "id"));
        }
        records_unlock();
        report(ok ? "online" : clock_ready ? "retrying" : "waiting_clock");
        cJSON_Delete(item);
    }
}
void cloud_start(void)
{
    xTaskCreate(sync_task, "gw_cloud", 8192, NULL, 3, &cloud_task);
}
