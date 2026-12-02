#include "scheduler.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "mailbox.h"
#include "pdu.h"
#include "records.h"
#include "values.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SCHEDULE_LIMIT 16
#define RUN_LIMIT 20
#define DEFAULT_RETRY_MINUTES 10

static const char *TAG = "gateway_sched";

static int64_t number64(const cJSON *o, const char *key)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, key);
    return cJSON_IsNumber(v) ? (int64_t)v->valuedouble : 0;
}

static bool valid_repeat(const char *value)
{
    return !strcmp(value, "none") || !strcmp(value, "daily") || !strcmp(value, "weekly");
}

static const char *repeat_of(const cJSON *o)
{
    const char *value = strval(o, "repeat");
    return valid_repeat(value) ? value : "none";
}

static bool enabled_of(const cJSON *o)
{
    return cJSON_HasObjectItem(o, "enabled") ? flag(o, "enabled") : true;
}

static int retry_minutes_of(const cJSON *o)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, "retry_minutes");
    if (!cJSON_IsNumber(v))
        return DEFAULT_RETRY_MINUTES;
    int minutes = v->valueint;
    return minutes < 0 ? 0 : minutes > 60 ? 60 : minutes;
}

static bool terminal(const cJSON *o)
{
    const char *status = strval(o, "status");
    return !strcmp(status, "done") || !strcmp(status, "failed");
}

static int error_reply(cJSON **reply, int status, const char *code)
{
    *reply = cJSON_CreateObject();
    if (*reply)
        setstr(*reply, "code", code);
    return status;
}

static void run_id_for(const cJSON *schedule, char out[37])
{
    char at[24];
    snprintf(at, sizeof(at), "%lld", (long long)number64(schedule, "at"));
    const char *fields[] = {strval(schedule, "id"), at};
    char digest[65];
    hash_fields(digest, fields, 2);
    strcpy(out, "run_");
    memcpy(out + 4, digest, 32);
    out[36] = 0;
}

static int64_t next_time(const cJSON *schedule, int64_t now)
{
    int64_t at = number64(schedule, "at");
    const char *repeat = repeat_of(schedule);
    int64_t step = !strcmp(repeat, "daily") ? 86400 : !strcmp(repeat, "weekly") ? 604800 : 0;
    if (!step || at > now)
        return at;
    return at + ((now - at) / step + 1) * step;
}

static void make_room_for_run(const char *id)
{
    if (record_find(id) >= 0)
        return;
    for (;;) {
        int count = 0, oldest = -1;
        unsigned seq = UINT32_MAX;
        for (int i = 0; i < record_slots(); i++) {
            if (record_kind(i) != GW_RUN)
                continue;
            count++;
            if (record_seq(i) < seq) {
                seq = record_seq(i);
                oldest = i;
            }
        }
        if (count < RUN_LIMIT || oldest < 0 || !record_drop(oldest))
            break;
    }
}

static void advance_schedule(cJSON *schedule, const cJSON *run, int64_t now)
{
    const char *outbox = strval(run, "outbox_id"), *error = strval(run, "error");
    setnum(schedule, "run_count", numval(schedule, "run_count") + 1);
    setnum(schedule, "executed_at", number64(run, "created"));
    if (*outbox)
        setstr(schedule, "outbox_id", outbox);
    else
        cJSON_DeleteItemFromObject(schedule, "outbox_id");
    if (*error)
        setstr(schedule, "error", error);
    else
        cJSON_DeleteItemFromObject(schedule, "error");
    if (!strcmp(repeat_of(schedule), "none")) {
        setstr(schedule, "status", !strcmp(strval(run, "status"), "accepted") ? "done" : "failed");
    } else {
        setstr(schedule, "status", "pending");
        setnum(schedule, "at", next_time(schedule, now));
    }
    if (!record_save(GW_SCHED, schedule))
        ESP_LOGW(TAG, "Cannot update schedule %s", strval(schedule, "id"));
}

static void finish(cJSON *schedule, const char *run_id, bool success, const char *error,
                   const char *outbox, int parts, int64_t now)
{
    const char *id = strval(schedule, "id");
    if (strncmp(id, "sch_", 4) || strlen(id) != 36)
        return;
    cJSON *run = cJSON_CreateObject();
    if (run) {
        setstr(run, "id", run_id);
        setstr(run, "schedule_id", id);
        setstr(run, "to", strval(schedule, "to"));
        setstr(run, "text", strval(schedule, "text"));
        setnum(run, "scheduled_at", number64(schedule, "at"));
        setnum(run, "created", now);
        setnum(run, "parts_total", parts > 0 ? parts : numval(schedule, "parts_total"));
        setstr(run, "status", success ? "accepted" : "failed");
        if (*outbox)
            setstr(run, "outbox_id", outbox);
        if (*error)
            setstr(run, "error", error);
        make_room_for_run(run_id);
        if (record_save(GW_RUN, run))
            advance_schedule(schedule, run, now);
        else
            ESP_LOGW(TAG, "Cannot save scheduled run %s", run_id);
        cJSON_Delete(run);
    } else
        ESP_LOGW(TAG, "Cannot allocate scheduled run");
}

static int create_locked(const cJSON *body, cJSON **reply)
{
    const char *text = strval(body, "text");
    char phone[18];
    if (!gw_phone(strval(body, "to"), phone))
        return error_reply(reply, 422, "INVALID_NUMBER");
    const char *repeat = strval(body, "repeat");
    if (*repeat && !valid_repeat(repeat))
        return error_reply(reply, 422, "INVALID_INPUT");
    if (!*repeat)
        repeat = "none";
    int retry = retry_minutes_of(body);
    if (cJSON_HasObjectItem(body, "retry_minutes") &&
        !cJSON_IsNumber(cJSON_GetObjectItemCaseSensitive(body, "retry_minutes")))
        return error_reply(reply, 422, "INVALID_INPUT");
    if (cJSON_HasObjectItem(body, "enabled") &&
        !cJSON_IsBool(cJSON_GetObjectItemCaseSensitive(body, "enabled")))
        return error_reply(reply, 422, "INVALID_INPUT");
    gw_pdus_t *pdus = malloc(sizeof(*pdus));
    if (!pdus)
        return error_reply(reply, 507, "STORAGE_FULL");
    const char *error = gw_encode(phone, text, 0, pdus);
    int parts = error ? 0 : (int)pdus->count;
    free(pdus);
    if (error)
        return error_reply(reply, 422, error);
    int64_t at = number64(body, "at"), now = utc_now();
    if (at <= 0)
        return error_reply(reply, 422, "INVALID_INPUT");
    if (now && at <= now)
        return error_reply(reply, 422, "SCHEDULE_PAST");
    if (now && at > now + 366LL * 86400)
        return error_reply(reply, 422, "INVALID_INPUT");
    int count = 0, oldest = -1;
    unsigned seq = UINT32_MAX;
    for (int i = 0; i < record_slots(); i++) {
        if (record_kind(i) != GW_SCHED)
            continue;
        count++;
        cJSON *r = record_get(i);
        if (r && terminal(r) && record_seq(i) < seq) {
            seq = record_seq(i);
            oldest = i;
        }
        cJSON_Delete(r);
    }
    if (count >= SCHEDULE_LIMIT && (oldest < 0 || !record_drop(oldest)))
        return error_reply(reply, 409, "SCHEDULE_FULL");
    cJSON *o = cJSON_CreateObject();
    if (!o)
        return error_reply(reply, 507, "STORAGE_FULL");
    char id[37] = "sch_";
    random_hex(id + 4, 16);
    setstr(o, "id", id);
    setstr(o, "to", phone);
    setstr(o, "text", text);
    setstr(o, "repeat", repeat);
    setnum(o, "retry_minutes", retry);
    setflag(o, "enabled", !cJSON_HasObjectItem(body, "enabled") ||
                              cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(body, "enabled")));
    setnum(o, "at", at);
    setnum(o, "created", now);
    setnum(o, "parts_total", parts);
    setnum(o, "run_count", 0);
    setstr(o, "status", "pending");
    if (!record_save(GW_SCHED, o)) {
        cJSON_Delete(o);
        return error_reply(reply, 507, "STORAGE_FULL");
    }
    *reply = o;
    return 202;
}

int scheduler_create(const cJSON *body, cJSON **reply)
{
    *reply = NULL;
    if (!cJSON_IsObject(body))
        return error_reply(reply, 400, "INVALID_INPUT");
    records_lock();
    int status = create_locked(body, reply);
    records_unlock();
    return status;
}

int scheduler_update(const char *id, const cJSON *body, cJSON **reply)
{
    *reply = NULL;
    if (!id || strncmp(id, "sch_", 4) || strlen(id) != 36 || !cJSON_IsObject(body))
        return error_reply(reply, 400, "INVALID_INPUT");
    records_lock();
    int slot = record_find(id);
    cJSON *schedule = record_kind(slot) == GW_SCHED ? record_get(slot) : NULL;
    if (!schedule) {
        records_unlock();
        return error_reply(reply, 404, "NOT_FOUND");
    }
    int status = 0;
    int64_t now = utc_now();
    if (cJSON_HasObjectItem(body, "to")) {
        char phone[18];
        if (!gw_phone(strval(body, "to"), phone)) {
            status = 422;
        } else
            setstr(schedule, "to", phone);
    }
    if (!status && cJSON_HasObjectItem(body, "text")) {
        gw_pdus_t *pdus = malloc(sizeof(*pdus));
        const char *error = pdus ? gw_encode(strval(schedule, "to"), strval(body, "text"), 0, pdus)
                                 : "STORAGE_FULL";
        if (pdus) {
            if (!error)
                setnum(schedule, "parts_total", pdus->count);
            free(pdus);
        }
        if (error)
            status = !strcmp(error, "STORAGE_FULL") ? 507 : 422;
        else
            setstr(schedule, "text", strval(body, "text"));
    }
    if (!status && cJSON_HasObjectItem(body, "at")) {
        int64_t at = number64(body, "at");
        if (at <= 0 || (now && at <= now) ||
            (now && at > now + 366LL * 86400))
            status = 422;
        else
            setnum(schedule, "at", at);
    }
    if (!status && cJSON_HasObjectItem(body, "repeat")) {
        const char *repeat = strval(body, "repeat");
        if (!valid_repeat(repeat))
            status = 422;
        else
            setstr(schedule, "repeat", repeat);
    }
    if (!status && cJSON_HasObjectItem(body, "retry_minutes")) {
        const cJSON *v = cJSON_GetObjectItemCaseSensitive(body, "retry_minutes");
        if (!cJSON_IsNumber(v) || v->valueint < 0 || v->valueint > 60)
            status = 422;
        else
            setnum(schedule, "retry_minutes", v->valueint);
    }
    if (!status && cJSON_HasObjectItem(body, "enabled")) {
        const cJSON *v = cJSON_GetObjectItemCaseSensitive(body, "enabled");
        if (!cJSON_IsBool(v))
            status = 422;
        else
            setflag(schedule, "enabled", cJSON_IsTrue(v));
    }
    if (!status && (cJSON_HasObjectItem(body, "at") || cJSON_HasObjectItem(body, "enabled"))) {
        if (enabled_of(schedule) && number64(schedule, "at") > now) {
            setstr(schedule, "status", "pending");
            cJSON_DeleteItemFromObject(schedule, "error");
            cJSON_DeleteItemFromObject(schedule, "outbox_id");
        }
    }
    if (status) {
        cJSON_Delete(schedule);
        records_unlock();
        return error_reply(reply, status, status == 507 ? "STORAGE_FULL" : "INVALID_INPUT");
    }
    if (!record_save(GW_SCHED, schedule)) {
        cJSON_Delete(schedule);
        records_unlock();
        return error_reply(reply, 507, "STORAGE_FULL");
    }
    *reply = schedule;
    records_unlock();
    return 200;
}

int scheduler_cancel(const char *id)
{
    if (!id || strncmp(id, "sch_", 4) || strlen(id) != 36)
        return 404;
    records_lock();
    int i = record_find(id);
    if (i < 0 || record_kind(i) != GW_SCHED) {
        records_unlock();
        return 404;
    }
    bool ok = record_drop(i);
    records_unlock();
    return ok ? 200 : 507;
}

cJSON *scheduler_page(void)
{
    cJSON *o = cJSON_CreateObject();
    if (!o)
        return NULL;
    cJSON *items = cJSON_AddArrayToObject(o, "items"),
           *runs = cJSON_AddArrayToObject(o, "records");
    if (!items || !runs) {
        cJSON_Delete(o);
        return NULL;
    }
    records_lock();
    for (int i = 0; i < record_slots(); i++) {
        int kind = record_kind(i);
        if (kind != GW_SCHED && kind != GW_RUN)
            continue;
        cJSON *r = record_get(i);
        if (!r)
            continue;
        if (kind == GW_SCHED)
            cJSON_AddItemToArray(items, r);
        else
            cJSON_AddItemToArray(runs, r);
    }
    records_unlock();
    return o;
}

static void execute(cJSON *schedule, bool expired, int64_t now)
{
    char run_id[37];
    run_id_for(schedule, run_id);
    int slot = record_find(run_id);
    if (record_kind(slot) == GW_RUN) {
        cJSON *run = record_get(slot);
        if (run)
            advance_schedule(schedule, run, now);
        cJSON_Delete(run);
        return;
    }

    cJSON *reply = NULL;
    int status = mailbox_scheduled_receipt(run_id, schedule, number64(schedule, "at"), &reply);
    if (status == 507) {
        cJSON_Delete(reply);
        return;
    }
    if (status == 404) {
        if (expired) {
            finish(schedule, run_id, false, "SCHEDULE_EXPIRED", "", 0, now);
            return;
        }
        status = mailbox_enqueue("admin", run_id, schedule, &reply);
    }
    if ((status == 200 || status == 202) && *strval(reply, "id")) {
        finish(schedule, run_id, true, "", strval(reply, "id"), numval(reply, "parts_total"), now);
    } else if (status == 400 || status == 409 || status == 422 ||
               (!expired && status != 200 && status != 202 && retry_minutes_of(schedule) == 0)) {
        const char *code = strval(reply, "code");
        finish(schedule, run_id, false, *code ? code : status == 429 ? "RATE_LIMITED" : "SEND_FAILED",
               "", 0, now);
    }
    cJSON_Delete(reply);
}

static void tick(void)
{
    int64_t now = utc_now();
    if (!now)
        return;
    records_lock();
    int due = -1, expired = -1;
    int64_t due_at = INT64_MAX;
    for (int i = 0; i < record_slots(); i++) {
        if (record_kind(i) != GW_SCHED)
            continue;
        cJSON *r = record_get(i);
        if (r && enabled_of(r) && !strcmp(strval(r, "status"), "pending")) {
            int64_t at = number64(r, "at");
            if (at > 0 && at <= now) {
                int retry = retry_minutes_of(r);
                if (retry > 0 && now > at + (int64_t)retry * 60) {
                    if (expired < 0)
                        expired = i;
                } else if (at < due_at) {
                    due_at = at;
                    due = i;
                }
            }
        }
        cJSON_Delete(r);
    }
    int selected = expired >= 0 ? expired : due;
    if (selected >= 0) {
        cJSON *schedule = record_get(selected);
        if (schedule)
            execute(schedule, expired >= 0, now);
        cJSON_Delete(schedule);
    }
    records_unlock();
}

static void scheduler_task(void *unused)
{
    (void)unused;
    for (;;) {
        tick();
        vTaskDelay(pdMS_TO_TICKS(5000));
    }
}

void scheduler_start(void)
{
    if (xTaskCreate(scheduler_task, "gw_sched", 5120, NULL, 2, NULL) != pdPASS)
        ESP_LOGE(TAG, "Cannot start scheduler");
}
