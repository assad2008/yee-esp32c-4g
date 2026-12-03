#pragma once
#include "journal_frame.h"
#include <stdbool.h>

#define GW_RECORD_SLOTS 240
#define GW_INBOX_BUDGET (128u * 1024)
#define GW_FRAGMENT_BUDGET (24u * 1024)
#define GW_OUTBOX_BUDGET (96u * 1024)
#define GW_SCHEDULE_BUDGET (20u * 1024)
#define GW_RUN_BUDGET (28u * 1024)
// Prune before the byte budget is exhausted so an incoming message still has room.
#define GW_INBOX_RETAIN_COUNT 150
#define GW_INBOX_RETAIN_BYTES (112u * 1024)

// Readiness promises headroom for the next incoming frame. Existing messages
// and smaller frames can still be written when the conservative threshold is crossed.
static inline const char *incoming_space_issue(bool available, size_t free_bytes, unsigned occupied,
                                              unsigned complete_bytes, unsigned fragment_bytes)
{
    const size_t reserve = GW_RECORD_MAX_PAYLOAD + GW_RECORD_OVERHEAD;
    if (!available) return "storage_unavailable";
    if (occupied >= GW_RECORD_SLOTS) return "index_full";
    if (free_bytes < reserve) return "filesystem_low";
    if (complete_bytes > GW_INBOX_BUDGET - reserve) return "inbox_low";
    if (fragment_bytes > GW_FRAGMENT_BUDGET - reserve) return "fragment_low";
    return NULL;
}
