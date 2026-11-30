#include "sync_receipt.h"
#include <string.h>
#include <limits.h>
#include <stdio.h>

int gw_retry_after(const char *value, int64_t now)
{
    if (!value || !*value) return 0;
    size_t digits = strspn(value, "0123456789");
    if (digits && !value[digits]) {
        int seconds = 0;
        for (; *value; value++) {
            int digit = *value - '0';
            if (seconds > (INT_MAX - digit) / 10) return INT_MAX;
            seconds = seconds * 10 + digit;
        }
        return seconds;
    }
    int d, y, h, min, s, end = 0;
    char month[4];
    if (now <= 0 || strlen(value) != 29 ||
        sscanf(value, "%*3[A-Za-z], %2d %3[A-Za-z] %4d %2d:%2d:%2d GMT%n",
               &d, month, &y, &h, &min, &s, &end) != 6 || end != 29 ||
        y < 1970 || h < 0 || h > 23 || min < 0 || min > 59 || s < 0 || s > 59) return 0;
    const char *months = "JanFebMarAprMayJunJulAugSepOctNovDec";
    const char *pos = strstr(months, month);
    if (!pos || (pos - months) % 3) return 0;
    int m = (pos - months) / 3;
    int days[] = {31,28,31,30,31,30,31,31,30,31,30,31};
    days[1] += y % 4 == 0 && (y % 100 != 0 || y % 400 == 0);
    if (d < 1 || d > days[m]) return 0;
    int prev = y - 1;
    int64_t elapsed = 365LL * (y - 1970) + prev / 4 - prev / 100 + prev / 400 - 477 + d - 1;
    for (int i = 0; i < m; i++) elapsed += days[i];
    int64_t delta = ((elapsed * 24 + h) * 60 + min) * 60 + s - now;
    return delta <= 0 ? 0 : delta > INT_MAX ? INT_MAX : (int)delta;
}
const char *gw_sync_http_error(int status, const char *code)
{
    if (status == 401) return "token_rejected";
    if (status == 403 && !strcmp(code, "DEVICE_MISMATCH")) return "device_mismatch";
    if (status == 403) return "device_forbidden";
    if (status == 429) return "rate_limited";
    if (!strcmp(code, "CONTENT_CONFLICT")) return "content_conflict";
    if (!strcmp(code, "NOT_ARCHIVED")) return "not_archived";
    if (!strcmp(code, "STORAGE_UNAVAILABLE")) return "cloud_storage";
    if (!strcmp(code, "INGEST_NOT_CONFIGURED")) return "cloud_unconfigured";
    if (status == 404 || (status >= 300 && status < 400)) return "endpoint_error";
    if (status >= 500) return "server_error";
    if (status == 422) return "invalid_content";
    return status >= 400 ? "request_rejected" : "invalid_receipt";
}

static bool lower_hex(const char *s, size_t n)
{
    return s && strlen(s) == n && strspn(s, "0123456789abcdef") == n;
}
bool gw_sync_accept_stored(const gw_content_ref_t *current, const gw_content_ref_t *receipt)
{
    return current && receipt && current->version > 0 && current->version == receipt->version &&
           lower_hex(current->message_id, 32) && lower_hex(current->sha256, 64) &&
           receipt->message_id && receipt->sha256 &&
           strcmp(current->message_id, receipt->message_id) == 0 &&
           strcmp(current->sha256, receipt->sha256) == 0;
}
