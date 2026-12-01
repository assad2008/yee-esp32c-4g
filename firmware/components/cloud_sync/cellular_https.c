#include "cellular_https.h"
#include "cloud_client.h"
#include "esp_crt_bundle.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "http_parser.h"
#include "mbedtls/ctr_drbg.h"
#include "mbedtls/entropy.h"
#include "mbedtls/net_sockets.h"
#include "mbedtls/ssl.h"
#include "modem_probe.h"
#include "runtime_status.h"
#include "sync_receipt.h"
#include "values.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

typedef struct {
    mbedtls_entropy_context entropy;
    mbedtls_ctr_drbg_context drbg;
    mbedtls_ssl_config config;
    mbedtls_ssl_context ssl;
    int64_t deadline;
    bool timed_out;
} tls_session_t;

static bool before_deadline(tls_session_t *tls)
{
    if (monotime() < tls->deadline)
        return true;
    tls->timed_out = true;
    return false;
}

static int send_tcp(void *context, const unsigned char *bytes, size_t length)
{
    if (!before_deadline(context))
        return MBEDTLS_ERR_SSL_TIMEOUT;
    int sent = gw_modem_cellular_send(bytes, length);
    return sent < 0 ? MBEDTLS_ERR_NET_SEND_FAILED : sent;
}

static int receive_tcp(void *context, unsigned char *bytes, size_t length)
{
    if (!before_deadline(context))
        return MBEDTLS_ERR_SSL_TIMEOUT;
    int received = gw_modem_cellular_read(bytes, length);
    if (received < 0)
        return MBEDTLS_ERR_NET_RECV_FAILED;
    if (!received) {
        vTaskDelay(pdMS_TO_TICKS(50));
        return MBEDTLS_ERR_SSL_WANT_READ;
    }
    return received;
}

static bool write_tls(tls_session_t *tls, const char *bytes, size_t length)
{
    while (length) {
        int n = mbedtls_ssl_write(&tls->ssl, (const unsigned char *)bytes, length > 1024 ? 1024 : length);
        if (n == MBEDTLS_ERR_SSL_WANT_READ || n == MBEDTLS_ERR_SSL_WANT_WRITE)
            continue;
        if (n <= 0)
            return false;
        bytes += n;
        length -= n;
    }
    return true;
}

typedef struct {
    char *body;
    size_t length, capacity;
    char field[sizeof("Retry-After")], value[64];
    size_t field_length, value_length;
    int retry_after;
    bool in_value, complete, overflow;
} http_response_t;

static void finish_header(http_response_t *r)
{
    if (r->field_length == sizeof("Retry-After") - 1 && r->value_length < sizeof(r->value) &&
        !strncasecmp(r->field, "Retry-After", r->field_length)) {
        r->value[r->value_length] = 0;
        r->retry_after = gw_retry_after(r->value, utc_now());
    }
}

static int header_field(http_parser *p, const char *bytes, size_t length)
{
    http_response_t *r = p->data;
    if (r->in_value) {
        finish_header(r);
        r->field_length = r->value_length = 0;
        r->in_value = false;
    }
    if (r->field_length + length < sizeof(r->field))
        memcpy(r->field + r->field_length, bytes, length);
    r->field_length += length;
    return 0;
}

static int header_value(http_parser *p, const char *bytes, size_t length)
{
    http_response_t *r = p->data;
    r->in_value = true;
    if (r->value_length + length < sizeof(r->value))
        memcpy(r->value + r->value_length, bytes, length);
    r->value_length += length;
    return 0;
}

static int headers_complete(http_parser *p)
{
    finish_header(p->data);
    return 0;
}

static int response_body(http_parser *p, const char *bytes, size_t length)
{
    http_response_t *r = p->data;
    if (length >= r->capacity - r->length || memchr(bytes, 0, length)) {
        r->overflow = true;
        return 1;
    }
    memcpy(r->body + r->length, bytes, length);
    r->length += length;
    r->body[r->length] = 0;
    return 0;
}

static int response_complete(http_parser *p)
{
    http_response_t *r = p->data;
    if (p->status_code >= 200) {
        r->complete = true;
        http_parser_pause(p, 1);
    }
    return 0;
}

static int response_begin(http_parser *p)
{
    http_response_t *r = p->data;
    r->field_length = r->value_length = 0;
    r->in_value = false;
    r->retry_after = 0;
    return 0;
}

static const char *read_http(tls_session_t *tls, http_response_t *r, int *status)
{
    const http_parser_settings callbacks = {.on_message_begin = response_begin,
                                            .on_header_field = header_field,
                                            .on_header_value = header_value,
                                            .on_headers_complete = headers_complete,
                                            .on_body = response_body,
                                            .on_message_complete = response_complete};
    http_parser parser = {0};
    http_parser_init(&parser, HTTP_RESPONSE);
    parser.data = r;
    unsigned char buffer[512];
    while (before_deadline(tls)) {
        int n = mbedtls_ssl_read(&tls->ssl, buffer, sizeof(buffer));
        if (n == MBEDTLS_ERR_SSL_WANT_READ || n == MBEDTLS_ERR_SSL_WANT_WRITE)
            continue;
        if (n < 0 && n != MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY)
            break;
        http_parser_execute(&parser, &callbacks, (const char *)buffer, n > 0 ? (size_t)n : 0);
        *status = parser.status_code >= 200 ? parser.status_code : 0;
        if (r->complete)
            return NULL;
        if (HTTP_PARSER_ERRNO(&parser) != HPE_OK || n <= 0)
            break;
    }
    if (tls->timed_out)
        return "network_timeout";
    return r->overflow || *status ? "invalid_receipt" : "cellular_unavailable";
}

const char *gw_cellular_https_post(const char *url, const char *authorization, const char *body,
                                  char *response, size_t capacity, int *status, int *retry_after)
{
    struct http_parser_url parsed;
    http_parser_url_init(&parsed);
    if (strncmp(url, "https://", 8) || http_parser_parse_url(url, strlen(url), 0, &parsed) ||
        !(parsed.field_set & (1 << UF_HOST)) || !(parsed.field_set & (1 << UF_PATH)) ||
        (parsed.field_set & ((1 << UF_USERINFO) | (1 << UF_QUERY) | (1 << UF_FRAGMENT))))
        return "endpoint_error";
    size_t host_length = parsed.field_data[UF_HOST].len;
    unsigned port = (parsed.field_set & (1 << UF_PORT)) ? parsed.port : 443;
    const char *path = url + parsed.field_data[UF_PATH].off;
    char host[170];
    if (!host_length || host_length >= sizeof(host) || !port || strpbrk(authorization, "\r\n"))
        return "endpoint_error";
    memcpy(host, url + parsed.field_data[UF_HOST].off, host_length);
    host[host_length] = 0;
    if (strspn(host, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789.-:") != host_length)
        return "endpoint_error";
    size_t body_length = strlen(body);
    char request[768];
    int header_length = snprintf(request, sizeof(request),
                                 "POST %s HTTP/1.1\r\nHost: %.*s\r\nAuthorization: %s\r\n"
                                 "Content-Type: application/json\r\nContent-Length: %u\r\n"
                                 "Accept-Encoding: identity\r\nConnection: close\r\n\r\n",
                                 path, (int)(path - (url + 8)), url + 8, authorization, (unsigned)body_length);
    if (header_length <= 0 || (size_t)header_length >= sizeof(request))
        return "endpoint_error";

    tls_session_t *tls = calloc(1, sizeof(*tls));
    if (!tls)
        return "local_memory";
    mbedtls_entropy_init(&tls->entropy);
    mbedtls_ctr_drbg_init(&tls->drbg);
    mbedtls_ssl_config_init(&tls->config);
    mbedtls_ssl_init(&tls->ssl);
    const char *error = "tls_failed";
    bool socket = false;
    if (mbedtls_ctr_drbg_seed(&tls->drbg, mbedtls_entropy_func, &tls->entropy, NULL, 0) ||
        mbedtls_ssl_config_defaults(&tls->config, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM,
                                    MBEDTLS_SSL_PRESET_DEFAULT))
        goto cleanup;
    mbedtls_ssl_conf_authmode(&tls->config, MBEDTLS_SSL_VERIFY_REQUIRED);
    mbedtls_ssl_conf_rng(&tls->config, mbedtls_ctr_drbg_random, &tls->drbg);
    if (esp_crt_bundle_attach(&tls->config) != ESP_OK || mbedtls_ssl_setup(&tls->ssl, &tls->config) ||
        mbedtls_ssl_set_hostname(&tls->ssl, host))
        goto cleanup;
    if (gw_status_get().wifi_has_ip || !cloud_cellular_allowed()) {
        error = "network_changed";
        goto cleanup;
    }
    socket = gw_modem_cellular_open(host, (uint16_t)port);
    if (!socket) {
        error = "cellular_unavailable";
        goto cleanup;
    }
    tls->deadline = monotime() + 25;
    mbedtls_ssl_set_bio(&tls->ssl, tls, send_tcp, receive_tcp, NULL);
    int ret;
    do {
        ret = mbedtls_ssl_handshake(&tls->ssl);
    } while (ret == MBEDTLS_ERR_SSL_WANT_READ || ret == MBEDTLS_ERR_SSL_WANT_WRITE);
    if (ret == MBEDTLS_ERR_NET_RECV_FAILED || ret == MBEDTLS_ERR_NET_SEND_FAILED)
        error = "cellular_unavailable";
    if (ret || mbedtls_ssl_get_verify_result(&tls->ssl))
        goto cleanup;
    if (gw_status_get().wifi_has_ip || !cloud_cellular_allowed()) {
        error = "network_changed";
        goto cleanup;
    }
    if (!write_tls(tls, request, (size_t)header_length) || !write_tls(tls, body, body_length)) {
        error = "cellular_unavailable";
        goto cleanup;
    }
    http_response_t result = {.body = response, .capacity = capacity};
    error = read_http(tls, &result, status);
    *retry_after = result.retry_after;

cleanup:
    if (socket)
        gw_modem_cellular_close();
    if (tls->timed_out)
        error = "network_timeout";
    mbedtls_ssl_free(&tls->ssl);
    mbedtls_ssl_config_free(&tls->config);
    mbedtls_ctr_drbg_free(&tls->drbg);
    mbedtls_entropy_free(&tls->entropy);
    free(tls);
    return error;
}
