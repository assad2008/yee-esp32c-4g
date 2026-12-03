#include "auth.h"
#include "config_store.h"
#include "gateway_web.h"
#include "mbedtls/md.h"
#include "mbedtls/pkcs5.h"
#include "nvs.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define SESSIONS 4
typedef struct {
    char id[65], csrf[33];
    int64_t until;
    bool http;
} session_t;
static session_t sessions[SESSIONS];
static char verifier[99], owner[41];
static bool default_password_active;
static int fails;
static int64_t retry;
static bool password_ok(const char *s)
{
    return strlen(s) >= 10 && strlen(s) <= 128;
}
static bool derive(const char *s, const char *salt, char out[65])
{
    unsigned char hash[32];
    int err = mbedtls_pkcs5_pbkdf2_hmac_ext(MBEDTLS_MD_SHA256, (const unsigned char *)s, strlen(s),
                                            (const unsigned char *)salt, 32, 60000, 32, hash);
    if (!err)
        hex_bytes(out, hash, 32);
    return !err;
}
static bool save_password(const char *s)
{
    if (!password_ok(s))
        return false;
    char stored[98];
    random_hex(stored, 16);
    char digest[65];
    if (!derive(s, stored, digest))
        return false;
    stored[32] = ':';
    strcpy(stored + 33, digest);
    if (gw_config_write("admin_v1", stored) != ESP_OK)
        return false;
    strcpy(verifier, stored);
    default_password_active = false;
    memset(sessions, 0, sizeof(sessions));
    fails = 0;
    return true;
}
void auth_init(void)
{
    esp_err_t err = gw_config_read("admin_v1", verifier, sizeof(verifier));
    default_password_active = err == ESP_ERR_NVS_NOT_FOUND ||
                              (err == ESP_OK && !strcmp(verifier, "reset"));
    if (err != ESP_OK || default_password_active)
        verifier[0] = 0;
}
bool auth_reset_usb(void)
{
    return gw_config_write("admin_v1", "reset") == ESP_OK;
}
bool auth_throttled(void)
{
    return monotime() < retry;
}
static bool attempt(bool valid)
{
    if (valid)
        fails = 0;
    else if (++fails >= 5) {
        retry = monotime() + 60;
        fails = 0;
    }
    return valid;
}
static bool check(const char *s)
{
    if (auth_throttled() || strlen(s) > 128)
        return false;
    if (default_password_active)
        return attempt(fixed_equal(s, "123654!"));
    if (strlen(verifier) != 97)
        return false;
    char salt[33], out[65];
    memcpy(salt, verifier, 32);
    salt[32] = 0;
    return attempt(derive(s, salt, out) && fixed_equal(verifier + 33, out));
}
bool auth_change(const char *old, const char *s)
{
    return check(old) && save_password(s);
}
static const char *session_cookie_name(bool http)
{
    return http ? "gw_lan_session" : "gw_session";
}
static session_t *current(httpd_req_t *r)
{
    size_t length = httpd_req_get_hdr_value_len(r, "Cookie");
    if (!length || length > 6144)
        return NULL;
    char *cookies = malloc(length + 1);
    if (!cookies)
        return NULL;
    bool http = web_is_http(r);
    const char *name = session_cookie_name(http);
    size_t name_len = strlen(name);
    session_t *found = NULL;
    if (httpd_req_get_hdr_value_str(r, "Cookie", cookies, length + 1) == ESP_OK) {
        char *save = NULL;
        for (char *p = strtok_r(cookies, ";", &save); p && !found; p = strtok_r(NULL, ";", &save)) {
            while (*p == ' ')
                p++;
            if (strncmp(p, name, name_len) || p[name_len] != '=')
                continue;
            for (int i = 0; i < SESSIONS; i++)
                if (sessions[i].http == http && sessions[i].until > monotime() &&
                    fixed_equal(p + name_len + 1, sessions[i].id)) {
                    found = &sessions[i];
                    break;
                }
        }
    }
    free(cookies);
    return found;
}
static void session_cookie(httpd_req_t *r, const char *value, unsigned max_age)
{
    bool http = web_is_http(r);
    static char cookie[160];
    snprintf(cookie, sizeof(cookie), "%s=%s; Path=/; HttpOnly; SameSite=Strict; Max-Age=%u%s",
             session_cookie_name(http), value, max_age, http ? "" : "; Secure");
    httpd_resp_set_hdr(r, "Set-Cookie", cookie);
}
bool auth_login(httpd_req_t *r, const char *username, const char *pw)
{
    if (strcmp(username, "admin"))
        return attempt(false);
    if (!check(pw))
        return false;
    int oldest = 0;
    for (int i = 1; i < SESSIONS; i++)
        if (sessions[i].until < sessions[oldest].until)
            oldest = i;
    session_t *s = &sessions[oldest];
    random_hex(s->id, 32);
    random_hex(s->csrf, 16);
    s->until = monotime() + 3600;
    s->http = web_is_http(r);
    session_cookie(r, s->id, 3600);
    return true;
}
void auth_logout(httpd_req_t *r)
{
    session_t *s = current(r);
    if (s)
        memset(s, 0, sizeof(*s));
    session_cookie(r, "", 0);
}
const char *auth_session(httpd_req_t *r)
{
    session_t *s = current(r);
    return s ? s->csrf : NULL;
}
static cJSON *keys(void)
{
    char *s = gw_config_read_alloc("api_keys", 3900);
    cJSON *a = s ? cJSON_Parse(s) : cJSON_CreateArray();
    free(s);
    return a;
}
static bool save_keys(cJSON *a)
{
    char *s = cJSON_PrintUnformatted(a);
    bool ok = s && gw_config_write("api_keys", s) == ESP_OK;
    free(s);
    return ok;
}
static bool owner_ok(const char *name)
{
    return *name && strlen(name) <= 40 && strcmp(name, "admin") &&
           strspn(name, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789._-") ==
               strlen(name);
}
cJSON *auth_keys(void)
{
    cJSON *a = keys(), *v = NULL;
    cJSON_ArrayForEach(v, a) cJSON_DeleteItemFromObject(v, "hash");
    return a;
}
cJSON *auth_keys_backup(void)
{
    return keys();
}
bool auth_keys_restore(const cJSON *in)
{
    int count = cJSON_GetArraySize(in);
    if (!cJSON_IsArray(in) || count > 12)
        return false;
    cJSON *copy = cJSON_CreateArray();
    if (!copy)
        return false;
    for (int i = 0; i < count; i++) {
        const cJSON *v = cJSON_GetArrayItem(in, i);
        const char *id = strval(v, "id"), *name = strval(v, "owner"), *hash = strval(v, "hash");
        size_t id_len = strlen(id), hash_len = strlen(hash);
        if (!cJSON_IsObject(v) || id_len != 16 || strspn(id, "0123456789abcdef") != id_len ||
            !owner_ok(name) || hash_len != 64 ||
            strspn(hash, "0123456789abcdef") != hash_len) {
            cJSON_Delete(copy);
            return false;
        }
        cJSON *item = cJSON_CreateObject();
        if (!item) {
            cJSON_Delete(copy);
            return false;
        }
        setstr(item, "id", id);
        setstr(item, "owner", name);
        setstr(item, "hash", hash);
        cJSON_AddItemToArray(copy, item);
    }
    bool ok = save_keys(copy);
    cJSON_Delete(copy);
    return ok;
}
cJSON *auth_issue(const char *name)
{
    if (!owner_ok(name))
        return NULL;
    cJSON *a = keys();
    if (!a || cJSON_GetArraySize(a) >= 12) {
        cJSON_Delete(a);
        return NULL;
    }
    char token[65], id[17], hash[65];
    random_hex(token, 32);
    random_hex(id, 8);
    const char *f[] = {token};
    hash_fields(hash, f, 1);
    cJSON *v = cJSON_CreateObject();
    setstr(v, "id", id);
    setstr(v, "owner", name);
    setstr(v, "hash", hash);
    cJSON_AddItemToArray(a, v);
    bool ok = save_keys(a);
    cJSON_Delete(a);
    if (!ok)
        return NULL;
    v = cJSON_CreateObject();
    setstr(v, "token", token);
    setstr(v, "id", id);
    return v;
}
bool auth_revoke(const char *id)
{
    cJSON *a = keys();
    int i = 0;
    cJSON *v = NULL;
    bool ok = false;
    cJSON_ArrayForEach(v, a)
    {
        if (!strcmp(id, strval(v, "id"))) {
            cJSON_DeleteItemFromArray(a, i);
            ok = save_keys(a);
            break;
        }
        i++;
    }
    cJSON_Delete(a);
    return ok;
}
const char *auth_machine(httpd_req_t *r)
{
    char header[100], hash[65];
    if (httpd_req_get_hdr_value_str(r, "Authorization", header, sizeof(header)) != ESP_OK ||
        strncmp(header, "Bearer ", 7) || strlen(header + 7) != 64)
        return NULL;
    const char *f[] = {header + 7};
    hash_fields(hash, f, 1);
    cJSON *a = keys(), *v = NULL;
    owner[0] = 0;
    cJSON_ArrayForEach(v, a) if (fixed_equal(hash, strval(v, "hash")))
    {
        snprintf(owner, sizeof(owner), "%s", strval(v, "owner"));
        break;
    }
    cJSON_Delete(a);
    return *owner ? owner : NULL;
}
