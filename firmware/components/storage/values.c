#include "values.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "mbedtls/sha256.h"
#include <string.h>
#include <time.h>
const char *strval(const cJSON *o, const char *k)
{
    const char *v = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(o, k));
    return v ? v : "";
}
int numval(const cJSON *o, const char *k)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, k);
    return cJSON_IsNumber(v) ? v->valueint : 0;
}
bool flag(const cJSON *o, const char *k) { return cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(o, k)); }
static void put(cJSON *o, const char *k, cJSON *v)
{
    if (!v)
        return;
    bool ok = cJSON_HasObjectItem(o, k) ? cJSON_ReplaceItemInObjectCaseSensitive(o, k, v)
                                        : cJSON_AddItemToObject(o, k, v);
    if (!ok)
        cJSON_Delete(v);
}
void setstr(cJSON *o, const char *k, const char *v) { put(o, k, cJSON_CreateString(v)); }
void setnum(cJSON *o, const char *k, double v) { put(o, k, cJSON_CreateNumber(v)); }
void setflag(cJSON *o, const char *k, bool v) { put(o, k, cJSON_CreateBool(v)); }
void hex_bytes(char *out, const unsigned char *b, size_t n)
{
    static const char alphabet[] = "0123456789abcdef";
    for (size_t i = 0; i < n; i++) {
        *out++ = alphabet[b[i] >> 4];
        *out++ = alphabet[b[i] & 15];
    }
    *out = 0;
}
void random_hex(char *out, size_t n)
{
    while (n--) {
        uint8_t b;
        esp_fill_random(&b, 1);
        hex_bytes(out, &b, 1);
        out += 2;
    }
}
bool fixed_equal(const char *a, const char *b)
{
    size_t n = strlen(a);
    if (n != strlen(b))
        return false;
    unsigned diff = 0;
    for (size_t i = 0; i < n; i++)
        diff |= (unsigned char)a[i] ^ (unsigned char)b[i];
    return diff == 0;
}
void hash_fields(char out[65], const char **f, size_t n)
{
    mbedtls_sha256_context ctx;
    uint8_t digest[32];
    mbedtls_sha256_init(&ctx);
    mbedtls_sha256_starts(&ctx, 0);
    for (size_t i = 0; i < n; i++) {
        uint32_t len = f[i] ? (uint32_t)strlen(f[i]) : UINT32_MAX;
        uint8_t head[] = {len >> 24, len >> 16, len >> 8, len};
        mbedtls_sha256_update(&ctx, head, 4);
        if (f[i])
            mbedtls_sha256_update(&ctx, (const uint8_t *)f[i], len);
    }
    mbedtls_sha256_finish(&ctx, digest);
    mbedtls_sha256_free(&ctx);
    hex_bytes(out, digest, 32);
}
int64_t monotime(void) { return esp_timer_get_time() / 1000000; }
int64_t utc_now(void)
{
    time_t now = time(NULL);
    return now > 1700000000 ? now : 0;
}
const char *boot_id(void)
{
    static char id[17];
    if (!*id)
        random_hex(id, 8);
    return id;
}
