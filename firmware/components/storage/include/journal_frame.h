#pragma once
#include <stddef.h>
#include <stdint.h>

#define GW_RECORD_MAX_PAYLOAD 8192u
#define GW_RECORD_OVERHEAD 16u

typedef struct {
    uint8_t kind;
    uint32_t seq;
    const uint8_t *payload;
    uint16_t length;
} gw_record_t;
typedef enum { GW_FRAME_OK, GW_FRAME_TRUNCATED, GW_FRAME_CORRUPT } gw_frame_status_t;

size_t gw_frame_encode(uint8_t *out, size_t capacity, const gw_record_t *record);
// Returned payload borrows input bytes. Advance the replay cursor only on GW_FRAME_OK.
gw_frame_status_t gw_frame_decode(const uint8_t *in, size_t available, gw_record_t *record,
                                  size_t *consumed);
