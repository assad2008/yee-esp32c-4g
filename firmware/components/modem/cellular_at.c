#include "cellular_at.h"
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static unsigned hex_value(unsigned char ch)
{
    return ch <= '9' ? ch - '0' : (ch | 0x20) - 'a' + 10;
}

int gw_cellular_decode_read(const char *line, unsigned char *out, size_t capacity)
{
    if (!*line)
        return 0;
    unsigned remaining, count;
    int offset = 0;
    if (sscanf(line, "+MIPRD: 0,%u,%u,%n", &remaining, &count, &offset) != 2 ||
        !offset || count > capacity)
        return -1;
    const char *hex = line + offset;
    bool quoted = *hex == '"';
    if (quoted) hex++;
    size_t digits = strspn(hex, "0123456789abcdefABCDEF");
    if (digits % 2 || digits / 2 != count || strcmp(hex + digits, quoted ? "\"" : ""))
        return -1;
    for (unsigned i = 0; i < count; i++)
        out[i] = (unsigned char)(hex_value(hex[i * 2]) * 16 + hex_value(hex[i * 2 + 1]));
    return (int)count;
}

time_t gw_cellular_parse_ntp(const char *line)
{
    int code, offset = 0;
    if (sscanf(line, "+MNTP: %d,%n", &code, &offset) != 1 || code || !offset)
        return 0;
    const char *stamp = line + offset;
    bool quoted = *stamp == '"';
    if (quoted) stamp++;
    int year, month, day, hour, minute, second, zone;
    char sign;
    offset = 0;
    if (sscanf(stamp, "%2d/%2d/%2d,%2d:%2d:%2d%c%2d%n", &year, &month, &day, &hour, &minute,
               &second, &sign, &zone, &offset) != 8 || offset != 20 ||
        strcmp(stamp + offset, quoted ? "\"" : "") ||
        year < 24 || year > 69 || month < 1 || month > 12 || day < 1 ||
        hour < 0 || hour > 23 || minute < 0 || minute > 59 || second < 0 || second > 59 ||
        (sign != '+' && sign != '-') || zone < 0 || zone > 56)
        return 0;
    // From 1970 through 2069, every fourth year is a leap year.
    const int month_days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (day > month_days[month - 1] + (month == 2 && year % 4 == 0))
        return 0;
    int days = day - 1;
    for (int i = 0; i < month - 1; i++)
        days += month_days[i] + (i == 1 && year % 4 == 0);
    for (int y = 1970; y < 2000 + year; y++)
        days += 365 + (y % 4 == 0);
    return (time_t)((int64_t)days * 86400 + hour * 3600 + minute * 60 + second -
                    (sign == '-' ? -zone : zone) * 900);
}
