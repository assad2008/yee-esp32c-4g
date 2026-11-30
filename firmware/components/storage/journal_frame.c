#include "journal_frame.h"
#include <string.h>

static uint32_t crc32(const uint8_t *data, size_t size)
{
    uint32_t crc = UINT32_MAX;
    for (size_t i = 0; i < size; ++i) {
        crc ^= data[i];
        for (unsigned bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ ((crc & 1) ? UINT32_C(0xedb88320) : 0);
    }
    return ~crc;
}

static void write32(uint8_t *p, uint32_t value)
{
    for (unsigned i = 0; i < 4; ++i) p[i] = (uint8_t)(value >> (i * 8));
}
static uint32_t read32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

size_t gw_frame_encode(uint8_t *out, size_t capacity, const gw_record_t *r)
{
    if (!r || !out || r->kind == 0 || r->length > GW_RECORD_MAX_PAYLOAD ||
        (r->length && !r->payload) || capacity < GW_RECORD_OVERHEAD + r->length) return 0;
    memcpy(out, "GWJ", 3);
    out[3] = 1; out[4] = r->kind; out[5] = 0;
    out[6] = (uint8_t)r->length; out[7] = (uint8_t)(r->length >> 8);
    write32(out + 8, r->seq);
    if (r->length) memcpy(out + 12, r->payload, r->length);
    write32(out + 12 + r->length, crc32(out, 12 + r->length));
    return GW_RECORD_OVERHEAD + r->length;
}

gw_frame_status_t gw_frame_decode(const uint8_t *in, size_t available,
                                  gw_record_t *r, size_t *consumed)
{
    if (!consumed) return GW_FRAME_CORRUPT;
    *consumed = 0;
    if (!r || (!in && available)) return GW_FRAME_CORRUPT;
    if (available < 12) return GW_FRAME_TRUNCATED;
    const unsigned length = (unsigned)in[6] | (unsigned)in[7] << 8;
    if (memcmp(in, "GWJ", 3) || in[3] != 1 || in[4] == 0 || in[5] ||
        length > GW_RECORD_MAX_PAYLOAD) return GW_FRAME_CORRUPT;
    if (available < GW_RECORD_OVERHEAD + length) return GW_FRAME_TRUNCATED;
    if (read32(in + 12 + length) != crc32(in, 12 + length)) return GW_FRAME_CORRUPT;
    *r = (gw_record_t){in[4], read32(in + 8), in + 12, (uint16_t)length};
    *consumed = GW_RECORD_OVERHEAD + length;
    return GW_FRAME_OK;
}
