#include "mailbox.h"
#include "config_store.h"
#include "journal_frame.h"
#include "mbedtls/md.h"
#include <stdio.h>
#include <string.h>
#include <time.h>

static char sim_id[65];
static bool registered, pdu_mode;
static const char *rx_mode = "initializing";
static int rssi = -1, queue_high_water;
#define SIGNAL_HISTORY 12
static int signal_history[SIGNAL_HISTORY];
static unsigned signal_count, signal_next;
static int64_t signal_sampled;
const char *mailbox_sim(void) { return sim_id; } // Only used by modem task.
void mailbox_radio(const char *id, bool reg, bool pdu, const char *rx, int signal)
{
    static char key[65];
    char fingerprint[65] = "";
    if (id && *id) {
        if (!*key && gw_config_read("sim_key", key, sizeof(key)) != ESP_OK) {
            random_hex(key, 32);
            if (gw_config_write("sim_key", key) != ESP_OK)
                key[0] = 0;
        }
        unsigned char h[32];
        if (*key && !mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), (uint8_t *)key,
                                     strlen(key), (uint8_t *)id, strlen(id), h))
            hex_bytes(fingerprint, h, 32);
    }
    records_lock();
    strcpy(sim_id, fingerprint);
    registered = reg;
    pdu_mode = pdu;
    rx_mode = rx;
    rssi = signal;
    if (signal >= 0 && (signal_count == 0 || monotime() - signal_sampled >= 300)) {
        signal_history[signal_next] = signal;
        signal_next = (signal_next + 1) % SIGNAL_HISTORY;
        if (signal_count < SIGNAL_HISTORY)
            signal_count++;
        signal_sampled = monotime();
    }
    records_unlock();
}
static bool active(const cJSON *o)
{
    const char *s = strval(o, "status");
    return !strcmp(s, "waiting_network") || !strcmp(s, "queued") || !strcmp(s, "sending");
}
static int64_t age(const cJSON *o)
{
    if (!strcmp(strval(o, "boot"), boot_id()))
        return monotime() - numval(o, "tick");
    int64_t created = numval(o, "created"), now = utc_now();
    return created > 0 && now >= created ? now - created : -1;
}
// If a previous boot had no usable wall clock, start a bounded window at this boot.
static int64_t bounded_age(const cJSON *o)
{
    int64_t elapsed = age(o);
    return elapsed >= 0 ? elapsed : monotime();
}

static void mark_ended(cJSON *o)
{
    setnum(o, "ended", utc_now());
    setnum(o, "ended_tick", monotime());
    setstr(o, "ended_boot", boot_id());
}

static int64_t terminal_age(const cJSON *o)
{
    if (!strcmp(strval(o, "ended_boot"), boot_id()))
        return monotime() - numval(o, "ended_tick");
    int64_t ended = numval(o, "ended"), now = utc_now();
    return ended > 0 && now >= ended ? now - ended : monotime();
}
static void timestamp(cJSON *o)
{
    setnum(o, "created", utc_now());
    setnum(o, "tick", monotime());
    setstr(o, "boot", boot_id());
}
void mailbox_limits(int *minute, int *day)
{
    char buf[80] = "";
    gw_config_read("limits", buf, sizeof(buf));
    if (sscanf(buf, "%d/%d", minute, day) != 2) {
        *minute = 5;
        *day = 50;
    }
}
void mailbox_client_limits(int *minute, int *day)
{
    int m, d;
    char buf[90] = "";
    gw_config_read("limits", buf, sizeof(buf));
    if (sscanf(buf, "%d/%d/%d/%d", &m, &d, minute, day) != 4) {
        *minute = 3;
        *day = 30;
    }
}
static void copy_field(cJSON *dst, const cJSON *src, const char *k)
{
    cJSON *v = cJSON_GetObjectItemCaseSensitive(src, k);
    if (v)
        cJSON_AddItemToObject(dst, k, cJSON_Duplicate(v, true));
}
cJSON *mailbox_public(const cJSON *o, bool admin, bool detail)
{
    cJSON *v = cJSON_CreateObject();
    const char *common[] = {
        "id",          "status", "parts_total",     "parts_submitted", "parts_unknown",
        "hold_reason", "error",  "delivery_status", "encoding",        "created"};
    for (unsigned i = 0; i < sizeof(common) / sizeof(*common); i++)
        copy_field(v, o, common[i]);
    if (detail)
        copy_field(v, o, "parts");
    if (admin) {
        const char *fields[] = {"sender",         "to",     "owner",  "read", "assembly_state",
                                "parts_received", "synced", "missing"};
        for (unsigned i = 0; i < sizeof(fields) / sizeof(*fields); i++)
            copy_field(v, o, fields[i]);
        const char *body = strval(o, "text");
        if (detail) {
            setstr(v, "text", body);
            copy_field(v, o, "raw_pdu");
            copy_field(v, o, "carrier_at");
        } else {
            size_t k = strlen(body);
            if (k > 96) {
                k = 96;
                while (((unsigned char)body[k] & 0xc0) == 0x80)
                    k--;
            }
            char excerpt[97];
            memcpy(excerpt, body, k);
            excerpt[k] = 0;
            setstr(v, "excerpt", excerpt);
        }
    }
    return v;
}

// Caller holds the records lock. Recognize an in-flight occurrence from older firmware
// only when its original acceptance was at or after this occurrence's scheduled time.
int mailbox_scheduled_receipt(const char *run_id, const cJSON *schedule, int64_t scheduled_at,
                              cJSON **reply)
{
    for (int i = 0; i < record_slots(); i++) {
        if (record_kind(i) != GW_OUT)
            continue;
        cJSON *row = record_get(i);
        if (!row)
            return 507;
        const char *key = strval(row, "key");
        bool legacy = !strcmp(key, strval(schedule, "id")) &&
                      numval(row, "created") >= scheduled_at &&
                      strcmp(strval(row, "id"), strval(schedule, "outbox_id"));
        bool found = !strcmp(strval(row, "owner"), "admin") && (!strcmp(key, run_id) || legacy);
        if (found)
            *reply = mailbox_public(row, false, false);
        cJSON_Delete(row);
        if (found)
            return *reply && *strval(*reply, "id") ? 200 : 507;
    }
    return 404;
}

int mailbox_enqueue(const char *owner, const char *key, const cJSON *body, cJSON **reply)
{
    const char *allowed = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._:-";
    const char *text = strval(body, "text");
    char phone[18], digest[65];
    int pending = 0, minute = 0, day = 0, client_day = 0, client_min = 0;
    if (!*key || strlen(key) > 64 || strspn(key, allowed) != strlen(key))
        return 400;
    if (!gw_phone(strval(body, "to"), phone)) {
        *reply = cJSON_CreateObject();
        setstr(*reply, "code", "INVALID_NUMBER");
        return 422;
    }
    const char *fields[] = {phone, text};
    hash_fields(digest, fields, 2);
    for (int i = 0; i < record_slots(); i++)
        if (record_kind(i) == GW_OUT) {
            cJSON *o = record_get(i);
            if (!o)
                return 507;
            bool own = !strcmp(owner, strval(o, "owner"));
            if (own && !strcmp(key, strval(o, "key"))) {
                bool same = !strcmp(digest, strval(o, "digest"));
                if (same)
                    *reply = mailbox_public(o, false, true);
                cJSON_Delete(o);
                return same ? 200 : 409;
            }
            pending += active(o);
            int64_t elapsed = bounded_age(o);
            int count = numval(o, "parts_total");
            if (elapsed < 60) {
                minute += count;
                if (own)
                    client_min += count;
            }
            if (elapsed < 86400) {
                day += count;
                if (own)
                    client_day += count;
            }
            cJSON_Delete(o);
        }
    gw_pdus_t *pdus = malloc(sizeof(*pdus));
    if (!pdus)
        return 503;
    const char *error = gw_encode(phone, text, 0, pdus);
    int count = error ? 0 : (int)pdus->count;
    free(pdus);
    if (error) {
        *reply = cJSON_CreateObject();
        setstr(*reply, "code", error);
        return 422;
    }
    if (!*sim_id || !pdu_mode || pending >= 16) {
        *reply = cJSON_CreateObject();
        setstr(*reply, "code",
               !*sim_id    ? "SIM_NOT_READY"
               : !pdu_mode ? "SMS_UNSUPPORTED"
                           : "QUEUE_FULL");
        return 503;
    }
    int m, d;
    mailbox_limits(&m, &d);
    int cm, cd;
    mailbox_client_limits(&cm, &cd);
    if (minute + count > m || day + count > d ||
        (strcmp(owner, "admin") && (client_min + count > cm || client_day + count > cd)))
        return 429;
    char id[37] = "out_";
    random_hex(id + 4, 16);
    cJSON *o = cJSON_CreateObject();
    setstr(o, "id", id);
    setstr(o, "owner", owner);
    setstr(o, "key", key);
    setstr(o, "digest", digest);
    setstr(o, "sim", sim_id);
    setstr(o, "to", phone);
    setstr(o, "text", text);
    setnum(o, "parts_total", count);
    setnum(o, "parts_submitted", 0);
    setnum(o, "parts_unknown", 0);
    cJSON_AddArrayToObject(o, "parts");
    setstr(o, "delivery_status", "unconfirmed");
    setstr(o, "status", registered ? "queued" : "waiting_network");
    if (!registered)
        setstr(o, "hold_reason", "searching");
    timestamp(o);
    bool complete = !strcmp(strval(o, "id"), id) && !strcmp(strval(o, "sim"), sim_id) &&
                    !strcmp(strval(o, "key"), key) && !strcmp(strval(o, "digest"), digest) &&
                    !strcmp(strval(o, "owner"), owner) && !strcmp(strval(o, "to"), phone) &&
                    !strcmp(strval(o, "text"), text) && !strcmp(strval(o, "boot"), boot_id()) &&
                    active(o) && numval(o, "parts_total") == count &&
                    cJSON_IsArray(cJSON_GetObjectItem(o, "parts"));
    bool ok = complete && record_save(GW_OUT, o);
    if (ok) {
        if (pending + 1 > queue_high_water)
            queue_high_water = pending + 1;
        *reply = mailbox_public(o, false, true);
    }
    cJSON_Delete(o);
    return ok ? 202 : 507;
}
cJSON *mailbox_page(int kind, unsigned cursor, int offset, int limit, const char *filter, bool unread,
                    bool with_total)
{
    cJSON *o = cJSON_CreateObject(), *a = cJSON_AddArrayToObject(o, "items");
    unsigned upper = cursor ? cursor : UINT32_MAX, last = 0;
    int matched = 0, added = 0;
    bool more = false;
    while (1) {
        int next = -1;
        unsigned best = 0;
        for (int i = 0; i < record_slots(); i++)
            if (record_kind(i) == kind && record_seq(i) < upper && record_seq(i) > best) {
                best = record_seq(i);
                next = i;
            }
        if (next < 0)
            break;
        upper = best;
        cJSON *r = record_get(next);
        bool visible = r && (kind != GW_IN || !strcmp(strval(r, "assembly_state"), "complete") ||
                             age(r) < 0 || age(r) >= 300);
        bool show = visible && r && !flag(r, "deleted") && (!unread || !flag(r, "read")) &&
                    (!*filter || !strcmp(strval(r, kind == GW_IN ? "sender" : "status"), filter));
        if (show) {
            if (matched++ < offset) {
                cJSON_Delete(r);
                continue;
            }
            if (added < limit) {
                cJSON_AddItemToArray(a, mailbox_public(r, true, false));
                last = best;
                added++;
            } else if (!with_total) {
                cJSON_Delete(r);
                setnum(o, "next_cursor", last);
                return o;
            } else
                more = true;
        }
        cJSON_Delete(r);
    }
    if (with_total)
        setnum(o, "total", matched);
    if (more)
        setnum(o, "next_cursor", last);
    else
        cJSON_AddNullToObject(o, "next_cursor");
    return o;
}
// A stored PDU remains protected from cache eviction until its modem slot
// was cleared, or a successful scan proved that slot is now empty.
static bool slot_pending(cJSON *row)
{
    cJSON *chunk = NULL;
    cJSON_ArrayForEach(chunk,
                       cJSON_GetObjectItem(row, "chunks")) if (*strval(chunk, "slot")) return true;
    return false;
}
void mailbox_reconcile_slots(const char *bank, int cleared, const uint8_t *seen, size_t bytes)
{
    records_lock();
    for (int i = 0; i < record_slots(); i++)
        if (record_kind(i) == GW_IN) {
            cJSON *r = record_get(i);
            bool changed = false;
            cJSON *chunk = NULL;
            if (r && !strcmp(strval(r, "sim"), sim_id)) {
                cJSON_ArrayForEach(chunk, cJSON_GetObjectItem(r, "chunks"))
                {
                    char name[3];
                    int n = -1;
                    if (sscanf(strval(chunk, "slot"), "%2[A-Z]/%d", name, &n) != 2 ||
                        strcmp(name, bank) || n < 0)
                        continue;
                    bool absent = seen && (unsigned)n < bytes * 8 && !(seen[n / 8] & (1u << (n % 8)));
                    if (n == cleared || absent) {
                        cJSON_DeleteItemFromObject(chunk, "slot");
                        changed = true;
                    }
                }
            }
            if (changed)
                record_save(GW_IN, r);
            cJSON_Delete(r);
        }
    records_unlock();
}
void mailbox_forget_text(cJSON *o)
{
    setstr(o, "text", "");
    cJSON_DeleteItemFromObject(o, "raw_pdu");
    cJSON *c = NULL, *chunks = cJSON_GetObjectItem(o, "chunks");
    cJSON_ArrayForEach(c, chunks) cJSON_DeleteItemFromObject(c, "body");
}
int mailbox_edit(const char *id, bool remove, bool read, bool confirm)
{
    int i = record_find(id), kind = record_kind(i);
    cJSON *o = record_get(i);
    if (!o || flag(o, "deleted")) {
        cJSON_Delete(o);
        return 404;
    }
    if (kind == GW_OUT &&
        (!remove || active(o) || (!confirm && !strcmp(strval(o, "status"), "unknown")))) {
        cJSON_Delete(o);
        return 409;
    }
    if (remove) {
        setflag(o, "deleted", true);
        setstr(o, "text", "");
        mailbox_forget_text(o);
    } else
        setflag(o, "read", read);
    if (kind == GW_IN) {
        setflag(o, "dirty", true);
        setnum(o, "mutation", numval(o, "mutation") + 1);
    }
    bool ok = record_save(kind, o);
    cJSON_Delete(o);
    return ok ? 200 : 507;
}
static int64_t last_collect = -60;
void mailbox_collect(bool local_only)
{
    if (monotime() - last_collect < 30)
        return;
    last_collect = monotime();
    // Keep accepted tasks and at least 24h of terminal receipts. Local deletions
    // keep a short PDU replay window, and archived deletions wait for a cloud receipt.
    int total = 0, oldest = -1;
    unsigned rank = UINT32_MAX;
    bool prefer_read = false;
    for (int i = 0; i < record_slots(); i++)
        if (record_kind(i)) {
            cJSON *r = record_get(i);
            if (!r)
                continue;
            if (record_kind(i) == GW_IN) {
                bool deleted = flag(r, "deleted"), synced = flag(r, "synced");
                bool cleared = !slot_pending(r);
                if (local_only && deleted && !synced && cleared && bounded_age(r) >= 300 &&
                    record_drop(i)) {
                    cJSON_Delete(r);
                    continue;
                }
                total++;
                bool eligible = synced && !flag(r, "dirty") && cleared && bounded_age(r) >= 86400;
                if (deleted && eligible && record_drop(i)) {
                    total--;
                    cJSON_Delete(r);
                    continue;
                }
                eligible = eligible && !deleted && !strcmp(strval(r, "assembly_state"), "complete");
                bool read = flag(r, "read");
                if (eligible &&
                    ((read && !prefer_read) || (read == prefer_read && record_seq(i) < rank))) {
                    oldest = i;
                    rank = record_seq(i);
                    prefer_read = read;
                }
            } else if (record_kind(i) == GW_OUT && !active(r) && terminal_age(r) >= 86400 &&
                       (flag(r, "deleted") || record_bytes(GW_OUT) > 76 * 1024 || record_slots() > 180))
                record_drop(i);
            cJSON_Delete(r);
        }
    if (oldest >= 0 && (total >= GW_INBOX_RETAIN_COUNT || record_bytes(GW_IN) > GW_INBOX_RETAIN_BYTES))
        record_drop(oldest);
}
bool mailbox_receive(const char *hex, const char *source, const char **failure)
{
    *failure = "receive_failed";
    gw_deliver_t msg;
    if (!*sim_id)
        return false;
    bool decoded = gw_decode(hex, &msg);
    if (!decoded) {
        size_t n = strlen(hex);
        if (!n || n > 510 || n % 2 || strspn(hex, "0123456789abcdefABCDEF") != n)
            return false;
        memset(&msg, 0, sizeof(msg));
        msg.total = msg.part = 1;
        strcpy(msg.sender, "模组诊断");
        strcpy(msg.text, "收到暂不支持的短信 PDU，原始数据保存在本机详情中。");
    }
    const char *fields[] = {sim_id, source, hex};
    char digest[65];
    hash_fields(digest, fields, 3);
    records_lock();
    cJSON *group = NULL;
    int opened = 0;
    for (int i = 0; i < record_slots(); i++)
        if (record_kind(i) == GW_IN) {
            cJSON *r = record_get(i);
            if (!r) {
                cJSON_Delete(group);
                records_unlock();
                return false;
            }
            cJSON *chunks = cJSON_GetObjectItem(r, "chunks"), *chunk = NULL;
            cJSON_ArrayForEach(chunk, chunks) if (!strcmp(strval(chunk, "hash"), digest))
            {
                cJSON_Delete(r);
                cJSON_Delete(group);
                records_unlock();
                return true;
            }
            int64_t elapsed = age(r);
            if (msg.total > 1 && elapsed >= 0 && elapsed < 86400 && !flag(r, "deleted") &&
                numval(r, "parts_received") < numval(r, "parts_total")) {
                opened++;
                char part[8];
                snprintf(part, sizeof(part), "%u", msg.part);
                if (!group && !strcmp(strval(r, "sim"), sim_id) &&
                    !strcmp(strval(r, "sender"), msg.sender) && numval(r, "ref") == msg.ref &&
                    numval(r, "bits") == msg.ref_bits && numval(r, "dcs") == msg.dcs &&
                    numval(r, "parts_total") == msg.total && !cJSON_HasObjectItem(chunks, part)) {
                    group = r;
                    continue;
                }
            }
            cJSON_Delete(r);
        }
    if (!group && msg.total > 1 && opened >= 8) {
        *failure = "assembly_full";
        records_unlock();
        return false;
    }
    if (!group) {
        group = cJSON_CreateObject();
        char id[33];
        random_hex(id, 16);
        setstr(group, "id", id);
        setstr(group, "sim", sim_id);
        setstr(group, "sender", msg.sender);
        setnum(group, "ref", msg.ref);
        setnum(group, "bits", msg.ref_bits);
        setnum(group, "dcs", msg.dcs);
        setnum(group, "parts_total", msg.total);
        setstr(group, "encoding", (msg.dcs & 12) == 8 ? "UCS-2" : "GSM-7");
        if (!decoded) {
            setstr(group, "encoding", "PDU");
            setstr(group, "raw_pdu", hex);
        }
        timestamp(group);
        cJSON_AddObjectToObject(group, "chunks");
        setflag(group, "read", false);
    }
    cJSON *chunks = cJSON_GetObjectItem(group, "chunks");
    char part[8];
    snprintf(part, sizeof(part), "%u", msg.part);
    // Keep the first valid service-centre time observed for this message.
    if (!*strval(group, "carrier_at") && *msg.carrier_at) {
        setstr(group, "carrier_at", msg.carrier_at);
        if (strcmp(strval(group, "carrier_at"), msg.carrier_at)) {
            *failure = "local_memory";
            cJSON_Delete(group);
            records_unlock();
            return false;
        }
    }
    cJSON *entry = cJSON_AddObjectToObject(chunks, part);
    setstr(entry, "hash", digest);
    if (strcmp(source, "direct"))
        setstr(entry, "slot", source);
    setstr(entry, "body", msg.text);
    if (!entry || (strcmp(source, "direct") && strcmp(strval(entry, "slot"), source)) ||
        !cJSON_HasObjectItem(entry, "body") || strcmp(strval(entry, "body"), msg.text)) {
        cJSON_Delete(group);
        records_unlock();
        return false;
    }
    int received = cJSON_GetArraySize(chunks);
    setnum(group, "parts_received", received);
    setnum(group, "content_version", received);
    setstr(group, "assembly_state", received == (int)msg.total ? "complete" : "incomplete");
    cJSON_DeleteItemFromObject(group, "missing");
    cJSON *missing = cJSON_AddArrayToObject(group, "missing");
    size_t required = 1;
    cJSON *segment = NULL;
    cJSON_ArrayForEach(segment, chunks) required += strlen(strval(segment, "body"));
    char *text = required < GW_RECORD_MAX_PAYLOAD ? calloc(1, required) : NULL;
    bool ok = text != NULL;
    if (ok) {
        size_t used = 0;
        for (unsigned j = 1; j <= msg.total; j++) {
            snprintf(part, sizeof(part), "%u", j);
            entry = cJSON_GetObjectItem(chunks, part);
            if (!entry) {
                cJSON_AddItemToArray(missing, cJSON_CreateNumber(j));
                continue;
            }
            const char *s = strval(entry, "body");
            size_t n = strlen(s);
            if (used + n >= GW_RECORD_MAX_PAYLOAD) {
                ok = false;
                break;
            }
            memcpy(text + used, s, n);
            used += n;
        }
    }
    if (ok) {
        setstr(group, "text", text);
        setflag(group, "synced", false);
        if (received == (int)msg.total) {
            cJSON *c = NULL;
            cJSON_ArrayForEach(c, chunks) cJSON_DeleteItemFromObject(c, "body");
        }
        cJSON *stored_part;
        char incoming_part[8];
        snprintf(incoming_part, sizeof(incoming_part), "%u", msg.part);
        stored_part = cJSON_GetObjectItem(chunks, incoming_part);
        ok = stored_part && !strcmp(strval(stored_part, "hash"), digest) &&
             !strcmp(strval(group, "text"), text) && !strcmp(strval(group, "sender"), msg.sender) &&
             !flag(group, "synced") && numval(group, "content_version") == received;
        if (ok && !record_save(GW_IN, group)) {
            *failure = record_write_error();
            ok = false;
        }
    }
    free(text);
    cJSON_Delete(group);
    records_unlock();
    return ok;
}
cJSON *mailbox_status(void)
{
    cJSON *o = cJSON_CreateObject();
    int unread = 0, waiting = 0, count = 0, pending = 0, oldest = 0;
    for (int i = 0; i < record_slots(); i++)
        if (record_kind(i)) {
            cJSON *r = record_get(i);
            if (!r)
                continue;
            if (record_kind(i) == GW_IN) {
                if (!flag(r, "synced") || flag(r, "dirty")) {
                    pending++;
                    int created = numval(r, "created");
                    if (created && (!oldest || created < oldest))
                        oldest = created;
                }
                if (!flag(r, "deleted")) {
                    count++;
                    unread += !flag(r, "read");
                }
            } else if (record_kind(i) == GW_OUT)
                waiting += active(r);
            cJSON_Delete(r);
        }
    setflag(o, "sim_ready", *sim_id);
    setflag(o, "cell_registered", registered);
    setflag(o, "sms_tx_ready", registered && pdu_mode && *sim_id && records_ready());
    const char *capacity = record_capacity(o);
    bool channel = !strcmp(rx_mode, "stored") || !strcmp(rx_mode, "direct");
    const char *reason = !channel ? rx_mode : !*sim_id ? "sim_unknown" :
                         !registered ? "not_registered" : capacity ? capacity : "ready";
    setstr(o, "rx_mode", rx_mode);
    setstr(o, "rx_reason", reason);
    setflag(o, "sms_rx_ready", !strcmp(reason, "ready"));
    setflag(o, "time_trusted", utc_now() != 0);
    setflag(o, "storage_writable", records_ready());
    setnum(o, "signal", rssi);
    setnum(o, "inbox_count", count);
    setnum(o, "unread", unread);
    if (waiting > queue_high_water)
        queue_high_water = waiting;
    setnum(o, "queue_high_water", queue_high_water);
    setnum(o, "queued", waiting);
    setnum(o, "oldest_pending_at", oldest);
    setnum(o, "cloud_pending", pending);
    setnum(o, "inbox_bytes", record_bytes(GW_IN));
    setnum(o, "outbox_bytes", record_bytes(GW_OUT));
    cJSON *history = cJSON_AddArrayToObject(o, "signal_history");
    for (unsigned i = 0; i < signal_count; i++) {
        unsigned at = (signal_next + SIGNAL_HISTORY - signal_count + i) % SIGNAL_HISTORY;
        cJSON_AddItemToArray(history, cJSON_CreateNumber(signal_history[at]));
    }
    return o;
}
static bool save_audit(const char *req, const char *owner, const char *path, int result, const char *error)
{
    records_lock();
    unsigned next = 0;
    for (int i = 0; i < record_slots(); i++)
        if (record_kind(i) == GW_AUDIT && record_seq(i) > next)
            next = record_seq(i);
    char id[20];
    snprintf(id, sizeof(id), "audit_%02u", (next + 1) % 24);
    cJSON *entry = cJSON_CreateObject();
    setstr(entry, "id", id);
    setnum(entry, "seq", next + 1);
    setstr(entry, "request_id", req);
    setstr(entry, "owner", owner);
    setstr(entry, "operation", path);
    setnum(entry, "result", result);
    setnum(entry, "created", utc_now());
    if (error) setstr(entry, "error", error);
    bool saved = record_save(GW_AUDIT, entry);
    cJSON_Delete(entry);
    records_unlock();
    return saved;
}
void mailbox_audit(const char *req, const char *owner, const char *path, int result)
{
    save_audit(req, owner, path, result, NULL);
}
// Keep unsuccessful requests visible even if the filesystem is full or read-only.
typedef struct {
    char request[24], owner[41], operation[32], reason[40];
    int status;
    int64_t created;
} failure_t;
static failure_t failures[12];
static unsigned failure_next, failure_count;

void mailbox_failure(const char *request, const char *owner, const char *operation, int status, const char *reason, bool persist)
{
    // Login probes and failed reads never cause flash writes. If recording an authenticated
    // mutation fails (including a full or read-only filesystem), retain it in the RAM ring.
    if (persist && save_audit(request, owner, operation, status, reason)) return;
    records_lock();
    failure_t *f = &failures[failure_next];
    snprintf(f->request, sizeof(f->request), "%s", request);
    snprintf(f->owner, sizeof(f->owner), "%s", owner);
    snprintf(f->operation, sizeof(f->operation), "%s", operation);
    snprintf(f->reason, sizeof(f->reason), "%s", reason);
    f->created = utc_now();
    f->status = status;
    failure_next = (failure_next + 1) % 12;
    if (failure_count < 12) failure_count++;
    records_unlock();
}
cJSON *mailbox_audit_page(void)
{
    records_lock();
    cJSON *a = cJSON_CreateArray();
    for (unsigned j = 0; j < failure_count; j++) {
        const failure_t *f = &failures[(failure_next + 11 - j) % 12];
        cJSON *entry = cJSON_CreateObject();
        setstr(entry, "request_id", f->request);
        setstr(entry, "owner", f->owner);
        setstr(entry, "operation", f->operation);
        setstr(entry, "error", f->reason);
        setnum(entry, "result", f->status);
        setnum(entry, "created", f->created);
        cJSON_AddItemToArray(a, entry);
    }
    unsigned upper = UINT32_MAX;
    for (unsigned j = 0; j < 24; j++) {
        int found = -1;
        unsigned best = 0;
        for (int i = 0; i < record_slots(); i++)
            if (record_kind(i) == GW_AUDIT && record_seq(i) < upper && record_seq(i) > best) {
                found = i;
                best = record_seq(i);
            }
        if (found < 0)
            break;
        cJSON *r = record_get(found);
        if (r)
            cJSON_AddItemToArray(a, r);
        upper = best;
    }
    records_unlock();
    return a;
}
void mailbox_recover(void)
{
    records_lock();
    for (int i = 0; i < record_slots(); i++)
        if (record_kind(i) == GW_OUT) {
            cJSON *r = record_get(i);
            if (r && flag(r, "armed"))
                mailbox_part(r, "unknown", -1, "POWER_INTERRUPTED");
            cJSON_Delete(r);
        }
    records_unlock();
}
cJSON *mailbox_next(void)
{
    records_lock();
    cJSON *pick = NULL;
    for (int i = 0; i < record_slots(); i++)
        if (record_kind(i) == GW_OUT) {
            cJSON *r = record_get(i);
            if (!r || !active(r)) {
                cJSON_Delete(r);
                continue;
            }
            if (flag(r, "armed")) {
                mailbox_part(r, "unknown", -1, "COMMIT_UNCONFIRMED");
                cJSON_Delete(r);
                continue;
            }
            int64_t elapsed = age(r);
            const char *reason = elapsed < 0                        ? "clock_unknown"
                                 : strcmp(sim_id, strval(r, "sim")) ? "original_sim"
                                 : !registered || !pdu_mode         ? "searching"
                                                                    : "";
            if ((elapsed >= 0 ? elapsed : monotime()) >= 600) {
                setstr(r, "status", numval(r, "parts_submitted") ? "partial" : "expired");
                mark_ended(r);
                record_save(GW_OUT, r);
            } else if (*reason && strcmp(reason, strval(r, "hold_reason"))) {
                setstr(r, "status", "waiting_network");
                setstr(r, "hold_reason", reason);
                record_save(GW_OUT, r);
            } else if (!*reason && (!pick || numval(r, "seq") < numval(pick, "seq"))) {
                cJSON_Delete(pick);
                pick = r;
                continue;
            }
            cJSON_Delete(r);
        }
    records_unlock();
    return pick;
}
int mailbox_cancel(const char *id)
{
    records_lock();
    int slot = record_find(id);
    cJSON *r = record_kind(slot) == GW_OUT ? record_get(slot) : NULL;
    int result = 404;
    if (r) {
        result = 409;
        if (!strcmp(strval(r, "status"), "waiting_network") && !flag(r, "armed")) {
            const char *terminal = numval(r, "parts_submitted") ? "partial" : "failed";
            setstr(r, "status", terminal);
            setstr(r, "error", "CANCELLED_BY_ADMIN");
            mark_ended(r);
            result = !strcmp(strval(r, "status"), terminal) && record_save(GW_OUT, r) ? 200 : 507;
        }
    }
    cJSON_Delete(r);
    records_unlock();
    return result;
}
bool mailbox_part(cJSON *r, const char *state, int mr, const char *error)
{    records_lock();
    bool arming = !strcmp(state, "armed");
    int before = numval(r, "parts_submitted");
    bool valid = true;
    if (arming) {
        // A user can abandon a frozen job between staging and the flash commit.
        cJSON *current = record_get(record_find(strval(r, "id")));
        bool still_pending = current && active(current) && !flag(current, "armed") &&
                             numval(current, "parts_submitted") == before;
        cJSON_Delete(current);
        if (!still_pending) {
            records_unlock();
            return false;
        }
        setflag(r, "armed", true);
        setstr(r, "status", "sending");
        setstr(r, "hold_reason", "");
    } else {
        setflag(r, "armed", false);
        int sent = numval(r, "parts_submitted");
        cJSON *parts = cJSON_GetObjectItem(r, "parts");
        cJSON *part = cJSON_CreateObject();
        setnum(part, "number", sent + 1);
        setstr(part, "state", state);
        int64_t observed = utc_now();
        if (!strcmp(state, "submitted") && observed)
            setnum(part, "submitted_at", observed);
        setnum(part, "mr", mr);
        valid = cJSON_AddItemToArray(parts, part) && numval(part, "number") == sent + 1 &&
                !strcmp(strval(part, "state"), state) && cJSON_IsNumber(cJSON_GetObjectItem(part, "mr"));
        if (!strcmp(state, "submitted")) {
            setnum(r, "parts_submitted", ++sent);
            setstr(r, "status", sent == numval(r, "parts_total") ? "submitted" : "queued");
        } else if (!strcmp(state, "unknown")) {
            setnum(r, "parts_unknown", 1);
            setstr(r, "status", "unknown");
        } else
            setstr(r, "status", sent ? "partial" : "failed");
        if (error && *error)
            setstr(r, "error", error);
        if (!active(r))
            mark_ended(r);
    }
    const char *expected = arming                      ? "sending"
                           : !strcmp(state, "unknown") ? "unknown"
                           : !strcmp(state, "submitted")
                               ? (before + 1 == numval(r, "parts_total") ? "submitted" : "queued")
                               : (before ? "partial" : "failed");
    valid = valid && flag(r, "armed") == arming && !strcmp(strval(r, "status"), expected) &&
            numval(r, "parts_submitted") == before + (!strcmp(state, "submitted"));
    bool ok = valid && record_save(GW_OUT, r);
    records_unlock();
    return ok;
}
bool mailbox_delivery(int mr, int status, const char *delivered_at)
{
    records_lock();
    int best = -1;
    unsigned best_seq = 0;
    for (int i = 0; i < record_slots(); i++) {
        if (record_kind(i) != GW_OUT)
            continue;
        cJSON *r = record_get(i);
        if (!r)
            continue;
        cJSON *parts = cJSON_GetObjectItem(r, "parts"), *part = NULL;
        bool found = false;
        cJSON_ArrayForEach(part, parts)
            if (numval(part, "mr") == mr && !strcmp(strval(part, "state"), "submitted") &&
                !cJSON_HasObjectItem(part, "delivery")) {
                found = true;
                break;
            }
        if (found && record_seq(i) > best_seq) {
            best_seq = record_seq(i);
            best = i;
        }
        cJSON_Delete(r);
    }
    bool ok = false;
    if (best >= 0) {
        cJSON *r = record_get(best);
        if (!r) {
            records_unlock();
            return false;
        }
        cJSON *parts = cJSON_GetObjectItem(r, "parts");
        cJSON *part = NULL;
        cJSON_ArrayForEach(part, parts)
            if (numval(part, "mr") == mr && !strcmp(strval(part, "state"), "submitted") &&
                !cJSON_HasObjectItem(part, "delivery")) {
                setstr(part, "delivery", status == 0 ? "delivered" : "delivery_failed");
                setnum(part, "delivery_code", status);
                if (delivered_at && *delivered_at)
                    setstr(part, "delivery_at", delivered_at);
                break;
            }
        int total = numval(r, "parts_total"), delivered = 0, failed = 0;
        cJSON_ArrayForEach(part, parts) {
            const char *state = strval(part, "delivery");
            if (!strcmp(state, "delivered"))
                delivered++;
            else if (!strcmp(state, "delivery_failed"))
                failed++;
        }
        setstr(r, "delivery_status",
               failed ? "failed" : delivered && delivered == total ? "delivered"
                                       : delivered ? "partial" : "unconfirmed");
        ok = record_save(GW_OUT, r);
        cJSON_Delete(r);
    }
    records_unlock();
    return ok;
}
