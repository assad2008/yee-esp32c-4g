#pragma once
#include <stdbool.h>
#include <stdint.h>
int gw_retry_after(const char *value, int64_t now);
const char *gw_sync_http_error(int status, const char *code);

typedef struct {
    const char *message_id;
    uint32_t version;
    const char *sha256;
} gw_content_ref_t;

// Called only for authenticated "stored" receipts. Never clears a newer outbox entry.
bool gw_sync_accept_stored(const gw_content_ref_t *current, const gw_content_ref_t *receipt);
