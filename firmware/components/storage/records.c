#include "records.h"
#include "esp_littlefs.h"
#include "esp_partition.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "journal_frame.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define JOURNAL "/sms/records"
#define COPY "/sms/compact"
typedef struct {
    char id[37];
    uint32_t offset, seq;
    uint16_t bytes;
    uint8_t kind;
    bool fragment;
} entry_t;
static entry_t index_rows[GW_RECORD_SLOTS];
static int slots;
static unsigned sequence, tail;
static bool writable;
static const char *write_error = "write_failed";
const char *record_write_error(void) { return write_error; }
static bool reject_write(const char *reason)
{
    write_error = reason;
    return false;
}
static SemaphoreHandle_t mutex;
void records_lock(void) { xSemaphoreTakeRecursive(mutex, portMAX_DELAY); }
void records_unlock(void) { xSemaphoreGiveRecursive(mutex); }
bool records_ready(void) { return writable; }
int record_slots(void) { return slots; }
int record_kind(int i) { return i >= 0 && i < slots ? index_rows[i].kind : 0; }
unsigned record_seq(int i) { return record_kind(i) ? index_rows[i].seq : 0; }
unsigned record_bytes(int kind)
{
    unsigned n = 0;
    for (int i = 0; i < slots; i++)
        if (index_rows[i].kind == kind)
            n += index_rows[i].bytes;
    return n;
}
int record_find(const char *id)
{
    for (int i = 0; i < slots; i++)
        if (index_rows[i].kind && !strcmp(id, index_rows[i].id))
            return i;
    return -1;
}
static int free_slot(void)
{
    for (int i = 0; i < slots; i++)
        if (!index_rows[i].kind)
            return i;
    return slots < GW_RECORD_SLOTS ? slots : -1;
}
// Report physical filesystem capacity separately from admission budgets and index capacity.
const char *record_capacity(cJSON *status)
{
    size_t total = 0, used = 0;
    bool measured = esp_littlefs_info("smsfs", &total, &used) == ESP_OK && used <= total;
    unsigned complete = 0, fragments = 0, occupied = 0;
    for (int i = 0; i < slots; i++) {
        const entry_t *e = &index_rows[i];
        if (e->kind) occupied++;
        if (e->kind == GW_IN) {
            if (e->fragment) fragments += e->bytes;
            else complete += e->bytes;
        }
    }
    setnum(status, "inbox_complete_bytes", complete);
    setnum(status, "inbox_budget", GW_INBOX_BUDGET);
    setnum(status, "fragment_bytes", fragments);
    setnum(status, "fragment_budget", GW_FRAGMENT_BUDGET);
    setnum(status, "outbox_budget", GW_OUTBOX_BUDGET);
    setnum(status, "record_slots_free", GW_RECORD_SLOTS - occupied);
    if (measured) {
        setnum(status, "storage_total_bytes", total);
        setnum(status, "storage_free_bytes", total - used);
    }
    return incoming_space_issue(writable && measured, measured ? total - used : 0,
                                occupied, complete, fragments);
}
static int frame_read(FILE *f, uint8_t *buf, gw_record_t *rec)
{
    size_t got = fread(buf, 1, 12, f);
    if (!got && feof(f))
        return 0;
    if (got < 12)
        return ferror(f) ? -2 : -1;
    if (memcmp(buf, "GWJ", 3) || buf[3] != 1 || !buf[4] || buf[5])
        return -2;
    unsigned len = buf[6] | ((unsigned)buf[7] << 8);
    if (len > GW_RECORD_MAX_PAYLOAD)
        return -2;
    got = fread(buf + 12, 1, len + 4, f);
    if (got != len + 4)
        return ferror(f) ? -2 : -1;
    size_t consumed;
    return gw_frame_decode(buf, 16 + len, rec, &consumed) == GW_FRAME_OK ? (int)consumed : -2;
}
static bool apply(int kind, cJSON *row, unsigned seq, unsigned off, unsigned size)
{
    const char *id = strval(row, "id");
    if (!*id || strlen(id) > 36 || kind < 1 || kind > 7)
        return false;
    int i = record_find(id);
    if (kind == 3) {
        if (i >= 0)
            index_rows[i].kind = 0;
        return true;
    }
    if (i < 0)
        i = free_slot();
    if (i < 0)
        return false;
    if (i == slots)
        slots++;
    entry_t *e = &index_rows[i];
    strcpy(e->id, id);
    e->kind = kind;
    e->offset = off;
    e->bytes = size;
    e->fragment = kind == GW_IN && !strcmp(strval(row, "assembly_state"), "incomplete");
    e->seq = numval(row, "seq");
    return e->seq && e->seq <= seq;
}
static bool blank_partition(void)
{
    const esp_partition_t *p =
        esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, "smsfs");
    uint8_t block[256];
    if (!p)
        return false;
    for (unsigned i = 0; i < p->size; i += sizeof(block)) {
        if (esp_partition_read(p, i, block, sizeof(block)) != ESP_OK)
            return false;
        for (size_t j = 0; j < sizeof(block); j++)
            if (block[j] != 255)
                return false;
    }
    return true;
}
static bool compact(void);
esp_err_t records_init(void)
{
    mutex = xSemaphoreCreateRecursiveMutex();
    if (!mutex)
        return ESP_ERR_NO_MEM;
    esp_vfs_littlefs_conf_t conf = {
        .base_path = "/sms", .partition_label = "smsfs", .format_if_mount_failed = blank_partition()};
    esp_err_t err = esp_vfs_littlefs_register(&conf);
    if (err != ESP_OK)
        return err;
    FILE *f = fopen(JOURNAL, "rb+");
    if (!f && errno == ENOENT)
        f = fopen(JOURNAL, "wb+");
    if (!f)
        return ESP_FAIL;
    uint8_t *buf = malloc(GW_RECORD_OVERHEAD + GW_RECORD_MAX_PAYLOAD);
    bool repair_tail = false;
    writable = buf != NULL;
    while (writable) {
        gw_record_t r;
        int size = frame_read(f, buf, &r);
        if (!size)
            break;
        if (size == -1) {
            repair_tail = true;
            break;
        }
        if (size < 0 || r.seq <= sequence) {
            writable = false;
            break;
        }
        if (r.kind == 5 && r.length == 0) {
            tail += size;
            sequence = r.seq;
            continue;
        }
        cJSON *o = cJSON_ParseWithLength((char *)r.payload, r.length);
        writable = o && apply(r.kind, o, r.seq, tail, size);
        cJSON_Delete(o);
        if (writable) {
            tail += size;
            sequence = r.seq;
        }
    }
    free(buf);
    fclose(f);
    if (writable && repair_tail)
        writable = compact();
    return writable ? ESP_OK : ESP_FAIL;
}
cJSON *record_get(int i)
{
    if (!record_kind(i))
        return NULL;
    entry_t *e = &index_rows[i];
    uint8_t *buf = malloc(e->bytes);
    FILE *f = fopen(JOURNAL, "rb");
    cJSON *o = NULL;
    if (f && buf && !fseek(f, e->offset, SEEK_SET) && fread(buf, 1, e->bytes, f) == e->bytes) {
        gw_record_t r;
        size_t n;
        if (gw_frame_decode(buf, e->bytes, &r, &n) == GW_FRAME_OK)
            o = cJSON_ParseWithLength((char *)r.payload, r.length);
    }
    if (f)
        fclose(f);
    free(buf);
    return o;
}
// LittleFS rename atomically replaces the old complete generation. Copy in original
// frame order so replay sequence numbers and creation cursors survive compaction.
static bool compact(void)
{
    unsigned *offsets = calloc(slots + 1, sizeof(unsigned));
    uint8_t *buf = malloc(GW_RECORD_MAX_PAYLOAD + 16);
    FILE *old = fopen(JOURNAL, "rb"), *dst = fopen(COPY, "wb");
    bool ok = offsets && buf && old && dst;
    unsigned pos = 0, next = 0;
    while (ok && pos < tail) {
        gw_record_t r;
        int n = frame_read(old, buf, &r);
        if (n <= 0) {
            ok = false;
            break;
        }
        for (int i = 0; i < slots; i++)
            if (index_rows[i].kind && index_rows[i].offset == pos) {
                ok = fwrite(buf, 1, n, dst) == (size_t)n;
                offsets[i] = next;
                next += n;
                break;
            }
        pos += n;
    }
    if (ok) {
        gw_record_t watermark = {5, sequence + 1, NULL, 0};
        size_t n = gw_frame_encode(buf, 16, &watermark);
        ok = n == 16 && fwrite(buf, 1, n, dst) == n;
        if (ok)
            next += n;
    }
    if (dst) {
        if (fflush(dst) || fsync(fileno(dst)))
            ok = false;
        if (fclose(dst))
            ok = false;
    }
    if (old)
        fclose(old);
    if (ok) {
        FILE *verify = fopen(COPY, "rb");
        unsigned checked = 0;
        if (!verify)
            ok = false;
        while (ok && checked < next) {
            gw_record_t r;
            int n = frame_read(verify, buf, &r);
            if (n <= 0)
                ok = false;
            else
                checked += n;
        }
        if (verify)
            fclose(verify);
        ok = ok && checked == next && rename(COPY, JOURNAL) == 0;
    }
    if (ok) {
        for (int i = 0; i < slots; i++)
            index_rows[i].offset = offsets[i];
        tail = next;
        sequence++;
    } else
        unlink(COPY);
    free(offsets);
    free(buf);
    return ok;
}
bool record_save(int kind, cJSON *o)
{
    write_error = "write_failed";
    if (!writable) return reject_write("storage_unavailable");
    if (!o || !*strval(o, "id"))
        return false;
    int i = record_find(strval(o, "id"));
    if (i < 0 && free_slot() < 0)
        return reject_write("index_full");
    if (tail + GW_RECORD_MAX_PAYLOAD + 16 > 320 * 1024 && !compact())
        return reject_write("compact_failed");
    unsigned seq = sequence + 1;
    if (!numval(o, "seq"))
        setnum(o, "seq", seq);
    if (!numval(o, "seq") || strlen(strval(o, "id")) > 36)
        return false;
    char *s = cJSON_PrintUnformatted(o);
    if (!s)
        return false;
    size_t len = strlen(s), n = 16 + len;
    unsigned budget = kind == GW_IN       ? GW_INBOX_BUDGET + GW_FRAGMENT_BUDGET
                      : kind == GW_AUDIT  ? 8u * 1024
                      : kind == GW_SCHED  ? GW_SCHEDULE_BUDGET
                      : kind == GW_RUN    ? GW_RUN_BUDGET
                                          : GW_OUTBOX_BUDGET;
    // New admissions preserve space for all pending tasks to reach a terminal state.
    if (kind == GW_OUT && i < 0 &&
        (record_bytes(GW_OUT) + n + 16 * 1024 > budget || free_slot() >= GW_RECORD_SLOTS - 8)) {
        free(s);
        return reject_write("budget_full");
    }
    if (len > GW_RECORD_MAX_PAYLOAD) {
        free(s);
        return reject_write("record_too_large");
    }
    if (kind != 3 && record_bytes(kind) + n - (i >= 0 ? index_rows[i].bytes : 0) > budget) {
        free(s);
        return reject_write("budget_full");
    }
    if (kind == GW_IN) {
        bool fragment = !strcmp(strval(o, "assembly_state"), "incomplete");
        size_t subtotal = n;
        for (int j = 0; j < slots; j++)
            if (j != i && index_rows[j].kind == GW_IN && index_rows[j].fragment == fragment)
                subtotal += index_rows[j].bytes;
        if (subtotal > (fragment ? GW_FRAGMENT_BUDGET : GW_INBOX_BUDGET)) {
            free(s);
            return reject_write("budget_full");
        }
    }
    uint8_t *buf = malloc(n);
    gw_record_t r = {kind, seq, (uint8_t *)s, len};
    bool ok = buf && gw_frame_encode(buf, n, &r) == n;
    FILE *f = ok ? fopen(JOURNAL, "ab") : NULL;
    if (!buf) write_error = "local_memory";
    if (!f && buf && errno == ENOSPC) write_error = "filesystem_full";
    if (f) {
        ok = fwrite(buf, 1, n, f) == n && !fflush(f) && !fsync(fileno(f));
        if (!ok && errno == ENOSPC) write_error = "filesystem_full";
        if (fclose(f)) {
            if (errno == ENOSPC) write_error = "filesystem_full";
            ok = false;
        }
        if (!ok) writable = false;
    } else
        ok = false;
    if (ok) {
        ok = apply(kind, o, seq, tail, n);
        tail += n;
        sequence = seq;
        if (!ok)
            writable = false;
    }
    free(s);
    free(buf);
    return ok;
}
bool record_drop(int i)
{
    if (!record_kind(i))
        return false;
    cJSON *o = cJSON_CreateObject();
    setstr(o, "id", index_rows[i].id);
    bool ok = record_save(3, o);
    cJSON_Delete(o);
    return ok;
}
