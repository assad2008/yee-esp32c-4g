#include "pdu.h"
#include <ctype.h>
#include <stdio.h>
#include <string.h>

static const uint16_t alphabet[128] = {
    '@',  0xa3,  '$',  0xa5,  0xe8,  0xe9,  0xf9,  0xec,  0xf2,  0xc7,  '\n',  0xd8,  0xf8, '\r', 0xc5,
    0xe5, 0x394, '_',  0x3a6, 0x393, 0x39b, 0x3a9, 0x3a0, 0x3a8, 0x3a3, 0x398, 0x39e, 0,    0xc6, 0xe6,
    0xdf, 0xc9,  ' ',  '!',   '"',   '#',   0xa4,  '%',   '&',   0x27,  '(',   ')',   '*',  '+',  ',',
    '-',  '.',   '/',  '0',   '1',   '2',   '3',   '4',   '5',   '6',   '7',   '8',   '9',  ':',  ';',
    '<',  '=',   '>',  '?',   0xa1,  'A',   'B',   'C',   'D',   'E',   'F',   'G',   'H',  'I',  'J',
    'K',  'L',   'M',  'N',   'O',   'P',   'Q',   'R',   'S',   'T',   'U',   'V',   'W',  'X',  'Y',
    'Z',  0xc4,  0xd6, 0xd1,  0xdc,  0xa7,  0xbf,  'a',   'b',   'c',   'd',   'e',   'f',  'g',  'h',
    'i',  'j',   'k',  'l',   'm',   'n',   'o',   'p',   'q',   'r',   's',   't',   'u',  'v',  'w',
    'x',  'y',   'z',  0xe4,  0xf6,  0xf1,  0xfc,  0xe0};
static const uint16_t extension[128] = {[10] = 12,  [20] = '^', [40] = '{', [41] = '}', [47] = '\\',
                                        [60] = '[', [61] = '~', [62] = ']', [64] = '|', [101] = 0x20ac};
static int gsm(uint16_t c)
{
    for (int i = 0; i < 128; i++)
        if (alphabet[i] == c)
            return i;
    for (int i = 0; i < 128; i++)
        if (extension[i] == c)
            return 128 + i;
    return -1;
}
bool gw_phone(const char *s, char out[18])
{
    if (!s)
        return false;
    bool intl = *s == '+';
    if (intl)
        s++;
    size_t n = strlen(s);
    if (strspn(s, "0123456789") != n || n > 15 || n < 3 || *s == '0')
        return false;
    if (!intl && (n != 11 || *s != '1'))
        return false;
    snprintf(out, 18, intl ? "+%s" : "+86%s", s);
    return true;
}
static int next_char(const unsigned char **p)
{
    const unsigned char *s = *p;
    int c = *s++;
    if (c >= 128) {
        int left = c >= 0xe0 ? 2 : 1;
        if (c < 0xc2 || c >= 0xf0)
            return -1;
        c &= left == 2 ? 15 : 31;
        for (int i = 0; i < left; i++) {
            if ((*s & 0xc0) != 0x80)
                return -1;
            c = (c << 6) | (*s++ & 63);
        }
        if ((left == 2 && c < 2048) || (c >= 0xd800 && c <= 0xdfff))
            return -1;
    }
    *p = s;
    return c;
}
static void put7(uint8_t *buf, unsigned bit, unsigned v)
{
    for (unsigned i = 0; i < 7; i++)
        if (v & (1u << i))
            buf[(bit + i) / 8] |= 1u << ((bit + i) % 8);
}
static unsigned get7(const uint8_t *buf, unsigned bit)
{
    unsigned v = 0;
    for (unsigned i = 0; i < 7; i++)
        v |= ((buf[(bit + i) / 8] >> ((bit + i) % 8)) & 1u) << i;
    return v;
}
const char *gw_encode(const char *phone, const char *text, uint8_t ref, gw_pdus_t *out)
{
    char addr[18];
    if (!gw_phone(phone, addr))
        return "INVALID_NUMBER";
    if (!text || !*text)
        return "EMPTY_TEXT";
    memset(out, 0, sizeof(*out));
    out->gsm = true;
    unsigned chars = 0, units = 0;
    const unsigned char *p = (const unsigned char *)text;
    while (*p) {
        int c = next_char(&p);
        if (c < 0)
            return "UNSUPPORTED_CHARACTER";
        int g = gsm(c);
        if (g < 0)
            out->gsm = false;
        units += 1 + (g >= 128);
        chars++;
        if (chars > 480)
            return "SMS_TOO_LONG";
    }
    if (!out->gsm)
        units = chars;
    bool multipart = units > (out->gsm ? 160u : 70u);
    unsigned limit = out->gsm ? (multipart ? 153 : 160) : (multipart ? 67 : 70);
    const unsigned char *start[GW_MAX_PARTS + 1];
    p = (const unsigned char *)text;
    start[0] = p;
    out->count = 1;
    unsigned used = 0;
    while (*p) {
        const unsigned char *before = p;
        int c = next_char(&p);
        unsigned cost = 1 + (out->gsm && gsm(c) >= 128);
        if (used + cost > limit) {
            if (out->count == GW_MAX_PARTS)
                return "SMS_TOO_LONG";
            start[out->count++] = before;
            used = 0;
        }
        used += cost;
    }
    start[out->count] = p;
    for (unsigned part = 0; part < out->count; part++) {
        uint8_t buf[180] = {0};
        unsigned n = 1;
        buf[n++] = multipart ? 0x61 : 0x21;
        buf[n++] = 0;
        unsigned digits = strlen(addr + 1);
        buf[n++] = digits;
        buf[n++] = 0x91;
        for (unsigned j = 0; j < digits; j += 2) {
            unsigned hi = j + 1 < digits ? (unsigned)(addr[j + 2] - '0') : 15;
            buf[n++] = (addr[j + 1] - '0') | (hi << 4);
        }
        buf[n++] = 0;
        buf[n++] = out->gsm ? 0 : 8;
        unsigned udl = n++;
        uint8_t *ud = buf + n;
        unsigned bits = 0, bytes = 0;
        if (multipart) {
            uint8_t header[] = {5, 0, 3, ref, out->count, part + 1};
            memcpy(ud, header, 6);
            bits = 49;
            bytes = 6;
        }
        p = start[part];
        while (p < start[part + 1]) {
            int c = next_char(&p);
            if (out->gsm) {
                int g = gsm(c);
                if (g >= 128) {
                    put7(ud, bits, 27);
                    bits += 7;
                }
                put7(ud, bits, g & 127);
                bits += 7;
            } else {
                ud[bytes++] = c >> 8;
                ud[bytes++] = c;
            }
        }
        buf[udl] = out->gsm ? bits / 7 : bytes;
        n += out->gsm ? (bits + 7) / 8 : bytes;
        out->tpdu[part] = n - 1;
        for (unsigned j = 0; j < n; j++)
            sprintf(out->hex[part] + 2 * j, "%02X", buf[j]);
    }
    return NULL;
}
static bool append(char **dst, size_t *left, int c)
{
    unsigned n = c < 128 ? 1 : c < 2048 ? 2 : 3;
    if (!c || (c >= 0xd800 && c <= 0xdfff) || *left <= n)
        return false;
    if (n == 3)
        *(*dst)++ = 0xe0 | (c >> 12);
    if (n > 1)
        *(*dst)++ = (n == 2 ? 0xc0 : 0x80) | ((c >> 6) & (n == 2 ? 31 : 63));
    *(*dst)++ = n == 1 ? c : 0x80 | (c & 63);
    **dst = 0;
    *left -= n;
    return true;
}
static bool unpack(const uint8_t *src, unsigned at, unsigned end, char *dst, size_t cap)
{
    bool escaped = false;
    for (; at < end; at += 7) {
        unsigned g = get7(src, at);
        if (!escaped && g == 27) {
            escaped = true;
            continue;
        }
        if (!append(&dst, &cap, escaped ? extension[g] : alphabet[g]))
            return false;
        escaped = false;
    }
    return !escaped;
}
static int nibble(char c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    c = tolower((unsigned char)c);
    return c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}
// TP-SCTS uses swapped decimal digits and a signed offset in 15-minute units.
static int decimal_pair(uint8_t b)
{
    return (b >> 4) <= 9 && (b & 15) <= 9 ? (b & 15) * 10 + (b >> 4) : -1;
}
static int month_days(int y, int m)
{
    static const int days[] = {31,28,31,30,31,30,31,31,30,31,30,31};
    return days[m - 1] + (m == 2 && y % 4 == 0 && (y % 100 != 0 || y % 400 == 0));
}
static void decode_timestamp(const uint8_t *raw, char out[21])
{
    int yy = decimal_pair(raw[0]), m = decimal_pair(raw[1]), d = decimal_pair(raw[2]);
    int h = decimal_pair(raw[3]), min = decimal_pair(raw[4]), sec = decimal_pair(raw[5]);
    int offset = decimal_pair(raw[6] & 0xf7);
    int y = 2000 + yy;
    if (yy < 0 || m < 1 || m > 12 || d < 1 || d > month_days(y, m) ||
        h < 0 || h > 23 || min < 0 || min > 59 || sec < 0 || sec > 59 || offset < 0 || offset > 56)
        return;
    int minutes = h * 60 + min - ((raw[6] & 8) ? -offset : offset) * 15;
    if (minutes < 0) {
        minutes += 1440;
        if (--d == 0) {
            if (--m == 0) { m = 12; y--; }
            d = month_days(y, m);
        }
    } else if (minutes >= 1440) {
        minutes -= 1440;
        if (++d > month_days(y, m)) {
            d = 1;
            if (++m == 13) { m = 1; y++; }
        }
    }
    snprintf(out, 21, "%04d-%02d-%02dT%02d:%02d:%02dZ", y, m, d, minutes / 60, minutes % 60, sec);
}
bool gw_decode(const char *hex, gw_deliver_t *o)
{    uint8_t buf[256];
    size_t len = strlen(hex), n = len / 2;
    if (len % 2 || n < 13 || n > sizeof(buf))
        return false;
    for (size_t i = 0; i < n; i++) {
        int h = nibble(hex[2 * i]), l = nibble(hex[2 * i + 1]);
        if (h < 0 || l < 0)
            return false;
        buf[i] = (h << 4) | l;
    }
    size_t i = 1 + buf[0];
    if (i + 3 > n)
        return false;
    unsigned flags = buf[i++], digits = buf[i++], type = buf[i++], addr = (digits + 1) / 2;
    if ((flags & 3) != 0 || digits > 40 || !digits || i + addr + 10 > n)
        return false;
    memset(o, 0, sizeof(*o));
    o->total = o->part = 1;
    if ((type & 0x70) == 0x50) {
        if (!unpack(buf + i, 0, (digits * 4 / 7) * 7, o->sender, sizeof(o->sender)))
            return false;
    } else {
        char *s = o->sender;
        if ((type & 0x70) == 0x10)
            *s++ = '+';
        for (unsigned j = 0; j < digits; j++) {
            unsigned d = (buf[i + j / 2] >> (4 * (j % 2))) & 15;
            if (d > 9)
                return false;
            *s++ = '0' + d;
        }
    }
    i += addr + 1;
    o->dcs = buf[i++];
    if ((o->dcs & 0xe0) != 0 || ((o->dcs & 12) != 0 && (o->dcs & 12) != 8))
        return false;
    decode_timestamp(buf + i, o->carrier_at);
    i += 7;
    unsigned udl = buf[i++];
    const uint8_t *ud = buf + i;
    bool ucs = (o->dcs & 12) == 8;
    unsigned bytes = ucs ? udl : (udl * 7 + 7) / 8, skip = 0;
    if (bytes > 140 || i + bytes != n)
        return false;
    if (flags & 0x40) {
        if (!bytes || (skip = 1 + ud[0]) > bytes)
            return false;
        for (unsigned j = 1; j < skip;) {
            if (j + 2 > skip)
                return false;
            unsigned tag = ud[j++], sz = ud[j++];
            if (j + sz > skip)
                return false;
            if ((tag == 0 && sz == 3) || (tag == 8 && sz == 4)) {
                o->ref_bits = tag ? 16 : 8;
                o->ref = tag ? (ud[j] << 8) | ud[j + 1] : ud[j];
                o->total = ud[j + sz - 2];
                o->part = ud[j + sz - 1];
                if (!o->part || o->part > o->total)
                    return false;
            }
            j += sz;
        }
    }
    if (!ucs) {
        unsigned offset = (skip * 8 + 6) / 7;
        return offset <= udl && unpack(ud, offset * 7, udl * 7, o->text, sizeof(o->text));
    }
    if ((bytes - skip) % 2)
        return false;
    char *s = o->text;
    size_t left = sizeof(o->text);
    for (unsigned j = skip; j < bytes; j += 2)
        if (!append(&s, &left, (ud[j] << 8) | ud[j + 1]))
            return false;
    return true;
}

bool gw_status_decode(const char *hex, gw_status_t *o)
{
    uint8_t buf[256];
    size_t len = strlen(hex), n = len / 2;
    if (!o || len % 2 || n < 13 || n > sizeof(buf))
        return false;
    for (size_t i = 0; i < n; i++) {
        int h = nibble(hex[2 * i]), l = nibble(hex[2 * i + 1]);
        if (h < 0 || l < 0)
            return false;
        buf[i] = (h << 4) | l;
    }
    size_t i = 1 + buf[0];
    if (i + 2 > n || (buf[i] & 3) != 2)
        return false;
    i++;
    unsigned mr = buf[i++];
    if (i + 2 > n)
        return false;
    unsigned digits = buf[i++], type = buf[i++], addr = (digits + 1) / 2;
    (void)type;
    if (digits > 40 || i + addr + 15 > n)
        return false;
    i += addr;
    memset(o, 0, sizeof(*o));
    o->mr = (int)mr;
    decode_timestamp(buf + i + 7, o->delivered_at);
    i += 7 + 7;
    o->status = buf[i];
    return true;
}
