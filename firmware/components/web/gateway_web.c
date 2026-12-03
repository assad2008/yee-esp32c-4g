#include "gateway_web.h"
#include "basic.h"
#include "cloud_client.h"
#include "config_store.h"
#include "driver/temperature_sensor.h"
#include "esp_flash.h"
#include "esp_heap_caps.h"
#include "esp_https_server.h"
#include "esp_image_format.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_crt_bundle.h"
#include "esp_timer.h"
#include "esp_tls.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lwip/inet.h"
#include "lwip/netdb.h"
#include "lwip/sockets.h"
#include "library.h"
#include "mailbox.h"
#include "modem_probe.h"
#include "runtime_status.h"
#include "scheduler.h"
#include "ui_manifest.h"
#include "wifi_manager.h"
#include <ctype.h>
#include <math.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/select.h>
#include <sys/time.h>
#include <unistd.h>
#define WEB_BODY_LIMIT (24u * 1024)
static char asset[161], candidate[161], test_id[33], test_session[33];
static int64_t test_exp;
static char ap_nonce[33], request_id[21];
static const char *base = "/api/v1";
static httpd_handle_t http_server;
static SemaphoreHandle_t web_lock;
static temperature_sensor_handle_t cpu_temp_sensor;
static int running_image_length(void);
static int cpu_load_percent(void);
static bool cpu_temperature_c(float *out);
bool web_is_http(httpd_req_t *r) { return r->handle == http_server; }
void gw_web_auth_init(void)
{
    auth_init();
    random_hex(ap_nonce, 16);
    gw_config_read("asset_base_url", asset, sizeof(asset));
}
bool gw_web_reset_usb(void) { return auth_reset_usb(); }
const char *web_setup_nonce(void) { return ap_nonce; }
bool web_asset_url(const char *s)
{
    if (strncmp(s, "https://", 8) || strlen(s) > 160 || s[strlen(s) - 1] != '/')
        return false;
    const char *host = s + 8,
               *p = host +
                    strspn(host, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789.-");
    if (host == p || *host == '.' || p[-1] == '.')
        return false;
    if (*p == ':') {
        char *end = NULL;
        long port = strtol(p + 1, &end, 10);
        if (port <= 0 || port > 65535)
            return false;
        p = end;
    }
    return *p == '/' && !strstr(p, "..") &&
           strspn(p, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789._-/") == strlen(p);
}
static const char *diagnostic_label(const char *code)
{
    static const struct { const char *code, *label; } reasons[] = {
        {"ready", "可接收短信"}, {"initializing", "正在检测模组"}, {"modem_offline", "模组未应答"},
        {"sim_unknown", "无法确认 SIM 身份"}, {"sim_absent", "未插入 SIM 卡"},
        {"sim_pin", "SIM 需要在现场解锁 PIN"}, {"sim_puk", "SIM 需要在现场解锁 PUK"},
        {"not_registered", "等待蜂窝网络注册"}, {"pdu_unavailable", "模组未进入 PDU 模式"},
        {"rx_unverified", "尚未验证读槽或直接上报能力"}, {"slot_pending", "模组仍有来信待补读"},
        {"storage_unavailable", "存储不可用或已转为只读"}, {"filesystem_low", "文件系统剩余空间不足"},
        {"inbox_low", "完整来信缓存接近预算上限"}, {"fragment_low", "长短信分片区接近预算上限"},
        {"slot_read_failed", "模组读槽失败"}, {"budget_full", "短信记录超过存储预算"},
        {"index_full", "记录索引已满"}, {"compact_failed", "日志整理失败"},
        {"filesystem_full", "文件系统空间已满"}, {"record_too_large", "本条记录超过单帧上限"},
        {"write_failed", "来信写入失败"}, {"assembly_full", "长短信组装已满"},
        {"receive_failed", "来信尚未完成落盘"}, {"token_rejected", "上报令牌无效，请核对设备和 Worker 配置"},
        {"device_mismatch", "设备 ID 与 Worker 配置不一致"}, {"device_forbidden", "设备上报身份被拒绝"}, {"rate_limited", "云端限流，等待重试"},
        {"content_conflict", "同一版本的短信内容存在冲突"}, {"stale_version", "云端已有更新的短信版本"},
        {"invalid_receipt", "云端回执格式、版本或摘要不匹配"}, {"not_archived", "云端尚无该短信记录"},
        {"cloud_storage", "云端数据库不可用"}, {"cloud_unconfigured", "Worker 缺少部署配置"},
        {"endpoint_error", "上报地址不存在或发生跳转"}, {"server_error", "云端服务异常"},
        {"request_rejected", "上报请求被拒绝"}, {"invalid_content", "上报内容未通过校验"},
        {"ack_write_failed", "云端已应答，本地回执保存失败"}, {"local_memory", "设备内存不足"},
        {"tls_failed", "TLS 握手或证书校验失败"}, {"dns_failed", "上报域名解析失败"},
        {"network_timeout", "上报连接超时"}, {"connect_failed", "无法连接上报服务"},
        {"cellular_unavailable", "蜂窝数据连接失败，请检查 SIM 卡流量和运营商 APN"},
        {"cellular_clock_failed", "蜂窝网络校时失败，等待重试"}
    };
    for (size_t i = 0; i < sizeof(reasons) / sizeof(*reasons); i++)
        if (!strcmp(code, reasons[i].code)) return reasons[i].label;
    return code;
}
void web_status_diagnostics(cJSON *s)
{
    gw_modem_identity(s);
    cloud_diagnostics(s);
    setstr(s, "cloud_status", cloud_health());
    setstr(s, "rx_description", diagnostic_label(strval(s, "rx_reason")));
    setstr(s, "rx_slot_description", diagnostic_label(strval(s, "rx_slot_error")));
    setstr(s, "cloud_error_description", diagnostic_label(strval(s, "cloud_last_error")));
}
static uint32_t socket_ipv4(const struct sockaddr_storage *s)
{
    if (s->ss_family == AF_INET)
        return ((const struct sockaddr_in *)s)->sin_addr.s_addr;
#if CONFIG_LWIP_IPV6
    if (s->ss_family == AF_INET6) {
        const struct sockaddr_in6 *a = (const struct sockaddr_in6 *)s;
        if (IN6_IS_ADDR_V4MAPPED(&a->sin6_addr)) {
            uint32_t ip;
            memcpy(&ip, a->sin6_addr.s6_addr + 12, 4);
            return ip;
        }
    }
#endif
    return 0;
}
static uint32_t local_ipv4(httpd_req_t *r)
{
    struct sockaddr_storage addr = {0};
    socklen_t len = sizeof(addr);
    return getsockname(httpd_req_to_sockfd(r), (struct sockaddr *)&addr, &len) ? 0 : socket_ipv4(&addr);
}
static bool form_origin_allowed(httpd_req_t *r, bool http)
{
    char origin[268], host[260];
    if (httpd_req_get_hdr_value_str(r, "Origin", origin, sizeof(origin)) != ESP_OK)
        return false;

    const char *authority;
    if (!strncmp(origin, "https://", 8))
        authority = origin + 8;
    else if (http && !strncmp(origin, "http://", 7))
        authority = origin + 7;
    else
        return false;
    if (!*authority)
        return false;

    // With TLS termination, the browser origin can differ from the upstream Host.
    if (http && httpd_req_get_hdr_value_len(r, "Sec-Fetch-Site")) {
        char site[16];
        return httpd_req_get_hdr_value_str(r, "Sec-Fetch-Site", site, sizeof(site)) == ESP_OK &&
               !strcmp(site, "same-origin");
    }
    if (httpd_req_get_hdr_value_str(r, "Host", host, sizeof(host)) == ESP_OK &&
        !strcmp(authority, host))
        return true;
    return http && httpd_req_get_hdr_value_str(r, "X-Forwarded-Host", host, sizeof(host)) == ESP_OK &&
           !strcmp(authority, host);
}
extern const char gw_desktop_css[];
extern const char gw_desktop_js[];

static esp_err_t desktop_asset(httpd_req_t *r, const char *mime, const char *content)
{
    httpd_resp_set_type(r, mime);
    return httpd_resp_sendstr(r, content);
}
static bool desktop_path(const char *path)
{
    static const char *const pages[] = {"/home", "/inbox", "/compose", "/outbox",
                                        "/scheduled", "/library", "/settings", "/logs",
                                        "/diagnostics"};
    for (size_t i = 0; i < sizeof(pages) / sizeof(*pages); i++) {
        if (!strcmp(path, pages[i]))
            return true;
    }

    const char *id;
    if (!strncmp(path, "/inbox/", sizeof("/inbox/") - 1))
        id = path + sizeof("/inbox/") - 1;
    else if (!strncmp(path, "/outbox/out_", sizeof("/outbox/out_") - 1))
        id = path + sizeof("/outbox/out_") - 1;
    else
        return false;
    return strlen(id) == 32 && strspn(id, "0123456789abcdef") == 32;
}
static esp_err_t desktop_page(httpd_req_t *r)
{
    httpd_resp_set_hdr(r, "Content-Security-Policy",
                       "default-src 'none'; script-src 'self'; style-src 'self'; connect-src 'self'; "
                       "base-uri 'none'; form-action 'self'; frame-ancestors 'none'");
    httpd_resp_set_type(r, "text/html; charset=utf-8");
    return httpd_resp_sendstr(
        r, "<!doctype html><html lang=zh-CN><head><meta charset=utf-8><meta name=viewport "
           "content='width=device-width,initial-scale=1'><title>短信网关</title>"
           "<link rel=stylesheet href='/ui/app.css'><script defer src='/ui/app.js'></script></head>"
           "<body><div id=app><main class=main><h1>短信网关</h1>"
           "<p><a href='/basic'>打开本机基础管理</a></p></main></div></body></html>");
}
static esp_err_t full(httpd_req_t *r)
{
    if (web_is_http(r) || !web_asset_url(asset))
        return desktop_page(r);
    char origin[162];
    snprintf(origin, sizeof(origin), "%s", asset);
    char *slash = strchr(origin + 8, '/');
    if (slash)
        *slash = 0;
    char policy[650];
    snprintf(policy, sizeof(policy),
             "default-src 'none'; script-src %s; style-src %s; connect-src 'self'; base-uri "
             "'none'; form-action 'self'; frame-ancestors 'none'",
             origin, origin);
    httpd_resp_set_hdr(r, "Content-Security-Policy", policy);
    char html[1700];
    snprintf(
        html, sizeof(html),
        "<!doctype html><html lang=zh-CN><meta charset=utf-8><meta name=viewport "
        "content='width=device-width,initial-scale=1'>"
        "<title>短信网关</title><link rel=stylesheet href='%s%s' crossorigin=anonymous integrity='%s'>"
        "<div id=app><h1>短信网关</h1><a href='/basic'>打开本机基础管理</a></div>"
        "<script defer src='%s%s' crossorigin=anonymous integrity='%s'></script></html>",
        asset, GW_UI_CSS_PATH, GW_UI_CSS_SRI, asset, GW_UI_JS_PATH, GW_UI_JS_SRI);
    httpd_resp_set_type(r, "text/html; charset=utf-8");
    return httpd_resp_sendstr(r, html);
}
static const char *reason(int n)
{
    switch (n) {
    case 200:
        return "200 OK";
    case 202:
        return "202 Accepted";
    case 400:
        return "400 Bad Request";
    case 401:
        return "401 Unauthorized";
    case 403:
        return "403 Forbidden";
    case 404:
        return "404 Not Found";
    case 409:
        return "409 Conflict";
    case 413:
        return "413 Content Too Large";
    case 415:
        return "415 Unsupported Media Type";
    case 422:
        return "422 Unprocessable Content";
    case 429:
        return "429 Too Many Requests";
    case 507:
        return "507 Insufficient Storage";
    default:
        return "503 Service Unavailable";
    }
}
static const char *errcode(int n)
{
    switch (n) {
    case 400:
        return "INVALID_REQUEST";
    case 401:
        return "AUTH_REQUIRED";
    case 403:
        return "SCOPE_DENIED";
    case 404:
        return "NOT_FOUND";
    case 409:
        return "CONFLICT";
    case 413:
        return "BODY_TOO_LARGE";
    case 415:
        return "JSON_REQUIRED";
    case 422:
        return "INVALID_INPUT";
    case 429:
        return "RATE_LIMITED";
    case 507:
        return "STORAGE_FULL";
    default:
        return "UNAVAILABLE";
    }
}
static const char *message(int n)
{
    switch (n) {
    case 400:
        return "请求字段或幂等键无效";
    case 401:
        return "请核对登录凭据";
    case 403:
        return "当前身份或配网接口无权执行此操作";
    case 404:
        return "记录或接口不存在";
    case 409:
        return "记录状态或请求内容冲突";
    case 413:
        return "请求正文超过上限";
    case 415:
        return "请使用 JSON 提交";
    case 422:
        return "请检查号码、字符、长度或配置值";
    case 429:
        return "已达到操作频率或发送限额";
    case 507:
        return "设备无法持久保存本次操作";
    default:
        return "设备暂时无法受理";
    }
}
static const char *failure_operation(const char *path)
{
    // Never record raw URLs, query parameters, credentials or submitted form data.
    const char *groups[] = {"/outbox", "/inbox", "/sms/preview", "/session", "/schedules",
        "/library", "/contacts", "/templates", "/backup",
        "/admin/keys", "/admin/settings", "/admin/password", "/admin/assets", "/settings/wifi",
        "/setup", "/diagnostics", "/status"};
    for (size_t i = 0; i < sizeof(groups) / sizeof(*groups); i++) {
        size_t n = strlen(groups[i]);
        if (!strncmp(path, groups[i], n) && strchr("/?", path[n])) return groups[i];
    }
    return "/other";
}
static void audit_failure(httpd_req_t *r, const char *path, int status, const char *reason)
{
    const char *owner = auth_machine(r);
    if (!owner) owner = auth_session(r) ? "admin" : "anonymous";
    bool persist = r->method != HTTP_GET && strcmp(owner, "anonymous") != 0;
    mailbox_failure(request_id, owner, failure_operation(path), status, *reason ? reason : errcode(status), persist);
}
static esp_err_t json_response(httpd_req_t *r, int status, cJSON *o)
{
    if (!o)
        o = cJSON_CreateObject();
    if (status >= 400) {
        const char *code = strval(o, "code");
        audit_failure(r, !strncmp(r->uri, "/api/v1/", 8) ? r->uri + 7 : r->uri, status, code);
        cJSON *e = cJSON_CreateObject();
        setstr(e, "code", *code ? code : errcode(status));
        setstr(e, "message", message(status));
        cJSON_AddItemToObject(o, "error", e);
        cJSON_DeleteItemFromObject(o, "code");
    }
    if (cJSON_IsObject(o)) {
        setstr(o, "request_id", request_id);
    }
    char *body = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    httpd_resp_set_status(r, reason(status));
    if (status == 429 || status == 503)
        httpd_resp_set_hdr(r, "Retry-After", "60");
    httpd_resp_set_type(r, "application/json; charset=utf-8");
    esp_err_t sent = httpd_resp_sendstr(r, body ? body : "{}");
    free(body);
    return sent;
}
static void query(httpd_req_t *r, const char *key, char *dest, size_t cap)
{
    char q[256];
    dest[0] = 0;
    if (httpd_req_get_url_query_str(r, q, sizeof(q)) == ESP_OK)
        httpd_query_key_value(q, key, dest, cap);
}
static bool cloud_settings_input(const cJSON *in)
{
    if (!in)
        return false;
    const char *fields[] = {"cloud_url", "device_id", "token", "history_url", "admin_url", "api_url"};
    for (size_t i = 0; i < sizeof(fields) / sizeof(*fields); i++)
        if (cJSON_HasObjectItem(in, fields[i]))
            return true;
    return false;
}
static int save_cloud_settings(cJSON *in)
{
    static const struct {
        const char *key, *field;
    } fields[] = {{"url", "cloud_url"}, {"device_id", "device_id"}, {"history_url", "history_url"},
                  {"admin_url", "admin_url"}, {"api_url", "api_url"}};
    cJSON *cfg = cJSON_CreateObject(), *previous = cloud_config_load();
    if (!cfg) {
        cJSON_Delete(previous);
        return 507;
    }
    for (size_t i = 0; i < sizeof(fields) / sizeof(*fields); i++)
        setstr(cfg, fields[i].key, strval(in, fields[i].field));
    const char *token = strval(in, "token");
    if (!*token)
        token = strval(previous, "token");
    setstr(cfg, "token", token);
    cJSON_Delete(previous);
    esp_err_t err = cloud_config_save(cfg);
    cJSON_Delete(cfg);
    if (err == ESP_OK) {
        cloud_notify_config();
        return 200;
    }
    return err == ESP_ERR_INVALID_ARG ? 422 : 507;
}
static cJSON *backup_export(void)
{
    cJSON *out = cJSON_CreateObject();
    char raw[512];
    if (!out)
        return NULL;
    setnum(out, "version", 1);
    setnum(out, "created", utc_now());
    if (gw_config_read("station", raw, sizeof(raw)) == ESP_OK && *raw) {
        cJSON *wifi = cJSON_Parse(raw);
        if (cJSON_IsObject(wifi))
            cJSON_AddItemToObject(out, "wifi", wifi);
        else
            cJSON_Delete(wifi);
    }
    cJSON *cloud = cloud_config_load();
    if (cloud)
        cJSON_AddItemToObject(out, "cloud", cloud);
    cJSON *settings = cJSON_AddObjectToObject(out, "settings");
    if (settings) {
        int offset = 480;
        if (gw_config_read("utc_offset", raw, sizeof(raw)) == ESP_OK)
            offset = atoi(raw);
        setnum(settings, "utc_offset", offset);
        raw[0] = 0;
        gw_config_read("asset_base_url", raw, sizeof(raw));
        setstr(settings, "asset_base_url", raw);
        int minute, day, client_minute, client_day;
        mailbox_limits(&minute, &day);
        mailbox_client_limits(&client_minute, &client_day);
        setnum(settings, "minute", minute);
        setnum(settings, "day", day);
        setnum(settings, "client_minute", client_minute);
        setnum(settings, "client_day", client_day);
        setflag(settings, "allow_cellular_sync", cloud_cellular_allowed());
    }
    cJSON *library = library_page();
    if (library)
        cJSON_AddItemToObject(out, "library", library);
    cJSON *api_keys = auth_keys_backup();
    if (api_keys)
        cJSON_AddItemToObject(out, "api_keys", api_keys);
    return out;
}
static int backup_import(const cJSON *in)
{
    if (!cJSON_IsObject(in) || numval(in, "version") != 1)
        return 422;
    const cJSON *wifi = cJSON_GetObjectItemCaseSensitive(in, "wifi");
    if (wifi) {
        if (!cJSON_IsObject(wifi) || strlen(strval(wifi, "ssid")) > 32 ||
            strlen(strval(wifi, "pass")) > 63)
            return 422;
        cJSON *station = cJSON_CreateObject();
        setstr(station, "ssid", strval(wifi, "ssid"));
        setstr(station, "pass", strval(wifi, "pass"));
        char *raw = cJSON_PrintUnformatted(station);
        bool ok = raw && gw_config_write("station", raw) == ESP_OK;
        free(raw);
        cJSON_Delete(station);
        if (!ok)
            return 507;
    }
    const cJSON *cloud = cJSON_GetObjectItemCaseSensitive(in, "cloud");
    if (cloud) {
        cJSON *copy = cJSON_Duplicate(cloud, true);
        if (!cJSON_IsObject(copy)) {
            cJSON_Delete(copy);
            return 422;
        }
        if (!*strval(copy, "token")) {
            cJSON *previous = cloud_config_load();
            setstr(copy, "token", strval(previous, "token"));
            cJSON_Delete(previous);
        }
        esp_err_t err = cloud_config_save(copy);
        cJSON_Delete(copy);
        if (err == ESP_ERR_INVALID_ARG)
            return 422;
        if (err != ESP_OK)
            return 507;
        cloud_notify_config();
    }
    const cJSON *settings = cJSON_GetObjectItemCaseSensitive(in, "settings");
    if (settings) {
        if (!cJSON_IsObject(settings))
            return 422;
        const cJSON *asset_value = cJSON_GetObjectItemCaseSensitive(settings, "asset_base_url");
        if (asset_value) {
            if (!cJSON_IsString(asset_value) ||
                (*asset_value->valuestring && !web_asset_url(asset_value->valuestring)))
                return 422;
            if (gw_config_write("asset_base_url", asset_value->valuestring) != ESP_OK)
                return 507;
            snprintf(asset, sizeof(asset), "%s", asset_value->valuestring);
        }
        const cJSON *zone = cJSON_GetObjectItemCaseSensitive(settings, "utc_offset");
        if (zone) {
            if (!cJSON_IsNumber(zone) || zone->valueint < -720 || zone->valueint > 840 ||
                zone->valueint % 15)
                return 422;
            char value[8];
            snprintf(value, sizeof(value), "%d", zone->valueint);
            if (gw_config_write("utc_offset", value) != ESP_OK)
                return 507;
        }
        const cJSON *minute = cJSON_GetObjectItemCaseSensitive(settings, "minute");
        const cJSON *day = cJSON_GetObjectItemCaseSensitive(settings, "day");
        const cJSON *client_minute = cJSON_GetObjectItemCaseSensitive(settings, "client_minute");
        const cJSON *client_day = cJSON_GetObjectItemCaseSensitive(settings, "client_day");
        if (minute || day || client_minute || client_day) {
            int m = minute && cJSON_IsNumber(minute) ? minute->valueint : 5;
            int d = day && cJSON_IsNumber(day) ? day->valueint : 50;
            int cm = client_minute && cJSON_IsNumber(client_minute) ? client_minute->valueint : 3;
            int cd = client_day && cJSON_IsNumber(client_day) ? client_day->valueint : 30;
            if (m < 1 || m > 100 || d < m || d > 10000 || cm < 1 || cm > 100 ||
                cd < cm || cd > 10000)
                return 422;
            char value[56];
            snprintf(value, sizeof(value), "%d/%d/%d/%d", m, d, cm, cd);
            if (gw_config_write("limits", value) != ESP_OK)
                return 507;
        }
        const cJSON *cellular = cJSON_GetObjectItemCaseSensitive(settings, "allow_cellular_sync");
        if (cellular) {
            if (!cJSON_IsBool(cellular))
                return 422;
            if (cloud_set_cellular_allowed(cJSON_IsTrue(cellular)) != ESP_OK)
                return 507;
        }
    }
    const cJSON *library = cJSON_GetObjectItemCaseSensitive(in, "library");
    if (library) {
        int status = library_import(library);
        if (status)
            return status;
    }
    const cJSON *api_keys = cJSON_GetObjectItemCaseSensitive(in, "api_keys");
    if (api_keys && !auth_keys_restore(api_keys))
        return 422;
    return 200;
}
static int network_probe(const cJSON *in, cJSON **out)
{
    const char *host = strval(in, "host");
    int port = numval(in, "port");
    bool want_tls = flag(in, "tls");
    if (!*host || strlen(host) > 120 || port < 1 || port > 65535 ||
        strspn(host, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-_") !=
            strlen(host))
        return 422;
    *out = cJSON_CreateObject();
    if (!*out)
        return 507;
    cJSON *dns = cJSON_AddObjectToObject(*out, "dns");
    cJSON *tcp = cJSON_AddObjectToObject(*out, "tcp");
    cJSON *tls = cJSON_AddObjectToObject(*out, "tls");
    char port_text[8];
    snprintf(port_text, sizeof(port_text), "%d", port);
    struct addrinfo hints = {.ai_family = AF_INET, .ai_socktype = SOCK_STREAM},
                    *resolved = NULL;
    int64_t start = esp_timer_get_time() / 1000;
    int error = getaddrinfo(host, port_text, &hints, &resolved);
    bool dns_ok = error == 0 && resolved != NULL;
    setflag(dns, "ok", dns_ok);
    setnum(dns, "ms", esp_timer_get_time() / 1000 - start);
    if (!dns_ok) {
        setstr(dns, "error", "dns_failed");
        setflag(tcp, "ok", false);
        setstr(tcp, "error", "dns_failed");
        setflag(tls, "ok", false);
        setstr(tls, "error", "dns_failed");
        if (resolved)
            freeaddrinfo(resolved);
        return 200;
    }
    struct sockaddr_in target;
    memcpy(&target, resolved->ai_addr, sizeof(target));
    char address[16];
    inet_ntoa_r(target.sin_addr, address, sizeof(address));
    setstr(dns, "address", address);
    freeaddrinfo(resolved);
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    bool tcp_ok = false;
    if (fd >= 0) {
        fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
        start = esp_timer_get_time() / 1000;
        int connected = connect(fd, (struct sockaddr *)&target, sizeof(target));
        if (!connected)
            tcp_ok = true;
        else if (errno == EINPROGRESS) {
            fd_set writable;
            FD_ZERO(&writable);
            FD_SET(fd, &writable);
            struct timeval timeout = {.tv_sec = 3};
            if (select(fd + 1, NULL, &writable, NULL, &timeout) > 0) {
                int socket_error = 0;
                socklen_t length = sizeof(socket_error);
                if (!getsockopt(fd, SOL_SOCKET, SO_ERROR, &socket_error, &length))
                    tcp_ok = socket_error == 0;
            }
        }
        close(fd);
    }
    setflag(tcp, "ok", tcp_ok);
    setnum(tcp, "ms", esp_timer_get_time() / 1000 - start);
    if (!tcp_ok)
        setstr(tcp, "error", "tcp_failed");
    setflag(tls, "ok", false);
    if (!want_tls) {
        setstr(tls, "error", "not_requested");
        return 200;
    }
    if (!tcp_ok) {
        setstr(tls, "error", "tcp_failed");
        return 200;
    }
    esp_tls_cfg_t cfg = {
        .timeout_ms = 3000, .crt_bundle_attach = esp_crt_bundle_attach};
    esp_tls_t *session = esp_tls_init();
    start = esp_timer_get_time() / 1000;
    bool tls_ok = session && esp_tls_conn_new_sync(host, strlen(host), port, &cfg, session) == 0;
    if (session)
        esp_tls_conn_destroy(session);
    setflag(tls, "ok", tls_ok);
    setnum(tls, "ms", esp_timer_get_time() / 1000 - start);
    if (!tls_ok)
        setstr(tls, "error", "tls_failed");
    return 200;
}
static int route(httpd_req_t *r, bool ap, const char *p, int method, cJSON *in, cJSON **out, bool form)
{
    bool get = method == HTTP_GET, post = method == HTTP_POST, del = method == HTTP_DELETE,
         patch = method == HTTP_PATCH;
    const char *csrf = auth_session(r);
    char token[70] = "";
    if (form)
        snprintf(token, sizeof(token), "%s", strval(in, "csrf"));
    else
        httpd_req_get_hdr_value_str(r, "X-CSRF-Token", token, sizeof(token));
    if (ap) {
        if (get && !strcmp(p, "/setup")) {
            *out = wifi_status();
            setstr(*out, "csrf", ap_nonce);
            return 200;
        }
        if (get && !strcmp(p, "/setup/networks")) {
            bool scanning;
            *out = wifi_networks(&scanning);
            if (!*out)
                return 503;
            if (scanning)
                httpd_resp_set_hdr(r, "Retry-After", "2");
            return scanning ? 202 : 200;
        }
        if (post && !strcmp(p, "/setup/wifi") && fixed_equal(ap_nonce, token))
            return wifi_trial(strval(in, "ssid"), strval(in, "password")) ? 202 : 422;
        return 403;
    }
    if (get && !strcmp(p, "/session")) {
        *out = cJSON_CreateObject();
        setflag(*out, "claimed", true);
        setflag(*out, "authenticated", csrf != NULL);
        if (csrf)
            setstr(*out, "csrf", csrf);
        return 200;
    }
    if (post && !strcmp(p, "/session")) {
        if (auth_throttled())
            return 429;
        return auth_login(r, strval(in, "username"), strval(in, "password")) ? 200 : 401;
    }
    const char *machine = auth_machine(r);
    if (!machine && !csrf)
        return 401;
    if (!get && !machine && !fixed_equal(csrf, token))
        return 403;
    const char *owner = machine ? machine : "admin";
    if (post && !strcmp(p, "/outbox")) {
        if (!form && (cJSON_GetArraySize(in) != 2 ||
                      !cJSON_IsString(cJSON_GetObjectItemCaseSensitive(in, "to")) ||
                      !cJSON_IsString(cJSON_GetObjectItemCaseSensitive(in, "text"))))
            return 400;
        char key[66] = "";
        if (form)
            snprintf(key, sizeof(key), "%s", strval(in, "key"));
        else
            httpd_req_get_hdr_value_str(r, "Idempotency-Key", key, sizeof(key));
        records_lock();
        int n = mailbox_enqueue(owner, key, in, out);
        records_unlock();
        if (n == 409) {
            *out = cJSON_CreateObject();
            setstr(*out, "code", "IDEMPOTENCY_CONFLICT");
        }
        if (n == 202) {
            static char loc[80];
            snprintf(loc, sizeof(loc), "/api/v1/outbox/%s", strval(*out, "id"));
            httpd_resp_set_hdr(r, "Location", loc);
        }
        return n;
    }
    if (get && !strncmp(p, "/outbox/", 8)) {
        records_lock();
        int i = record_find(p + 8);
        cJSON *o = record_kind(i) == GW_OUT ? record_get(i) : NULL;
        if (o && (!machine || !strcmp(strval(o, "owner"), machine)) && (!flag(o, "deleted") || machine))
            *out = mailbox_public(o, !machine, true);
        cJSON_Delete(o);
        records_unlock();
        return *out ? 200 : 404;
    }
    if (machine)
        return 403;
    if (get && !strcmp(p, "/backup")) {
        httpd_resp_set_hdr(r, "Content-Disposition", "attachment; filename=\"gateway-backup.json\"");
        *out = backup_export();
        return *out ? 200 : 507;
    }
    if (post && !strcmp(p, "/backup"))
        return backup_import(in);
    if (get && !strcmp(p, "/schedules")) {
        *out = scheduler_page();
        return 200;
    }
    if (post && !strcmp(p, "/schedules"))
        return scheduler_create(in, out);
    if (patch && !strncmp(p, "/schedules/", 11))
        return scheduler_update(p + 11, in, out);
    if (del && !strncmp(p, "/schedules/", 11))
        return scheduler_cancel(p + 11);
    if (get && !strcmp(p, "/library")) {
        *out = library_page();
        return *out ? 200 : 507;
    }
    if (post && !strcmp(p, "/contacts"))
        return library_create("contacts", in, out);
    if (post && !strcmp(p, "/contacts/touch")) {
        library_touch(strval(in, "phone"));
        return 200;
    }
    if (patch && !strncmp(p, "/contacts/", 10))
        return library_update("contacts", p + 10, in, out);
    if (del && !strncmp(p, "/contacts/", 10))
        return library_delete("contacts", p + 10);
    if (post && !strcmp(p, "/templates"))
        return library_create("templates", in, out);
    if (patch && !strncmp(p, "/templates/", 11))
        return library_update("templates", p + 11, in, out);
    if (del && !strncmp(p, "/templates/", 11))
        return library_delete("templates", p + 11);
    if (post && !strncmp(p, "/outbox/out_", 12) && strlen(p) == 51 && !strcmp(p + 44, "/cancel")) {
        char id[37];
        memcpy(id, p + 8, 36);
        id[36] = 0;
        return mailbox_cancel(id);
    }
    if (del && !strcmp(p, "/session")) {
        auth_logout(r);
        return 200;
    }
    if (post && !strcmp(p, "/diagnostics/probe"))
        return network_probe(in, out);
    if (get && !strcmp(p, "/diagnostics/audit")) {
        *out = mailbox_audit_page();
        return 200;
    }
    if (post && !strcmp(p, "/diagnostics/refresh")) {
        static int64_t last = -10;
        if (monotime() - last < 10)
            return 429;
        last = monotime();
        gw_modem_refresh();
        return 202;
    }
    if (get && !strcmp(p, "/status")) {
        records_lock();
        *out = mailbox_status();
        records_unlock();
        cJSON *net = wifi_status();
        setflag(*out, "wifi_has_ip", flag(net, "wifi_has_ip"));
        cJSON_AddItemToObject(*out, "network", net);
        web_status_diagnostics(*out);
        setnum(*out, "rx_errors", gw_modem_rx_errors());
        setflag(*out, "modem_responding", gw_status_get().modem_responding);
        setnum(*out, "largest_free_block",
               heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
        setnum(*out, "free_heap", esp_get_free_heap_size());
        setnum(*out, "min_heap", esp_get_minimum_free_heap_size());
        setnum(*out, "last_cloud_ack_at", cloud_last_ack());
        setnum(*out, "now", utc_now());
        setnum(*out, "uptime", monotime());
        setnum(*out, "cpu_percent", cpu_load_percent());
        float cpu_temp;
        if (cpu_temperature_c(&cpu_temp))
            setnum(*out, "cpu_temp_c", roundf(cpu_temp));
        const esp_partition_t *running = esp_ota_get_running_partition();
        if (running) {
            setstr(*out, "app_partition", running->label);
            setnum(*out, "app_partition_size", running->size);
        }
        int image = running_image_length();
        if (image > 0)
            setnum(*out, "app_image_size", image);
        uint32_t flash_size = 0;
        if (esp_flash_get_size(NULL, &flash_size) == ESP_OK)
            setnum(*out, "flash_size", flash_size);
        setstr(*out, "firmware", "1.0.0");
        setstr(*out, "ui_version", "0.1.0");
        return 200;
    }
    if (get && (!strcmp(p, "/outbox") || !strcmp(p, "/inbox"))) {
        bool inbox = p[1] == 'i';
        char cursor[16], limit[8], offset[16], filter[96], unread[8];
        query(r, "cursor", cursor, sizeof(cursor));
        query(r, "limit", limit, sizeof(limit));
        query(r, "offset", offset, sizeof(offset));
        query(r, inbox ? "from" : "status", filter, sizeof(filter));
        query(r, "unread", unread, sizeof(unread));
        int count = *limit ? atoi(limit) : 20;
        int skip = *offset ? atoi(offset) : 0;
        bool with_total = *offset != 0;
        if (count < 1 || count > 50 || skip < 0)
            return 422;
        records_lock();
        *out = mailbox_page(inbox ? GW_IN : GW_OUT, strtoul(cursor, NULL, 10), skip, count, filter,
                            !strcmp(unread, "true"), with_total);
        records_unlock();
        return 200;
    }
    if (!strncmp(p, "/inbox/", 7) || !strncmp(p, "/outbox/", 8)) {
        bool inbox = p[1] == 'i';
        const char *id = p + (inbox ? 7 : 8);
        int status = 404;
        records_lock();
        int i = record_find(id);
        if (record_kind(i) == (inbox ? GW_IN : GW_OUT)) {
            if (get) {
                cJSON *r = record_get(i);
                if (r && !flag(r, "deleted")) {
                    *out = mailbox_public(r, true, true);
                    status = 200;
                }
                cJSON_Delete(r);
            } else if (del ||
                       (patch && inbox && (form || cJSON_IsBool(cJSON_GetObjectItem(in, "read")))))
                status = mailbox_edit(id, del, flag(in, "read") || !strcmp(strval(in, "read"), "true"),
                                      flag(in, "confirm") || !strcmp(strval(in, "confirm"), "yes"));
        }
        records_unlock();
        return status;
    }
    if (post && !strcmp(p, "/sms/preview")) {
        gw_pdus_t *d = calloc(1, sizeof(*d));
        if (!d)
            return 503;
        const char *err = gw_encode("+12025550123", strval(in, "text"), 0, d);
        *out = cJSON_CreateObject();
        if (err)
            setstr(*out, "code", err);
        else {
            setstr(*out, "encoding", d->gsm ? "GSM-7" : "UCS-2");
            setnum(*out, "parts_total", d->count);
        }
        free(d);
        return err ? 422 : 200;
    }
    if (get && !strcmp(p, "/settings/wifi")) {
        *out = wifi_status();
        return 200;
    }
    if (post && !strcmp(p, "/settings/wifi/test"))
        return wifi_trial(strval(in, "ssid"), strval(in, "password")) ? 202 : 422;
    if (get && !strcmp(p, "/admin/keys")) {
        *out = auth_keys();
        return 200;
    }
    if (post && !strcmp(p, "/admin/keys")) {
        *out = auth_issue(strval(in, "owner"));
        return *out ? 200 : 422;
    }
    if (del && !strncmp(p, "/admin/keys/", 12))
        return auth_revoke(p + 12) ? 200 : 404;
    if (post && !strcmp(p, "/admin/password"))
        return auth_change(strval(in, "old"), strval(in, "password")) ? 200 : 403;
    if (get && !strcmp(p, "/admin/settings")) {
        int m, d;
        mailbox_limits(&m, &d);
        *out = cJSON_CreateObject();
        setnum(*out, "minute", m);
        setnum(*out, "day", d);
        int cm, cd;
        mailbox_client_limits(&cm, &cd);
        setnum(*out, "client_minute", cm);
        setnum(*out, "client_day", cd);
        char zone[8];
        int offset = gw_config_read("utc_offset", zone, sizeof(zone)) == ESP_OK ? atoi(zone) : 480;
        setnum(*out, "utc_offset", offset);
        setstr(*out, "asset_base_url", asset);
        setflag(*out, "allow_cellular_sync", cloud_cellular_allowed());
        cJSON *cloud = cloud_config_load();
        setstr(*out, "cloud_url", strval(cloud, "url"));
        setstr(*out, "device_id", strval(cloud, "device_id"));
        setstr(*out, "history_url", strval(cloud, "history_url"));
        setstr(*out, "admin_url", strval(cloud, "admin_url"));
        setstr(*out, "api_url", strval(cloud, "api_url"));
        setflag(*out, "token_set", *strval(cloud, "token") != 0);
        cJSON_Delete(cloud);
        return 200;
    }
    if (post && !strcmp(p, "/admin/assets/test")) {
        const char *url = strval(in, "asset_base_url");
        if (!web_asset_url(url))
            return 422;
        strcpy(candidate, url);
        strcpy(test_session, csrf);
        random_hex(test_id, 16);
        test_exp = monotime() + 180;
        *out = cJSON_CreateObject();
        setstr(*out, "test_id", test_id);
        setstr(*out, "js", GW_UI_JS_PATH);
        setstr(*out, "js_sri", GW_UI_JS_SRI);
        setstr(*out, "css", GW_UI_CSS_PATH);
        setstr(*out, "css_sri", GW_UI_CSS_SRI);
        return 200;
    }
    if (patch && !strcmp(p, "/admin/settings")) {
        if (cloud_settings_input(in))
            return save_cloud_settings(in);
        const cJSON *cellular = cJSON_GetObjectItemCaseSensitive(in, "allow_cellular_sync");
        if (cellular) {
            const char *value = strval(in, "allow_cellular_sync");
            if (form ? (strcmp(value, "yes") && strcmp(value, "no")) : !cJSON_IsBool(cellular))
                return 422;
            bool allowed = form ? !strcmp(value, "yes") : cJSON_IsTrue(cellular);
            return cloud_set_cellular_allowed(allowed) == ESP_OK ? 200 : 507;
        }
        if (cJSON_HasObjectItem(in, "utc_offset")) {
            int z = numval(in, "utc_offset");
            if (!cJSON_IsNumber(cJSON_GetObjectItem(in, "utc_offset")) || z < -720 || z > 840 || z % 15)
                return 422;
            char v[8];
            snprintf(v, sizeof(v), "%d", z);
            return gw_config_write("utc_offset", v) == ESP_OK ? 200 : 507;
        }
        if (cJSON_HasObjectItem(in, "reset_assets") || cJSON_HasObjectItem(in, "test_id")) {
            bool reset = flag(in, "reset_assets") || !strcmp(strval(in, "reset_assets"), "yes");
            if (!reset && (!*test_id || test_exp <= monotime() || !fixed_equal(csrf, test_session) ||
                           !fixed_equal(test_id, strval(in, "test_id"))))
                return 403;
            if (gw_config_write("asset_base_url", reset ? "" : candidate) != ESP_OK)
                return 507;
            strcpy(asset, reset ? "" : candidate);
            test_id[0] = 0;
            return 200;
        }
        int m = numval(in, "minute"), d = numval(in, "day");
        if (form) {
            m = atoi(strval(in, "minute"));
            d = atoi(strval(in, "day"));
        }
        if (m < 1 || m > 100 || d < m || d > 10000)
            return 422;
        int cm, cd;
        mailbox_client_limits(&cm, &cd);
        if (cJSON_HasObjectItem(in, "client_minute"))
            cm = numval(in, "client_minute");
        if (cJSON_HasObjectItem(in, "client_day"))
            cd = numval(in, "client_day");
        if (cm < 1 || cm > 100 || cd < cm || cd > 10000)
            return 422;
        char buf[56];
        snprintf(buf, sizeof(buf), "%d/%d/%d/%d", m, d, cm, cd);
        return gw_config_write("limits", buf) == ESP_OK ? 200 : 507;
    }
    return 404;
}
// This page can contact exactly the candidate origin. Candidate JavaScript is
// fetched as data with SRI, never attached to the document as a script.
static esp_err_t verify_assets(httpd_req_t *r)
{
    const char *csrf = auth_session(r);
    char requested[34];
    query(r, "test", requested, sizeof(requested));
    if (!csrf || !*test_id || monotime() >= test_exp || !fixed_equal(requested, test_id) ||
        !fixed_equal(csrf, test_session))
        return json_response(r, 403, NULL);
    char origin[162], nonce[33], policy[512];
    random_hex(nonce, 16);
    snprintf(origin, sizeof(origin), "%s", candidate);
    char *slash = strchr(origin + 8, '/');
    if (slash)
        *slash = 0;
    snprintf(policy, sizeof(policy),
             "default-src 'none'; script-src 'nonce-%s'; style-src 'unsafe-inline'; connect-src 'self' "
             "%s; base-uri 'none'; frame-ancestors 'none'",
             nonce, origin);
    httpd_resp_set_hdr(r, "Content-Security-Policy", policy);
    httpd_resp_set_type(r, "text/html; charset=utf-8");
    char *page = malloc(3600);
    if (!page)
        return json_response(r, 503, NULL);
    int size = snprintf(
        page, 3600,
        "<!doctype html><html lang=zh-CN><meta charset=utf-8><meta name=viewport "
        "content='width=device-width,initial-scale=1'>"
        "<title>校验前端资源</title><style>body{font:16px/1.7 "
        "system-ui;background:#edf2eb;color:#214233;padding:6vw}main{max-width:560px;margin:8vh "
        "auto;background:white;padding:24px;border-radius:16px}a{color:#256744}</style>"
        "<main><h1>校验前端资源</h1><p id=state role=status>正在核对脚本和样式的完整性…</p><p><a "
        "href='/'>打开管理首页</a>　<a href='/basic?box=settings'>返回本机设置</a></p></main>"
        "<script nonce='%s'>(async()=>{const s=document.querySelector('#state');try{for(const "
        "[path,hash] of [['%s','%s'],['%s','%s']]){"
        "const r=await "
        "fetch('%s'+path,{credentials:'omit',redirect:'error',referrerPolicy:'no-referrer',integrity:"
        "hash,cache:'no-store',signal:AbortSignal.timeout(12000)});"
        "if(!r.ok)throw Error();await r.arrayBuffer()}const r=await "
        "fetch('/api/v1/admin/settings',{method:'PATCH',headers:{'Content-Type':'application/"
        "json','X-CSRF-Token':'%s'},body:JSON.stringify({test_id:'%s'})});"
        "if(!r.ok)throw "
        "Error();s.textContent='校验通过，已保存新的资源地址。'}catch{s.textContent='"
        "校验未完成，原设置已保留。请检查地址、跨域响应头、超时或文件版本。'}})()</script></html>",
        nonce, GW_UI_JS_PATH, GW_UI_JS_SRI, GW_UI_CSS_PATH, GW_UI_CSS_SRI, candidate, csrf, test_id);
    esp_err_t e = size > 0 && size < 3600 ? httpd_resp_send(r, page, size) : ESP_FAIL;
    free(page);
    return e;
}
static int running_image_length(void)
{
    static bool known;
    static int length = -1;
    if (known)
        return length;
    const esp_partition_t *part = esp_ota_get_running_partition();
    if (part) {
        const esp_partition_pos_t pos = {.offset = part->address, .size = part->size};
        esp_image_metadata_t meta;
        if (esp_image_get_metadata(&pos, &meta) == ESP_OK)
            length = (int)meta.image_len;
    }
    known = true;
    return length;
}
static int cpu_load_percent(void)
{
#if CONFIG_FREERTOS_GENERATE_RUN_TIME_STATS
    UBaseType_t capacity = uxTaskGetNumberOfTasks() + 2;
    TaskStatus_t *tasks = malloc(capacity * sizeof(*tasks));
    if (!tasks)
        return -1;
    configRUN_TIME_COUNTER_TYPE total = 0, idle = 0;
    UBaseType_t count = uxTaskGetSystemState(tasks, capacity, &total);
    for (UBaseType_t i = 0; i < count; i++)
        if (tasks[i].pcTaskName && !strncmp(tasks[i].pcTaskName, "IDLE", 4))
            idle += tasks[i].ulRunTimeCounter;
    free(tasks);
    if (!total || idle > total)
        return -1;
    static configRUN_TIME_COUNTER_TYPE previous_total, previous_idle;
    static int64_t previous_time;
    static int cached = -1;
    int64_t now = monotime();
    if (previous_total && now > previous_time) {
        if (total > previous_total && idle >= previous_idle) {
            uint64_t elapsed = (uint64_t)(total - previous_total);
            uint64_t idle_elapsed = (uint64_t)(idle - previous_idle);
            cached = idle_elapsed > elapsed ? 0
                                            : (int)((elapsed - idle_elapsed) * 100 / elapsed);
        }
        previous_total = total;
        previous_idle = idle;
        previous_time = now;
    }
    if (cached < 0) {
        uint64_t total64 = total, idle64 = idle;
        cached = (int)((total64 - idle64) * 100 / total64);
    }
    return cached > 100 ? 100 : cached;
#else
    return -1;
#endif
}
static bool cpu_temperature_c(float *out)
{
    return cpu_temp_sensor &&
           temperature_sensor_get_celsius(cpu_temp_sensor, out) == ESP_OK;
}
static esp_err_t dispatch(httpd_req_t *r, bool ap, bool http, char *body)
{
    strcpy(request_id, "req_");
    random_hex(request_id + 4, 8);
    httpd_resp_set_hdr(r, "Cache-Control", "no-store");
    httpd_resp_set_hdr(r, "Referrer-Policy", "same-origin");
    httpd_resp_set_hdr(r, "X-Content-Type-Options", "nosniff");
    httpd_resp_set_hdr(r, "X-Frame-Options", "DENY");
    char path[140];
    size_t n = strcspn(r->uri, "?");
    if (n >= sizeof(path))
        return json_response(r, 404, NULL);
    memcpy(path, r->uri, n);
    path[n] = 0;
    bool form = !strcmp(path, "/basic/action") && r->method == HTTP_POST;
    if (r->method == HTTP_GET) {
        if (!ap && !strcmp(path, "/ui/app.css"))
            return desktop_asset(r, "text/css; charset=utf-8", gw_desktop_css);
        if (!ap && !strcmp(path, "/ui/app.js"))
            return desktop_asset(r, "text/javascript; charset=utf-8", gw_desktop_js);
        if (!ap && !strcmp(path, "/assets/check"))
            return verify_assets(r);
        if (!strcmp(path, "/"))
            return ap ? basic_page(r, true, NULL) : full(r);
        if (!ap && desktop_path(path))
            return full(r);
        if (!strcmp(path, "/setup") || (!ap && !strcmp(path, "/basic")))
            return basic_page(r, ap, NULL);
    }
    if (!form && (strncmp(path, base, 7) || path[7] != '/'))
        return json_response(r, 404, NULL);
    if (form && !form_origin_allowed(r, http))
        return json_response(r, 403, NULL);
    if (r->content_len > WEB_BODY_LIMIT)
        return json_response(r, 413, NULL);
    cJSON *in = NULL, *out = NULL;
    if (r->content_len) {
        char type[80] = "";
        httpd_req_get_hdr_value_str(r, "Content-Type", type, sizeof(type));
        if (form ? strncmp(type, "application/x-www-form-urlencoded", 33)
                 : strncmp(type, "application/json", 16))
            return json_response(r, 415, NULL);
        if (!body)
            return json_response(r, 503, NULL);
        if (!memchr(body, 0, r->content_len) && !strstr(body, "\\u0000"))
            in = form ? basic_decode(body) : cJSON_ParseWithOpts(body, NULL, true);
        if (!cJSON_IsObject(in)) {
            cJSON_Delete(in);
            return json_response(r, 400, NULL);
        }
    } else
        in = cJSON_CreateObject();
    const char *p = form ? strval(in, "action") : path + 7;
    int method = r->method;
    if (form) {
        const char *op = strval(in, "method");
        method = !strcmp(op, "DELETE") ? HTTP_DELETE : !strcmp(op, "PATCH") ? HTTP_PATCH : HTTP_POST;
    }
    int code = route(r, ap, p, method, in, &out, form);
    if (!ap && method != HTTP_GET && code < 300 && strcmp(p, "/sms/preview") &&
        strcmp(p, "/diagnostics/refresh")) {
        const char *client = auth_machine(r);
        const char *target = p;
        char outbox_target[86];
        if (!strcmp(p, "/outbox") && *strval(out, "id")) {
            snprintf(outbox_target, sizeof(outbox_target), "/outbox/%s", strval(out, "id"));
            target = outbox_target;
        }
        mailbox_audit(request_id, client ? client : "admin", target, code);
    }
    if (form) {
        if (code >= 400) audit_failure(r, p, code, strval(out, "code"));
        if (code < 300) {
            if (!strcmp(p, "/sms/preview")) {
                const char *csrf = auth_session(r);
                esp_err_t e = basic_confirm(r, in, out, csrf);
                cJSON_Delete(in);
                cJSON_Delete(out);
                return e;
            }
            if (!strcmp(p, "/admin/keys") && *strval(out, "token")) {
                char once[160];
                snprintf(once, sizeof(once), "业务 Key 仅显示一次，请复制保存：%s",
                         strval(out, "token"));
                cJSON_Delete(in);
                cJSON_Delete(out);
                return basic_page(r, false, once);
            }
            static char loc[130];
            const char *dest = ap ? "/setup" : "/basic";
            if (!strcmp(p, "/admin/assets/test")) {
                snprintf(loc, sizeof(loc), "/assets/check?test=%s", test_id);
                dest = loc;
            } else if (!strcmp(p, "/outbox") && out) {
                snprintf(loc, sizeof(loc), "/basic?box=outbox&id=%s", strval(out, "id"));
                dest = loc;
            } else if ((!strcmp(p, "/admin/settings") && cJSON_HasObjectItem(in, "allow_cellular_sync")) ||
                       !strcmp(p, "/setup/wifi") || !strcmp(p, "/settings/wifi/test"))
                dest = ap ? "/setup?trial=1" : "/basic?box=settings";
            httpd_resp_set_status(r, "303 See Other");
            httpd_resp_set_hdr(r, "Location", dest);
            cJSON_Delete(in);
            cJSON_Delete(out);
            return httpd_resp_sendstr(r, "");
        }
        char notice[120];
        snprintf(notice, sizeof(notice), "操作未完成 · %s",
                 out && *strval(out, "code") ? strval(out, "code") : errcode(code));
        httpd_resp_set_status(r, reason(code));
        cJSON_Delete(in);
        cJSON_Delete(out);
        return basic_page(r, ap, notice);
    }
    cJSON_Delete(in);
    return json_response(r, code, out);
}
static esp_err_t handle_request(httpd_req_t *r)
{
    uint32_t local = local_ipv4(r);
    bool http = web_is_http(r);
    bool ap = wifi_is_ap(local);
    if (!ap && !wifi_is_station_address(local)) {
        httpd_resp_set_status(r, "403 Forbidden");
        return httpd_resp_sendstr(r, "Forbidden");
    }

    char *body = NULL;
    if (r->content_len && r->content_len <= WEB_BODY_LIMIT) {
        body = malloc(r->content_len + 1);
        if (body) {
            size_t offset = 0;
            int64_t deadline = monotime() + 6;
            while (offset < r->content_len) {
                int got = httpd_req_recv(r, body + offset, r->content_len - offset);
                if (got <= 0 || monotime() >= deadline) {
                    free(body);
                    return ESP_FAIL;
                }
                offset += got;
            }
            body[offset] = 0;
        }
    }

    // Both listeners share the session store, settings and response buffers.
    if (xSemaphoreTake(web_lock, pdMS_TO_TICKS(5000)) != pdTRUE) {
        free(body);
        httpd_resp_set_status(r, "503 Service Unavailable");
        return httpd_resp_sendstr(r, "Busy");
    }
    esp_err_t err = dispatch(r, ap, http, body);
    xSemaphoreGive(web_lock);
    free(body);
    return err;
}
static esp_err_t register_routes(httpd_handle_t server)
{
    const int methods[] = {HTTP_GET, HTTP_POST, HTTP_PATCH, HTTP_DELETE};
    for (size_t i = 0; i < sizeof(methods) / sizeof(*methods); i++) {
        httpd_uri_t h = {.uri = "/*", .method = methods[i], .handler = handle_request};
        esp_err_t err = httpd_register_uri_handler(server, &h);
        if (err != ESP_OK)
            return err;
    }
    return ESP_OK;
}
esp_err_t gw_web_start_http(void)
{
    web_lock = xSemaphoreCreateMutex();
    if (!web_lock)
        return ESP_ERR_NO_MEM;

    temperature_sensor_config_t temp_config = TEMPERATURE_SENSOR_CONFIG_DEFAULT(-10, 80);
    if (temperature_sensor_install(&temp_config, &cpu_temp_sensor) != ESP_OK) {
        cpu_temp_sensor = NULL;
        ESP_LOGW("gateway", "CPU temperature sensor unavailable");
    } else if (temperature_sensor_enable(cpu_temp_sensor) != ESP_OK) {
        temperature_sensor_uninstall(cpu_temp_sensor);
        cpu_temp_sensor = NULL;
        ESP_LOGW("gateway", "CPU temperature sensor unavailable");
    }

    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.ctrl_port = 32769;
    cfg.stack_size = 10240;
    cfg.max_open_sockets = 4;
    cfg.recv_wait_timeout = 2;
    cfg.send_wait_timeout = 2;
    cfg.uri_match_fn = httpd_uri_match_wildcard;
    cfg.lru_purge_enable = true;
    esp_err_t err = httpd_start(&http_server, &cfg);
    if (err == ESP_OK && (err = register_routes(http_server)) != ESP_OK) {
        httpd_stop(http_server);
        http_server = NULL;
    }
    return err;
}
esp_err_t gw_web_start_https(const char *cert, const char *key)
{
    if (!cert || !key || !*cert || !*key)
        return ESP_ERR_INVALID_ARG;
    if (!web_lock)
        return ESP_ERR_NO_MEM;
    httpd_ssl_config_t cfg = HTTPD_SSL_CONFIG_DEFAULT();
    cfg.httpd.stack_size = 10240;
    cfg.httpd.max_open_sockets = 2;
    cfg.httpd.recv_wait_timeout = 2;
    cfg.httpd.send_wait_timeout = 2;
    cfg.httpd.uri_match_fn = httpd_uri_match_wildcard;
    cfg.httpd.lru_purge_enable = true;
    cfg.servercert = (const uint8_t *)cert;
    cfg.servercert_len = strlen(cert) + 1;
    cfg.prvtkey_pem = (const uint8_t *)key;
    cfg.prvtkey_len = strlen(key) + 1;
    httpd_handle_t server = NULL;
    esp_err_t err = httpd_ssl_start(&server, &cfg);
    if (err == ESP_OK && (err = register_routes(server)) != ESP_OK)
        httpd_ssl_stop(server);
    return err;
}
